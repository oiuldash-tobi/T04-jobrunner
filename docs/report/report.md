---
title: "T04 Job Runner: Term Project Report"
subtitle: "SOC 3010 Operating Systems, Fall 2026"
author: "Team T04: Olloer Iuldashaliev, Laziza Islomova, Abdurahmon Muxtorov, Qobuljon Olimov, Gayrat Usmanov, Azizbek Najimov"
date: "December 2026"
---

<!-- source of report.pdf, build it with: make report (max 4 pages) -->

# 1. Design in one diagram

![Figure 1. The three programs on two laptops](design.svg)

The server runs on one laptop and the worker on another. The worker is
always started with the server laptop's address, never `127.0.0.1`. The client opens a new connection for every command. The
worker connects once, tells the server how many jobs it can run at the same
time (K), and stays connected.

The server starts one thread per connection, so a client that connects and
sends nothing only blocks its own thread. All threads share one job table
with one mutex. Every state change writes its line to `jobs.log` first and
then changes the table, while holding the lock, so the journal has the
changes in the same order they happened. Finished output is saved in
`out/<id>.out`. Log lines go through a separate logger thread so a slow
terminal never holds the lock.

**Two-machine run.** On 12 December we ran `draft-main` (`6715394`) on two
laptops on the same local network:

- server and client: Abdurahmon's laptop (`U2410154`), Ubuntu in WSL2 (NAT mode)
- worker: Olloer's laptop (`DESKTOP-OU5BA2D`), Ubuntu in WSL2

Because WSL2 in NAT mode sits behind Windows, the worker connected to the
server laptop's Windows address `192.168.16.152`, port 5000, and Windows
passed the connection into WSL. A job crossed the two machines, and so did a
`kill -9` of the server in the middle of a job:

```
worker laptop:  worker: connected to 192.168.16.152:5000, K=1
server laptop:  server: job T04-1 sent to worker 0 (... waited=368s)
                server: job finished T04-1 DONE 0
                $ ./client 127.0.0.1 5000 fetch T04-1
                hello from worker
                (T04-2 RUNNING, server killed with kill -9, restarted)
                server: job T04-2 sent to worker 0 (... waited=152s)
                server: job finished T04-2 DONE 0
```

The full terminal output of both laptops is in `docs/report/logs/two-machines/`.

# 2. The protocol

Every message is one line ending with `\n`. We read in a loop until the `\n`,
because one `write` on one side is not always one `read` on the other.
Output is sent after a header that says how many bytes it is.

| Message | From → to | Answer / what happens |
|---|---|---|
| `SUBMIT <timeout> <priority> <command>` | client → server | `<id>`, sent only after it is in `jobs.log` |
| `STATUS <id>` | client → server | `<id> QUEUED` / `RUNNING` / `DONE <code>` / `KILLED TIMEOUT` / `KILLED SIGNAL <n>` / `CANCELLED` |
| `CANCEL <id>` | client → server | `<id> CANCELLED` or `<id> ALREADY FINISHED` |
| `FETCH <id>` | client → server | `OK <bytes>` and then the bytes, or `NOT FINISHED` |
| unknown id | server → client | `<id> UNKNOWN` (client exits 2) |
| bad request | server → client | `ERR <reason>` |
| `WORKER <K>` | worker → server | no reply. First line on the connection; K = how many jobs it can run at once |
| `ASSIGN <id> <timeout> <command>` | server → worker | no reply. The worker runs the job and later sends one `REPORT` for it |
| `KILL <id>` | server → worker | no reply. The worker kills the job's process group, then sends `REPORT <id> <bytes> CANCELLED` |
| `REPORT <id> <bytes> <state>` + bytes | worker → server | no reply. Exactly `<bytes>` bytes of stdout and stderr follow the line |

On the worker connection a line that does not parse makes the other side
close the connection.

How `fetch` knows where the output ends: from the byte count. The client
reads exactly that many bytes after `OK <bytes>` and prints them as they are,
so output with many lines or without a last newline still comes out the same.
If the job has not finished, the client prints `<id> NOT FINISHED` on stderr
and exits 1.

# 3. The policy and a trace that proves it

The server adds one point to each job's submitted priority (0-9) for every
3 seconds it has waited. It sends the job with the highest effective priority
to the first worker with a free slot, and breaks ties by shorter timeout and
then earlier submission.

Real run on `draft-main` `6715394` (Ubuntu 24.04, one worker, K = 1, 15
December). `T04-1` (`sleep 25`) keeps the worker busy. `T04-2` (priority 0)
is submitted right after it, `T04-3` (priority 5) 19 s later:

```
server: job T04-1 sent to worker 0 (base=0 eff=0 timeout=60 waited=0s)
server: job T04-2 sent to worker 0 (base=0 eff=8 timeout=30 waited=26s)
server: job T04-3 sent to worker 0 (base=5 eff=6 timeout=30 waited=5s)
```

