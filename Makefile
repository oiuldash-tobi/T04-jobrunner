# T04 Job Runner - build for SOC 3010 Operating Systems.
# `make` in the root builds exactly ./server ./worker ./client on a fresh
# Ubuntu with build-essential only. No language-standard flag: gcc default mode.
# Recipe lines start with a TAB.

CC      = gcc
# -pthread: the server uses one thread per client and per worker connection.
CFLAGS  = -Wall -Wextra -g -pthread
LDLIBS  = -pthread

# Every .c file each program is built from. Add new files here.
SERVER_SRCS = src/server.c src/jobs.c src/scheduler.c
WORKER_SRCS = src/worker.c
CLIENT_SRCS = src/client.c

# Shared headers (journal.h, jobrunner.h, jobs.h, scheduler.h, ...):
# if one changes, every program is rebuilt.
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

# Unit tests: built and run only by `make test`, never by plain `make`.
TEST_SCHEDULER      = tests/test_scheduler
TEST_SCHEDULER_SRCS = tests/test_scheduler.c src/scheduler.c

.PHONY: all clean test zip report

all: $(PROGRAMS)

server: $(SERVER_SRCS) $(HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(SERVER_SRCS) $(LDLIBS)

worker: $(WORKER_SRCS) $(HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(WORKER_SRCS) $(LDLIBS)

client: $(CLIENT_SRCS) $(HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(CLIENT_SRCS) $(LDLIBS)

test: $(TEST_SCHEDULER)
	./$(TEST_SCHEDULER)

$(TEST_SCHEDULER): $(TEST_SCHEDULER_SRCS) $(HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(TEST_SCHEDULER_SRCS) $(LDLIBS)

clean:
	rm -f $(PROGRAMS) $(TEST_SCHEDULER)

# The ZIP for eClass: exactly the last commit, nothing uncommitted.
zip:
	git archive --format=zip --prefix=T04-jobrunner/ -o T04-jobrunner.zip HEAD
	@echo "wrote T04-jobrunner.zip from commit $$(git rev-parse --short HEAD)"

# report.pdf from docs/report/report.md (needs pandoc and Chrome; not part of `all`).
report:
	docs/report/build.sh
