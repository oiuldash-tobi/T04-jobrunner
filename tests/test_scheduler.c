#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "../src/jobs.h"
#include "../src/scheduler.h"

static int state_changes;
static int sends;
static int send_failures_remaining;
static unsigned long fail_requeue_seq;
static size_t send_attempts;
static Worker *attempted_workers[16];
static int log_calls;
static unsigned long logged_seq;
static size_t logged_worker;
static unsigned int logged_base;
static long logged_effective;
static unsigned int logged_timeout;
static long logged_waited;
static unsigned long sent_seq[16];

int set_state(Job *job, JobState new_state)
{
    assert(job != NULL);
    if (new_state == JOB_QUEUED && job->seq == fail_requeue_seq) {
        return -1;
    }
    job->state = new_state;
    if (new_state == JOB_QUEUED) {
        job->worker = NULL;
    }
    ++state_changes;
    return 0;
}

static int mock_send_job(Worker *worker, Job *job)
{
    assert(worker != NULL);
    assert(job != NULL);
    if (send_attempts <
        sizeof(attempted_workers) / sizeof(attempted_workers[0])) {
        attempted_workers[send_attempts] = worker;
    }
    ++send_attempts;
    if (send_failures_remaining > 0) {
        --send_failures_remaining;
        return -1;
    }
    if (sends < (int)(sizeof(sent_seq) / sizeof(sent_seq[0]))) {
        sent_seq[sends] = job->seq;
    }
    ++sends;
    return 0;
}

static void mock_log_dispatch(const Job *job, size_t worker_index,
                              unsigned int base_priority,
                              long effective_priority,
                              unsigned int timeout_seconds,
                              long waited_seconds)
{
    assert(job != NULL);
    ++log_calls;
    logged_seq = job->seq;
    logged_worker = worker_index;
    logged_base = base_priority;
    logged_effective = effective_priority;
    logged_timeout = timeout_seconds;
    logged_waited = waited_seconds;
}

static Job make_job(const char *id, unsigned long seq, JobState state,
                    unsigned int priority, unsigned int timeout_seconds,
                    time_t queued_at)
{
    Job job;
    job.id = id;
    job.seq = seq;
    job.state = state;
    job.priority = priority;
    job.timeout_seconds = timeout_seconds;
    job.queued_at = queued_at;
    job.worker = NULL;
    return job;
}

static void reset_mocks(void)
{
    state_changes = 0;
    sends = 0;
    send_failures_remaining = 0;
    fail_requeue_seq = 0UL;
    send_attempts = 0U;
    log_calls = 0;
    logged_seq = 0UL;
    logged_worker = 0U;
    logged_base = 0U;
    logged_effective = 0L;
    logged_timeout = 0U;
    logged_waited = 0L;
}

static int dispatch(Job *jobs, size_t njobs, Worker *workers,
                    size_t nworkers, time_t now)
{
    return scheduler_dispatch(jobs, njobs, workers, nworkers, now,
                              mock_send_job, mock_log_dispatch);
}

static void test_effective_priority(void)
{
    Job job = make_job("T12-1", 1UL, JOB_QUEUED, 2U, 10U, 100);
#if AGING_ENABLED
    assert(sched_effective_priority(&job, 100) == 2L);
    assert(sched_effective_priority(&job, 102) == 2L);
    assert(sched_effective_priority(&job, 103) == 3L);
    assert(sched_effective_priority(&job, 105) == 3L);
    assert(sched_effective_priority(&job, 106) == 4L);
    assert(sched_effective_priority(&job, 130) == 12L);
    assert(sched_effective_priority(&job, 99) == 2L);
#else
    assert(sched_effective_priority(&job, 100) == 2L);
    assert(sched_effective_priority(&job, 130) == 2L);
#endif

    job.priority = UINT_MAX;
    assert(sched_effective_priority(&job, 100) == 9L);
#if AGING_ENABLED
    assert(sched_effective_priority(&job, 103) == 10L);
#endif
    assert(sched_effective_priority(NULL, 100) == 0L);
}