The old job waited 26 s, so it got 0 + 26/3 = 8 (rounded down). The fresh
job got 5 + 5/3 = 6. The old priority 0 job went first. Without aging,
`T04-2` would wait behind every higher priority job that keeps arriving.
The full runs, including FIFO, are in `docs/scheduler-integration.md`.

# 4. Part 2: the journal

Two kinds of lines, one per change:

```
SUBMIT <id> <submit time> <timeout> <priority> <command>
STATE <id> RUNNING | QUEUED | DONE <code> | KILLED TIMEOUT | KILLED SIGNAL <n> | CANCELLED
```

When a worker reports, the server first writes the output to `out/<id>.out`
(through a temp file, `fsync`, then `rename`), and only after that appends
the `DONE` or `KILLED` line, so a journal line never points to missing
output. `STATE QUEUED` is written when a worker goes away while it runs a job, so
the job is put back in the queue. We keep the submit time so a job that goes
back to the queue keeps its waiting time for aging.

At restart the server does this, in order:

1. reads `jobs.log` line by line and rebuilds the job table (it writes nothing while doing this)
2. puts jobs that were still `RUNNING` back to `QUEUED`, only in memory
3. continues the ids after the highest one it saw
4. opens the journal for appending (a half-written last line is cut off)
5. starts listening for clients and workers

Our row 13 run (12 December, `draft-main` `6715394`, `$C` is
`./client 127.0.0.1 5000`). A finished, B was running and C was waiting
when we killed the server with `kill -9`:

```
$C status T04-1  ->  T04-1 DONE 0       $C fetch T04-1  ->  a
$C status T04-2  ->  T04-2 DONE 0       $C fetch T04-3  ->  c
$C status T04-3  ->  T04-3 DONE 0       $C submit "echo d" 10  ->  T04-4
```

The journal shows B running twice, once before and once after the restart:

```
SUBMIT T04-2 1797097040 20 0 sleep 4
STATE T04-2 RUNNING
SUBMIT T04-3 1797097040 10 0 echo c
                                    <- kill -9, then restart
STATE T04-3 RUNNING
STATE T04-3 DONE 0
STATE T04-2 RUNNING                 <- B runs again from the start
STATE T04-2 DONE 0
```

C ran first after the restart because both were waiting and C has the
shorter timeout. The full client output, journal and server log are in
`docs/report/logs/row13/`.

We write first and answer after: the `SUBMIT` line is on disk (`fsync`)
before the client gets the id, so a job whose id was printed survives
`kill -9`. `kill -9` only kills the process, but a power cut stops the whole
OS, and only `fsync` helps with that.

A command that must not run twice: `B` above ran twice. That is fine for
`sleep 4`, but `echo line >> file.txt` would add its line twice, because the
first run already changed the file before the server died.

# 5. One real failure

Cancel killed the worker. On 9 December we ran `submit "sleep 30" 60` and
then `cancel`. The client printed `T04-1 CANCELLED`, but right after that the
worker process was gone and no new job could run. The server log just stopped
after the job was sent, with no `job finished` line. To see what the worker
did, we ran it under `strace -f -tt` (worker pid 920, job group 925):

```
16:58:57.630890 recvfrom(3, "KILL T04-1\n", 8192, 0, NULL, NULL) = 11
16:58:57.631595 kill(-925, SIGKILL) = 0
16:58:57.634390 sendto(3, "REPORT T04-1 0 CANCELLED\n", 25, MSG_NOSIGNAL, NULL, 0) = 25
16:58:57.640500 recvfrom(3, "", 8192, 0, NULL, NULL) = 0
16:58:57.641239 exit_group(1)     = ?
```

The worker did its part: it killed the whole process group and sent its
`REPORT`. Then `recvfrom` returned 0, which means the server closed the
connection, so the worker exited. The bug was in the server. The job was
already `CANCELLED` in the table, so saving this report returned "late report
after cancel", and the server treated any non-zero result as an error and
dropped the worker.

Fix (commit `2ecf913`): the server accepts a report that comes after a
cancel, keeps the job `CANCELLED` and keeps the worker connected. After the
fix the same steps give `T04-1 CANCELLED`, the worker is still alive 3 s
later, and a new `echo after` job ends `DONE 0`. The server log now has
`job finished T04-1 CANCELLED`. The full strace and both server logs are in
`docs/report/logs/` with their checksums.

# 6. Who owns what

Team leader: Olloer Iuldashaliev.

| Component | Owner | Student ID |
|---|---|---|
| Protocol and client | Laziza Islomova | U2410097 |
| Scheduler and policy | Abdurahmon Muxtorov | U2410154 |
| Worker and limits | Olloer Iuldashaliev | U2410099 |
| Durability and recovery | Qobuljon Olimov | U2410180 |
| Operations and report | Gayrat Usmanov | U2110281 |
| Testing and load | Azizbek Najimov | U2410155 |
