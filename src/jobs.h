#ifndef JOBS_H
#define JOBS_H

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#include "jobrunner.h"

/* Shared definitions used by Jobs & Recovery and CPU Scheduler. */
typedef enum job_state JobState;

typedef struct Worker {
    bool connected;
    int active_jobs;
    int max_slots;
} Worker;

typedef struct Job {
    const char *id;
    unsigned long seq;
    JobState state;
    unsigned int priority;
    unsigned int timeout_seconds;
    time_t queued_at;
    Worker *worker;
} Job;

typedef struct JobData {
    char *command;
    char *output_path;
    int exit_code;
    enum job_kill_reason kill_reason;
    int signal_number;
    bool report_received;
} JobData;

typedef struct JobTable {
    Job *jobs;
    JobData *data;
    size_t count;
    size_t capacity;
    unsigned long next_seq;
    int journal_fd;
} JobTable;

int jobs_init(JobTable *table, const char *journal_path);
void jobs_destroy(JobTable *table);

/* Caller holds the shared job-table lock around every mutation. */
int jobs_submit(JobTable *table, const struct job_request *request,
                char *id_out, size_t id_out_size);
int set_state(Job *job, JobState new_state);
/* Returns 0 on cancel, 1 if already terminal, 2 if unknown, -1 on error. */
int jobs_cancel(JobTable *table, const char *id, int *was_running);
/*
 * Saves output before journalling a terminal result. If cancellation was
 * already journalled, a late worker report supplies output but cannot replace
 * CANCELLED. On success this clears job->worker. The server should save the
 * Worker pointer before calling this function, then release that slot once.
 */
int jobs_complete(JobTable *table, const char *id,
                  const struct job_result *result,
                  const void *output, size_t output_size);
int jobs_worker_disconnected(JobTable *table, Worker *worker);

Job *jobs_find(JobTable *table, const char *id);
const Job *jobs_find_const(const JobTable *table, const char *id);
const JobData *jobs_data_const(const JobTable *table, const Job *job);

/* Returns 0 on success, 1 when not finished, -1 on error or unknown ID. */
int jobs_fetch(const JobTable *table, const char *id, int fd);

/* Returns 0 on success, -1 on invalid arguments or insufficient buffer. */
int jobs_format_status(const JobTable *table, const char *id,
                       char *buffer, size_t buffer_size);

#endif
