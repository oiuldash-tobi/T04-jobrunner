#ifndef JOBS_H
#define JOBS_H

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#include "jobrunner.h"

/*
 * Shared job/worker definitions.
 * When integrating scheduler.h, remove its temporary Job and Worker
 * definitions and include this file instead.
 */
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
} JobData;

typedef struct JobTable {
    Job *jobs;                 /* contiguous: scheduler_dispatch uses this */
    JobData *data;             /* metadata at the same array index */
    size_t count;
    size_t capacity;
    unsigned long next_seq;
    int journal_fd;
} JobTable;

/* Initialise by replaying jobs.log, then opening it for append. */
int jobs_init(JobTable *table, const char *journal_path);
void jobs_destroy(JobTable *table);

/* The caller holds the job-table mutex around every public mutation. */
int jobs_submit(JobTable *table, const struct job_request *request,
                char *id_out, size_t id_out_size);
int set_state(Job *job, JobState new_state);
int jobs_cancel(JobTable *table, const char *id, int *was_running);
int jobs_complete(JobTable *table, const char *id,
                  const struct job_result *result,
                  const void *output, size_t output_size);
int jobs_worker_disconnected(JobTable *table, Worker *worker);

Job *jobs_find(JobTable *table, const char *id);
const Job *jobs_find_const(const JobTable *table, const char *id);
const JobData *jobs_data_const(const JobTable *table, const Job *job);

/* Fetch writes saved output to fd; returns 0, 1 if not finished, -1 on error. */
int jobs_fetch(const JobTable *table, const char *id, int fd);

/* Formats: ID QUEUED | ID RUNNING | ID DONE n | ID KILLED ... | ID CANCELLED */
int jobs_format_status(const JobTable *table, const char *id,
                       char *buffer, size_t buffer_size);

#endif

