# T04 Job Runner QA · 13/13 PASS

The run for Issue #9 tested `draft-main` at `6715394dd2dc2baf899fd6a844153734e3ac5466` on Ubuntu 24.04.4 LTS (Noble Numbat). The working tree was clean, `git pull --ff-only origin draft-main` returned 0 and port 5000 was free. Both `make` and `make clean` succeeded. The original Details 1 and 2 documents were unavailable for independent comparison.

See the [run instructions](README.md), [main script](qa.py) and [corrected recovery script](exact/retest.py). Original logs, journal snapshots and command output are available on request and remain outside Git.

## Checks 11 → 12 · PASS

Server PID 9325 and worker PID 9328 stayed in use from startup through the load test and into check 12. All 100 jobs completed successfully. Open descriptor counts stayed at 7 for the server and 4 for the worker. The shutdown failure did not recur. A new server bound to port 5000 immediately.

## Results

Times are in seconds. The scripts use a monotonic clock. Completion times include status polling delays.

|#|Expected|Observed (seconds)|
|---|---|---|
|1|make, three executables, port 5000, K=1|PASS. make returned 0. Server PID 9325 printed `server: listening on port 5000`. Worker PID 9328 printed `worker: connected to 127.0.0.1:5000, K=1`. The client worked.|
|2|ID, DONE 0 and hello after 2 s|PASS. T04-1, status +2.000148 DONE 0, fetch +2.003391 hello.|
|3|DONE 3 and DONE 2, No such file|PASS. T04-2 DONE 3 with empty output. T04-3 DONE 2 with No such file or directory.|
|4|+4 KILLED TIMEOUT, no sleep process|PASS. T04-4 +4.001674 KILLED TIMEOUT. pgrep returned 1 with no output.|
|5|+1 RUNNING, two CANCELLED responses, no sleep process|PASS. T04-5 +1.002736 RUNNING. Both cancel and status returned CANCELLED. pgrep returned 1 with no output.|
|6|K=1, at most 1 concurrent job, three DONE 0 results within 12 s|PASS. T04-6…8, 20 samples at 0.5 s intervals, maximum 1 concurrent job. All three reached DONE 0 in 9.526 s.|
|7|8 launches within 1 s, distinct IDs within 2 s, all DONE 0 within 25 s|PASS. Launches spanned 0.005675 s. IDs T04-9…16 arrived within 0.029061 s. All reached DONE 0 within 16.232 s of the first launch.|
|8|ID within 2 s while nc stays connected and silent|PASS. nc PID 10455 was in ESTAB. T04-17 arrived in 0.008681 s.|
|9|T12-99999 UNKNOWN, rc 2|PASS. T12-99999 UNKNOWN, rc 2.|
|10|Live worker with no Z children|PASS. PID 9328 was alive. ps printed only the header and returned 1.|
|11|100 DONE 0 results, unchanged file descriptor counts|PASS. 100 DONE 0 results in 6.300 s. Server 7→7, worker 4→4.|
|12|TERM at +1, after 2 s expect KILLED SIGNAL 9, no sleep or zombie processes, server exit in ≤2 s and immediate rebind|PASS. Same PIDs as in #11. TERM at +1.0004. Worker exited with rc 0 in 0.00161 s. At +2.0011 after TERM, status returned T04-118 KILLED SIGNAL 9. pgrep found no match and ps listed no children. The only system-wide Z entry was an unrelated firefox process, PID 8628. Server exited with rc 0 in 0.00269 s. New server PID 12786 launched at +0.00317 and listened on port 5000. The failure did not recur, so no separate rerun was needed.|
|13|A/B/C DONE 0, outputs a and c, new D ID, B runs again|PASS. B at +2.000513 from A, C at +0.007589 from B, KILL at +1.000761 from C and TERM at +1.000892 from C. First status at +12.001476 from worker restart. T04-1…3 DONE 0. fetch returned a and c. D received T04-4. Both servers logged T04-2 sent to worker, once before the crash and once after restart. B then reached DONE 0.|

## Check 13 · Corrected rerun

The first run passed but included a 150 ms readiness delay before the timer started. Two attempts to rerun the check stopped before testing because of a script syntax error. The table uses the corrected rerun with a separate build and a fresh directory. The restarted server reused the journal from the forced shutdown.

The worker launch was recorded at 3.779597 s and the first status call began at 15.781073 s, a difference of 12.001476 s. A, B and C all returned DONE 0. The first lines fetched for A and C were `a` and `c`. Both server logs recorded dispatch of B (T04-2), and the second recorded its completion. D received a new ID, T04-4.
