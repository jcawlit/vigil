/* check_docker.c — container state, health, OOM and restart loops. */
#include "check_docker.h"
#include "json.h"
#include "sock.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DOCKER_TIMEOUT_MS 3000
#define INSPECT_MAX (512 * 1024)
#define LIST_MAX (4 * 1024 * 1024)

void docker_resp_free(docker_resp *r)
{
    free(r->raw);
    memset(r, 0, sizeof *r);
}

int docker_get(const char *sock_path, const char *path, int timeout_ms, size_t max_bytes,
               docker_resp *out, char *err, size_t errlen)
{
    memset(out, 0, sizeof *out);
    double deadline = vg_now_ms() + timeout_ms;
    int fd = sock_connect_unix(sock_path, err, errlen);
    if (fd < 0)
        return -1;

    char req[512];
    int n = snprintf(req, sizeof req,
                     "GET %s HTTP/1.1\r\nHost: docker\r\nUser-Agent: vigil/" VIGIL_VERSION
                     "\r\nAccept: application/json\r\nConnection: close\r\n\r\n",
                     path);
    if (n < 0 || (size_t)n >= sizeof req) {
        snprintf(err, errlen, "request path too long");
        close(fd);
        return -1;
    }
    if (sock_send_all(fd, req, (size_t)n, deadline) != 0) {
        snprintf(err, errlen, "send to docker failed");
        close(fd);
        return -1;
    }
    out->raw = malloc(max_bytes); /* ownership passes to *out */
    if (!out->raw) {
        snprintf(err, errlen, "out of memory");
        close(fd);
        return -1;
    }
    long got = sock_recv(fd, out->raw, max_bytes, deadline, 0);
    close(fd);
    if (got < 0) {
        snprintf(err, errlen, "%s", got == SOCK_TIMEOUT ? "docker API timed out"
                                    : got == SOCK_TOOBIG ? "docker response too large" : "docker read failed");
        docker_resp_free(out);
        return -1;
    }
    if (http_parse_response(out->raw, (size_t)got, &out->status, &out->body, &out->body_len) != 0) {
        snprintf(err, errlen, "malformed HTTP response from docker");
        docker_resp_free(out);
        return -1;
    }
    return 0;
}

static void get_str(const json_doc *d, const char *path, char *out, size_t cap)
{
    out[0] = '\0';
    (void)json_str(d, json_path(d, 0, path), out, cap);
}

static int get_int(const json_doc *d, const char *path)
{
    double v = 0;
    if (json_num(d, json_path(d, 0, path), &v) != 0)
        return 0;
    return (int)v;
}

static int get_bool(const json_doc *d, const char *path)
{
    int b = 0;
    (void)json_bool(d, json_path(d, 0, path), &b);
    return b;
}

/* Keep bounded, printable summaries of metadata already in inspect.
 * Never copy the environment, labels or command line. */
static void printable(char *s)
{
    for (; *s; s++)
        if ((unsigned char)*s < 32 || *s == 127)
            *s = '?';
}

static void add_mapping(char *buf, size_t cap, char *from, char *to)
{
    if (!*from || !*to)
        return;
    printable(from);
    printable(to);
    size_t used = strlen(buf);
    if (used + strlen(from) + strlen(to) + 10 >= cap) {
        if (used + 4 <= cap && !strstr(buf, "..."))
            vg_strlcpy(buf + used, "...", cap - used);
        return;
    }
    snprintf(buf + used, cap - used, "%s%s -> %s", used ? ", " : "", from, to);
}

static void inspect_details(const json_doc *d, vg_docker_detail *c)
{
    get_str(d, "Config.Image", c->image, sizeof c->image);
    get_str(d, "HostConfig.RestartPolicy.Name", c->policy, sizeof c->policy);
    if (c->running)
        get_str(d, "State.StartedAt", c->started, sizeof c->started);
    printable(c->image);
    printable(c->policy);
    printable(c->started);
    int mounts = json_get(d, 0, "Mounts");
    if (mounts >= 0 && d->toks[mounts].type == JSON_ARRAY) {
        int item = mounts + 1;
        for (int i = 0; i < d->toks[mounts].size; i++, item = json_skip(d, item)) {
            char src[256], dest[256];
            if (!json_str(d, json_get(d, item, "Source"), src, sizeof src) &&
                !json_str(d, json_get(d, item, "Destination"), dest, sizeof dest))
                add_mapping(c->mounts, sizeof c->mounts, src, dest);
        }
    }
    int ports = json_path(d, 0, "NetworkSettings.Ports");
    if (ports < 0 || d->toks[ports].type != JSON_OBJECT)
        return;
    int k = ports + 1;
    for (int i = 0; i < d->toks[ports].size; i++, k = json_skip(d, k + 1)) {
        char dest[32];
        if (json_str(d, k, dest, sizeof dest) || d->toks[k + 1].type != JSON_ARRAY)
            continue;
        int item = k + 2;
        for (int j = 0; j < d->toks[k + 1].size; j++, item = json_skip(d, item)) {
            char port[16], ip[64] = "", src[96];
            if (json_str(d, json_get(d, item, "HostPort"), port, sizeof port))
                continue;
            (void)json_str(d, json_get(d, item, "HostIp"), ip, sizeof ip);
            snprintf(src, sizeof src, "%s%s%s%s", strchr(ip, ':') ? "[" : "", ip,
                     strchr(ip, ':') ? "]:" : *ip ? ":" : "", port);
            add_mapping(c->ports, sizeof c->ports, src, dest);
        }
    }
}

