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

# Convenient demo commands

PORT ?= 5000
HOST ?=
K ?= 1
DEMO_DIR ?= $(HOME)/T04-demo
BIND_IP ?= 127.0.0.1
IMAGE ?= t04-jobrunner

.PHONY: demo-server demo-worker demo-help
.PHONY: docker-build docker-server docker-worker docker-stop

demo-server: all
	mkdir -p "$(DEMO_DIR)"
	cd "$(DEMO_DIR)" && exec "$(CURDIR)/server" $(PORT)

demo-worker: all
	@test -n "$(HOST)" || { echo "Usage: make demo-worker HOST=<server-ip>"; exit 1; }
	./worker "$(HOST)" $(PORT) $(K)

docker-build:
	docker build -t $(IMAGE) .

docker-server:
	docker run --rm --name t04-server \
		-p $(BIND_IP):$(PORT):$(PORT) \
		-v t04-demo-data:/data \
		$(IMAGE) /app/server $(PORT)

docker-worker:
	@test -n "$(HOST)" || { echo "Usage: make docker-worker HOST=<server-ip>"; exit 1; }
	docker run --rm --name t04-worker \
		$(IMAGE) /app/worker "$(HOST)" $(PORT) $(K)

docker-stop:
	docker stop t04-worker t04-server

demo-help:
	@echo "make demo-server"
	@echo "make demo-worker HOST=<server-ip> K=1"
	@echo "make docker-build"
	@echo "make docker-server BIND_IP=<local-private-ip>"
	@echo "make docker-worker HOST=<server-ip> K=1"
	@echo "make zip"
