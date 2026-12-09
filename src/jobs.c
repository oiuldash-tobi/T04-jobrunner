#define _POSIX_C_SOURCE 200809L

#include "jobs.h"
#include "journal.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define JOB_ID_SIZE 32

static JobTable *active_table;

static char *copy_string(const char *s)
{
    size_t n;
    char *copy;

    if (s == NULL)
        return NULL;
    n = strlen(s) + 1;
    copy = malloc(n);
    if (copy != NULL)
        memcpy(copy, s, n);
    return copy;
}

static int ensure_capacity(JobTable *table)
{
    size_t new_capacity;
    Job *new_jobs;
    JobData *new_data;

    if (table->count < table->capacity)
        return 0;

    new_capacity = table->capacity == 0 ? 16 : table->capacity * 2;
    if (new_capacity < table->capacity ||
        new_capacity > SIZE_MAX / sizeof(*table->jobs) ||
        new_capacity > SIZE_MAX / sizeof(*table->data))
        return -1;

    new_jobs = calloc(new_capacity, sizeof(*new_jobs));
    new_data = calloc(new_capacity, sizeof(*new_data));
    if (new_jobs == NULL || new_data == NULL) {
        free(new_jobs);
        free(new_data);
        return -1;
    }

    if (table->count != 0) {
        memcpy(new_jobs, table->jobs, table->count * sizeof(*new_jobs));
        memcpy(new_data, table->data, table->count * sizeof(*new_data));
    }

    free(table->jobs);
    free(table->data);
    table->jobs = new_jobs;
    table->data = new_data;
    table->capacity = new_capacity;
    return 0;
}

static size_t job_index(const JobTable *table, const Job *job)
{
    size_t i;

    for (i = 0; i < table->count; i++) {
        if (&table->jobs[i] == job)
            return i;
    }
    return table->count;
}

static int is_terminal(JobState state)
{
    return state == JOB_DONE || state == JOB_KILLED ||
           state == JOB_CANCELLED;
}

static const char *state_name(JobState state)
{
    switch (state) {
    case JOB_QUEUED: return "QUEUED";
    case JOB_RUNNING: return "RUNNING";
    case JOB_DONE: return "DONE";
    case JOB_KILLED: return "KILLED";
    case JOB_CANCELLED: return "CANCELLED";
    }
    return "UNKNOWN";
}

static int make_output_path(const char *id, char **path_out)
{
    char path[128];
    int n;
    char *copy;

    n = snprintf(path, sizeof(path), JOBS_OUTPUT_DIRECTORY "/%s.out", id);
    if (n < 0 || (size_t)n >= sizeof(path))
        return -1;
    copy = copy_string(path);
    if (copy == NULL)
        return -1;
    *path_out = copy;
    return 0;
}

static int restore_output_path(JobData *data, const char *id)
{
    char *copy = NULL;

    if (make_output_path(id, &copy) == -1)
        return -1;
    free(data->output_path);
    data->output_path = copy;
    return 0;
}

Job *jobs_find(JobTable *table, const char *id)
{
    size_t i;

    if (table == NULL || id == NULL)
        return NULL;
    for (i = 0; i < table->count; i++) {
        if (strcmp(table->jobs[i].id, id) == 0)
            return &table->jobs[i];
    }
    return NULL;
}

const Job *jobs_find_const(const JobTable *table, const char *id)
{
    size_t i;

    if (table == NULL || id == NULL)
        return NULL;
    for (i = 0; i < table->count; i++) {
        if (strcmp(table->jobs[i].id, id) == 0)
            return &table->jobs[i];
    }
    return NULL;
}

const JobData *jobs_data_const(const JobTable *table, const Job *job)
{
    size_t index;

    if (table == NULL || job == NULL)
        return NULL;
    index = job_index(table, job);
    return index == table->count ? NULL : &table->data[index];
}

