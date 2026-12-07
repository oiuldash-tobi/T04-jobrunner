# T04 Job Runner - build for SOC 3010 Operating Systems.
# `make` in the root builds ./server ./worker ./client on a fresh Ubuntu
# with build-essential only. Recipe lines start with a TAB.

CC      = gcc
# -pthread: the server uses one thread per client and per worker connection.
CFLAGS  = -Wall -Wextra -g -pthread
LDLIBS  = -pthread

# Every .c file each program is built from. Add new files here.
SERVER_SRCS = src/server.c
WORKER_SRCS = src/worker.c
CLIENT_SRCS = src/client.c

# Shared headers: if one changes, everything is rebuilt.
HEADERS = $(wildcard src/*.h)

# Scheduler switches for the demo, e.g. `make -B POLICY=FIFO`.
ifdef POLICY
CPPFLAGS += -DACTIVE_POLICY=POLICY_$(POLICY)
endif
ifdef AGING
CPPFLAGS += -DAGING_ENABLED=$(AGING)
endif
ifdef AGING_INTERVAL
CPPFLAGS += -DAGING_INTERVAL=$(AGING_INTERVAL)
endif

PROGRAMS = server worker client

.PHONY: all clean zip report

all: $(PROGRAMS)

server: $(SERVER_SRCS) $(HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(SERVER_SRCS) $(LDLIBS)

worker: $(WORKER_SRCS) $(HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(WORKER_SRCS) $(LDLIBS)

client: $(CLIENT_SRCS) $(HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(CLIENT_SRCS) $(LDLIBS)

clean:
	rm -f $(PROGRAMS)

# The ZIP for eClass: exactly the last commit, nothing uncommitted.
zip:
	git archive --format=zip --prefix=T04-jobrunner/ -o T04-jobrunner.zip HEAD
	@echo "wrote T04-jobrunner.zip from commit $$(git rev-parse --short HEAD)"

# report.pdf from docs/report/report.md (needs pandoc and Chrome; not part of `all`).
report:
	docs/report/build.sh
