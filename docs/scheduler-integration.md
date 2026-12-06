# Scheduler integration contract

This note describes the boundary between the scheduler and the server, job
table, worker, and journal owners. The current server is still a stub. Keep
server, shared-type, and journal changes with their owners; this document does
not require edits to those files.

## Fields the server tables must provide

The central job table is a single array scanned by `pick_next_job()`. Each job
must provide:

- `id`: string ID, for example `"T12-7"`.
- `seq`: unique numeric submission sequence. Use it only as the final
  tie-breaker. Do not compare ID strings: `"T12-10"` sorts before `"T12-9"`.
- `state`: the shared `enum job_state` from `jobrunner.h`.
- `priority`: `unsigned int`, validated to 0 through 9 when accepted.
- `timeout_seconds`: `unsigned int`; valid submitted timeouts are at least 1.
- `queued_at`: `time_t`, set at original submission and never reset by
  requeueing or recovery.
- `worker`: the assigned worker while running, or `NULL` when unassigned.

The temporary `Job` adapter in `scheduler.h` mirrors these fields. Replace or
align the adapter when the job-table owner publishes the real structure.

Each worker-table entry must provide:

- `connected`: whether the worker can currently receive work.
- `active_jobs`: its currently occupied slots.
- `max_slots`: its reported capacity `K`, defaulting to 1. Treat values less
  than or equal to zero as 1.

The temporary `Worker` adapter in `scheduler.h` mirrors these fields. Workers
are considered in array order; the scheduler selects the first connected
worker with `active_jobs < max_slots`.

## Callback contracts

The job-table owner supplies this state-transition function:

```c
int set_state(Job *job, JobState new_state);
```

It must append the journal record before updating in-memory state, return 0 on
success, and must not lock the job table. The scheduler calls it for
`QUEUED` to `RUNNING` and for returning a failed-send job to `QUEUED`.
Cancellation, completion, and worker-disconnect transitions remain the
responsibility of the server and durability owners.

The server supplies this send callback:

```c
int send_job_to_worker(Worker *worker, Job *job);
```

Return 0 if the job was sent, or -1 if sending failed. On send failure the
scheduler marks that worker disconnected, clears its active count, and returns
the failed job to `QUEUED` through `set_state()` without changing `queued_at`.
The durability owner handles any other jobs assigned to a disconnected worker.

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

After a job finishes:

```c
worker->active_jobs--;
set_state(job, result_state);
server_dispatch(srv);
```

After cancelling a running job:

```c
worker->active_jobs--;
set_state(job, JOB_CANCELLED);
server_dispatch(srv);
```

A queued-job cancellation still uses `set_state()`, but does not release a
worker slot.

After the journal replay is complete and the worker list is initialized:

```c
server_dispatch(srv); /* no connected workers is a harmless no-op */
```

After worker disconnect handling:

```c
/* The durability owner handles this worker's jobs and slot accounting. */
server_dispatch(srv); /* this hook only dispatches */
```

The disconnect hook itself only dispatches. Requeueing the disconnected
worker's jobs, preserving their original `queued_at`, and maintaining durable
state belong to the job-table/durability owner.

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

## Makefile example

Add the scheduler source to the server target and link with pthread support.
Keep the project's compiler default language mode; no `-std` flag is needed.

```make
server: src/server.c src/scheduler.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Wall -pthread -o $@ $^ $(LDFLAGS)
```
