# Scheduler trace (real run, Ubuntu 24.04, 2026-12-09)

Branches merged for the run: cpu-scheduler, jobs-recovery, operations-report,
client-protocol, worker-limits, server-integration. One worker, K = 1.

## Run 1: priority order
Worker busy with `sleep 8` (T04-1). Submitted while it ran:
T04-2 "echo low" priority 0, T04-3 "echo mid" priority 5, T04-4 "echo high" priority 9.

    server: job T04-1 sent to worker 0 (base=0 eff=0 timeout=60 waited=0s)
    server: job T04-4 sent to worker 0 (base=9 eff=11 timeout=30 waited=7s)
    server: job T04-3 sent to worker 0 (base=5 eff=7 timeout=30 waited=7s)
    server: job T04-2 sent to worker 0 (base=0 eff=2 timeout=30 waited=7s)

Highest effective priority runs first; waited=7s adds +2 (7 / 3).

## Run 2: aging
T04-5 "sleep 25" runs. T04-6 "echo old" (priority 0) is submitted 1 s later,
T04-7 "echo fresh" (priority 5) is submitted 19 s after that.

    server: job T04-5 sent to worker 0 (base=0 eff=0 timeout=60 waited=0s)
    server: job T04-6 sent to worker 0 (base=0 eff=8 timeout=30 waited=24s)
    server: job T04-7 sent to worker 0 (base=5 eff=6 timeout=30 waited=5s)

The old priority-0 job (eff 8) runs before the fresh priority-5 job (eff 6).
Aging stops starvation: +1 effective priority per 3 s waited.
