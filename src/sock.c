/* sock.c — non-blocking connect/send/recv with poll() deadlines + HTTP parsing. */
#include "sock.h"
#include "util.h"

#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/* 1 ready, 0 timeout, -1 error */
static int wait_fd(int fd, short events, double deadline)
{
    for (;;) {
        int left = (int)(deadline - vg_now_ms());
        if (left <= 0)
            return 0;
        struct pollfd p = {fd, events, 0};
        int r = poll(&p, 1, left);
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0)
            return -1;
        return r > 0 ? 1 : 0;
    }
}

int sock_connect_tcp(const char *host, int port, double deadline, char *err, size_t errlen)
{
    char portstr[8];
    snprintf(portstr, sizeof portstr, "%d", port);
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_NUMERICSERV;
    int rc = getaddrinfo(host, portstr, &hints, &res);
    if (rc != 0) {
        snprintf(err, errlen, "cannot resolve %s: %s", host, gai_strerror(rc));
        return -1;
    }
    int fd = -1, last = ECONNREFUSED, timed_out = 0;
    for (struct addrinfo *ai = res; ai && !timed_out; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) {
            last = errno;
            continue;
        }
        if (vg_set_nonblock(fd) != 0) {
            last = errno;
            close(fd);
            fd = -1;
            continue;
        }
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
            break;
        if (errno == EINPROGRESS) {
            int w = wait_fd(fd, POLLOUT, deadline);
            if (w == 1) {
                int soerr = 0;
                socklen_t sl = sizeof soerr;
                if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl) != 0)
                    soerr = errno;
                if (soerr == 0)
                    break;
                last = soerr;
            } else if (w == 0) {
                timed_out = 1;
            } else {
                last = errno;
            }
        } else {
            last = errno;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        if (timed_out)
            snprintf(err, errlen, "connect timed out");
        else
            snprintf(err, errlen, "%s", strerror(last));
    }
    return fd;
}