static int apply_submit(JobTable *table, const char *line)
{
    char id[JOB_ID_SIZE];
    long long queued_at;
    unsigned int timeout;
    unsigned int priority;
    int consumed = 0;
    const char *command;
    char *command_copy;
    char *id_copy;
    unsigned long id_seq;
    char *id_end;
    Job *job;
    JobData *data;
    size_t prefix_length = sizeof(JOBS_ID_PREFIX) - 1;

    if (sscanf(line, "SUBMIT %31s %lld %u %u%n",
               id, &queued_at, &timeout, &priority, &consumed) != 4 ||
        consumed <= 0 || timeout == 0 || priority > 9 ||
        strncmp(id, JOBS_ID_PREFIX, prefix_length) != 0 ||
        line[consumed] != ' ')
        return 0;

    errno = 0;
    if (id[prefix_length] < '0' || id[prefix_length] > '9')
        return 0;
    id_seq = strtoul(id + prefix_length, &id_end, 10);
    if (errno != 0 || id_end == id + prefix_length ||
        *id_end != '\0' || id_seq == 0)
        return 0;
    if (jobs_find(table, id) != NULL)
        return 0;

    /* Skip exactly the separator after priority; keep the command verbatim. */
    command = line + consumed + 1;
    if (*command == '\0')
        return 0;

    command_copy = copy_string(command);
    id_copy = copy_string(id);
    if (command_copy == NULL || id_copy == NULL) {
        free(command_copy);
        free(id_copy);
        return -1;
    }
    if (ensure_capacity(table) == -1) {
        free(command_copy);
        free(id_copy);
        return -1;
    }

    job = &table->jobs[table->count];
    data = &table->data[table->count];
    memset(job, 0, sizeof(*job));
    memset(data, 0, sizeof(*data));

    job->id = id_copy;
    job->seq = id_seq;
    job->state = JOB_QUEUED;
    job->priority = priority;
    job->timeout_seconds = timeout;
    job->queued_at = (time_t)queued_at;
    job->worker = NULL;
    data->command = command_copy;

    if (id_seq > table->next_seq)
        table->next_seq = id_seq;
    table->count++;
    return 0;
}

static int apply_state(JobTable *table, const char *line)
{
    char id[JOB_ID_SIZE];
    char state[24];
    char detail[24] = "";
    int value = 0;
    int fields;
    Job *job;
    JobData *data;
    size_t index;

    fields = sscanf(line, "STATE %31s %23s %23s %d",
                    id, state, detail, &value);
    if (fields < 2)
        return 0;

    job = jobs_find(table, id);
    if (job == NULL)
        return 0;
    index = job_index(table, job);
    if (index == table->count)
        return 0;
    data = &table->data[index];

    if (is_terminal(job->state))
        return 0;

    if (strcmp(state, "QUEUED") == 0 && fields == 2) {
        if (job->state == JOB_RUNNING) {
            job->state = JOB_QUEUED;
            job->worker = NULL;
        }
    } else if (strcmp(state, "RUNNING") == 0 && fields == 2) {
        if (job->state == JOB_QUEUED)
            job->state = JOB_RUNNING;
    } else if (strcmp(state, "DONE") == 0 && fields == 3) {
        char *end;
        long parsed;

        errno = 0;
        parsed = strtol(detail, &end, 10);
        if (errno != 0 || end == detail || *end != '\0' ||
            parsed < INT_MIN || parsed > INT_MAX ||
            (job->state != JOB_QUEUED && job->state != JOB_RUNNING))
            return 0;
        data->exit_code = (int)parsed;
        if (restore_output_path(data, id) == -1)
            return -1;
        data->report_received = true;
        job->state = JOB_DONE;
        job->worker = NULL;
    } else if (strcmp(state, "CANCELLED") == 0 && fields == 2) {
        if (job->state != JOB_QUEUED && job->state != JOB_RUNNING)
            return 0;
        if (restore_output_path(data, id) == -1)
            return -1;
        data->report_received = true;
        job->state = JOB_CANCELLED;
        job->worker = NULL;
    } else if (strcmp(state, "KILLED") == 0 && fields >= 3) {
        if (job->state != JOB_QUEUED && job->state != JOB_RUNNING)
            return 0;
        if (strcmp(detail, "TIMEOUT") == 0 && fields == 3) {
            data->kill_reason = JOB_KILL_TIMEOUT;
        } else if (strcmp(detail, "SIGNAL") == 0 && fields == 4 && value > 0) {
            data->kill_reason = JOB_KILL_SIGNAL;
            data->signal_number = value;
        } else {
            return 0;
        }
        if (restore_output_path(data, id) == -1)
            return -1;
        data->report_received = true;
        job->state = JOB_KILLED;
        job->worker = NULL;
    }
    return 0;
}

