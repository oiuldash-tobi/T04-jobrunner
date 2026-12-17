#define _GNU_SOURCE
#include "jobs.h"
#include "scheduler.h"
#include <arpa/inet.h>
#include <errno.h>
#include <stdatomic.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <unistd.h>

#define CONNECTIONS 256
#define LINE_SIZE 8192
#define CAPTURE 65536

/* Fixed addresses are essential: Job.worker points into this array. */
static Worker workers[CONNECTIONS];
struct connection { int fd; bool used, registered; };
static struct connection peers[CONNECTIONS];
static JobTable table;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t drained = PTHREAD_COND_INITIALIZER;
static bool stopping;
static size_t live;

/* Producers only copy into this bounded FIFO. Only the logger touches stdout.
 * A stalled consumer may lose events once the FIFO fills. */
#define LOG_SLOTS 1024
#define LOG_LINE 256
static char messages[LOG_SLOTS][LOG_LINE];
static size_t head, queued;
static bool log_closed;
static atomic_ulong dropped_events;
/* Retain evidence of every lost event even after a warning is attempted. */
static atomic_bool log_loss;
static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t log_ready = PTHREAD_COND_INITIALIZER;

static void event(const char *format, ...)
{
    pthread_mutex_lock(&log_lock);
    if (queued < LOG_SLOTS) {
        va_list args;
        va_start(args, format);
        vsnprintf(messages[(head + queued) % LOG_SLOTS], LOG_LINE, format, args);
        va_end(args);
        queued++;
        pthread_cond_signal(&log_ready);
    } else {
        atomic_fetch_add(&dropped_events, 1);
        atomic_store(&log_loss, true);
    }
    pthread_mutex_unlock(&log_lock);
}

static void *write_events(void *unused)
{
    (void)unused;
    for (;;) {
        char line[LOG_LINE];
        pthread_mutex_lock(&log_lock);
        while (!queued && !log_closed)
            pthread_cond_wait(&log_ready, &log_lock);
        if (!queued) {
            pthread_mutex_unlock(&log_lock);
            return NULL;
        }
        memcpy(line, messages[head], sizeof(line));
        head = (head + 1) % LOG_SLOTS;
        queued--;
        pthread_mutex_unlock(&log_lock);

        unsigned long dropped = atomic_exchange(&dropped_events, 0);
        if (dropped)
            dprintf(STDOUT_FILENO, "server: warning: %lu log events dropped\n", dropped);
        size_t left = strlen(line);
        const char *next = line;
        while (left) {
            ssize_t n = write(STDOUT_FILENO, next, left);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            left -= (size_t)n;
            next += n;
        }
    }
}

static bool number(const char *s, unsigned long max, unsigned long *value)
{
    if (!s || !*s || s[strspn(s,"0123456789")])
        return false;
    errno = 0;
    *value = strtoul(s, NULL, 10);
    return !errno && *value <= max;
}

/* Called under lock. A partial frame invalidates the connection. */
static int send_control(Worker *worker, const char *line)
{
    int fd = peers[worker - workers].fd;
    size_t size = strlen(line);
    if (send(fd, line, size, MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)size)
        return 0;
    worker->connected = false;
    shutdown(fd, SHUT_RDWR);
    return -1;
}

static int assign(Worker *worker, Job *job)
{
    const JobData *data = jobs_data_const(&table, job);
    char line[LINE_SIZE];
    int n = snprintf(line, sizeof(line), "ASSIGN %s %u %s\n",
                     job->id, job->timeout_seconds, data->command);
    return n > 0 && (size_t)n < sizeof(line) ? send_control(worker, line) : -1;
}

static void trace(const Job *j, size_t w, unsigned int base, long effective,
                  unsigned int timeout, long waited)
{
    event("server: job %s sent to worker %zu (base=%u eff=%ld timeout=%u waited=%lds)\n",
           j->id, w, base, effective, timeout, waited);
}

static void dispatch(void)
{
    if (!stopping && scheduler_dispatch(table.jobs, table.count, workers, CONNECTIONS,
                                        time(NULL), assign, trace) < 0)
        event("server: dispatch failed\n");
}

static bool decode_state(char *s, struct job_result *r)
{
    unsigned long n;
    if (!strcmp(s,"CANCELLED"))
        r->state = JOB_CANCELLED;
    else if (!strcmp(s,"KILLED TIMEOUT")) {
        r->state = JOB_KILLED;
        r->kill_reason = JOB_KILL_TIMEOUT;
    } else if (!strncmp(s,"DONE ",5) && number(s+5,255,&n)) {
        r->state = JOB_DONE;
        r->exit_code = (int)n;
    } else if (!strncmp(s,"KILLED SIGNAL ",14) && number(s+14,NSIG-1,&n) && n) {
        r->state = JOB_KILLED;
        r->kill_reason = JOB_KILL_SIGNAL;
        r->signal_number = (int)n;
    } else return false;
    return true;
}