int sock_connect_unix(const char *path, char *err, size_t errlen)
{
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof sa.sun_path) {
        snprintf(err, errlen, "socket path too long");
        return -1;
    }
    vg_strlcpy(sa.sun_path, path, sizeof sa.sun_path);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        snprintf(err, errlen, "socket: %s", strerror(errno));
        return -1;
    }
    /* Unix connects complete immediately; set non-blocking afterwards. */
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) != 0 || vg_set_nonblock(fd) != 0) {
        snprintf(err, errlen, "%s: %s", path, strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

int sock_send_all(int fd, const char *buf, size_t len, double deadline)
{
    while (len > 0) {
        ssize_t n = write(fd, buf, len);
        if (n > 0) {
            buf += n;
            len -= (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
            return SOCK_ERR;
        int w = wait_fd(fd, POLLOUT, deadline);
        if (w == 0)
            return SOCK_TIMEOUT;
        if (w < 0)
            return SOCK_ERR;
    }
    return 0;
}

long sock_recv(int fd, char *buf, size_t cap, double deadline, int headers_only)
{
    size_t used = 0;
    if (cap < 2)
        return SOCK_ERR;
    buf[0] = '\0';
    for (;;) {
        if (used >= cap - 1)
            return headers_only ? (long)used : SOCK_TOOBIG;
        ssize_t n = read(fd, buf + used, cap - 1 - used);
        if (n > 0) {
            used += (size_t)n;
            buf[used] = '\0';
            if (headers_only && vg_memfind(buf, used, "\r\n\r\n"))
                return (long)used;
            continue;
        }
        if (n == 0)
            return (long)used;
        if (errno == EINTR)
            continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK)
            return SOCK_ERR;
        int w = wait_fd(fd, POLLIN, deadline);
        if (w == 0)
            return SOCK_TIMEOUT;
        if (w < 0)
            return SOCK_ERR;
    }
}

/* ---- HTTP ---------------------------------------------------------------- */

int http_parse_url(const char *url, http_url *u)
{
    memset(u, 0, sizeof *u);
    const char *p;
    if (vg_starts_with(url, "http://")) {
        p = url + 7;
        u->port = 80;
    } else if (vg_starts_with(url, "https://")) {
        p = url + 8;
        u->port = 443;
        u->tls = 1;
    } else {
        return -1;
    }
    size_t authlen = strcspn(p, "/?#");
    if (authlen == 0 || authlen >= sizeof u->hostport)
        return -1;
    memcpy(u->hostport, p, authlen);
    u->hostport[authlen] = '\0';
    if (strchr(u->hostport, '@'))
        return -1; /* userinfo not supported */

    const char *hp = u->hostport, *portp = NULL;
    size_t hlen;
    if (hp[0] == '[') {
        const char *rb = strchr(hp, ']');
        if (!rb)
            return -1;
        hlen = (size_t)(rb - hp - 1);
        if (hlen == 0 || hlen >= sizeof u->host)
            return -1;
        memcpy(u->host, hp + 1, hlen);
        if (rb[1] == ':')
            portp = rb + 2;
        else if (rb[1] != '\0')
            return -1;
    } else {
        const char *colon = strchr(hp, ':');
        hlen = colon ? (size_t)(colon - hp) : strlen(hp);
        if (hlen == 0 || hlen >= sizeof u->host)
            return -1;
        memcpy(u->host, hp, hlen);
        if (colon)
            portp = colon + 1;
    }
    u->host[hlen] = '\0';
    if (portp) {
        long port;
        if (vg_parse_long(portp, &port) != 0 || port < 1 || port > 65535)
            return -1;
        u->port = (int)port;
    }
    const char *path = p + authlen;
    if (*path == '\0')
        path = "/";
    if (*path != '/') {
        /* "?q" directly after authority */
        if (strlen(path) + 2 > sizeof u->path)
            return -1;
        u->path[0] = '/';
        vg_strlcpy(u->path + 1, path, sizeof u->path - 1);
    } else if (vg_strlcpy(u->path, path, sizeof u->path) >= sizeof u->path) {
        return -1;
    }
    char *frag = strchr(u->path, '#');
    if (frag)
        *frag = '\0';
    return 0;
}

int http_status_code(const char *buf, size_t len)
{
    if (len < 12 || memcmp(buf, "HTTP/1.", 7) != 0 || buf[8] != ' ')
        return -1;
    int code = 0;
    for (int i = 9; i < 12; i++) {
        if (buf[i] < '0' || buf[i] > '9')
            return -1;
        code = code * 10 + (buf[i] - '0');
    }
    if (len > 12 && buf[12] != ' ' && buf[12] != '\r')
        return -1;
    return code;
}

/* Decode chunked transfer encoding in place. Returns decoded length or -1. */
static long dechunk(char *b, size_t len)
{
    size_t r = 0, w = 0;
    for (;;) {
        const char *eol = vg_memfind(b + r, len - r, "\r\n");
        if (!eol)
            return -1;
        char *end = NULL;
        unsigned long sz = strtoul(b + r, &end, 16);
        if (end == b + r)
            return -1;
        r = (size_t)(eol - b) + 2;
        if (sz == 0)
            return (long)w;
        if (sz > len - r || len - r - sz < 2)
            return -1;
        memmove(b + w, b + r, sz);
        w += sz;
        r += sz;
        if (b[r] != '\r' || b[r + 1] != '\n')
            return -1;
        r += 2;
    }
}

int http_parse_response(char *buf, size_t len, int *status, char **body, size_t *body_len)
{
    int code = http_status_code(buf, len);
    if (code < 0)
        return -1;
    const char *hend = vg_memfind(buf, len, "\r\n\r\n");
    if (!hend)
        return -1;
    size_t hlen = (size_t)(hend - buf);
    char *b = buf + hlen + 4;
    size_t blen = len - hlen - 4;

    int chunked = 0;
    long clen = -1;
    const char *line = vg_memfind(buf, hlen, "\r\n");
    while (line && line < hend) {
        line += 2;
        const char *next = vg_memfind(line, (size_t)(hend + 2 - line), "\r\n");
        size_t ll = next ? (size_t)(next - line) : 0;
        char h[256];
        if (ll > 0 && ll < sizeof h) {
            memcpy(h, line, ll);
            h[ll] = '\0';
            if (!strncasecmp(h, "transfer-encoding:", 18) && strstr(h + 18, "chunked"))
                chunked = 1;
            else if (!strncasecmp(h, "content-length:", 15))
                clen = strtol(h + 15, NULL, 10);
        }
        line = next;
    }
    if (chunked) {
        long d = dechunk(b, blen);
        if (d < 0)
            return -1;
        blen = (size_t)d;
    } else if (clen >= 0) {
        if ((size_t)clen > blen)
            return -1; /* truncated */
        blen = (size_t)clen;
    }
    b[blen] = '\0'; /* safe: blen <= original body length, buf is NUL-terminated */
    *status = code;
    *body = b;
    *body_len = blen;
    return 0;
}
