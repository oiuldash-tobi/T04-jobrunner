#include <assert.h>
#include <stdio.h>

#include "../src/scheduler.h"

static int state_changes;
static int sends;
static int send_failures_remaining;
static Worker *last_worker;
static unsigned long sent_ids[16];

int set_state(Job *job, JobState new_state)
{
    assert(job != NULL);
    job->state = new_state;
    ++state_changes;
    return 0;
}

static int mock_send_job(Worker *worker, Job *job)
{
    assert(worker != NULL);
    assert(job != NULL);
    last_worker = worker;
    if (send_failures_remaining > 0) {
        --send_failures_remaining;
        return -1;
    }
    if (sends < (int)(sizeof(sent_ids) / sizeof(sent_ids[0]))) {
        sent_ids[sends] = job->id;
    }
    ++sends;
    return 0;
}

static Job make_job(unsigned long id, JobState state, int priority,
                    unsigned int timeout, time_t queued_at)
{
    Job job;
    job.id = id;
    job.state = state;
    job.priority = priority;
    job.timeout = timeout;
    job.queued_at = queued_at;
    job.worker = NULL;
    return job;
}

static void reset_mocks(void)
{
    state_changes = 0;
    sends = 0;
    send_failures_remaining = 0;
    last_worker = NULL;
}

static void test_effective_priority(void)
{
    Job job = make_job(1UL, JOB_QUEUED, 2, 10U, 100);
#if AGING_ENABLED
    assert(sched_effective_priority(&job, 100) == 2);
    assert(sched_effective_priority(&job, 102) == 2);
    assert(sched_effective_priority(&job, 103) == 3);
    assert(sched_effective_priority(&job, 105) == 3);
    assert(sched_effective_priority(&job, 106) == 4);
    assert(sched_effective_priority(&job, 130) == 12);
    assert(sched_effective_priority(&job, 99) == 2);
#else
    assert(sched_effective_priority(&job, 100) == 2);
    assert(sched_effective_priority(&job, 130) == 2);
#endif
    assert(sched_effective_priority(NULL, 100) == 0);
}

static void test_priority_and_tie_breakers(void)
{
    Job jobs[] = {
        make_job(1UL, JOB_QUEUED, 2, 10U, 100),
        make_job(2UL, JOB_QUEUED, 8, 20U, 100)
    };

#if ACTIVE_POLICY == POLICY_PRIORITY
    assert(pick_next_job(jobs, 2U, 100) == 1);
    jobs[0].priority = 5;
    jobs[1].priority = 5;
    jobs[0].timeout = 5U;
    jobs[1].timeout = 9U;
    assert(pick_next_job(jobs, 2U, 100) == 0);

    jobs[0].timeout = 9U;
    jobs[1].timeout = 9U;
    jobs[0].queued_at = 99;
    jobs[1].queued_at = 100;
    assert(pick_next_job(jobs, 2U, 100) == 0);

    jobs[0].queued_at = 100;
    jobs[1].queued_at = 100;
    jobs[0].id = 20UL;
    jobs[1].id = 10UL;
    assert(pick_next_job(jobs, 2U, 100) == 1);

    jobs[0].id = 1UL;
    jobs[1].id = 2UL;
    jobs[0].timeout = 0U;
    jobs[1].timeout = 100U;
    assert(pick_next_job(jobs, 2U, 100) == 1);
#else
    assert(pick_next_job(jobs, 2U, 100) == 0);
#endif
}

static void test_aging_overtake(void)
{
    Job jobs[] = {
        make_job(1UL, JOB_QUEUED, 0, 20U, 0),
        make_job(2UL, JOB_QUEUED, 5, 20U, 18)
    };

#if AGING_ENABLED
    assert(sched_effective_priority(&jobs[0], 18) == 6);
    assert(sched_effective_priority(&jobs[1], 18) == 5);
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
    assert(sched_effective_priority(&jobs[0], 15) == 5);
    assert(sched_effective_priority(&jobs[1], 15) == 5);
    jobs[0].timeout = 9U;
    jobs[1].timeout = 1U;
    assert(pick_next_job(jobs, 2U, 15) == 1);
#endif
}

