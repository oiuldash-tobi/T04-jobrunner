# Makefile for the T04 job runner
# make builds server, worker and client

CC     = gcc
CFLAGS = -Wall -Wextra -g -pthread
LDLIBS = -pthread

# .c files for each program
SERVER_SRCS = src/server.c src/jobs.c src/scheduler.c
WORKER_SRCS = src/worker.c
CLIENT_SRCS = src/client.c

# rebuild everything if a header changes
HEADERS = $(wildcard src/*.h)

# scheduler settings for the demo, e.g. make -B POLICY=FIFO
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

# not part of plain make
test: $(TEST_SCHEDULER)
	./$(TEST_SCHEDULER)

$(TEST_SCHEDULER): $(TEST_SCHEDULER_SRCS) $(HEADERS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ $(TEST_SCHEDULER_SRCS) $(LDLIBS)

clean:
	rm -f $(PROGRAMS) $(TEST_SCHEDULER)

# zip of the last commit for eClass
zip:
	git archive --format=zip --prefix=T04-jobrunner/ -o T04-jobrunner.zip HEAD
	@echo "made T04-jobrunner.zip from $$(git rev-parse --short HEAD)"

# report.pdf (needs pandoc and chrome)
report:
	docs/report/build.sh
