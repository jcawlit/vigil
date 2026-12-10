/* check_net.c — service reachability probes. */
#include "check_net.h"
#include "cmd.h"
#include "exec.h"
#include "sock.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void latency_eval(vg_result *r, double ms, int warn_ms)
{
    r->d.net.latency_ms = ms;
    r->metric = ms;
    r->has_detail = 1;
    if (warn_ms > 0 && ms > warn_ms)
        vg_result_add(r, VG_WARN, "slow: %.0f ms (warn %d ms)", ms, warn_ms);
}

void check_tcp(const vg_tcp_cfg *c, vg_result *r)
{
    vg_result_init(r, VG_K_TCP, c->name);
    char err[160];
    double t0 = vg_now_ms();
    int fd = sock_connect_tcp(c->host, c->port, t0 + c->timeout_ms, err, sizeof err);
    if (fd < 0) {
        vg_result_add(r, VG_CRIT, "%s:%d %s", c->host, c->port, err);
        return;
    }
    double ms = vg_now_ms() - t0;
    close(fd);
    latency_eval(r, ms, c->warn_ms);
}

static void check_https_curl(const vg_http_cfg *c, vg_result *r)
{
    char secs[32], url[VG_PATH_MAX], out[512];
    snprintf(secs, sizeof secs, "%.3f", c->timeout_ms / 1000.0);
    vg_strlcpy(url, c->url, sizeof url);
    char a0[] = "curl", a1[] = "-sS", a2[] = "-o", a3[] = "/dev/null", a4[] = "-w",
         a5[] = "%{http_code} %{time_total}", a6[] = "--max-time", a8[] = "--url";
    char *argv[] = {a0, a1, a2, a3, a4, a5, a6, secs, a8, url, NULL};
    cmd_add_ran(r, "HTTPS probe: status code and seconds taken", argv);
    int status = 0;
    int rc = vg_run(argv, c->timeout_ms + 1000, out, sizeof out, &status);
    if (rc == VG_RUN_TIMEOUT) {
        vg_result_add(r, VG_CRIT, "timed out after %d ms", c->timeout_ms);
        return;
    }
    if (rc != VG_RUN_OK || status == 127) {
        vg_result_add(r, VG_WARN, "https:// probes need curl installed");
        return;
    }
    int code = 0;
    double secs_total = 0;
    /* curl prints errors first (from -sS), then our -w line last. */
    const char *last = strrchr(out, '\n');
    last = last ? last + 1 : out;
    if (sscanf(last, "%d %lf", &code, &secs_total) != 2 || code == 0) {
        char *nl = strchr(out, '\n');
        if (nl)
            *nl = '\0';
        vg_result_add(r, VG_CRIT, "%s", out[0] ? out : "request failed");
        return;
    }
    r->d.net.http_status = code;
    latency_eval(r, secs_total * 1000.0, c->warn_ms);
    if (code != c->expect_status)
        vg_result_add(r, VG_CRIT, "HTTP %d (expected %d)", code, c->expect_status);
}

void check_http(const vg_http_cfg *c, vg_result *r)
{
    vg_result_init(r, VG_K_HTTP, c->name);
    http_url u;
    if (http_parse_url(c->url, &u) != 0) {
        vg_result_add(r, VG_CRIT, "invalid url");
        return;
    }
    if (u.tls) {
        check_https_curl(c, r);
        return;
    }
    char err[160], req[1536], resp[8192];
    double t0 = vg_now_ms(), deadline = t0 + c->timeout_ms;
    int fd = sock_connect_tcp(u.host, u.port, deadline, err, sizeof err);
    if (fd < 0) {
        vg_result_add(r, VG_CRIT, "%s", err);
        return;
    }
    int n = snprintf(req, sizeof req,
                     "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: vigil/" VIGIL_VERSION
                     "\r\nAccept: */*\r\nConnection: close\r\n\r\n",
                     u.path, u.hostport);
    if (n < 0 || (size_t)n >= sizeof req) {
        close(fd);
        vg_result_add(r, VG_CRIT, "url too long");
        return;
    }
    long got = SOCK_ERR;
    if (sock_send_all(fd, req, (size_t)n, deadline) == 0)
        got = sock_recv(fd, resp, sizeof resp, deadline, 1);
    double ms = vg_now_ms() - t0;
    close(fd);

    if (got == SOCK_TIMEOUT) {
        vg_result_add(r, VG_CRIT, "no response within %d ms", c->timeout_ms);
        return;
    }
    int code = got > 0 ? http_status_code(resp, (size_t)got) : -1;
    if (code < 0) {
        vg_result_add(r, VG_CRIT, "%s", got <= 0 ? "connection closed without response" : "invalid HTTP response");
        return;
    }
    r->d.net.http_status = code;
    latency_eval(r, ms, c->warn_ms);
    if (code != c->expect_status)
        vg_result_add(r, VG_CRIT, "HTTP %d (expected %d)", code, c->expect_status);
}
