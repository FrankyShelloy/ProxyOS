#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>

#include "http.h"

#define DEFAULT_HTTP_PORT "80"

int read_http_request(int fd, char *buf, int buf_size) {
    int total = 0;
    while (total < buf_size - 1) {
        ssize_t n = recv(fd, buf + total, buf_size - 1 - total, 0);
        if (n <= 0) {
            return -1;
        }
        total += (int)n;
        buf[total] = '\0';
        if (strstr(buf, "\r\n\r\n") != NULL || strstr(buf, "\n\n") != NULL) {
            return total;
        }
    }
    return -1;
}

static void parse_host_port(const char *src, int len, char *host, int host_sz, char *port, int port_sz) {
    const char *colon = memchr(src, ':', len);
    if (colon != NULL) {
        int hlen = (int)(colon - src);
        int plen = len - hlen - 1;
        if (hlen >= host_sz) {
            hlen = host_sz - 1;
        }
        if (plen >= port_sz) {
            plen = port_sz - 1;
        }
        memcpy(host, src, hlen);
        host[hlen] = '\0';
        if (plen > 0) {
            memcpy(port, colon + 1, plen);
            port[plen] = '\0';
        } else {
            snprintf(port, port_sz, "%s", DEFAULT_HTTP_PORT);
        }
    } else {
        int hlen = len;
        if (hlen >= host_sz) {
            hlen = host_sz - 1;
        }
        memcpy(host, src, hlen);
        host[hlen] = '\0';
        snprintf(port, port_sz, "%s", DEFAULT_HTTP_PORT);
    }
}

static int find_host_header(const char *raw, char *host, int host_sz, char *port, int port_sz) {
    const char *p = strstr(raw, "\r\n");
    if (p == NULL) {
        return -1;
    }
    p += 2;
    while (*p != '\0' && *p != '\r' && *p != '\n') {
        const char *line_end = strstr(p, "\r\n");
        if (line_end == NULL) {
            break;
        }
        if (strncasecmp(p, "Host:", 5) == 0) {
            const char *val = p + 5;
            while (val < line_end && (*val == ' ' || *val == '\t')) {
                val++;
            }
            int len = (int)(line_end - val);
            if (len <= 0) {
                return -1;
            }
            parse_host_port(val, len, host, host_sz, port, port_sz);
            return 0;
        }
        p = line_end + 2;
    }
    return -1;
}

int parse_http_request(const char *raw, http_request_t *req) {
    memset(req, 0, sizeof(*req));

    const char *line_end = strstr(raw, "\r\n");
    if (line_end == NULL) {
        line_end = strstr(raw, "\n");
        if (line_end == NULL) {
            return -1;
        }
    }

    const char *sp1 = memchr(raw, ' ', line_end - raw);
    if (sp1 == NULL) {
        return -1;
    }
    int mlen = (int)(sp1 - raw);
    if (mlen <= 0 || mlen >= HTTP_METHOD_LEN) {
        return -1;
    }
    memcpy(req->method, raw, mlen);
    req->method[mlen] = '\0';

    const char *uri = sp1 + 1;
    while (uri < line_end && *uri == ' ') {
        uri++;
    }
    const char *sp2 = memchr(uri, ' ', line_end - uri);
    if (sp2 == NULL) {
        return -1;
    }
    int uri_len = (int)(sp2 - uri);
    if (uri_len <= 0) {
        return -1;
    }

    if (strncasecmp(uri, "http://", 7) == 0) {
        const char *host_start = uri + 7;
        int rem = uri_len - 7;
        const char *slash = memchr(host_start, '/', rem);
        if (slash != NULL) {
            int hp_len = (int)(slash - host_start);
            parse_host_port(host_start, hp_len, req->host, HTTP_HOST_LEN, req->port, HTTP_PORT_LEN);
            int path_len = (int)(uri + uri_len - slash);
            if (path_len >= HTTP_PATH_LEN) {
                return -1;
            }
            memcpy(req->path, slash, path_len);
            req->path[path_len] = '\0';
        } else {
            parse_host_port(host_start, rem, req->host, HTTP_HOST_LEN, req->port, HTTP_PORT_LEN);
            snprintf(req->path, HTTP_PATH_LEN, "/");
        }
    } else {
        if (uri_len >= HTTP_PATH_LEN) {
            return -1;
        }
        memcpy(req->path, uri, uri_len);
        req->path[uri_len] = '\0';
        if (find_host_header(raw, req->host, HTTP_HOST_LEN, req->port, HTTP_PORT_LEN) < 0) {
            return -1;
        }
    }

    if (req->host[0] == '\0') {
        return -1;
    }

    snprintf(req->url, HTTP_URL_LEN, "http://%s:%s%s", req->host, req->port, req->path);
    return 0;
}

int build_upstream_request(const http_request_t *req, const char *raw, char *out, int out_size) {
    int pos = snprintf(out, out_size, "%s %s HTTP/1.0\r\n", req->method, req->path);
    if (pos < 0 || pos >= out_size) {
        return -1;
    }

    int flag_has_host = 0;
    const char *p = strstr(raw, "\r\n");
    if (p != NULL) {
        p += 2;
        while (*p != '\0' && !(*p == '\r' && *(p + 1) == '\n')) {
            const char *line_end = strstr(p, "\r\n");
            if (line_end == NULL) {
                break;
            }
            int line_len = (int)(line_end - p);
            if (strncasecmp(p, "Connection:", 11) == 0 ||
                strncasecmp(p, "Proxy-Connection:", 17) == 0) {
                p = line_end + 2;
                continue;
            }
            if (strncasecmp(p, "Host:", 5) == 0) {
                flag_has_host = 1;
            }
            if (pos + line_len + 2 >= out_size) {
                return -1;
            }
            memcpy(out + pos, p, line_len);
            pos += line_len;
            out[pos++] = '\r';
            out[pos++] = '\n';
            p = line_end + 2;
        }
    }

    if (!flag_has_host) {
        int n = snprintf(out + pos, out_size - pos, "Host: %s\r\n", req->host);
        if (n < 0 || pos + n >= out_size) {
            return -1;
        }
        pos += n;
    }

    int n = snprintf(out + pos, out_size - pos, "Connection: close\r\n\r\n");
    if (n < 0 || pos + n >= out_size) {
        return -1;
    }
    pos += n;

    return pos;
}