static void test_skipped_states_and_empty_inputs(void)
{
    Worker default_slot[] = {
        {true, 0, 0}
    };
    Job jobs[] = {
        make_job(1UL, JOB_CANCELLED, 9, 1U, 0),
        make_job(2UL, JOB_RUNNING, 9, 1U, 1),
        make_job(3UL, JOB_DONE, 9, 1U, 2)
    };

    assert(pick_next_job(jobs, 3U, 10) == -1);
    assert(pick_next_job(NULL, 3U, 10) == -1);
    assert(pick_next_job(jobs, 0U, 10) == -1);
    assert(pick_worker(NULL, 1U) == -1);
    assert(pick_worker(default_slot, 1U) == 0);
    {
        Worker no_workers[1];
        assert(pick_worker(no_workers, 0U) == -1);
    }
    assert(scheduler_dispatch(NULL, 0U, NULL, 0U, 10, mock_send_job) == 0);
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
        make_job(1UL, JOB_QUEUED, 1, 10U, 0),
        make_job(2UL, JOB_QUEUED, 1, 10U, 1),
        make_job(3UL, JOB_QUEUED, 1, 10U, 2)
    };

    assert(pick_worker(workers, 4U) == 2);
    assert(pick_worker(NULL, 0U) == -1);

    reset_mocks();
    assert(scheduler_dispatch(jobs, 3U, workers, 4U, 10, mock_send_job) == 3);
    assert(sends == 3);
    assert(workers[2].active_jobs == 2);
    assert(workers[3].active_jobs == 2);
    assert(jobs[0].worker == &workers[2]);
    assert(jobs[1].worker == &workers[2]);
    assert(jobs[2].worker == &workers[3]);
    assert(state_changes == 3);

    workers[1].active_jobs = 2;
    workers[2].active_jobs = 2;
    workers[3].active_jobs = 2;
    jobs[0].state = JOB_QUEUED;
    jobs[0].worker = NULL;
    reset_mocks();
    assert(pick_worker(workers, 4U) == -1);
    assert(scheduler_dispatch(jobs, 1U, workers, 4U, 10, mock_send_job) == 0);
    assert(jobs[0].state == JOB_QUEUED);
    assert(sends == 0);
    assert(state_changes == 0);
}

static void test_fifo_oldest_and_id_order(void)
{
    Job jobs[] = {
        make_job(9UL, JOB_QUEUED, 0, 1U, 10),
        make_job(3UL, JOB_QUEUED, 9, 99U, 12),
        make_job(4UL, JOB_QUEUED, 5, 1U, 11)
    };

#if ACTIVE_POLICY == POLICY_FIFO
    assert(pick_next_job(jobs, 3U, 20) == 0);
    jobs[2].queued_at = 10;
    assert(pick_next_job(jobs, 3U, 20) == 2);
#else
    (void)jobs;
#endif
}

static void test_requeue_preserves_aging(void)
{
    Job job = make_job(7UL, JOB_QUEUED, 0, 30U, 0);
    time_t original_queued_at = job.queued_at;

    assert(set_state(&job, JOB_RUNNING) == 0);
    assert(set_state(&job, JOB_QUEUED) == 0);
    assert(job.queued_at == original_queued_at);
#if AGING_ENABLED
    assert(sched_effective_priority(&job, 18) == 6);
#else
    assert(sched_effective_priority(&job, 18) == 0);
#endif
}

static void test_send_failure_disconnects_and_requeues(void)
{
    Worker workers[] = {
        {true, 0, 1},
        {true, 0, 1}
    };
    Job jobs[] = {
        make_job(1UL, JOB_QUEUED, 4, 10U, 10)
    };
    time_t queued_at = jobs[0].queued_at;

    reset_mocks();
    send_failures_remaining = 1;
    assert(scheduler_dispatch(jobs, 1U, workers, 2U, 10, mock_send_job) == 1);
    assert(!workers[0].connected);
    assert(workers[0].active_jobs == 0);
    assert(workers[1].active_jobs == 1);
    assert(jobs[0].state == JOB_RUNNING);
    assert(jobs[0].worker == &workers[1]);
    assert(jobs[0].queued_at == queued_at);
    assert(state_changes == 3);
    assert(sends == 1);
}

int main(void)
{
    test_effective_priority();
    test_priority_and_tie_breakers();
    test_aging_overtake();
    test_skipped_states_and_empty_inputs();
    test_worker_selection_and_dispatch();
    test_fifo_oldest_and_id_order();
    test_requeue_preserves_aging();
    test_send_failure_disconnects_and_requeues();
    puts("scheduler tests passed");
    return 0;
}
