# T04 Job Runner

SOC 3010 Operating Systems term project, team T04 (Inha University in Tashkent, Fall 2026).

A job runner written in C for Linux. You send a shell command to the server
with the client, the server puts it in a queue and gives it to a worker,
usually on another computer. The worker runs it, keeps its output and kills it
if it takes longer than its timeout. The server writes everything to
`jobs.log`, so after a crash and restart it still knows about every job.

## Team

Team leader: Olloer Iuldashaliev

| Component | Owner | Student ID |
| --- | --- | --- |
| Protocol and client | Laziza Islomova | U2410097 |
| Scheduler and policy | Abdurahmon Muxtorov | U2410154 |
| Worker and limits | Olloer Iuldashaliev | U2410099 |
| Durability and recovery | Qobuljon Olimov | U2410180 |
| Operations and report | Gayrat Usmanov | U2110281 |
| Testing and load | Azizbek Najimov | U2410155 |

## Build

You need Ubuntu 22.04 or 24.04 with `build-essential`.

```sh
make          # builds server, worker and client
make test     # builds and runs the scheduler tests
make clean    # deletes what make built
```

`src/journal.h` is the file we got from the course. Don't change it.

To try a different scheduling setting, rebuild with `-B`:

```sh
make -B POLICY=FIFO        # FIFO instead of priority
make -B AGING=0            # priority without aging
make -B AGING_INTERVAL=5   # +1 priority every 5 seconds of waiting
```

`make zip` packs the last commit into `T04-jobrunner.zip` for the eClass upload.

## Run

```sh
./server 5000
./worker <server-ip> 5000 [K]
./client <server-ip> 5000 submit "echo hello" 10 [priority]
./client <server-ip> 5000 status T04-1
./client <server-ip> 5000 cancel T04-1
./client <server-ip> 5000 fetch  T04-1
```

The server creates `jobs.log` and `out/` in the folder you start it from.
They are not in git.

## Two-machine demo

Server laptop:

```sh
ip a                  # note the address, e.g. 192.168.16.152
./server 5000
```

Worker laptop, using that address (never 127.0.0.1):

```sh
nc -vz 192.168.16.152 5000      # should say "succeeded"
./worker 192.168.16.152 5000 1
```

Clients can run on either laptop.

If a laptop runs Ubuntu in WSL2, check `wslinfo --networking-mode`. In
`nat` mode `ip a` shows a 172.x address that the other laptop can't reach.
Two ways to fix it on the server laptop:

1. Mirrored mode (easiest): put this in `C:\Users\<you>\.wslconfig`,
   run `wsl --shutdown` in Windows and open WSL again. Now `ip a` shows the
   real 192.168.x.x address.

   ```
   [wsl2]
   networkingMode=mirrored
   ```

2. Or forward the port. In PowerShell as admin, with the 172.x address
   from `hostname -I` inside WSL:

   ```
   netsh interface portproxy add v4tov4 listenaddress=0.0.0.0 listenport=5000 connectaddress=<wsl-ip> connectport=5000
   New-NetFirewallRule -DisplayName "T04 job runner" -Direction Inbound -Protocol TCP -LocalPort 5000 -Action Allow
   ```

   The worker then uses the Windows address (`ipconfig` in Windows). The
   WSL address changes after a restart, so redo the first line if needed.

## Folders

- `src/` - the code
- `tests/` - tests and load scripts
- `docs/` - protocol, architecture, report sources
- `docs/notes/` - our own work notes
- `report.pdf` - the final report

More: [CONTRIBUTING.md](CONTRIBUTING.md), [docs/architecture.md](docs/architecture.md),
[docs/protocol.md](docs/protocol.md), [tests/README.md](tests/README.md)

## Demo convenience commands

| Command | Purpose |
| --- | --- |
| `make demo-help` | Display available demo commands |
| `make demo-server` | Start server with separate persistent data |
| `make demo-worker HOST=<server-ip> K=1` | Start worker |
| `make docker-build` | Build the optional Docker image |
| `make docker-server` | Start containerized server |
| `make docker-worker HOST=<server-ip>` | Start containerized worker |
| `make zip` | Archive the committed repository |

Native Ubuntu execution is recommended for the project fair.
Use two physical laptops or two virtual machines as required.

Use a private network only. The server accepts shell jobs
without authentication.

See [final QA results](docs/notes/final-qa.md).
Docker support is optional and has not been runtime-tested.
