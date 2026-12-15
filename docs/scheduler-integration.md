# Scheduler: policy, trace and integration

Last verified: 15 December 2026, on draft-main commit 6715394 (Ubuntu 24.04).

## 1. Policy (two sentences for the report)

Jobs have a priority from 0 (default, lowest) to 9 (highest). The job with the highest effective priority runs first, where effective priority is the base priority plus one point for every full 3 seconds elapsed since its original submission (`queued_at`); ties go to the smaller timeout, then the earlier arrival, then the lower numeric submission sequence, and the job goes to the first connected worker that has a free slot.

## 2. What starves, and what stops it

With plain priority, a steady stream of high-priority jobs could keep priority-0 jobs waiting forever: they starve. Aging stops this. Effective priority is calculated from elapsed time since the original `queued_at`; every full 3 seconds adds +1, and the value is not capped at 9. A waiting job therefore eventually outranks newcomers. The formula is `effective = base + floor(seconds since queued_at / 3)`.

## 3. Real trace

All runs used one worker with K=1, started after the server printed `listening`. The first job (`sleep 8` or `sleep 25`) kept the worker busy while the other jobs waited. These traces were captured from draft-main commit 6715394 on 15 December 2026; each trace line below is exactly as printed by the server.

### Run 1: priority order (default policy, aging on)

    submitted: sleep 8 (timeout 60) -> T04-1; echo low (30, priority 0) -> T04-2; echo mid (30, priority 5) -> T04-3; echo high (30, priority 9) -> T04-4
    server: job T04-1 sent to worker 0 (base=0 eff=0 timeout=60 waited=0s)
    server: job T04-4 sent to worker 0 (base=9 eff=11 timeout=30 waited=7s)
    server: job T04-3 sent to worker 0 (base=5 eff=7 timeout=30 waited=7s)
    server: job T04-2 sent to worker 0 (base=0 eff=2 timeout=30 waited=7s)

The queued jobs ran high, mid, low. At dispatch, aging gave the 7-second waits a +2 bonus: 9 + floor(7/3) = 11, 5 + floor(7/3) = 7, and 0 + floor(7/3) = 2.

### Run 2: aging overtake

    submitted: sleep 25 (timeout 60) -> T04-1; echo old (30, priority 0) -> T04-2; 19 s later echo fresh (30, priority 5) -> T04-3
    server: job T04-1 sent to worker 0 (base=0 eff=0 timeout=60 waited=0s)
    server: job T04-2 sent to worker 0 (base=0 eff=8 timeout=30 waited=26s)
    server: job T04-3 sent to worker 0 (base=5 eff=6 timeout=30 waited=5s)

The old priority-0 job waited 26 s: 0 + floor(26/3) = 8. The fresh priority-5 job waited 5 s: 5 + floor(5/3) = 6. The old job was dispatched first, demonstrating that aging can overtake a newer higher-base-priority job.

### Run 3: FIFO (ACTIVE_POLICY changed to POLICY_FIFO)

    submitted: sleep 8 (timeout 60) -> T04-1; echo low (30, priority 0) -> T04-2; echo mid (30, priority 5) -> T04-3; echo high (30, priority 9) -> T04-4
    server: job T04-1 sent to worker 0 (base=0 eff=0 timeout=60 waited=0s)
    server: job T04-2 sent to worker 0 (base=0 eff=2 timeout=30 waited=7s)
    server: job T04-3 sent to worker 0 (base=5 eff=7 timeout=30 waited=7s)
    server: job T04-4 sent to worker 0 (base=9 eff=11 timeout=30 waited=7s)

The queued jobs ran in submission order: low, mid, high. The log still prints `eff=`, but FIFO ignores priority and timeout.

## 4. Live-demo recipe

The defaults are set by three macros at the top of `src/scheduler.h`: `ACTIVE_POLICY` (`POLICY_PRIORITY` or `POLICY_FIFO`), `AGING_ENABLED` (1 or 0), and `AGING_INTERVAL` (seconds per +1, default 3). Each default is inside an `#ifndef`; editing the line works, and `-DACTIVE_POLICY=...` or `-DAGING_ENABLED=...` can also override the defaults on a gcc command line. To change the policy: edit one line, run `make` (the Makefile rebuilds the server when `scheduler.h` changes), stop the server, and start it again.

    grep -n define src/scheduler.h | head
    sed -i 's/^#define ACTIVE_POLICY POLICY_PRIORITY$/#define ACTIVE_POLICY POLICY_FIFO/' src/scheduler.h       # FIFO
    sed -i 's/^#define ACTIVE_POLICY POLICY_FIFO$/#define ACTIVE_POLICY POLICY_PRIORITY/' src/scheduler.h       # back to priority
    sed -i 's/^#define AGING_ENABLED 1$/#define AGING_ENABLED 0/' src/scheduler.h                      # aging off
    make

