#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "jobrunner.h"

#define OUTPUT_LIMIT (64u * 1024u)
#define TICK_MS 20
#define SHUTDOWN_REPORT_MS 1400

enum stop_reason { NATURAL, TIME_LIMIT, CANCELLATION, SHUTDOWN };

struct job {
    struct job *next;
    char *id;
    pid_t pid;
    int pipe_fd;
    int64_t deadline;
    enum stop_reason reason;
    int leader_exited;
    int status;
    size_t size;
    unsigned char output[OUTPUT_LIMIT];
    char *header;
    size_t header_size;
    size_t sent;
};

struct worker {
    int socket;
    unsigned int capacity, count;
    struct job *jobs;
    struct job *writing;  /* A partial report owns the stream until its last byte. */
    char *line;
    size_t used, allocated;
};

static volatile sig_atomic_t stopping;
static volatile sig_atomic_t serving;

static void on_term(int signal_number)
{
    (void)signal_number;
    if (!serving)
        _exit(0);  /* DNS or connect, before any job exists. */
    stopping = 1;
}

static sigset_t original_mask;
static sigset_t poll_mask;

static void on_child(int signal_number)
{
    (void)signal_number;
}

static int64_t monotonic_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int positive_number(const char *text, unsigned int limit, unsigned int *out)
{
    unsigned int value = 0;
    if (!*text)
        return -1;
    for (; *text; text++) {
        if (*text < '0' || *text > '9')
            return -1;
        unsigned int digit = (unsigned int)(*text - '0');
        if (value > (limit - digit) / 10)
            return -1;
        value = value * 10 + digit;
    }
    *out = value;
    return value ? 0 : -1;
}

static int nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    return flags < 0 ? -1 : fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static int connect_server(const char *host, const char *port)
{
    struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM,
                              .ai_flags = AI_NUMERICSERV };
    struct addrinfo *list;
    if (getaddrinfo(host, port, &hints, &list) != 0)
        return -1;
    int fd = -1;
    for (struct addrinfo *a = list; a; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
        if (fd < 0)
            continue;
        if (connect(fd, a->ai_addr, a->ai_addrlen) == 0)
            break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(list);
    return fd;
}

static int register_worker(struct worker *w)
{
    char line[64];
    size_t len = (size_t)snprintf(line, sizeof(line), "WORKER %u\n", w->capacity);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(w->socket, line + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        sent += (size_t)n;
    }
    return nonblocking(w->socket);
}

static void exec_command(int read_end, int write_end, const char *command)
{
    if (sigprocmask(SIG_SETMASK, &original_mask, NULL) < 0)
        _exit(126);
    if (setpgid(0, 0) < 0)
        _exit(126);
    close(read_end);
    int input = open("/dev/null", O_RDONLY);
    if (input < 0 || dup2(input, STDIN_FILENO) < 0 ||
        dup2(write_end, STDOUT_FILENO) < 0 || dup2(write_end, STDERR_FILENO) < 0)
        _exit(126);
    if (input > STDERR_FILENO)
        close(input);
    close(write_end);
    /* The socket and all other jobs' pipes are close-on-exec. */
    execl("/bin/sh", "sh", "-c", command, (char *)NULL);
    _exit(127);
}

