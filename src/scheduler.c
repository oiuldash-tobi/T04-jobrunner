#include "scheduler.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>

#if ACTIVE_POLICY == POLICY_PRIORITY
static bool timeout_precedes(unsigned int a, unsigned int b)
{
    return a < b;
}
#endif

static long seconds_waited(time_t queued_at, time_t now)
{
    long double elapsed = (long double)difftime(now, queued_at);

    if (elapsed <= 0.0L) {
        return 0L;
    }
    if (elapsed >= (long double)LONG_MAX) {
        return LONG_MAX;
    }
    return (long)elapsed;
}

long sched_effective_priority(const Job *job, time_t now)
{
    long base_priority;

    if (job == NULL) {
        return 0L;
    }

    base_priority = job->priority > 9U ? 9L : (long)job->priority;
#if !AGING_ENABLED
    (void)now;
    return base_priority;
#else
    {
        long double elapsed = (long double)difftime(now, job->queued_at);
        long double bonus;

        if (elapsed <= 0.0L) {
            return base_priority;
        }

        bonus = elapsed / (long double)AGING_INTERVAL;
        if (bonus >= (long double)(LONG_MAX - base_priority)) {
            return LONG_MAX;
        }
        return base_priority + (long)bonus;
    }
#endif
}

bool sched_job_better(const Job *a, const Job *b, time_t now)
{
    if (a == NULL || b == NULL) {
        return false;
    }

#if ACTIVE_POLICY == POLICY_FIFO
    (void)now;
    if (a->queued_at != b->queued_at) {
        return a->queued_at < b->queued_at;
    }
    return a->seq < b->seq;
#else
    {
        long a_priority = sched_effective_priority(a, now);
        long b_priority = sched_effective_priority(b, now);

        if (a_priority != b_priority) {
            return a_priority > b_priority;
        }
    }
    if (a->timeout_seconds != b->timeout_seconds) {
        return timeout_precedes(a->timeout_seconds, b->timeout_seconds);
    }
    if (a->queued_at != b->queued_at) {
        return a->queued_at < b->queued_at;
    }
    return a->seq < b->seq;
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

static void log_dispatch(const Job *job, size_t worker_index, time_t now,
                         SchedulerLog callback)
{
    long effective_priority = sched_effective_priority(job, now);
    long waited_seconds = seconds_waited(job->queued_at, now);

    if (callback != NULL) {
        callback(job, worker_index, job->priority, effective_priority,
                 job->timeout_seconds, waited_seconds);
        return;
    }

    (void)fprintf(stdout,
                  "server: job %s sent to worker %lu "
                  "(base=%u eff=%ld timeout=%u waited=%lds)\n",
                  job->id != NULL ? job->id : "(null)",
                  (unsigned long)worker_index, job->priority,
                  effective_priority, job->timeout_seconds, waited_seconds);
}

int scheduler_dispatch(Job *jobs, size_t njobs,
                       Worker *workers, size_t nworkers, time_t now,
                       SchedulerSendJob send_job,
                       SchedulerLog log_callback)
{
    size_t iteration;
    size_t max_iterations;
    int dispatched = 0;
    int transition_failed = 0;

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

        /* Recheck while the caller still owns the job-table lock. */
        if (job->state != JOB_QUEUED) {
            continue;
        }
        if (send_job == NULL || set_state(job, JOB_RUNNING) != 0) {
            return -1;
        }
        job->worker = worker;
        ++worker->active_jobs;

        if (send_job(worker, job) == 0) {
            ++dispatched;
            log_dispatch(job, (size_t)worker_index, now, log_callback);
            continue;
        }

        /* A failed send means the worker is gone; recover every job it owns. */
        worker->connected = false;
        worker->active_jobs = 0;
        {
            size_t i;

            for (i = 0U; i < njobs; ++i) {
                if (jobs[i].state != JOB_RUNNING ||
                    jobs[i].worker != worker) {
                    continue;
                }
                if (set_state(&jobs[i], JOB_QUEUED) != 0) {
                    transition_failed = 1;
                    continue;
                }
                jobs[i].worker = NULL;
            }
        }
    }

    return transition_failed ? -1 : dispatched;
}
