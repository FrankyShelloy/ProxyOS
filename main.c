#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>

#include "proxy.h"
#include "cache.h"

#define DEFAULT_PORT 80
#define MAX_PORT 65535
#define LISTEN_BACKLOG 128

static volatile sig_atomic_t flag_running = 1;

static void sig_handler(int sig) {
    if (sig == SIGINT || sig == SIGTERM) {
        flag_running = 0;
    }
}

int main(int argc, char *argv[]) {
    int port = DEFAULT_PORT;
    if (argc > 1) {
        port = atoi(argv[1]);
        if (port <= 0 || port > MAX_PORT) {
            fprintf(stderr, "wrong port: %s\n", argv[1]);
            return 1;
        }
    }

    signal(SIGPIPE, SIG_IGN);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = sig_handler;
    if (sigaction(SIGINT, &sa, NULL) == -1 || sigaction(SIGTERM, &sa, NULL) == -1) {
        perror("sigaction");
        return 1;
    }

    if (cache_init() < 0) {
        fprintf(stderr, "cache_init failed\n");
        return 1;
    }

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("socket");
        cache_destroy();
        return 1;
    }

    int opt = 1;
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        perror("setsockopt");
        close(server_fd);
        cache_destroy();
        return 1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(server_fd);
        cache_destroy();
        return 1;
    }

    if (listen(server_fd, LISTEN_BACKLOG) < 0) {
        perror("listen");
        close(server_fd);
        cache_destroy();
        return 1;
    }

    printf("listening on port %d\n", port);

    while (flag_running) {
        int client_fd = accept(server_fd, NULL, NULL);
        if (client_fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("accept");
            break;
        }

        int *pfd = malloc(sizeof(int));
        if (pfd == NULL) {
            close(client_fd);
            continue;
        }
        *pfd = client_fd;

        pthread_t tid;
        if (pthread_create(&tid, NULL, client_thread, pfd) != 0) {
            perror("pthread_create");
            free(pfd);
            close(client_fd);
            continue;
        }
        pthread_detach(tid);
    }

    close(server_fd);
    cache_destroy();
    return 0;
}