static int apply_line(JobTable *table, const char *line)
{
    if (strncmp(line, "SUBMIT ", 7) == 0)
        return apply_submit(table, line);
    if (strncmp(line, "STATE ", 6) == 0)
        return apply_state(table, line);
    return 0; /* Unknown journal records are intentionally skipped. */
}

static int append_state_record(JobTable *table, const Job *job,
                               JobState state, const JobData *data)
{
    char line[JOURNAL_LINE];
    int n;

    switch (state) {
    case JOB_QUEUED:
    case JOB_RUNNING:
    case JOB_CANCELLED:
        n = snprintf(line, sizeof(line), "STATE %s %s",
                     job->id, state_name(state));
        break;
    case JOB_DONE:
        n = snprintf(line, sizeof(line), "STATE %s DONE %d",
                     job->id, data->exit_code);
        break;
    case JOB_KILLED:
        if (data->kill_reason == JOB_KILL_TIMEOUT) {
            n = snprintf(line, sizeof(line), "STATE %s KILLED TIMEOUT",
                         job->id);
        } else if (data->kill_reason == JOB_KILL_SIGNAL &&
                   data->signal_number > 0) {
            n = snprintf(line, sizeof(line), "STATE %s KILLED SIGNAL %d",
                         job->id, data->signal_number);
        } else {
            return -1;
        }
        break;
    default:
        return -1;
    }

    if (n < 0 || (size_t)n >= sizeof(line))
        return -1;
    return journal_append(table->journal_fd, line);
}

static int valid_transition(JobState old_state, JobState new_state)
{
    if (old_state != JOB_QUEUED && old_state != JOB_RUNNING)
        return 0;
    if (new_state == JOB_RUNNING)
        return old_state == JOB_QUEUED;
    if (new_state == JOB_QUEUED)
        return old_state == JOB_RUNNING;
    return new_state == JOB_DONE || new_state == JOB_KILLED ||
           new_state == JOB_CANCELLED;
}

int set_state(Job *job, JobState new_state)
{
    size_t index;
    JobData *data;

    if (active_table == NULL || job == NULL ||
        active_table->journal_fd < 0)
        return -1;
    index = job_index(active_table, job);
    if (index == active_table->count)
        return -1;
    if (!valid_transition(job->state, new_state))
        return -1;

    data = &active_table->data[index];
    if (append_state_record(active_table, job, new_state, data) == -1)
        return -1;

    job->state = new_state;
    if (new_state == JOB_QUEUED || new_state == JOB_DONE ||
        new_state == JOB_KILLED)
        job->worker = NULL;
    /* Keep the worker pointer on RUNNING -> CANCELLED for its one late report. */
    return 0;
}

static int save_output(const char *id, const void *output, size_t size,
                       char **path_out)
{
    char path[128];
    char temp_path[160];
    int fd = -1;
    int n;
    const unsigned char *bytes = output;
    size_t written = 0;
    char *path_copy = NULL;

    if (size > 0 && output == NULL)
        return -1;
    if (mkdir(JOBS_OUTPUT_DIRECTORY, 0755) == -1 && errno != EEXIST)
        return -1;

    n = snprintf(path, sizeof(path), JOBS_OUTPUT_DIRECTORY "/%s.out", id);
    if (n < 0 || (size_t)n >= sizeof(path))
        return -1;
    n = snprintf(temp_path, sizeof(temp_path), "%s.tmp", path);
    if (n < 0 || (size_t)n >= sizeof(temp_path))
        return -1;

    path_copy = copy_string(path);
    if (path_copy == NULL)
        return -1;

    fd = open(temp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd == -1) {
        free(path_copy);
        return -1;
    }

    while (written < size) {
        ssize_t count = write(fd, bytes + written, size - written);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0) {
            int saved_errno = errno;
            (void)close(fd);
            (void)unlink(temp_path);
            free(path_copy);
            errno = saved_errno;
            return -1;
        }
        written += (size_t)count;
    }

    {
        int sync_failed = fsync(fd) == -1;
        int close_failed = close(fd) == -1;
        fd = -1;
        if (sync_failed || close_failed) {
            int saved_errno = errno;
            (void)unlink(temp_path);
            free(path_copy);
            errno = saved_errno;
            return -1;
        }
    }

    if (rename(temp_path, path) == -1) {
        int saved_errno = errno;
        (void)unlink(temp_path);
        free(path_copy);
        errno = saved_errno;
        return -1;
    }

    {
        int dir_fd = open(JOBS_OUTPUT_DIRECTORY, O_RDONLY);
        if (dir_fd == -1) {
            int saved_errno = errno;
            free(path_copy);
            errno = saved_errno;
            return -1;
        }
        if (fsync(dir_fd) == -1) {
            int saved_errno = errno;
            (void)close(dir_fd);
            free(path_copy);
            errno = saved_errno;
            return -1;
        }
        if (close(dir_fd) == -1) {
            int saved_errno = errno;
            free(path_copy);
            errno = saved_errno;
            return -1;
        }
    }

    *path_out = path_copy;
    return 0;
}

