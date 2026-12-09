# Scheduler integration contract

This note describes the boundary between the scheduler and the server, job
table, worker, and journal owners. The current server is still a stub. Shared
job and worker types are defined by `jobs.h`; this document does not require
changes to server or journal files.

## Report Section 3 Ready Text

"Our server uses a non-preemptive Priority-with-Aging scheduling policy (priorities 0–9, breaking ties by shortest timeout) where each waiting job's effective priority increases by 1 every 3 seconds (`eff = base + waited / 3`) to prevent low-priority starvation. Whenever a worker has a free slot (`active_jobs < max_slots`), the dispatcher selects the highest-effective-priority `QUEUED` job in O(N) time and falls back to FIFO when compiled with `-DACTIVE_POLICY=POLICY_FIFO`."

Pure priority scheduling starves a priority-0 job if continuous priority-9
arrivals keep higher-priority work available. The 3-second aging increment
raises the old job's effective priority until it reaches or exceeds the newly
submitted high-priority work.

### Live dispatch trace placeholder

```text
# Paste a live trace here after draft-main submit handles a multi-word command.
# Each line should include:
# server: job <id> sent to worker <w> (base=<b> eff=<e> timeout=<t> waited=<s>s)
```

## Fields the server tables must provide

The central job table is a single array scanned by `pick_next_job()`. Each job
must provide:

- `id`: string ID, for example `"T12-7"`.
- `seq`: unique numeric submission sequence. Use it only as the final
  tie-breaker. Do not compare ID strings: `"T12-10"` sorts before `"T12-9"`.
- `state`: `JobState`, the shared `enum job_state` alias from `jobs.h`.
- `priority`: `unsigned int`, validated to 0 through 9 when accepted.
- `timeout_seconds`: `unsigned int`; valid submitted timeouts are at least 1.
- `queued_at`: `time_t`, set at original submission and never reset by
  requeueing or recovery.
- `worker`: the assigned worker while running, or `NULL` when unassigned.

Each worker-table entry must provide:

- `connected`: whether the worker can currently receive work.
- `active_jobs`: its currently occupied slots.
- `max_slots`: its reported capacity `K`, defaulting to 1. Treat values less
  than or equal to zero as 1.

`Job` and `Worker` are shared definitions from `jobs.h`, included by
`scheduler.h`. Workers are considered in array order; the scheduler selects
the first connected worker with `active_jobs < max_slots`.

## Callback contracts

`jobs.h` declares this state-transition function:

```c
int set_state(Job *job, JobState new_state);
```

It must append the journal record before updating in-memory state, return 0 on
success, and must not lock the job table. The scheduler calls it for
`QUEUED` to `RUNNING` and when requeueing jobs after a failed send.
Cancellation, completion, and real worker-disconnect transitions are handled
by the jobs and server APIs.

The server supplies this send callback:

```c
int send_job_to_worker(Worker *worker, Job *job);
```

Return 0 if the job was sent, or -1 if sending failed. A failed send means the
worker is gone: the scheduler marks it disconnected, clears its active count,
and attempts to requeue every `RUNNING` job assigned to it through
`set_state()`. Successful requeues clear each job's worker pointer and
preserve `queued_at`; a failed state transition leaves that job unchanged and
does not stop the scan. Already requeued jobs are left alone, so this is
idempotent if the send callback has already called
`jobs_worker_disconnected()`. Dispatch continues to other connected workers.

The scheduler also accepts an optional dispatch-log callback:

```c
void log_dispatch(const Job *job, size_t worker_index,
                  unsigned int base_priority, long effective_priority,
                  unsigned int timeout_seconds, long waited_seconds);
```

It is called once per successful send. If the callback is `NULL`, the
scheduler writes this trace to standard output:

```text
server: job <id> sent to worker <w> (base=<b> eff=<e> timeout=<t> waited=<s>s)
```

Tests can pass a quiet callback; production integrations can keep the default
trace for the policy report.

## Locking and dispatch

The caller must hold the job-table lock for the entire `scheduler_dispatch()`
call. Use whichever synchronization primitive the server design selects
(mutex, semaphore, or another lock); the scheduler itself never locks.
Selection, state transition, slot accounting, and sending must remain inside
that same critical section. If a call site already owns the lock, call
`scheduler_dispatch()` directly rather than acquiring it again. Do not
re-enter dispatch from the send callback.

