---
title: "T04 Job Runner"
subtitle: "SOC 3010 Operating Systems, Fall 2026, team T04"
---

<!-- source of report.pdf, build it with: make report (max 4 pages)
     TODO = fill in after we have real runs -->

# 1. Design

![Client, server and worker](design.svg)

The server runs on one computer and the worker on another. We find each
computer's address with `ip a` and start the worker with the server's
address (not `127.0.0.1`). The client opens a new connection for every
command. The worker connects once, tells the server how many jobs it can run
at the same time (K), and stays connected.

The server uses one thread per connection, so a client that connects and
sends nothing only blocks its own thread. All threads share one job table
with one mutex. Every state change goes through `set_state()`: it writes the
line to `jobs.log` first and then changes the table, while holding the lock.
That way the journal has the changes in the same order they happened. Job
output is saved in `out/<id>`.

TODO: check this against the merged code (function names, where output goes).

# 2. Protocol

Every message is one line ending with `\n`. We read in a loop until the `\n`,
because one `write` on one side is not always one `read` on the other.
Output is sent after a header that says how many bytes it is.

| Message | From → to | Answer / what happens |
|---|---|---|
| `SUBMIT <timeout> <priority> <command>` | client → server | `<id>`, sent only after it is in `jobs.log` |
| `STATUS <id>` | client → server | `<id> QUEUED` / `RUNNING` / `DONE <code>` / `KILLED TIMEOUT` / `KILLED SIGNAL <n>` / `CANCELLED` |
| `CANCEL <id>` | client → server | `<id> CANCELLED` or `<id> ALREADY FINISHED` |
| `FETCH <id>` | client → server | `OK <bytes>` and then the bytes, or `NOT FINISHED` |
| unknown id | server → client | `<id> UNKNOWN` |
| bad request | server → client | `ERR <reason>` |
| `WORKER <K>` | worker → server | first message, K = how many jobs at once |
| `ASSIGN <id> <timeout> <command>` | server → worker | run this job |
| `KILL <id>` | server → worker | kill the job's process group (cancel) |
| `REPORT <id> <bytes> <state>` + bytes | worker → server | result and output |

How `fetch` knows where the output ends: from the byte count. The client
reads exactly that many bytes after `OK <bytes>` and prints them as they are,
so output with many lines or without a last newline still comes out the same.

TODO: check against the final `docs/protocol.md`.

# 3. Policy and trace

We use priority with aging. A job's priority is what was submitted (0-9,
default 0) plus 1 for every 3 seconds it has waited, so low priority jobs
don't wait forever. If two jobs are equal, the shorter timeout goes first,
then the one that came first. A job goes to the first worker in the list that
has a free slot.

TODO: paste a real trace. Plan: one worker with K=1 busy on `sleep 20`,
submit a priority 0 job, then priority 9 jobs every few seconds. The
`server: job ... sent to worker ...` lines should show the 9s going first
until the old job has waited long enough to get ahead of them.

# 4. Journal

TODO (Kobuljon): our line format, for example
`SUBMIT <id> <time> <timeout> <priority> <command>` and `STATE <id> <state>`.
We keep the submit time so a job that is put back in the queue after a
restart keeps its old place.

At restart: TODO, in order. Read `jobs.log` line by line and rebuild the
table, put jobs that were RUNNING back to QUEUED, continue ids after the
highest one, open the journal for writing, start listening.

We write first and answer after: the SUBMIT line is on disk (`fsync`) before
the client gets the id, so if the server is killed with `kill -9` right
after, the job is still there. `kill -9` only kills the process, but a power
cut stops the whole OS, and only `fsync` helps with that.

A command that should not run twice: a job that was RUNNING when the server
died runs again from the start. `echo line >> file.txt` would add the line
twice. TODO: choose the example we show.

# 5. A real failure

TODO: one real bug from our work with our own log lines, how we found it and
what we changed (commit). We collect them in `docs/report/failures.md`.

# 6. Who did what

Team leader: Olloer.

| Component | Owner |
|---|---|
| Protocol and client | Laziza |
| Scheduler and policy | Abdurahmon Muxtorov |
| Worker and limits | Olloer |
| Durability and recovery | Kobuljon |
| Operations and report | Gayrat Usmanov |
| Testing and load | Azizbek |