int jobs_init(JobTable *table, const char *journal_path)
{
    int read_fd;
    char line[JOURNAL_LINE];
    int rc;

    if (table == NULL)
        return -1;
    if (journal_path == NULL)
        journal_path = JOBS_JOURNAL_FILE;

    memset(table, 0, sizeof(*table));
    table->journal_fd = -1;

    read_fd = journal_read_open(journal_path);
    if (read_fd < 0 && errno != ENOENT)
        return -1;

    if (read_fd >= 0) {
        for (;;) {
            errno = 0;
            rc = journal_next(read_fd, line, (int)sizeof(line));
            if (rc == 1) {
                if (apply_line(table, line) == -1) {
                    int saved_errno = errno;
                    journal_read_close(read_fd);
                    jobs_destroy(table);
                    errno = saved_errno;
                    return -1;
                }
                continue;
            }

            /* journal_next() returns 0 both at EOF and on read failure.
               Clearing errno first lets the caller distinguish those cases. */
            if (rc == 0 && errno == 0)
                break;

            {
                int saved_errno = errno != 0 ? errno : EIO;
                journal_read_close(read_fd);
                jobs_destroy(table);
                errno = saved_errno;
                return -1;
            }
        }
        journal_read_close(read_fd);
    }

    /* Restore RUNNING as QUEUED in memory only; preserve original queued_at. */
    {
        size_t i;
        for (i = 0; i < table->count; i++) {
            if (table->jobs[i].state == JOB_RUNNING) {
                table->jobs[i].state = JOB_QUEUED;
                table->jobs[i].worker = NULL;
            }
        }
    }

    /* Relative paths resolve from the server's startup working directory. */
    table->journal_fd = journal_open(journal_path);
    if (table->journal_fd == -1) {
        jobs_destroy(table);
        return -1;
    }
    active_table = table;
    return 0;
}

void jobs_destroy(JobTable *table)
{
    size_t i;

    if (table == NULL)
        return;
    for (i = 0; i < table->count; i++) {
        free((char *)table->jobs[i].id);
        free(table->data[i].command);
        free(table->data[i].output_path);
    }
    if (table->journal_fd >= 0)
        close(table->journal_fd);
    free(table->jobs);
    free(table->data);
    if (active_table == table)
        active_table = NULL;
    memset(table, 0, sizeof(*table));
    table->journal_fd = -1;
}

