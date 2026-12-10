/*
 * sock.h — deadline-based socket I/O (TCP + Unix domain) and a tiny HTTP/1.1
 * response parser shared by the HTTP probe and the Docker client.
 *
 * All fds returned are non-blocking + close-on-exec; every wait goes through
 * poll() against an absolute monotonic deadline (vg_now_ms()).
 */
#ifndef VIGIL_SOCK_H
#define VIGIL_SOCK_H

#include <stddef.h>

enum { SOCK_ERR = -1, SOCK_TIMEOUT = -2, SOCK_TOOBIG = -3 };

/* Returns connected fd or -1 (err filled; contains "timed out" on timeout). */
int sock_connect_tcp(const char *host, int port, double deadline, char *err, size_t errlen);
int sock_connect_unix(const char *path, char *err, size_t errlen);

int sock_send_all(int fd, const char *buf, size_t len, double deadline);

/* Read into buf until EOF (or, with headers_only, until "\r\n\r\n" is seen).
 * NUL-terminates. Returns byte count or SOCK_ERR / SOCK_TIMEOUT / SOCK_TOOBIG. */
long sock_recv(int fd, char *buf, size_t cap, double deadline, int headers_only);

/* ---- HTTP helpers (pure) ---- */

typedef struct {
    char host[256];     /* without brackets for IPv6 */
    char hostport[272]; /* value for the Host: header */
    int port;
    char path[1024];
    int tls;
} http_url;

int http_parse_url(const char *url, http_url *u);
int http_status_code(const char *buf, size_t len); /* -1 if no valid status line */

/* Parse a complete response held in buf (modified in place: chunked bodies are
 * decoded). On success *body points into buf. Returns 0 or -1 if malformed. */
int http_parse_response(char *buf, size_t len, int *status, char **body, size_t *body_len);

#endif