static int run_job(struct worker *w, const char *id, unsigned int timeout,
                   const char *command)
{
    struct job *job = calloc(1, sizeof(*job));
    int ends[2];
    if (!job)
        return -1;
    job->id = strdup(id);
    if (!job->id || pipe2(ends, O_CLOEXEC) < 0)
        goto fail;
    if (nonblocking(ends[0]) < 0)
        goto fail_pipe;
    job->deadline = monotonic_ms() + (int64_t)timeout * 1000;
    job->pid = fork();
    if (job->pid == 0)
        exec_command(ends[0], ends[1], command);
    if (job->pid < 0)
        goto fail_pipe;
    /* Both sides establish the group. EACCES means exec already succeeded. */
    if (setpgid(job->pid, job->pid) < 0 && errno != EACCES && errno != ESRCH) {
        kill(job->pid, SIGKILL);
        while (waitpid(job->pid, NULL, 0) < 0 && errno == EINTR) {}
        goto fail_pipe;
    }
    close(ends[1]);
    job->pipe_fd = ends[0];
    job->next = w->jobs;
    w->jobs = job;
    w->count++;
    int log_fd = open("/dev/tty", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (log_fd >= 0) {
        dprintf(log_fd,
                "worker: job %s started (PID=%ld, slots=%u/%u)\n",
                job->id, (long)job->pid, w->count, w->capacity);
        close(log_fd);
    }
    return 0;

fail_pipe:
    close(ends[0]);
    close(ends[1]);
fail:
    free(job->id);
    free(job);
    return -1;
}

static int drain_output(struct job *job)
{
    unsigned char buffer[8192];
    /* Bound each turn so one noisy job cannot starve another job's timer. */
    size_t budget = OUTPUT_LIMIT;
    while (job->pipe_fd >= 0 && budget > 0) {
        ssize_t n = read(job->pipe_fd, buffer, sizeof(buffer));
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return 0;
        if (n < 0)
            return -1;
        if (n == 0) {
            close(job->pipe_fd);
            job->pipe_fd = -1;
            break;
        }
        size_t keep = OUTPUT_LIMIT - job->size;
        if (keep > (size_t)n)
            keep = (size_t)n;
        memcpy(job->output + job->size, buffer, keep);
        job->size += keep;
        budget -= (size_t)n;
    }
    return 0;
}

/* Observe before signalling. WNOWAIT pins the leader PID until group cleanup. */
static int update_leader(struct job *job, enum stop_reason request)
{
    if (job->leader_exited)
        return 0;
    siginfo_t info = {0};
    if (waitid(P_PID, job->pid, &info, WEXITED | WNOHANG | WNOWAIT) < 0)
        return errno == EINTR ? 0 : -1;
    if (info.si_pid) {
        job->leader_exited = 1;
        /* The shell may have left background children in this group. */
        if (kill(-job->pid, SIGKILL) < 0 && errno != ESRCH)
            return -1;
    } else if (job->reason == NATURAL && request != NATURAL) {
        if (kill(-job->pid, SIGKILL) == 0)
            job->reason = request;
        else if (errno != ESRCH)
            return -1;
    }
    return 0;
}

static struct job_result result_for(const struct job *job)
{
    struct job_result result = {0};
    if (WIFEXITED(job->status)) {
        result.state = JOB_DONE;
        result.exit_code = WEXITSTATUS(job->status);
    } else if (WIFSIGNALED(job->status)) {
        result.signal_number = WTERMSIG(job->status);
        result.state = JOB_KILLED;
        result.kill_reason = JOB_KILL_SIGNAL;
        if (result.signal_number == SIGKILL && job->reason == TIME_LIMIT)
            result.kill_reason = JOB_KILL_TIMEOUT;
        if (result.signal_number == SIGKILL && job->reason == CANCELLATION)
            result.state = JOB_CANCELLED;
    }
    return result;
}

static int prepare_report(struct job *job)
{
    char state[64];
    struct job_result result = result_for(job);
    if (result.state == JOB_DONE)
        snprintf(state, sizeof(state), "DONE %d", result.exit_code);
    else if (result.state == JOB_CANCELLED)
        strcpy(state, "CANCELLED");
    else if (result.state == JOB_KILLED && result.kill_reason == JOB_KILL_TIMEOUT)
        strcpy(state, "KILLED TIMEOUT");
    else if (result.state == JOB_KILLED)
        snprintf(state, sizeof(state), "KILLED SIGNAL %d", result.signal_number);
    else
        return -1;
    int len = asprintf(&job->header, "REPORT %s %zu %s\n", job->id, job->size, state);
    if (len < 0)
        return -1;
    job->header_size = (size_t)len;

    int log_fd = open("/dev/tty", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (log_fd >= 0) {
        dprintf(log_fd,
                "worker: job %s finished (%s, output=%zu bytes)\n",
                job->id, state, job->size);
        close(log_fd);
    }
    return 0;
}

/* Return 1 only when the shell and its adopted group children have been reaped. */
static int collect_job(struct job *job, enum stop_reason request)
{
    if (update_leader(job, request) < 0 || drain_output(job) < 0)
        return -1;
    if (!job->leader_exited)
        return 0;
    for (;;) {
        int status;
        pid_t pid = waitpid(-job->pid, &status, WNOHANG);
        if (pid == job->pid)
            job->status = status;
        if (pid > 0 || (pid < 0 && errno == EINTR))
            continue;
        if (pid == 0)
            return 0;
        if (errno != ECHILD)
            return -1;
        break;
    }
    /* The last writer could have written just before exiting. */
    if (drain_output(job) < 0)
        return -1;
    if (job->pipe_fd >= 0) {
        close(job->pipe_fd);
        job->pipe_fd = -1;
    }
    return 1;
}

static int valid_id(const char *id)
{
    return strncmp(id, "T04-", 4) == 0 && id[4] &&
           id[4 + strspn(id + 4, "0123456789")] == '\0';
}

static int handle_line(struct worker *w, char *line)
{
    char *rest = line;
    char *verb = strsep(&rest, " ");
    if (!rest)
        return -1;
    char *id = strsep(&rest, " ");
    if (!valid_id(id))
        return -1;
    struct job *job = w->jobs;
    while (job && strcmp(job->id, id))
        job = job->next;
    if (!strcmp(verb, "KILL") && !rest)
        return job && !job->header ? update_leader(job, CANCELLATION) : 0;
    if (strcmp(verb, "ASSIGN") || !rest || job || w->count >= w->capacity)
        return -1;
    char *seconds = strsep(&rest, " ");
    unsigned int timeout;
    if (!rest || !*rest || positive_number(seconds, UINT_MAX, &timeout) < 0)
        return -1;
    return run_job(w, id, timeout, rest);
}

/* Return 0 for a valid read, 1 for EOF, -1 for an invalid or broken stream. */
static int receive_commands(struct worker *w)
{
    char buffer[8192];
    ssize_t n = recv(w->socket, buffer, sizeof(buffer), 0);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return 0;
    if (n <= 0)
        return n == 0 && !w->used ? 1 : -1;
    if (memchr(buffer, '\0', (size_t)n))
        return -1;
    for (ssize_t i = 0; i < n && !stopping; i++) {
        if (w->used == w->allocated) {
            size_t next = w->allocated ? 2 * w->allocated : sizeof(buffer);
            if (next <= w->allocated)
                return -1;
            char *p = realloc(w->line, next);
            if (!p)
                return -1;
            w->line = p;
            w->allocated = next;
        }
        if (buffer[i] == '\n') {
            w->line[w->used] = '\0';
            if (handle_line(w, w->line) < 0)
                return -1;
            w->used = 0;
        } else {
            w->line[w->used++] = buffer[i];
        }
    }
    return 0;
}

static int write_report(struct worker *w)
{
    struct job *job = w->writing;
    size_t total = job->header_size + job->size;
    while (job->sent < total) {
        int header = job->sent < job->header_size;
        const void *data = header ? (void *)(job->header + job->sent) :
            (void *)(job->output + (job->sent - job->header_size));
        size_t len = (header ? job->header_size : total) - job->sent;
        ssize_t n = send(w->socket, data, len, MSG_NOSIGNAL);
        if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            return 0;
        if (n <= 0)
            return -1;
        job->sent += (size_t)n;
    }
    return 1;
}

static void remove_job(struct worker *w, struct job **link)
{
    struct job *job = *link;
    *link = job->next;
    if (w->writing == job)
        w->writing = NULL;
    if (job->pipe_fd >= 0)
        close(job->pipe_fd);
    free(job->header);
    free(job->id);
    free(job);
    w->count--;
}

static void disconnect_peer(struct worker *w)
{
    if (w->socket >= 0)
        close(w->socket);
    w->socket = -1;
    w->writing = NULL;
}

/* Poll all read ends so a pipe-capacity write can finish before the timer. */
static int wait_for_io(struct worker *w)
{
    struct pollfd *fds = calloc((size_t)w->count + 1, sizeof(*fds));
    if (!fds)
        return -1;
    fds[0].fd = w->socket;
    fds[0].events = (stopping ? 0 : POLLIN) | (w->writing ? POLLOUT : 0);
    nfds_t used = 1;
    for (struct job *j = w->jobs; j; j = j->next)
        if (j->pipe_fd >= 0)
            fds[used++] = (struct pollfd){ .fd = j->pipe_fd, .events = POLLIN };
    struct timespec timeout = {
        .tv_sec = TICK_MS / 1000,
        .tv_nsec = (TICK_MS % 1000) * 1000000L
    };

    int ready = ppoll(fds, used, &timeout, &poll_mask);
    int events = fds[0].revents;
    free(fds);
    if (ready < 0)
        return errno == EINTR ? 0 : -1;
    return events;
}

static int serve(struct worker *w)
{
    int failed = 0;
    int64_t stop_at = 0;
    while (w->socket >= 0 || w->jobs) {
        int64_t now = monotonic_ms();
        if (stopping && !stop_at)
            stop_at = now + SHUTDOWN_REPORT_MS;
        if (stop_at && now >= stop_at)
            disconnect_peer(w);

        struct job **link = &w->jobs;
        while (*link) {
            struct job *j = *link;
            if (!j->header) {
                enum stop_reason request = NATURAL;
                if (stopping || w->socket < 0)
                    request = SHUTDOWN;
                else if (now >= j->deadline)
                    request = TIME_LIMIT;
                int done = collect_job(j, request);
                if (done == 1 && w->socket < 0) {
                    remove_job(w, link);
                    continue;
                }
                if (done < 0 || (done == 1 && prepare_report(j) < 0)) {
                    failed = 1;
                    disconnect_peer(w);
                }
            }
            if (j->header && w->socket < 0) {
                remove_job(w, link);
                continue;
            }
            if (j->header && !w->writing)
                w->writing = j;
            if (w->writing == j) {
                int sent = write_report(w);
                if (sent > 0) {
                    remove_job(w, link);
                    continue;
                }
                if (sent < 0) {
                    failed = 1;
                    disconnect_peer(w);
                }
            }
            link = &j->next;
        }
        if (!w->jobs && (stopping || w->socket < 0))
            break;
        int events = wait_for_io(w);
        if (events < 0 || (events & (POLLERR | POLLNVAL))) {
            failed = 1;
            disconnect_peer(w);
        } else if (!stopping && events & (POLLIN | POLLHUP)) {
            int result = receive_commands(w);
            if (result) {
                if (result < 0)
                    fputs("worker: invalid or broken control stream\n", stderr);
                failed = 1;
                disconnect_peer(w);
            }
        } else if (events & POLLHUP) {
            disconnect_peer(w);
        }
    }
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}

int main(int argc, char **argv)
{
    struct worker w = { .socket = -1, .capacity = 1 };
    unsigned int port;
    if ((argc != 3 && argc != 4) || !argv[1][0] ||
        positive_number(argv[2], 65535, &port) < 0 ||
        (argc == 4 && positive_number(argv[3], INT_MAX, &w.capacity) < 0)) {
        fputs("usage: ./worker <server-host> <server-port> [K]\n", stderr);
        return EXIT_FAILURE;
    }

    struct sigaction action = { .sa_handler = on_term };
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM, &action, NULL) < 0 ||
        prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) < 0) {
        perror("worker: initialization");
        return EXIT_FAILURE;
    }
    struct sigaction child_action = {
        .sa_handler = on_child,
        .sa_flags = SA_NOCLDSTOP
    };

    sigemptyset(&child_action.sa_mask);

    sigset_t blocked;
    sigemptyset(&blocked);
    sigaddset(&blocked, SIGCHLD);

    if (sigaction(SIGCHLD, &child_action, NULL) < 0 ||
        sigprocmask(SIG_BLOCK, &blocked, &original_mask) < 0) {
        perror("worker: SIGCHLD initialization");
        return EXIT_FAILURE;
    }

    poll_mask = original_mask;
    sigdelset(&poll_mask, SIGCHLD);
    w.socket = connect_server(argv[1], argv[2]);
    if (w.socket < 0 || register_worker(&w) < 0) {
        fprintf(stderr, "worker: cannot connect to %s:%s\n", argv[1], argv[2]);
        disconnect_peer(&w);
        return EXIT_FAILURE;
    }
    printf("worker: connected to %s:%s, K=%u\n", argv[1], argv[2], w.capacity);
    fflush(stdout);
    serving = 1;
    int status = serve(&w);
    disconnect_peer(&w);
    free(w.line);
    return status;
}
