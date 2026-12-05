#ifndef HTTP_H
#define HTTP_H

#define HTTP_MAX_REQ_SIZE 16384
#define HTTP_METHOD_LEN 16
#define HTTP_HOST_LEN 256
#define HTTP_PORT_LEN 16
#define HTTP_PATH_LEN 2048
#define HTTP_URL_LEN 2560

typedef struct {
    char method[HTTP_METHOD_LEN];
    char host[HTTP_HOST_LEN];
    char port[HTTP_PORT_LEN];
    char path[HTTP_PATH_LEN];
    char url[HTTP_URL_LEN];
} http_request_t;

int read_http_request(int fd, char *buf, int buf_size);
int parse_http_request(const char *raw, http_request_t *req);
int build_upstream_request(const http_request_t *req, const char *raw, char *out, int out_size);

#endif
