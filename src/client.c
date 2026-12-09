#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <limits.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "protocol.h"

static int parse_uint(const char *str, unsigned int *out) {
    if (str == NULL || *str == '\0' || *str == '-' || *str == '+')
        return -1;

    errno = 0;
    char *end = NULL;
    unsigned long val = strtoul(str, &end, 10);
    if (errno != 0 || end == str || *end != '\0' || val > UINT_MAX)
        return -1;

    *out = (unsigned int)val;
    return 0;
}

static int connect_server(const char *host, const char *port) {
    struct addrinfo hints, *res, *rp;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    if (getaddrinfo(host, port, &hints, &res) != 0)
        return -1;

    int fd = -1;
    for (rp = res; rp != NULL; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd < 0) continue;
        if (connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    return fd;
}

int main(int argc, char *argv[]) {
    if (argc < 4) {
        fprintf(stderr, "usage: %s <host> <port> <submit|status|cancel|fetch> [args...]\n", argv[0]);
        return 1;
    }

    const char *host = argv[1];
    const char *port = argv[2];
    const char *verb = argv[3];
    char req[PROTO_MAX_LINE];

    if (strcmp(verb, "submit") == 0) {
        if (argc < 6 || argc > 7) {
            fprintf(stderr, "usage: %s <host> <port> submit <command> <timeout> [priority]\n", argv[0]);
            return 1;
        }
        const char *cmd = argv[4];
        if (*cmd == '\0' || strchr(cmd, '\n') != NULL || strchr(cmd, '\r') != NULL) {
            fprintf(stderr, "client: invalid command\n");
            return 1;
        }

        unsigned int timeout = 0;
        if (parse_uint(argv[5], &timeout) < 0 || timeout == 0) {
            fprintf(stderr, "client: invalid timeout '%s'\n", argv[5]);
            return 1;
        }

        unsigned int priority = 0;
        if (argc == 7) {
            if (parse_uint(argv[6], &priority) < 0 || priority > 9) {
                fprintf(stderr, "client: invalid priority '%s' (expected 0..9)\n", argv[6]);
                return 1;
            }
        }

        if (snprintf(req, sizeof(req), "SUBMIT %u %u %s\n", timeout, priority, cmd) >= (int)sizeof(req)) {
            fprintf(stderr, "client: request too long\n");
            return 1;
        }
    } else if (strcmp(verb, "status") == 0) {
        if (argc != 5) {
            fprintf(stderr, "usage: %s <host> <port> status <id>\n", argv[0]);
            return 1;
        }
        if (snprintf(req, sizeof(req), "STATUS %s\n", argv[4]) >= (int)sizeof(req))
            return 1;
    } else if (strcmp(verb, "cancel") == 0) {
        if (argc != 5) {
            fprintf(stderr, "usage: %s <host> <port> cancel <id>\n", argv[0]);
            return 1;
        }
        if (snprintf(req, sizeof(req), "CANCEL %s\n", argv[4]) >= (int)sizeof(req))
            return 1;
    } else if (strcmp(verb, "fetch") == 0) {
        if (argc != 5) {
            fprintf(stderr, "usage: %s <host> <port> fetch <id>\n", argv[0]);
            return 1;
        }
        if (snprintf(req, sizeof(req), "FETCH %s\n", argv[4]) >= (int)sizeof(req))
            return 1;
    } else {
        fprintf(stderr, "client: unknown verb '%s'\n", verb);
        return 1;
    }

    int fd = connect_server(host, port);
    if (fd < 0) {
        fprintf(stderr, "client: cannot connect to %s:%s\n", host, port);
        return 3;
    }

    if (proto_write_all(fd, req, strlen(req)) < 0) {
        close(fd);
        return 1;
    }

    char line[PROTO_MAX_LINE];
    if (proto_recv_line(fd, line, sizeof(line)) <= 0) {
        close(fd);
        return 1;
    }

    /* Any verb receiving "<id> UNKNOWN" prints it to stdout and exits 2 */
    size_t len = strlen(line);
    if (len >= 8 && strcmp(line + len - 8, " UNKNOWN") == 0) {
        printf("%s\n", line);
        close(fd);
        return 2;
    }

    if (strcmp(verb, "submit") == 0) {
        if (strncmp(line, "ERR ", 4) == 0) {
            fprintf(stderr, "%s\n", line);
            close(fd);
            return 1;
        }
        printf("%s\n", line);
        close(fd);
        return 0;
    }

    if (strcmp(verb, "status") == 0) {
        printf("%s\n", line);
        close(fd);
        return 0;
    }

    if (strcmp(verb, "cancel") == 0) {
        printf("%s\n", line);
        close(fd);
        return (strstr(line, "ALREADY FINISHED") != NULL) ? 1 : 0;
    }

    if (strcmp(verb, "fetch") == 0) {
        if (strncmp(line, "OK ", 3) == 0) {
            size_t out_bytes = (size_t)strtoull(line + 3, NULL, 10);
            if (out_bytes > 0) {
                char *buf = malloc(out_bytes);
                if (!buf || proto_read_exact(fd, buf, out_bytes) < 0) {
                    free(buf);
                    close(fd);
                    return 1;
                }
                fwrite(buf, 1, out_bytes, stdout);
                free(buf);
            }
            close(fd);
            return 0;
        }
        fprintf(stderr, "%s NOT FINISHED\n", argv[4]);
        close(fd);
        return 1;
    }

    close(fd);
    return 0;
}