static void test_priority_and_tie_breakers(void)
{
    Job jobs[] = {
        make_job("T12-1", 1UL, JOB_QUEUED, 2U, 10U, 100),
        make_job("T12-2", 2UL, JOB_QUEUED, 8U, 20U, 100)
    };

#if ACTIVE_POLICY == POLICY_PRIORITY
    assert(pick_next_job(jobs, 2U, 100) == 1);
    jobs[0].priority = 5U;
    jobs[1].priority = 5U;
    jobs[0].timeout_seconds = 5U;
    jobs[1].timeout_seconds = 9U;
    assert(pick_next_job(jobs, 2U, 100) == 0);

    jobs[0].timeout_seconds = 9U;
    jobs[1].timeout_seconds = 9U;
    jobs[0].queued_at = 99;
    jobs[1].queued_at = 100;
    assert(pick_next_job(jobs, 2U, 100) == 0);

    jobs[0].queued_at = 100;
    jobs[1].queued_at = 100;
    jobs[0].seq = 20UL;
    jobs[1].seq = 10UL;
    assert(pick_next_job(jobs, 2U, 100) == 1);

    jobs[0].id = "T12-9";
    jobs[0].seq = 9UL;
    jobs[1].id = "T12-10";
    jobs[1].seq = 10UL;
    assert(strcmp(jobs[1].id, jobs[0].id) < 0);
    assert(pick_next_job(jobs, 2U, 100) == 0);
#else
    assert(pick_next_job(jobs, 2U, 100) == 0);
#endif
}

static void test_aging_overtake(void)
{
    Job jobs[] = {
        make_job("T12-1", 1UL, JOB_QUEUED, 0U, 20U, 0),
        make_job("T12-2", 2UL, JOB_QUEUED, 5U, 20U, 18)
    };

#if AGING_ENABLED
    assert(sched_effective_priority(&jobs[0], 18) == 6L);
    assert(sched_effective_priority(&jobs[1], 18) == 5L);
#endif
#if ACTIVE_POLICY == POLICY_PRIORITY && AGING_ENABLED
    assert(pick_next_job(jobs, 2U, 18) == 0);
#elif ACTIVE_POLICY == POLICY_FIFO
    assert(pick_next_job(jobs, 2U, 18) == 0);
#else
    assert(pick_next_job(jobs, 2U, 18) == 1);
#endif

#if ACTIVE_POLICY == POLICY_PRIORITY && AGING_ENABLED
    jobs[1].queued_at = 15;
    assert(sched_effective_priority(&jobs[0], 15) == 5L);
    assert(sched_effective_priority(&jobs[1], 15) == 5L);
    jobs[0].timeout_seconds = 9U;
    jobs[1].timeout_seconds = 1U;
    assert(pick_next_job(jobs, 2U, 15) == 1);
#endif
}

static void test_skipped_states_and_empty_inputs(void)
{
    Worker default_slot[] = {
        {true, 0, 0}
    };
    Job jobs[] = {
        make_job("T12-1", 1UL, JOB_CANCELLED, 9U, 1U, 0),
        make_job("T12-2", 2UL, JOB_RUNNING, 9U, 1U, 1),
        make_job("T12-3", 3UL, JOB_DONE, 9U, 1U, 2)
    };
    Worker no_workers[1];

    assert(pick_next_job(jobs, 3U, 10) == -1);
    assert(pick_next_job(NULL, 3U, 10) == -1);
    assert(pick_next_job(jobs, 0U, 10) == -1);
    assert(pick_worker(NULL, 1U) == -1);
    assert(pick_worker(default_slot, 1U) == 0);
    assert(pick_worker(no_workers, 0U) == -1);
    assert(scheduler_dispatch(NULL, 0U, NULL, 0U, 10,
                              mock_send_job, mock_log_dispatch) == 0);
}

static void test_worker_selection_and_dispatch(void)
{
    Worker workers[] = {
        {false, 0, 1},
        {true, 2, 2},
        {true, 0, 2},
        {true, 1, 2}
    };
    Job jobs[] = {
        make_job("T12-1", 1UL, JOB_QUEUED, 1U, 10U, 0),
        make_job("T12-2", 2UL, JOB_QUEUED, 1U, 10U, 1),
        make_job("T12-3", 3UL, JOB_QUEUED, 1U, 10U, 2)
    };

    assert(pick_worker(workers, 4U) == 2);
    assert(pick_worker(NULL, 0U) == -1);

    reset_mocks();
    assert(dispatch(jobs, 3U, workers, 4U, 10) == 3);
    assert(sends == 3);
    assert(workers[2].active_jobs == 2);
    assert(workers[3].active_jobs == 2);
    assert(jobs[0].worker == &workers[2]);
    assert(jobs[1].worker == &workers[2]);
    assert(jobs[2].worker == &workers[3]);
    assert(state_changes == 3);
    assert(log_calls == 3);
    assert(logged_worker == 3U);
    assert(logged_base == 1U);
    assert(logged_timeout == 10U);
    assert(logged_waited == 8L);

    workers[1].active_jobs = 2;
    workers[2].active_jobs = 2;
    workers[3].active_jobs = 2;
    jobs[0].state = JOB_QUEUED;
    jobs[0].worker = NULL;
    reset_mocks();
    assert(pick_worker(workers, 4U) == -1);
    assert(dispatch(jobs, 1U, workers, 4U, 10) == 0);
    assert(jobs[0].state == JOB_QUEUED);
    assert(sends == 0);
    assert(state_changes == 0);
    assert(log_calls == 0);
}

