#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#include "jobrunner.h"

/* Change ACTIVE_POLICY or AGING_ENABLED and rebuild for the live demo. */
#define POLICY_PRIORITY 1
#define POLICY_FIFO 2

#ifndef ACTIVE_POLICY
#define ACTIVE_POLICY POLICY_PRIORITY
#endif

#ifndef AGING_ENABLED
#define AGING_ENABLED 1
#endif

#ifndef AGING_INTERVAL
#define AGING_INTERVAL 3
#endif

#if AGING_INTERVAL <= 0
#error "AGING_INTERVAL must be greater than zero"
#endif

#if ACTIVE_POLICY != POLICY_PRIORITY && ACTIVE_POLICY != POLICY_FIFO
#error "ACTIVE_POLICY must be POLICY_PRIORITY or POLICY_FIFO"
#endif

typedef enum job_state JobState;

enum {
    QUEUED = JOB_QUEUED,
    RUNNING = JOB_RUNNING,
    DONE = JOB_DONE,
    KILLED = JOB_KILLED,
    CANCELLED = JOB_CANCELLED
};

typedef struct Worker Worker;

/*
 * Temporary adapter: the server's central job table must provide these fields.
 * seq, not the string id, breaks final ties: "T12-10" sorts before "T12-9".
 */
typedef struct Job {
    const char *id;
    unsigned long seq;
    JobState state;
    unsigned int priority;
    unsigned int timeout_seconds;
    time_t queued_at;
    Worker *worker;
} Job;

/* Temporary adapter: mirror these fields in the server's worker table. */
struct Worker {
    bool connected;
    int active_jobs;
    int max_slots;
};

typedef int (*SchedulerSendJob)(Worker *worker, Job *job);
typedef void (*SchedulerLog)(const Job *job, size_t worker_index,
                             unsigned int base_priority,
                             long effective_priority,
                             unsigned int timeout_seconds,
                             long waited_seconds);

/*
 * The server owns the job table and holds its table lock for the entire call.
 * The scheduler does not lock. set_state() journals before updating memory and
 * does not lock; the send callback returns 0 on success or -1 on failure.
 *
 * Example call, after the server APIs exist:
 *
 *     lock_job_table(srv);
 *     scheduler_dispatch(srv->jobs, srv->job_count, srv->workers,
 *                        srv->worker_count, time(NULL), send_job_to_worker,
 *                        NULL);
 *     unlock_job_table(srv);
 *
 * Make that call after submit, worker connect, job finish, cancellation of a
 * running job, journal replay, and worker disconnect. On worker disconnect,
 * this hook only dispatches; requeueing that worker's jobs belongs to the
 * durability owner. Do not call dispatch recursively from the send callback.
 */
int set_state(Job *job, JobState new_state);

/* Pure selection helpers; they do not lock, mutate, or perform I/O. */
long sched_effective_priority(const Job *job, time_t now);
bool sched_job_better(const Job *a, const Job *b, time_t now);
int pick_next_job(const Job *jobs, size_t njobs, time_t now);
int pick_worker(const Worker *workers, size_t nworkers);

/*
 * The caller holds the job-table lock. A NULL log callback prints the dispatch
 * trace to stdout; pass a callback to customize or silence it.
 * Returns the number sent, or -1 if a required state transition/send callback
 * fails.
 */
int scheduler_dispatch(Job *jobs, size_t njobs,
                       Worker *workers, size_t nworkers, time_t now,
                       SchedulerSendJob send_job,
                       SchedulerLog log_dispatch);

#endif
