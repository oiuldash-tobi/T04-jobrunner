# T04 Job Runner

Team **T04**, SOC 3010 Operating Systems, Inha University in Tashkent, Fall 2026.

A distributed job runner in C for Linux. A client submits a shell command, the
server queues it and picks the next job with its scheduling policy, and a worker
on another machine runs it, captures its output, enforces its timeout and
reports the result. The server keeps a journal (`jobs.log`) so that no accepted
job is lost when it is killed and started again. Job ids look like `T04-1`.

## Team

**Team leader:** Olloer

| Component | Owner |
| --- | --- |
| Protocol and client | Laziza |
| Scheduler and policy | Abdurahmon Muxtorov |
| Worker and limits | Olloer |
| Durability and recovery | Kobuljon |
| Operations and report | Gayrat Usmanov |
| Testing and load | Azizbek |

This table must agree with section 6 of `report.pdf`.

## Build

On Ubuntu 22.04 or 24.04 with only `build-essential` installed, in the root of
the repository:

```sh
make          # builds ./server ./worker ./client
make test     # builds and runs the scheduler unit tests (not part of make)
make clean    # removes all of them
```

`src/journal.h` is the course-provided file and must stay unchanged.

Scheduler settings for a live demo (`-B` forces a full rebuild):

```sh
make -B POLICY=FIFO        # FIFO instead of priority with aging
make -B AGING=0            # priority without aging
make -B AGING_INTERVAL=5   # one priority point per 5 s of waiting
```

`make zip` writes `T04-jobrunner.zip` from the last commit (`git archive`), the
ZIP uploaded on eClass together with the repository URL and `report.pdf`.

## Run

```sh
./server 5000
./worker <server-ip> 5000 [K]
./client <server-ip> 5000 submit "echo hello" 10 [priority]
./client <server-ip> 5000 status T04-1
./client <server-ip> 5000 cancel T04-1
./client <server-ip> 5000 fetch  T04-1
```

The server writes `jobs.log` and `out/` in the directory it was started from.
Both are runtime data and are not committed.

## Repository layout

| Path | Contents |
| --- | --- |
| `src/` | `server.c`, `worker.c`, `client.c` and shared headers |
| `tests/` | Test and load scripts |
| `docs/` | Protocol, architecture, report sources |
| `docs/notes/` | Personal work notes (keep them out of the root) |
| `report.pdf` | The final report (four pages at most) |

## Team workflow

- [Branches and pull requests](CONTRIBUTING.md)
- [Architecture and component boundaries](docs/architecture.md)
- [Command-line contract and TCP protocol](docs/protocol.md)
- [Test plan](tests/README.md)