Example wrapper; substitute the actual server fields and lock functions when
their owner supplies them:

```c
static int server_dispatch(Server *srv)
{
    int result;

    job_table_lock(srv);
    result = scheduler_dispatch(srv->jobs, srv->job_count,
                                srv->workers, srv->worker_count,
                                time(NULL), send_job_to_worker, NULL);
    job_table_unlock(srv);
    return result;
}
```

If clients are served by forked processes, the job table and its lock must be
in shared memory; process-local copies cannot coordinate dispatch or slot
counts.

## Dispatch hook points

Call the wrapper after each event has updated the table. If the event handler
already holds the table lock, make the call directly before releasing that
lock, using the same arguments shown in the wrapper.

After accepting and inserting a submitted job:

```c
job->queued_at = time(NULL); /* original submission only */
set_state(job, JOB_QUEUED);  /* journal first, then update the table */
server_dispatch(srv);
```

After registering a worker and its capacity:

```c
worker->max_slots = reported_k > 0 ? reported_k : 1;
worker->active_jobs = 0;
worker->connected = true;
server_dispatch(srv);
```

When processing a worker report, save the job's worker pointer before calling
`jobs_complete()`, because an accepted report clears that pointer. Release a
slot only for an accepted report (`JOBS_REPORT_SAVED` or
`JOBS_REPORT_LATE_SAVED_AFTER_CANCEL`) and only if `worker->active_jobs > 0`.
Do not decrement for duplicate, unknown, or failed reports. For example:

```c
Worker *worker = job->worker;
enum jobs_report_result result = jobs_complete(
    &srv->job_table, job_id, report, output, output_size);

if ((result == JOBS_REPORT_SAVED ||
     result == JOBS_REPORT_LATE_SAVED_AFTER_CANCEL) &&
    worker != NULL && worker->active_jobs > 0) {
    --worker->active_jobs;
}
server_dispatch(srv);
```

After cancelling a running job, do not release its slot merely because
`jobs_cancel()` accepted the cancellation. A later accepted worker report
releases it under the rule above. A queued-job cancellation does not use a
worker slot.

```c
jobs_cancel(&srv->job_table, job_id, NULL);
server_dispatch(srv);
```

Initialize the table with a non-NULL journal path relative to the working
directory (pass `JOBS_JOURNAL_FILE` to use the default filename). After replay
is complete and the worker list is initialized:

```c
jobs_init(&srv->job_table, JOBS_JOURNAL_FILE);
server_dispatch(srv); /* no connected workers is a harmless no-op */
```

After worker disconnect handling:

```c
jobs_worker_disconnected(&srv->job_table, worker);
server_dispatch(srv); /* this hook only dispatches */
```

For a real disconnect, the server calls `jobs_worker_disconnected()` and then
dispatches. That function marks the worker disconnected, requeues its running
jobs through `set_state()`, preserves their original `queued_at`, and clears
its active slot count. The scheduler's failed-send handling provides the same
recovery for a send callback that has not already handled the disconnect.

## Journal and recovery

Store enough submission data to rebuild each job in one line. For example:

```text
SUBMIT <id> <queued_at> <timeout> <priority> <command>
```

Parse the first five fields and treat the rest of the line as `command`, so
commands may contain spaces. The values written for `queued_at`, timeout, and
priority must match those stored in the job table.

Replay must apply records in memory without appending new journal entries.
Use the replay `apply()` path only; do not call `set_state()` during replay.
After replay has finished, turn each last-seen `RUNNING` job back into
`QUEUED` in memory while preserving its original `queued_at`. Do this before
calling `journal_open()` for normal appends. A job last seen `QUEUED` remains
queued; terminal jobs remain terminal.

The course-provided `journal_next()` returns 1 for a line and 0 both at
end-of-file and on read error. This interface limitation means callers cannot
distinguish a clean end from a journal read failure.

## Makefile example

Add the scheduler source to the server target and link with pthread support.
Keep the project's compiler default language mode; no `-std` flag is needed.

```make
server: src/server.c src/scheduler.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -pthread -o $@ $^ $(LDFLAGS)
```