static bool read_line(FILE *in, char *line)
{
    for (size_t i=0; i<LINE_SIZE; i++) {
        int c = fgetc(in);
        if (c == EOF || c == 0) return false;
        if (c == '\n') { line[i] = 0; return true; }
        line[i] = (char)c;
    }
    return false;
}

static void worker_stream(struct connection *peer, FILE *in, unsigned long k)
{
    Worker *w = &workers[peer-peers];
    pthread_mutex_lock(&lock);
    *w = (Worker){ .connected=true, .max_slots=(int)k };
    peer->registered = true;
    dispatch();
    pthread_mutex_unlock(&lock);

    char line[LINE_SIZE];
    unsigned char output[CAPTURE];
    while (read_line(in,line)) {
        char *tail = line;
        char *verb = strsep(&tail," ");
        char *id = strsep(&tail," ");
        char *length = strsep(&tail," ");
        struct job_result r = {0};
        unsigned long bytes;
        if (strcmp(verb,"REPORT") || !id || !tail || !number(length,CAPTURE,&bytes) ||
            !decode_state(tail,&r) || fread(output,1,bytes,in) != bytes)
            break;
        pthread_mutex_lock(&lock);
        Job *job = jobs_find(&table,id);
        if (job && job->worker == w && w->active_jobs > 0) {
            enum jobs_report_result result = jobs_complete(&table,id,&r,output,bytes);
            if (result == JOBS_REPORT_SAVED ||
                result == JOBS_REPORT_LATE_SAVED_AFTER_CANCEL) {
                char status[128];
                if (!jobs_format_status(&table,id,status,sizeof(status)))
                    event("server: job finished %s\n", status);
                w->active_jobs--;
                dispatch();
            } else if (result == JOBS_REPORT_ERROR)
                event("server: completion failed for %s\n", id);
        }
        pthread_mutex_unlock(&lock);
    }
}

static void client_request(char *line, int fd)
{
    char *tail = line;
    char *verb = strsep(&tail," ");
    char reply[LINE_SIZE] = "ERR invalid request\n";
    FILE *body = NULL;
    pthread_mutex_lock(&lock);
    if (!strcmp(verb,"SUBMIT") && tail) {
        char *seconds = strsep(&tail," ");
        char *priority = strsep(&tail," ");
        unsigned long t, p;
        if (tail && *tail && number(seconds,UINT_MAX,&t) && t && number(priority,9,&p)) {
            struct job_request request = { tail,(unsigned int)t,(unsigned int)p };
            char id[64];
            if (!jobs_submit(&table,&request,id,sizeof(id))) {
                event("server: job %s accepted\n", id);
                snprintf(reply,sizeof(reply),"%s\n",id);
                dispatch();
            } else strcpy(reply,"ERR submission failed\n");
        }
    } else if (tail && strlen(tail)<64 && !strchr(tail,' ') &&
               (!strcmp(verb,"STATUS") || !strcmp(verb,"CANCEL") || !strcmp(verb,"FETCH"))) {
        Job *j = jobs_find(&table,tail);
        if (!j) snprintf(reply,sizeof(reply),"%s UNKNOWN\n",tail);
        else if (!strcmp(verb,"STATUS")) {
            if (!jobs_format_status(&table,tail,reply,sizeof(reply)-1)) strcat(reply,"\n");
        } else if (!strcmp(verb,"CANCEL")) {
            Worker *w = j->worker;
            int running = 0;
            int rc = jobs_cancel(&table,tail,&running);
            if (rc == 1) snprintf(reply,sizeof(reply),"%s ALREADY FINISHED\n",tail);
            if (!rc) {
                snprintf(reply,sizeof(reply),"%s CANCELLED\n",tail);
                if (running && w) {
                    char msg[96];
                    snprintf(msg,sizeof(msg),"KILL %s\n",tail);
                    send_control(w,msg);
                    dispatch();
                }
            }
        } else {
            body = tmpfile();
            int rc = body ? jobs_fetch(&table,tail,fileno(body)) : -1;
            if (!rc) {
                off_t length = lseek(fileno(body),0,SEEK_CUR);
                rewind(body);
                snprintf(reply,sizeof(reply),"OK %lld\n",(long long)length);
            } else {
                if (body) fclose(body);
                body = NULL;
                strcpy(reply,rc == 1 ? "NOT FINISHED\n" : "ERR fetch failed\n");
            }
        }
    }
    pthread_mutex_unlock(&lock);
    /* Only this thread writes client responses. Shutdown interrupts a slow reader. */
    FILE *out = fdopen(dup(fd),"wb");
    if (out) {
        fputs(reply,out);
        char buffer[8192];
        size_t n;
        while (body && (n=fread(buffer,1,sizeof(buffer),body)) && fwrite(buffer,1,n,out)==n) {}
        fclose(out);
    }
    if (body) fclose(body);
}

