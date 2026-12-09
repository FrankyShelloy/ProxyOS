#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netdb.h>

#include "proxy.h"
#include "http.h"
#include "cache.h"

#define IO_BUF_SIZE 8192

typedef struct {
    cache_entry_t *entry;
    char host[HTTP_HOST_LEN];
    char port[HTTP_PORT_LEN];
    char out_req[HTTP_MAX_REQ_SIZE];
    int out_len;
} download_task_t;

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

static void forward_direct(int client_fd, const http_request_t *req, const char *out_req, int out_len) {
    int server_fd = connect_to_host(req->host, req->port);
    if (server_fd < 0) {
        const char *err_resp = "HTTP/1.0 502 Bad Gateway\r\nConnection: close\r\n\r\n";
        send_all(client_fd, err_resp, (int)strlen(err_resp));
        return;
    }

    if (send_all(server_fd, out_req, out_len) < 0) {
        close(server_fd);
        return;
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
}

static void *downloader_thread(void *arg) {
    download_task_t *task = (download_task_t *)arg;
    cache_entry_t *entry = task->entry;

    int server_fd = connect_to_host(task->host, task->port);
    if (server_fd < 0) {
        cache_finish(entry, 0);
        cache_release(entry);
        free(task);
        return NULL;
    }

    if (send_all(server_fd, task->out_req, task->out_len) < 0) {
        close(server_fd);
        cache_finish(entry, 0);
        cache_release(entry);
        free(task);
        return NULL;
    }

    int flag_ok = 1;
    char buf[IO_BUF_SIZE];
    while (1) {
        ssize_t n = recv(server_fd, buf, sizeof(buf), 0);
        if (n == 0) {
            break;
        }
        if (n < 0) {
            flag_ok = 0;
            break;
        }
        if (cache_append(entry, buf, (size_t)n) < 0) {
            flag_ok = 0;
            break;
        }
    }

    close(server_fd);
    cache_finish(entry, flag_ok);
    cache_release(entry);
    free(task);
    return NULL;
}

static void stream_from_cache(int client_fd, cache_entry_t *entry) {
    size_t offset = 0;
    char buf[IO_BUF_SIZE];

    while (1) {
        pthread_mutex_lock(&entry->mutex);

        while (offset == entry->size && !entry->flag_complete && !entry->flag_error) {
            pthread_cond_wait(&entry->cond, &entry->mutex);
        }

        if (offset < entry->size) {
            size_t chunk = entry->size - offset;
            if (chunk > sizeof(buf)) {
                chunk = sizeof(buf);
            }
            memcpy(buf, entry->data + offset, chunk);
            offset += chunk;
            pthread_mutex_unlock(&entry->mutex);

            if (send_all(client_fd, buf, (int)chunk) < 0) {
                break;
            }
            continue;
        }

        int flag_err = entry->flag_error;
        pthread_mutex_unlock(&entry->mutex);

        if (flag_err && offset == 0) {
            const char *err_resp = "HTTP/1.0 502 Bad Gateway\r\nConnection: close\r\n\r\n";
            send_all(client_fd, err_resp, (int)strlen(err_resp));
        }
        break;
    }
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

    if (strcasecmp(req.method, "GET") != 0) {
        forward_direct(client_fd, &req, out_req, out_len);
        close(client_fd);
        return NULL;
    }

    int flag_created = 0;
    cache_entry_t *entry = cache_get_or_create(req.url, &flag_created);
    if (entry == NULL) {
        forward_direct(client_fd, &req, out_req, out_len);
        close(client_fd);
        return NULL;
    }

    if (flag_created) {
        download_task_t *task = malloc(sizeof(download_task_t));
        if (task == NULL) {
            cache_finish(entry, 0);
            cache_release(entry);
            close(client_fd);
            return NULL;
        }

        task->entry = entry;
        memcpy(task->host, req.host, sizeof(task->host));
        memcpy(task->port, req.port, sizeof(task->port));
        memcpy(task->out_req, out_req, out_len);
        task->out_len = out_len;

        cache_retain(entry);
        pthread_t dtid;
        if (pthread_create(&dtid, NULL, downloader_thread, task) != 0) {
            free(task);
            cache_finish(entry, 0);
            cache_release(entry);
            cache_release(entry);
            close(client_fd);
            return NULL;
        }
        pthread_detach(dtid);
    }

    stream_from_cache(client_fd, entry);
    cache_release(entry);
    close(client_fd);
    return NULL;
}
