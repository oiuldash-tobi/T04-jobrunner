# Final Integration Verification — Team T04

Date: December 18, 2026
Tested commit: fa439c0076a9998234866dd1b781e4d14d731b39

## Results

| Check | Result |
|---|---|
| Clean build | PASS |
| Scheduler unit tests | PASS |
| Local acceptance checks | 13/13 PASS |
| Concurrent clients | 8 unique IDs in 16.3 ms |
| Worker capacity K=1 | PASS |
| Zombie observations before fix | 4/30 |
| Zombie observations after fix | 0/100 |
| Server file descriptors | 7 -> 7 |
| Worker file descriptors | 4 -> 4 |
| Stress test | 100/100 jobs in 4.581 s |
| Timeout and cancellation | PASS |
| Graceful shutdown | PASS |
| Crash recovery | PASS |

## Worker improvement

Commit 0b3dbe5 introduced SIGCHLD and ppoll to reduce
child process reaping latency.

Regression evidence:
- ../report/logs/zombie/before-fix.log
- ../report/logs/zombie/after-fix.log

The final recovery test used SIGKILL for the server
and SIGTERM for the worker.

These results come from local WSL testing using adapted
QA scripts. They are not official examiner results.
The Docker configuration is supplementary and has not
been runtime-tested.
