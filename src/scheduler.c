#include "scheduler.h"

#include <limits.h>
#include <stdint.h>

#if ACTIVE_POLICY == POLICY_PRIORITY
static int timeout_precedes(unsigned int a, unsigned int b)
{
    /* A zero timeout means no timeout, so compare it as the largest value. */
    if (a == 0U) {
        return 0;
    }
    if (b == 0U) {
        return 1;
    }
    return a < b;
}
#endif

int sched_effective_priority(const Job *job, time_t now)
{
#if AGING_ENABLED
    double elapsed;
    double bonus_value;
    int64_t bonus;
    int64_t effective;
#endif

    if (job == NULL) {
        return 0;
    }

#if !AGING_ENABLED
    (void)now;
    return job->priority;
#else
    elapsed = difftime(now, job->queued_at);
    if (elapsed <= 0.0) {
        return job->priority;
    }

    bonus_value = elapsed / (double)AGING_INTERVAL;
    if (bonus_value >= (double)INT_MAX - (double)job->priority) {
        return INT_MAX;
    }
    bonus = (int64_t)bonus_value;
    effective = (int64_t)job->priority + bonus;

    return (int)effective;
#endif
}

bool sched_job_better(const Job *a, const Job *b, time_t now)
{
#if ACTIVE_POLICY == POLICY_PRIORITY
    int a_priority;
    int b_priority;
#endif

    if (a == NULL || b == NULL) {
        return false;
    }

#if ACTIVE_POLICY == POLICY_FIFO
    (void)now;
    if (a->queued_at != b->queued_at) {
        return a->queued_at < b->queued_at;
    }
    return a->id < b->id;
#else
    a_priority = sched_effective_priority(a, now);
    b_priority = sched_effective_priority(b, now);
    if (a_priority != b_priority) {
        return a_priority > b_priority;
    }
    if (a->timeout != b->timeout) {
        return timeout_precedes(a->timeout, b->timeout);
    }
    if (a->queued_at != b->queued_at) {
        return a->queued_at < b->queued_at;
    }
    return a->id < b->id;
#endif
}

int pick_next_job(const Job *jobs, size_t njobs, time_t now)
{
    size_t i;
    size_t limit;
    int best_index = -1;

    if (jobs == NULL || njobs == 0U) {
        return -1;
    }

    limit = njobs;
    if (limit > (size_t)INT_MAX) {
        limit = (size_t)INT_MAX;
    }

    for (i = 0U; i < limit; ++i) {
        if (jobs[i].state != JOB_QUEUED) {
            continue;
        }
        if (best_index < 0 ||
            sched_job_better(&jobs[i], &jobs[(size_t)best_index], now)) {
            best_index = (int)i;
        }
    }
    return best_index;
}

int pick_worker(const Worker *workers, size_t nworkers)
{
    size_t i;
    size_t limit;

    if (workers == NULL || nworkers == 0U) {
        return -1;
    }

    limit = nworkers;
    if (limit > (size_t)INT_MAX) {
        limit = (size_t)INT_MAX;
    }

    for (i = 0U; i < limit; ++i) {
        int max_slots = workers[i].max_slots;
        if (!workers[i].connected) {
            continue;
        }
        if (max_slots <= 0) {
            max_slots = 1;
        }
        if (workers[i].active_jobs < max_slots) {
            return (int)i;
        }
    }
    return -1;
}

static int requeue_worker_jobs(Job *jobs, size_t njobs, Worker *worker)
{
    size_t i;

    for (i = 0U; i < njobs; ++i) {
        if (jobs[i].state == JOB_RUNNING && jobs[i].worker == worker) {
            if (set_state(&jobs[i], JOB_QUEUED) != 0) {
                return -1;
            }
            jobs[i].worker = NULL;
        }
    }
    return 0;
}

int scheduler_dispatch(Job *jobs, size_t njobs,
                       Worker *workers, size_t nworkers, time_t now,
                       SchedulerSendJob send_job)
{
    size_t iteration;
    size_t max_iterations;
    int dispatched = 0;

    if (jobs == NULL || workers == NULL || njobs == 0U || nworkers == 0U) {
        return 0;
    }

    max_iterations = njobs;
    if (max_iterations <= SIZE_MAX - nworkers) {
        max_iterations += nworkers;
    } else {
        max_iterations = SIZE_MAX;
    }

    for (iteration = 0U; iteration < max_iterations; ++iteration) {
        int worker_index = pick_worker(workers, nworkers);
        int job_index;
        Job *job;
        Worker *worker;

        if (worker_index < 0) {
            break;
        }
        job_index = pick_next_job(jobs, njobs, now);
        if (job_index < 0) {
            break;
        }

        job = &jobs[(size_t)job_index];
        worker = &workers[(size_t)worker_index];

        /* Recheck under the caller-held lock before committing the transition. */
        if (job->state != JOB_QUEUED) {
            continue;
        }
        if (send_job == NULL) {
            return -1;
        }
        if (set_state(job, JOB_RUNNING) != 0) {
            return -1;
        }
        job->worker = worker;
        ++worker->active_jobs;

        if (send_job(worker, job) == 0) {
            ++dispatched;
            continue;
        }

        worker->connected = false;
        worker->active_jobs = 0;
        if (requeue_worker_jobs(jobs, njobs, worker) != 0) {
            return -1;
        }
    }

    return dispatched;
}
