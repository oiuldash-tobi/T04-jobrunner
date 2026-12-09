# Bugs we hit

When something breaks, add a row here: when, who, the log lines (copy them
as they are), what the cause was and the commit that fixed it.
One of these goes into section 5 of the report.

| Date | Who | What happened (log lines) | Cause | Fix (commit) |
|---|---|---|---|---|
| 2026-12-09 | Gayrat | Running all 13 rows in a row on draft-main (K=1): row 12 got `T04-118 QUEUED` 1 s after submit instead of `RUNNING`. Alone, row 12 passes (`T04-101 RUNNING` then `KILLED SIGNAL 9`). | 100 `echo hi` jobs from row 11 take about 5.4 s with K=1 (about 54 ms each), so the row 12 job was still waiting behind them. Probably the server's 100 ms wait between dispatches. Still open. | |