For the three queued jobs at priorities 0, 5, and 9 while the worker is busy:

- Priority with aging: high, mid, low (Run 1).
- Priority with aging disabled: high, mid, low for this short wait; for the long wait in Run 2, the fresh priority-5 job would go before the old priority-0 job. The unit tests cover this aging-disabled behavior.
- FIFO: low, mid, high (Run 3).

For a clean queue before a demo, stop the server and remove `jobs.log` and `out/` from the directory where it was started.

## 5. Integration contract (as implemented on draft-main)

- Types: `Job`, `Worker`, `JobState`, and `set_state()` are defined by `jobs.h`. The server's `dispatch()` calls `scheduler_dispatch(table.jobs, table.count, workers, CONNECTIONS, time(NULL), assign, trace)`. The `assign` callback sends a job; `trace` records successful dispatches.
- Locking: each server dispatch call runs while the job-table mutex is held. `set_state()` does not lock; it journals before updating memory. `scheduler.c` never locks.
- Selection: dispatch chooses the first connected worker with `active_jobs < max_slots` (K, default 1), then the best QUEUED job by the policy above, calls `set_state(job, JOB_RUNNING)`, increments `active_jobs`, sends the job, and records the trace.
- Call sites in draft-main commit 6715394: after worker registration (`src/server.c:175`), an accepted worker report (`src/server.c:200`), submit (`src/server.c:225`), cancellation of a RUNNING job (`src/server.c:245`), worker disconnect handling (`src/server.c:293`), and startup journal replay (`src/server.c:346`). At startup `jobs_init()` replays the journal before `listen()`; the initial dispatch at `src/server.c:346` has no connected worker, and the first worker registration dispatches any recovered queued jobs. The `listen()` call is at `src/server.c:348`.
- Slot release: `jobs_complete()` returns SAVED = 0, LATE_SAVED_AFTER_CANCEL = 1, DUPLICATE = 2, UNKNOWN_JOB = 3, or ERROR = -1. Only 0 and 1 release a slot, and only when `active_jobs > 0`; each is followed by dispatch. The other results release nothing, and a valid worker connection stays open. Commit 2ecf913 fixed the cancelled-job handling so a late accepted report is treated as a successful completion rather than an error that disconnects the worker.
- Failed send: when `assign` fails, the scheduler marks that worker disconnected and sets `active_jobs` to 0. It calls `set_state(job, JOB_QUEUED)` for every RUNNING job assigned to that worker, preserving `queued_at` and clearing the worker pointer after a successful transition, then continues with other connected workers. If a requeue transition fails, it keeps scanning and returns an error.

## 6. Journal and recovery (what matters for the scheduler)

- `queued_at` is set once at submission and stored in the SUBMIT record: `SUBMIT <id> <queued_at> <timeout> <priority> <command>`. It is not reset when a job is requeued or recovered, so downtime counts toward its wait and aging.
- Replay uses the in-memory `apply()` path and does not append journal records. After replay, jobs last recorded RUNNING return to QUEUED with their original `queued_at`.
- Job IDs are strings such as `T04-12`. The final tie-break uses the numeric submission sequence, not the ID string; for example, `T04-10` sorts before `T04-9` as text.

## 7. Tests

    gcc -Wall -Wextra -pthread tests/test_scheduler.c src/scheduler.c -o /tmp/ts && /tmp/ts
    gcc -Wall -Wextra -pthread -DACTIVE_POLICY=POLICY_FIFO tests/test_scheduler.c src/scheduler.c -o /tmp/ts_fifo && /tmp/ts_fifo
    gcc -Wall -Wextra -pthread -DAGING_ENABLED=0 tests/test_scheduler.c src/scheduler.c -o /tmp/ts_noaging && /tmp/ts_noaging
    valgrind --leak-check=full --error-exitcode=1 /tmp/ts

Each test run prints `scheduler tests passed`; Valgrind should report 0 errors and no leaks.