int docker_eval_inspect(const char *json, size_t len, int max_restarts, vg_result *r)
{
    int cap = 8192;
    json_tok *toks = malloc((size_t)cap * sizeof *toks); /* owned here */
    if (!toks)
        return -1;
    json_doc d;
    int rc = json_parse(&d, json, len, toks, cap);
    if (rc < 0 || toks[0].type != JSON_OBJECT || json_get(&d, 0, "State") < 0) {
        free(toks);
        return -1;
    }
    vg_docker_detail *c = &r->d.docker;
    get_str(&d, "State.Status", c->state, sizeof c->state);
    get_str(&d, "State.Health.Status", c->health, sizeof c->health);
    c->running = get_bool(&d, "State.Running");
    c->oom_killed = get_bool(&d, "State.OOMKilled");
    c->exit_code = get_int(&d, "State.ExitCode");
    c->restarts = get_int(&d, "RestartCount");
    printable(c->state);
    printable(c->health);
    inspect_details(&d, c);
    free(toks);

    r->has_detail = 1;
    r->metric = c->restarts;
    if (!c->running || strcmp(c->state, "running") != 0) {
        if (strcmp(c->state, "exited") == 0)
            vg_result_add(r, VG_CRIT, "exited (code %d)", c->exit_code);
        else if (strcmp(c->state, "paused") == 0)
            vg_result_add(r, VG_WARN, "paused");
        else
            vg_result_add(r, VG_CRIT, "%s", c->state[0] ? c->state : "not running");
    }
    if (c->oom_killed)
        vg_result_add(r, c->running ? VG_WARN : VG_CRIT, "OOM-killed");
    if (strcmp(c->health, "unhealthy") == 0)
        vg_result_add(r, VG_CRIT, "healthcheck unhealthy");
    else if (strcmp(c->health, "starting") == 0)
        vg_result_add(r, VG_WARN, "healthcheck starting");
    if (c->restarts > max_restarts)
        vg_result_add(r, VG_WARN, "%d restarts total (max %d)", c->restarts, max_restarts);
    return 0;
}

static void socket_hint(vg_result *r, const char *sock_path, const char *err)
{
    if (strstr(err, "Permission denied"))
        vg_result_add(r, VG_WARN, "%s: permission denied", sock_path);
    else if (strstr(err, "No such file"))
        vg_result_add(r, VG_CRIT, "%s not found (is docker running?)", sock_path);
    else
        vg_result_add(r, VG_CRIT, "%s", err);
}

void check_docker(const vg_docker_cfg *c, const char *sock_path, vg_result *r)
{
    vg_result_init(r, VG_K_DOCKER, c->name);
    r->metric = -1;
    char path[VG_NAME_MAX + 32], err[160];
    snprintf(path, sizeof path, "/containers/%s/json", c->container);
    docker_resp resp;
    if (docker_get(sock_path, path, DOCKER_TIMEOUT_MS, INSPECT_MAX, &resp, err, sizeof err) != 0) {
        socket_hint(r, sock_path, err);
        return;
    }
    if (resp.status == 404)
        vg_result_add(r, VG_CRIT, "container '%s' not found", c->container);
    else if (resp.status != 200)
        vg_result_add(r, VG_WARN, "docker API returned HTTP %d", resp.status);
    else if (docker_eval_inspect(resp.body, resp.body_len, c->max_restarts, r) != 0)
        vg_result_add(r, VG_WARN, "could not parse docker inspect output");
    docker_resp_free(&resp);
}

int docker_list_names(const char *sock_path, char names[][VG_NAME_MAX], int max, char *err, size_t errlen)
{
    docker_resp resp;
    if (docker_get(sock_path, "/containers/json?all=1", DOCKER_TIMEOUT_MS, LIST_MAX, &resp, err, errlen) != 0)
        return -1;
    if (resp.status != 200) {
        snprintf(err, errlen, "docker API returned HTTP %d", resp.status);
        docker_resp_free(&resp);
        return -1;
    }
    int cap = 65536, count = -1;
    json_tok *toks = malloc((size_t)cap * sizeof *toks); /* owned here */
    json_doc d;
    if (toks && json_parse(&d, resp.body, resp.body_len, toks, cap) > 0 && toks[0].type == JSON_ARRAY) {
        count = 0;
        for (int i = 0; i < toks[0].size && count < max; i++) {
            char nm[VG_NAME_MAX + 2];
            int item = json_index(&d, 0, i);
            if (json_str(&d, json_path(&d, item, "Names.0"), nm, sizeof nm) != 0)
                continue;
            const char *name = nm[0] == '/' ? nm + 1 : nm;
            if (strlen(name) < VG_NAME_MAX && config_valid_container(name))
                vg_strlcpy(names[count++], name, VG_NAME_MAX);
        }
    } else {
        snprintf(err, errlen, "could not parse container list");
    }
    free(toks);
    docker_resp_free(&resp);
    return count;
}
