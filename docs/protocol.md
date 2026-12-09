# T04 Wire Protocol

Every control message is one UTF-8 line terminated by `\n`. Because TCP is a byte stream, both sides read in a loop until `\n` (or for exact byte lengths on binary payloads).

## Client to Server (One Request per TCP Connection)

| Verb | Wire Request | Server Reply | Client Behavior & Exit Code |
| :--- | :--- | :--- | :--- |
| `submit` | `SUBMIT <timeout> <priority> <command>\n` | `<id>\n` (written after `jobs.log` `fsync`) | Prints `<id>` to `stdout`, exits `0` |
| `status` | `STATUS <id>\n` | `<id> <STATE> [detail]\n` | Prints line to `stdout`, exits `0` |
| `cancel` | `CANCEL <id>\n` | `<id> CANCELLED\n` or `<id> ALREADY FINISHED\n` | Prints line to `stdout`; exits `0` if cancelled, `1` if already finished |
| `fetch` | `FETCH <id>\n` | `OK <bytes>\n` + `<bytes>` raw bytes, or `NOT FINISHED\n` | On `OK`: writes exact `<bytes>` to `stdout`, exits `0`. On `NOT FINISHED`: prints `<id> NOT FINISHED` to `stderr`, exits `1` |
| *(any)* | *(unknown `<id>`)* | `<id> UNKNOWN\n` | Prints `<id> UNKNOWN` to `stdout`, exits `2` |
| *(any)* | *(connection refused/error)* | *(none)* | Prints `client: cannot connect to <host>:<port>` to `stderr`, exits `3` |

## Worker to Server (Persistent TCP Connection)

| Direction | Message | Meaning |
| :--- | :--- | :--- |
| Worker -> Server | `WORKER <K>\n` | Handshake on connect; `K` is max concurrent jobs (default `1`) |
| Server -> Worker | `ASSIGN <id> <timeout> <command>\n` | Start job `<id>` with `<timeout>` seconds |
| Server -> Worker | `KILL <id>\n` | Kill process group of running job `<id>` (on `cancel`) |
| Worker -> Server | `REPORT <id> <bytes> <state>\n` + `<bytes>` | Report output byte count `<bytes>` and final status (`DONE <code>`, `KILLED TIMEOUT`, `KILLED SIGNAL <n>`, `CANCELLED`), followed immediately by `<bytes>` of captured `stdout`+`stderr` |

## How `fetch` Framing Works
Job output can span multiple lines or omit a trailing newline. Instead of scanning for `\n`, the server sends `OK <bytes>\n` first and then streams the exact file byte count (`jobs_fetch()`). The client reads the byte count from the header and calls `read()` in a loop until all `<bytes>` arrive.