static void test_fifo_oldest_and_sequence_tie(void)
{
    Job jobs[] = {
        make_job("T12-9", 9UL, JOB_QUEUED, 0U, 1U, 10),
        make_job("T12-10", 10UL, JOB_QUEUED, 9U, 99U, 12),
        make_job("T12-11", 11UL, JOB_QUEUED, 5U, 1U, 11)
    };

#if ACTIVE_POLICY == POLICY_FIFO
    assert(pick_next_job(jobs, 3U, 20) == 0);
    jobs[2].queued_at = 10;
    assert(pick_next_job(jobs, 3U, 20) == 0);
#else
    (void)jobs;
#endif
}

static void test_requeue_preserves_aging(void)
{
    Job job = make_job("T12-7", 7UL, JOB_QUEUED, 0U, 30U, 0);
    time_t original_queued_at = job.queued_at;

    assert(set_state(&job, JOB_RUNNING) == 0);
    assert(set_state(&job, JOB_QUEUED) == 0);
    assert(job.queued_at == original_queued_at);
#if AGING_ENABLED
    assert(sched_effective_priority(&job, 18) == 6L);
#else
    assert(sched_effective_priority(&job, 18) == 0L);
#endif
}

static void test_aging_crossover_at_19_seconds(void)
{
    Job old_job = make_job("T12-OLD", 1UL, JOB_QUEUED, 0U, 30U, 0);
    Job fresh_job = make_job("T12-FRESH", 2UL, JOB_QUEUED, 5U, 30U, 18);

#if AGING_ENABLED
    assert(sched_effective_priority(&old_job, 19) == 6L);
    assert(sched_effective_priority(&fresh_job, 19) == 5L);
#endif
#if ACTIVE_POLICY == POLICY_PRIORITY && AGING_ENABLED
    Job jobs[] = {old_job, fresh_job};
    assert(pick_next_job(jobs, 2U, 19) == 0);
#endif
#if !AGING_ENABLED
    (void)old_job;
    (void)fresh_job;
#endif
}

static void test_multislot_worker_capacity(void)
{
    Worker worker = {true, 0, 2};
    Job jobs[] = {
        make_job("T12-1", 1UL, JOB_QUEUED, 5U, 10U, 0),
        make_job("T12-2", 2UL, JOB_QUEUED, 4U, 10U, 1),
        make_job("T12-3", 3UL, JOB_QUEUED, 3U, 10U, 2)
    };

    reset_mocks();
    assert(dispatch(jobs, 3U, &worker, 1U, 10) == 2);
    assert(worker.active_jobs == 2);
    assert(worker.active_jobs <= worker.max_slots);
    assert(jobs[0].state == JOB_RUNNING);
    assert(jobs[1].state == JOB_RUNNING);
    assert(jobs[2].state == JOB_QUEUED);
    assert(sends == 2);
    assert(log_calls == 2);

    worker.active_jobs = 1;
    reset_mocks();
    assert(dispatch(jobs, 3U, &worker, 1U, 11) == 1);
    assert(worker.active_jobs == 2);
    assert(jobs[2].state == JOB_RUNNING);
    assert(jobs[2].worker == &worker);
    assert(sends == 1);
}

static void test_failed_send_with_existing_running_job(void)
{
    Worker worker = {true, 1, 2};
    Job jobs[] = {
        make_job("T12-RUNNING", 1UL, JOB_RUNNING, 4U, 30U, 10),
        make_job("T12-QUEUED", 2UL, JOB_QUEUED, 4U, 30U, 11)
    };
    time_t running_queued_at = jobs[0].queued_at;
    time_t queued_queued_at = jobs[1].queued_at;

    jobs[0].worker = &worker;
    reset_mocks();
    send_failures_remaining = 1;
    assert(dispatch(jobs, 2U, &worker, 1U, 20) == 0);
    assert(!worker.connected);
    assert(worker.active_jobs == 0);
    assert(worker.active_jobs >= 0);
    assert(jobs[0].state == JOB_QUEUED);
    assert(jobs[0].worker == NULL);
    assert(jobs[1].state == JOB_QUEUED);
    assert(jobs[1].worker == NULL);
    assert(jobs[0].queued_at == running_queued_at);
    assert(jobs[1].queued_at == queued_queued_at);
    assert(state_changes == 3);
    assert(send_attempts == 1U);
    assert(sends == 0);
    assert(log_calls == 0);
}

