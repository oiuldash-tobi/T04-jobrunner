#ifndef JOBS_H
#define JOBS_H

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#include "jobrunner.h"

/* Team and working-directory conventions used by this repository. */
#define JOBS_ID_PREFIX "T04-"
#define JOBS_JOURNAL_FILE "jobs.log"
#define JOBS_OUTPUT_DIRECTORY "out"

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

/*
 * Accepted reports that release a worker slot:
 * JOBS_REPORT_SAVED and JOBS_REPORT_LATE_SAVED_AFTER_CANCEL.
 * JOBS_REPORT_ERROR, JOBS_REPORT_DUPLICATE and
 * JOBS_REPORT_UNKNOWN_JOB do not release a worker slot.
 */


enum jobs_report_result {
    JOBS_REPORT_ERROR = -1,
    JOBS_REPORT_SAVED = 0,
    JOBS_REPORT_LATE_SAVED_AFTER_CANCEL = 1,
    JOBS_REPORT_DUPLICATE = 2,
    JOBS_REPORT_UNKNOWN_JOB = 3
};

/*
 * Replay jobs.log and then open it for append. Pass NULL or
 * JOBS_JOURNAL_FILE to use "jobs.log" in the server's current directory.
 * Output files are stored under JOBS_OUTPUT_DIRECTORY in that same directory.
 */
int jobs_init(JobTable *table, const char *journal_path);
void jobs_destroy(JobTable *table);

/* The caller holds the shared job-table lock around every mutation. */
int jobs_submit(JobTable *table, const struct job_request *request,
                char *id_out, size_t id_out_size);
int set_state(Job *job, JobState new_state);
/* 0=cancelled, 1=already terminal, 2=unknown ID, -1=error. */
int jobs_cancel(JobTable *table, const char *id, int *was_running);

/*
 * Process one worker report. Returns one of enum jobs_report_result:
 *   SAVED: first report for a RUNNING job;
 *   LATE_CANCELLED: first report after a RUNNING job was cancelled;
 *   DUPLICATE: a report was already processed, or no report is outstanding;
 *   UNKNOWN_JOB: ID is not in the table;
 *   ERROR: invalid input or an I/O/journal error.
 *
 * Does not change Worker.active_jobs. Before calling, the server saves
 * job->worker. It decrements that worker's slot only for SAVED or
 * LATE_CANCELLED, and only when worker->active_jobs > 0. This prevents a late
 * report after disconnect (which resets active_jobs to zero) from making it
 * negative. Duplicate and unknown reports never release a slot.
 */
enum jobs_report_result jobs_complete(JobTable *table, const char *id,
                                       const struct job_result *result,
                                       const void *output, size_t output_size);

/* Requeue only RUNNING jobs assigned to this worker; preserve queued_at. */
int jobs_worker_disconnected(JobTable *table, Worker *worker);

Job *jobs_find(JobTable *table, const char *id);
const Job *jobs_find_const(const JobTable *table, const char *id);
const JobData *jobs_data_const(const JobTable *table, const Job *job);

/* 0=success, 1=not finished, -1=unknown ID or I/O error. */
int jobs_fetch(const JobTable *table, const char *id, int fd);

/* 0=success, -1=invalid arguments or insufficient buffer. */
int jobs_format_status(const JobTable *table, const char *id,
                       char *buffer, size_t buffer_size);

#endif
