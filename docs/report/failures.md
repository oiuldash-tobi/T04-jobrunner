# Bugs we hit

When something breaks, add a row here: when, who, the log lines (copy them
as they are), what the cause was and the commit that fixed it.
One of these goes into section 5 of the report.

| Date | Who | What happened (log lines) | Cause | Fix (commit) |
|---|---|---|---|---|
| 2026-12-09 | Gayrat | Running all 13 rows in a row on draft-main (K=1): row 12 got `T04-118 QUEUED` 1 s after submit instead of `RUNNING`. Alone, row 12 passes (`T04-101 RUNNING` then `KILLED SIGNAL 9`). | The 100 `echo hi` jobs from row 11 took about 5.4 s with K=1, so the row 12 job was still waiting behind them. Cause of the slow dispatch not confirmed. Later grader-style runs (waiting for row 11 to finish) passed. | not fixed |
| 2026-12-09 | Abdurahmon | Cancel made the worker exit: strace shows `sendto(3, "REPORT T04-1 0 CANCELLED\n" ...)`, then `recvfrom(3, "", ...) = 0` and `exit_group(1)`. Full log in `logs/strace.log`. | Server treated a report that came after a cancel as an error and closed the worker connection. Found with `strace -f -tt` on the worker. | 2ecf913 |
