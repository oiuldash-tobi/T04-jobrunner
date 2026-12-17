FROM ubuntu:24.04

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    procps \
    iproute2 \
    netcat-openbsd \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app

COPY Makefile .
COPY src/ src/
COPY tests/test_scheduler.c tests/test_scheduler.c

RUN make && make test

RUN useradd -m runner \
    && mkdir -p /data \
    && chown runner:runner /data

USER runner

WORKDIR /data

EXPOSE 5000

CMD ["/app/server", "5000"]
