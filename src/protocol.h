#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <errno.h>
#include <stddef.h>
#include <unistd.h>

#define PROTO_MAX_LINE 4096

static inline int proto_write_all(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf;
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = write(fd, p + sent, len - sent);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static inline int proto_read_exact(int fd, void *buf, size_t len) {
    char *p = (char *)buf;
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, p + got, len - got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    return 0;
}

/* Returns 1 on complete line, 0 on clean EOF before any byte, -1 on error/partial EOF */
static inline int proto_recv_line(int fd, char *buf, size_t max_len) {
    size_t i = 0;
    while (i + 1 < max_len) {
        char c;
        ssize_t n = read(fd, &c, 1);
        if (n == 0) return (i == 0) ? 0 : -1;
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (c == '\n') {
            buf[i] = '\0';
            return 1;
        }
        buf[i++] = c;
    }
    buf[i] = '\0';
    return -1;
}

#endif