int jobs_submit(JobTable *table, const struct job_request *request,
                char *id_out, size_t id_out_size)
{
    char id[JOB_ID_SIZE];
    char line[JOURNAL_LINE];
    char *command_copy;
    char *id_copy;
    time_t submitted_at;
    int n;
    int id_length;
    Job *job;
    JobData *data;

    if (table == NULL || table != active_table || table->journal_fd < 0 ||
        request == NULL || request->command == NULL || id_out == NULL ||
        request->timeout_seconds == 0 || request->priority > 9 ||
        strchr(request->command, '\n') != NULL ||
        strchr(request->command, '\r') != NULL)
        return -1;

    if (table->next_seq == ULONG_MAX)
        return -1;
    id_length = snprintf(id, sizeof(id), "%s%lu", JOBS_ID_PREFIX,
                         table->next_seq + 1);
    if (id_length < 0 || (size_t)id_length >= sizeof(id) ||
        (size_t)id_length + 1 > id_out_size)
        return -1;

    submitted_at = time(NULL);
    n = snprintf(line, sizeof(line), "SUBMIT %s %lld %u %u %s",
                 id, (long long)submitted_at, request->timeout_seconds,
                 request->priority, request->command);
    if (n < 0 || (size_t)n >= sizeof(line))
        return -1;

    command_copy = copy_string(request->command);
    id_copy = copy_string(id);
    if (command_copy == NULL || id_copy == NULL ||
        ensure_capacity(table) == -1) {
        free(command_copy);
        free(id_copy);
        return -1;
    }

    /* Durable SUBMIT must precede making the ID visible to the client. */
    if (journal_append(table->journal_fd, line) == -1) {
        free(command_copy);
        free(id_copy);
        return -1;
    }

    job = &table->jobs[table->count];
    data = &table->data[table->count];
    memset(job, 0, sizeof(*job));
    memset(data, 0, sizeof(*data));
    job->id = id_copy;
    job->seq = table->next_seq + 1;
    job->state = JOB_QUEUED;
    job->priority = request->priority;
    job->timeout_seconds = request->timeout_seconds;
    job->queued_at = submitted_at;
    job->worker = NULL;
    data->command = command_copy;
    table->count++;
    table->next_seq++;
    memcpy(id_out, id, (size_t)id_length + 1);
    return 0;
}

int jobs_cancel(JobTable *table, const char *id, int *was_running)
{
    Job *job;
    size_t index;
    char *saved_path = NULL;
    int running;

    if (table == NULL || table != active_table || id == NULL)
        return -1;
    job = jobs_find(table, id);
    if (job == NULL)
        return 2;
    if (is_terminal(job->state))
        return 1;

    running = job->state == JOB_RUNNING;
    index = job_index(table, job);
    if (index == table->count)
        return -1;

    if (table->data[index].output_path == NULL &&
        save_output(id, NULL, 0, &saved_path) == -1)
        return -1;

    if (set_state(job, JOB_CANCELLED) == -1) {
        if (saved_path != NULL) {
            (void)unlink(saved_path);
            free(saved_path);
        }
        return -1;
    }

    if (saved_path != NULL)
        table->data[index].output_path = saved_path;
    if (was_running != NULL)
        *was_running = running;
    return 0;
}

enum jobs_report_result jobs_complete(JobTable *table, const char *id,
                                       const struct job_result *result,
                                       const void *output, size_t output_size)
{
    Job *job;
    JobData *data;
    JobData old_data;
    size_t index;
    char *saved_path = NULL;
    bool was_cancelled;

    if (table == NULL || table != active_table || id == NULL || result == NULL ||
        (output_size > 0 && output == NULL) || !is_terminal(result->state))
        return JOBS_REPORT_ERROR;

    job = jobs_find(table, id);
    if (job == NULL)
        return JOBS_REPORT_UNKNOWN_JOB;

    index = job_index(table, job);
    if (index == table->count)
        return JOBS_REPORT_ERROR;
    data = &table->data[index];

    if (data->report_received)
        return JOBS_REPORT_DUPLICATE;

    was_cancelled = job->state == JOB_CANCELLED;
    if (was_cancelled) {
        /* A queued cancellation or disconnected worker has no report pending. */
        if (job->worker == NULL)
            return JOBS_REPORT_DUPLICATE;

        if (save_output(id, output, output_size, &saved_path) == -1)
            return JOBS_REPORT_ERROR;

        free(data->output_path);
        data->output_path = saved_path;
        data->report_received = true;
        job->worker = NULL;
        return JOBS_REPORT_LATE_SAVED_AFTER_CANCEL;
    }

    /* A queued job has no report outstanding (for example, it was requeued
       after a disconnect); do not let a stale report release a worker slot. */
    if (job->state != JOB_RUNNING)
        return JOBS_REPORT_DUPLICATE;

    if (result->state == JOB_KILLED &&
        result->kill_reason != JOB_KILL_TIMEOUT &&
        result->kill_reason != JOB_KILL_SIGNAL)
        return JOBS_REPORT_ERROR;
    if (result->state == JOB_KILLED &&
        result->kill_reason == JOB_KILL_SIGNAL && result->signal_number <= 0)
        return JOBS_REPORT_ERROR;

    if (save_output(id, output, output_size, &saved_path) == -1)
        return JOBS_REPORT_ERROR;

    /* set_state() formats DONE/KILLED using JobData. Back it up, supply the
       candidate result, and restore every field if journal_append fails. */
    old_data = *data;
    if (result->state == JOB_DONE)
        data->exit_code = result->exit_code;
    else if (result->state == JOB_KILLED) {
        data->kill_reason = result->kill_reason;
        data->signal_number = result->signal_number;
    }

    if (set_state(job, result->state) == -1) {
        *data = old_data;
        free(saved_path);
        return JOBS_REPORT_ERROR;
    }

    free(data->output_path);
    data->output_path = saved_path;
    data->report_received = true;
    job->worker = NULL;
    return JOBS_REPORT_SAVED;
}