static void *serve_connection(void *arg)
{
    struct connection *p = arg;
    FILE *in = fdopen(p->fd,"rb");
    char line[LINE_SIZE];
    if (in && read_line(in,line)) {
        unsigned long k;
        if (!strncmp(line,"WORKER ",7) && number(line+7,INT_MAX,&k) && k) {
            pthread_mutex_lock(&lock);
            event("server: worker connected (connection %zu, K=%lu)\n",
                  (size_t)(p-peers), k);
            pthread_mutex_unlock(&lock);

            worker_stream(p,in,k);
        } else {
            pthread_mutex_lock(&lock);
            event("server: client connected (connection %zu)\n",
                  (size_t)(p-peers));
            pthread_mutex_unlock(&lock);

            client_request(line,p->fd);
        }
    }
    pthread_mutex_lock(&lock);
    if (p->registered) {
        if (jobs_worker_disconnected(&table,&workers[p-peers]) < 0) {
            /* Durable requeue failed. Stop before this slot address can be reused. */
            stopping = true;
            kill(getpid(),SIGTERM);
        }
        dispatch();
    }
    if (in) fclose(in); else close(p->fd);
    p->used = false;
    live--;
    pthread_cond_signal(&drained);
    pthread_mutex_unlock(&lock);
    return NULL;
}

static void accept_peer(int listener)
{
    int fd = accept4(listener,NULL,NULL,SOCK_CLOEXEC);
    if (fd < 0) return;
    pthread_mutex_lock(&lock);
    size_t i=0;
    while (i<CONNECTIONS && peers[i].used) i++;
    if (i<CONNECTIONS && !stopping) {
        peers[i]=(struct connection){ .fd=fd,.used=true };
        pthread_t thread;
        if (!pthread_create(&thread,NULL,serve_connection,&peers[i])) {
            pthread_detach(thread);
            live++;
            fd=-1;
        } else peers[i].used=false;
    }
    pthread_mutex_unlock(&lock);
    if (fd>=0) close(fd);
}

int main(int argc, char **argv)
{
    unsigned long port;
    if (argc!=2 || !number(argv[1],65535,&port) || !port) return 1;
    signal(SIGPIPE,SIG_IGN);
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask,SIGTERM);
    if (pthread_sigmask(SIG_BLOCK,&mask,NULL)) return 1;
    int sigfd=signalfd(-1,&mask,SFD_CLOEXEC);
    int listener=socket(AF_INET,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    int one=1;
    struct sockaddr_in addr={ .sin_family=AF_INET,.sin_port=htons(port),.sin_addr={htonl(INADDR_ANY)} };
    if (sigfd<0 || listener<0 || setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one)) ||
        bind(listener,(struct sockaddr *)&addr,sizeof(addr))) {
        perror("server: startup");
        return 1;
    }
    pthread_mutex_lock(&lock);
    pthread_t logger;
    if (pthread_create(&logger,NULL,write_events,NULL)) return 1;
    if (jobs_init(&table,"jobs.log")) { perror("server: journal"); return 1; }
    dispatch();
    pthread_mutex_unlock(&lock);
    if (listen(listener,128)) { perror("server: listen"); return 1; }
    event("server: listening on port %lu\n",port);
    struct pollfd fds[]={{listener,POLLIN,0},{sigfd,POLLIN,0}};
    for (;;) {
        if (poll(fds,2,-1)<0) { if(errno==EINTR) continue; break; }
        if (fds[1].revents) break;
        if (fds[0].revents & POLLIN) accept_peer(listener);
    }
    close(listener);
    event("server: shutting down\n");
    pthread_mutex_lock(&lock);
    stopping=true;
    for (size_t i=0;i<CONNECTIONS;i++)
        if(peers[i].used) shutdown(peers[i].fd,SHUT_RDWR);
    while(live) pthread_cond_wait(&drained,&lock);
    jobs_destroy(&table);
    pthread_mutex_unlock(&lock);
    close(sigfd);
    pthread_mutex_lock(&log_lock);
    log_closed = true;
    pthread_cond_signal(&log_ready);
    pthread_mutex_unlock(&log_lock);
    struct timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_nsec += 100000000;
    if (deadline.tv_nsec >= 1000000000) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000;
    }
    /* Connections and journal are already closed. Bound the final log drain. */
    if (pthread_clockjoin_np(logger, NULL, CLOCK_MONOTONIC, &deadline)) {
        /* Undelivered log lines are reflected in the process exit status. */
        _exit(2);
    }
    return atomic_load(&log_loss) ? 2 : 0;
}
