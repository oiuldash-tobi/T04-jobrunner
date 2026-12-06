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

typedef struct Job {
    unsigned long id;
    JobState state;
    int priority;             /* Base priority, validated to 0..9 on submit. */
    unsigned int timeout;     /* Zero represents no timeout for tie-breaking. */
    time_t queued_at;         /* Set once on original submission. */
    Worker *worker;
} Job;

struct Worker {
    bool connected;
    int active_jobs;
    int max_slots;
};

typedef int (*SchedulerSendJob)(Worker *worker, Job *job);

/*
 * The server owns the central Job array and Worker list. It must hold the job
 * table lock for the entire scheduler_dispatch() call. The scheduler never
 * locks; all state changes go through set_state(), which must journal before
 * updating Job.state.
 *
 * Integration after Issues #1-#3 provide the server APIs:
 *
 *     JOBTABLE_LOCK(srv);
 *     scheduler_dispatch(srv->jobs, srv->job_count, srv->workers,
 *                        srv->worker_count, time(NULL), send_job_to_worker);
 *     JOBTABLE_UNLOCK(srv);
 *
 * Call this wrapper after submitting a QUEUED job, registering a worker,
 * completing/cancelling a running job, finishing journal replay, and
 * requeuing jobs after worker disconnect. Do not call it while already holding
 * the lock; invoke scheduler_dispatch() directly in that case. Do not
 * re-enter dispatch from send_job_to_worker; guard the wrapper if an
 * event-loop send callback can trigger another dispatch.
 */

/* Implemented by the job-table owner; returns 0 on success. */
int set_state(Job *job, JobState new_state);

/* Pure selection helpers; they do not lock, mutate, or perform I/O. */
int sched_effective_priority(const Job *job, time_t now);
bool sched_job_better(const Job *a, const Job *b, time_t now);
int pick_next_job(const Job *jobs, size_t njobs, time_t now);
int pick_worker(const Worker *workers, size_t nworkers);

/*
 * Dispatches using the caller-owned arrays and supplied worker-send callback.
 * The caller must hold the job-table lock. Returns the number sent, or -1 if
 * a required state transition fails. A send callback returns 0 on success.
 */
int scheduler_dispatch(Job *jobs, size_t njobs,
                       Worker *workers, size_t nworkers, time_t now,
                       SchedulerSendJob send_job);

#endif