static void test_send_failure_disconnects_and_requeues(void)
{
    Worker workers[] = {
        {true, 1, 2},
        {true, 0, 1}
    };
    Job jobs[] = {
        make_job("T12-1", 1UL, JOB_RUNNING, 4U, 10U, 10),
        make_job("T12-2", 2UL, JOB_QUEUED, 4U, 10U, 11)
    };
    time_t queued_at_a = jobs[0].queued_at;
    time_t queued_at_b = jobs[1].queued_at;

    reset_mocks();
    send_failures_remaining = 1;
    jobs[0].worker = &workers[0];
    assert(dispatch(jobs, 2U, workers, 2U, 20) == 1);
    assert(!workers[0].connected);
    assert(workers[0].active_jobs == 0);
    assert(workers[1].active_jobs == 1);
    assert(workers[1].connected);
    assert(jobs[0].queued_at == queued_at_a);
    assert(jobs[1].queued_at == queued_at_b);
    assert(jobs[0].state == JOB_RUNNING);
    assert(jobs[0].worker == &workers[1]);
    assert(jobs[1].state == JOB_QUEUED);
    assert(jobs[1].worker == NULL);
    assert(state_changes == 4);
    assert(sends == 1);
    assert(send_attempts == 2U);
    assert(attempted_workers[0] == &workers[0]);
    assert(attempted_workers[1] == &workers[1]);
    assert(log_calls == 1);
    assert(logged_worker == 1U);
}

static void test_send_failure_with_no_other_worker(void)
{
    Worker workers[] = {
        {true, 0, 1}
    };
    Job jobs[] = {
        make_job("T12-1", 1UL, JOB_QUEUED, 4U, 10U, 10)
    };
    time_t queued_at = jobs[0].queued_at;

    reset_mocks();
    send_failures_remaining = 1;
    assert(dispatch(jobs, 1U, workers, 1U, 20) == 0);
    assert(!workers[0].connected);
    assert(workers[0].active_jobs == 0);
    assert(jobs[0].state == JOB_QUEUED);
    assert(jobs[0].worker == NULL);
    assert(jobs[0].queued_at == queued_at);
    assert(state_changes == 2);
    assert(send_attempts == 1U);
    assert(attempted_workers[0] == &workers[0]);
    assert(sends == 0);
    assert(log_calls == 0);
}

static void test_requeue_failure_does_not_stop_dispatch(void)
{
    Worker workers[] = {
        {true, 1, 2},
        {true, 0, 1}
    };
    Job jobs[] = {
        make_job("T12-1", 1UL, JOB_RUNNING, 4U, 10U, 10),
        make_job("T12-2", 2UL, JOB_QUEUED, 4U, 10U, 11)
    };
    time_t queued_at_a = jobs[0].queued_at;
    time_t queued_at_b = jobs[1].queued_at;

    reset_mocks();
    jobs[0].worker = &workers[0];
    fail_requeue_seq = jobs[0].seq;
    send_failures_remaining = 1;
    assert(dispatch(jobs, 2U, workers, 2U, 20) == -1);
    assert(!workers[0].connected);
    assert(workers[0].active_jobs == 0);
    assert(workers[1].active_jobs == 1);
    assert(jobs[0].state == JOB_RUNNING);
    assert(jobs[0].worker == &workers[0]);
    assert(jobs[1].state == JOB_RUNNING);
    assert(jobs[1].worker == &workers[1]);
    assert(jobs[0].queued_at == queued_at_a);
    assert(jobs[1].queued_at == queued_at_b);
    assert(send_attempts == 2U);
    assert(attempted_workers[0] == &workers[0]);
    assert(attempted_workers[1] == &workers[1]);
}

int main(void)
{
    test_effective_priority();
    test_priority_and_tie_breakers();
    test_aging_overtake();
    test_skipped_states_and_empty_inputs();
    test_worker_selection_and_dispatch();
    test_fifo_oldest_and_sequence_tie();
    test_requeue_preserves_aging();
    test_aging_crossover_at_19_seconds();
    test_multislot_worker_capacity();
    test_failed_send_with_existing_running_job();
    test_send_failure_disconnects_and_requeues();
    test_send_failure_with_no_other_worker();
    test_requeue_failure_does_not_stop_dispatch();
    puts("scheduler tests passed");
    return 0;
}
