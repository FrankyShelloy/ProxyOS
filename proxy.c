#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netdb.h>

#include "proxy.h"
#include "http.h"

#define IO_BUF_SIZE 8192

static int send_all(int fd, const char *buf, int len) {
    int sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n <= 0) {
            return -1;
        }
        sent += (int)n;
    }
    return 0;
}

static int connect_to_host(const char *host, const char *port) {
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    int err = getaddrinfo(host, port, &hints, &res);
    if (err != 0) {
        fprintf(stderr, "getaddrinfo %s:%s: %s\n", host, port, gai_strerror(err));
        return -1;
    }

    int fd = -1;
    for (struct addrinfo *p = res; p != NULL; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) {
            continue;
        }
        if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) {
            break;
        }
        close(fd);
        fd = -1;
    }

    freeaddrinfo(res);
    return fd;
}

void *client_thread(void *arg) {
    int client_fd = *(int *)arg;
    free(arg);

    char raw_req[HTTP_MAX_REQ_SIZE];
    if (read_http_request(client_fd, raw_req, sizeof(raw_req)) < 0) {
        close(client_fd);
        return NULL;
    }

    http_request_t req;
    if (parse_http_request(raw_req, &req) < 0) {
        const char *bad = "HTTP/1.0 400 Bad Request\r\nConnection: close\r\n\r\n";
        send_all(client_fd, bad, (int)strlen(bad));
        close(client_fd);
        return NULL;
    }

    char out_req[HTTP_MAX_REQ_SIZE];
    int out_len = build_upstream_request(&req, raw_req, out_req, sizeof(out_req));
    if (out_len < 0) {
        close(client_fd);
        return NULL;
    }

    int server_fd = connect_to_host(req.host, req.port);
    if (server_fd < 0) {
        const char *err_resp = "HTTP/1.0 502 Bad Gateway\r\nConnection: close\r\n\r\n";
        send_all(client_fd, err_resp, (int)strlen(err_resp));
        close(client_fd);
        return NULL;
    }

    if (send_all(server_fd, out_req, out_len) < 0) {
        close(server_fd);
        close(client_fd);
        return NULL;
    }

    char buf[IO_BUF_SIZE];
    while (1) {
        ssize_t n = recv(server_fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            break;
        }
        if (send_all(client_fd, buf, (int)n) < 0) {
            break;
        }
    }

    close(server_fd);
    close(client_fd);
    return NULL;
}
