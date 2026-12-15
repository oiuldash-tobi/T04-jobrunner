# Two-machine run, 12 December 2026

Terminal output copied as it was, from draft-main 6715394.

- `server-laptop-server.txt` and `server-laptop-client.txt`: Abdurahmon's laptop (U2410154), server and client
- `worker-laptop.txt`: Olloer's laptop (DESKTOP-OU5BA2D), worker started with `./worker 192.168.16.152 5000`

Both laptops ran Ubuntu in WSL2. The server laptop's WSL was in NAT mode (`wslinfo --networking-mode` printed `nat`), so the worker reached the server through that laptop's Windows address 192.168.16.152.