int jobs_worker_disconnected(JobTable *table, Worker *worker)
{
    size_t i;
    int result = 0;

    if (table == NULL || table != active_table || worker == NULL)
        return -1;

    /* The connection is gone; no new work may be assigned to this worker. */
    worker->connected = false;

    for (i = 0; i < table->count; i++) {
        Job *job = &table->jobs[i];

        if (job->worker != worker)
            continue;

        if (job->state == JOB_RUNNING) {
            if (set_state(job, JOB_QUEUED) == -1) {
                result = -1;
                break;
            }
        } else {
            /* A report already made it terminal; never requeue it. */
            job->worker = NULL;
        }
    }

    /* Disconnect invalidates all remaining slots. Late reports are not accepted
       after their job->worker association has been cleared or requeued. */
    worker->active_jobs = 0;
    return result;
}

int jobs_fetch(const JobTable *table, const char *id, int fd)
{
    const Job *job = jobs_find_const(table, id);
    const JobData *data;
    int input;
    char buffer[4096];

    if (job == NULL)
        return -1;
    if (!is_terminal(job->state))
        return 1;
    data = jobs_data_const(table, job);
    if (data == NULL || data->output_path == NULL)
        return -1;

    input = open(data->output_path, O_RDONLY);
    if (input == -1)
        return -1;

    for (;;) {
        ssize_t n = read(input, buffer, sizeof(buffer));
        size_t sent = 0;

        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0) {
            (void)close(input);
            return -1;
        }
        if (n == 0)
            break;

        while (sent < (size_t)n) {
            ssize_t written = write(fd, buffer + sent, (size_t)n - sent);
            if (written < 0 && errno == EINTR)
                continue;
            if (written <= 0) {
                (void)close(input);
                return -1;
            }
            sent += (size_t)written;
        }
    }

    if (close(input) == -1)
        return -1;
    return 0;
}

int jobs_format_status(const JobTable *table, const char *id,
                       char *buffer, size_t buffer_size)
{
    const Job *job;
    const JobData *data;
    int n;

    if (table == NULL || id == NULL || buffer == NULL || buffer_size == 0)
        return -1;

    job = jobs_find_const(table, id);
    if (job == NULL) {
        n = snprintf(buffer, buffer_size, "%s UNKNOWN", id);
    } else {
        data = jobs_data_const(table, job);
        if (data == NULL)
            return -1;

        switch (job->state) {
        case JOB_QUEUED:
        case JOB_RUNNING:
        case JOB_CANCELLED:
            n = snprintf(buffer, buffer_size, "%s %s", job->id,
                         state_name(job->state));
            break;
        case JOB_DONE:
            n = snprintf(buffer, buffer_size, "%s DONE %d", job->id,
                         data->exit_code);
            break;
        case JOB_KILLED:
            if (data->kill_reason == JOB_KILL_TIMEOUT)
                n = snprintf(buffer, buffer_size, "%s KILLED TIMEOUT",
                             job->id);
            else
                n = snprintf(buffer, buffer_size, "%s KILLED SIGNAL %d",
                             job->id, data->signal_number);
            break;
        default:
            return -1;
        }
    }

    return n < 0 || (size_t)n >= buffer_size ? -1 : 0;
}
