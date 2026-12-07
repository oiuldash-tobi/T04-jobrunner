---
title: "T04 Job Runner — Report"
subtitle: "SOC 3010 Operating Systems, Inha University in Tashkent, Fall 2026 — Team T04"
---

<!-- Source of report.pdf. Build: docs/report/build.sh. Four pages at most.
     Written from what we built, not from what we hoped to build.
     Lines marked TODO must be replaced with real data before the upload. -->

# 1. Design in one diagram

![Three programs on two machines](design.svg)

The **server** runs on machine A and the **worker** on machine B (two laptops,
or two virtual machines on one laptop). Each machine shows its own address
with `ip a`, and the worker is started with the server's address, never
`127.0.0.1`. The **client** opens a new TCP connection for every request; the
worker opens one long-lived TCP connection to the server and announces its
capacity *K*, so the server needs no list of workers.

The server is one process with **one thread per connection** (pthreads): a
client that connects and says nothing blocks only its own thread. All threads
share one **job table** guarded by one **mutex**. Every change of a job's state
goes through one function, `set_state()`, which appends a line to `jobs.log`
and then changes the table while holding the mutex, so the order of lines in
the journal is the order of the changes. Finished output is kept in
`out/<id>` next to the journal.

TODO (after integration): confirm thread layout, function names and where the
output files live against the merged code.

# 2. The protocol

One message per line, ending in `\n`, read in a loop until `\n` (one `write`
is not one `read`). Output bytes follow a header that carries their length.

| Message | Sender → receiver | Answer / effect |
|---|---|---|
| `SUBMIT <timeout> <priority> <command>` | client → server | `<id>`, sent after the line is in `jobs.log` |
| `STATUS <id>` | client → server | `<id> QUEUED` · `RUNNING` · `DONE <code>` · `KILLED TIMEOUT` · `KILLED SIGNAL <n>` · `CANCELLED` |
| `CANCEL <id>` | client → server | `<id> CANCELLED` or `<id> ALREADY FINISHED` |
| `FETCH <id>` | client → server | `OK <bytes>` + exactly `<bytes>` raw bytes, or `NOT FINISHED` |
| unknown id (any verb) | server → client | `<id> UNKNOWN` |
| bad request | server → client | `ERR <reason>` |
| `WORKER <K>` | worker → server | first message: capacity *K* |
| `ASSIGN <id> <timeout> <command>` | server → worker | worker runs the job |
| `KILL <id>` | server → worker | worker kills the job's process group (cancel) |
| `REPORT <id> <bytes> <state>` + bytes | worker → server | final state and captured output |

**How the answer to `fetch` ends:** by its length prefix. The client reads
exactly `<bytes>` bytes after `OK <bytes>\n` and writes them to standard
output unchanged, so output with many lines, or with no final newline, arrives
byte for byte. `REPORT` carries the output to the server the same way.

TODO: re-check against the merged `docs/protocol.md` and the code.

# 3. The policy and a trace that proves it

**Priority with aging.** The highest effective priority runs first, where the
effective priority is the submitted priority (0–9, default 0) plus one point
for every 3 seconds the job has waited, so a low-priority job cannot starve.
Ties go to the shorter timeout, then the earlier arrival, then the lower
submission number; the free worker is chosen first-fit in connection order.

TODO: trace from a real run on two machines. Planned run: one worker with
K = 1 busy on `sleep 20`; submit a priority-0 job, then priority-9 jobs every
few seconds; the server's `server: job <id> sent to worker <w> (base= eff=
waited=)` lines show the priority-9 jobs going first until the old job's
aging bonus lifts it above them. Paste the real lines here.

# 4. Part 2: the journal

TODO (Durability and recovery owner): final line format, e.g.
`SUBMIT <id> <submit-time> <timeout> <priority> <command>` and
`STATE <id> <state>`. The submit time is needed so that a job re-queued after a
restart keeps its original arrival time for aging.

**At restart, in order:** TODO — open `jobs.log` for reading; apply every line
to the table without writing to the journal; jobs left `RUNNING` go back to
`QUEUED`; the next id continues after the highest id seen; open the journal for
appending; start listening.

**Write first, then answer:** the `SUBMIT` line is on the disk (`fsync` in
`journal_append`) before the id is sent, so a job whose id the client printed
survives `kill -9`. A `kill -9` ends only the process, but a power cut also
ends the OS, and only `fsync` protects against that.

**A command that must not run twice:** a job that was `RUNNING` when the server
died runs again from the start. `echo entry >> ledger.txt` would then append
its line twice; a command that moves money or sends a message would repeat its
effect. TODO: pick the example we show at the fair.

# 5. One real failure

TODO: a real bug from our development, with our own log lines, how we found
the cause, and what we changed (commit id). Collect candidates during
integration in `docs/report/failures.md`.

# 6. Who owns what

Team leader: **Olloer**. This table agrees with `README.md`.

| Component | Owner |
|---|---|
| Protocol and client | Laziza |
| Scheduler and policy | Abdurahmon Muxtorov |
| Worker and limits | Olloer |
| Durability and recovery | Kobuljon |
| Operations and report | Gayrat Usmanov |
| Testing and load | Azizbek |
