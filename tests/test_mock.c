/* test_mock.c — end-to-end tests against real sockets served by forked mocks. */
#include "test.h"
#include "check_docker.h"
#include "check_net.h"
#include "daemon.h"
#include "util.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

/* Read one request (until blank line or EOF); return the request path. */
static void read_request(int c, char *path, size_t plen)
{
    char req[4096];
    size_t used = 0;
    path[0] = '\0';
    while (used < sizeof req - 1) {
        ssize_t n = read(c, req + used, sizeof req - 1 - used);
        if (n <= 0)
            break;
        used += (size_t)n;
        req[used] = '\0';
        if (strstr(req, "\r\n\r\n"))
            break;
    }
    req[used] = '\0';
    if (strncmp(req, "GET ", 4) == 0) {
        size_t l = strcspn(req + 4, " ");
        if (l < plen) {
            memcpy(path, req + 4, l);
            path[l] = '\0';
        }
    }
}

static void say(int c, const char *s)
{
    (void)vg_write_all(c, s, strlen(s));
}

/* Send status line + body, framed with Content-Length. */
static void say_body(int c, const char *status, const char *body)
{
    char hdr[256];
    snprintf(hdr, sizeof hdr, "HTTP/1.1 %s\r\nContent-Type: application/json\r\nContent-Length: %zu\r\n\r\n",
             status, strlen(body));
    say(c, hdr);
    say(c, body);
}

/* Send a 200 with the body split into the given chunks (Transfer-Encoding: chunked). */
static void say_chunked(int c, const char *const *parts, int nparts)
{
    say(c, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
    for (int i = 0; i < nparts; i++) {
        char sz[32];
        snprintf(sz, sizeof sz, "%zx\r\n", strlen(parts[i]));
        say(c, sz);
        say(c, parts[i]);
        say(c, "\r\n");
    }
    say(c, "0\r\n\r\n");
}

/* ---- mock Docker Engine on a Unix socket ---------------------------------- */

static const char *INSPECT_OK = "{\"Id\":\"abc\",\"State\":{\"Status\":\"running\",\"Running\":true,"
                                "\"OOMKilled\":false,\"ExitCode\":0,\"Health\":{\"Status\":\"healthy\"}},"
                                "\"RestartCount\":0,\"Name\":\"/web\"}";

static void docker_server(int lfd, int nconn)
{
    for (int i = 0; i < nconn; i++) {
        int c = accept(lfd, NULL, NULL);
        if (c < 0)
            _exit(1);
        char path[256];
        read_request(c, path, sizeof path);
        if (!strcmp(path, "/containers/web/json")) {
            say_body(c, "200 OK", INSPECT_OK);
        } else if (!strcmp(path, "/containers/crashy/json")) {
            /* chunked, split mid-token */
            const char *parts[] = {"{\"State\":{\"Status\":\"restar", "ting\",\"Running\":true,\"ExitCode\":1},",
                                   "\"RestartCount\":7}"};
            say_chunked(c, parts, 3);
        } else if (!strcmp(path, "/containers/json?all=1")) {
            const char *parts[] = {"[{\"Names\":[\"/web\"]},", "{\"Names\":[\"/crashy\"]}]"};
            say_chunked(c, parts, 2);
        } else if (!strcmp(path, "/containers/garbage/json")) {
            say(c, "this is not http\r\n\r\n");
        } else {
            say_body(c, "404 Not Found", "{\"message\":\"No such container: ghost\"}");
        }
        close(c);
    }
}

void suite_mock_docker(void)
{
    char dir[256], sock[400];
    CHECK(tmpdir_new(dir, sizeof dir) != NULL);
    snprintf(sock, sizeof sock, "%s/docker.sock", dir);

    int lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    vg_strlcpy(sa.sun_path, sock, sizeof sa.sun_path);
    CHECK(lfd >= 0 && bind(lfd, (struct sockaddr *)&sa, sizeof sa) == 0 && listen(lfd, 8) == 0);

    const int nconn = 8;
    pid_t pid = fork();
    if (pid == 0) {
        docker_server(lfd, nconn);
        _exit(0);
    }
    close(lfd);

    vg_docker_cfg dc = {"web", "web", 3, 0};
    vg_result r;
    check_docker(&dc, sock, &r);
    CHECK_INT(r.status, VG_OK);
    CHECK_STR(r.d.docker.state, "running");
    CHECK_STR(r.d.docker.health, "healthy");

    vg_docker_cfg crashy = {"crashy", "crashy", 3, 0};
    check_docker(&crashy, sock, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_INT(r.d.docker.restarts, 7);
    CHECK_CONTAINS(r.msg, "restarting");
    CHECK_CONTAINS(r.msg, "7 restarts total");

    vg_docker_cfg ghost = {"ghost", "ghost", 3, 0};
    check_docker(&ghost, sock, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "container 'ghost' not found");

    vg_docker_cfg garbage = {"garbage", "garbage", 3, 0};
    check_docker(&garbage, sock, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "malformed HTTP response");

    char names[4][VG_NAME_MAX], err[160];
    CHECK_INT(docker_list_names(sock, names, 4, err, sizeof err), 2);
    CHECK_STR(names[0], "web");
    CHECK_STR(names[1], "crashy");

    /* Runtime discovery uses the configured socket and honors aliases. */
    static vg_config cfg;
    vg_ctx ctx = {0};
    vg_result found[4];
    CHECK_INT(config_parse(&cfg, "[general]\ndiscover_disks=no\n[host]\nenabled=no\n"
                          "[systemd]\nenabled=no\n[docker frontend]\ncontainer=web\n", "t", err, sizeof err), 0);
    vg_strlcpy(cfg.docker_socket, sock, sizeof cfg.docker_socket);
    CHECK_INT(runner_run(&cfg, &ctx, found, 4), 2);
    CHECK_STR(found[0].name, "frontend");
    CHECK_CONTAINS(found[0].cmds[0].text, sock);
    CHECK_INT(found[0].status, VG_OK);
    CHECK_STR(found[1].name, "crashy");
    CHECK_INT(found[1].status, VG_CRIT);

    int st = -1;
    CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);

    /* Socket gone. */
    unlink(sock);
    check_docker(&dc, sock, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "is docker running?");

    /* Socket without permission (only meaningful when not root). */
    if (geteuid() != 0) {
        lfd = socket(AF_UNIX, SOCK_STREAM, 0);
        CHECK(lfd >= 0 && bind(lfd, (struct sockaddr *)&sa, sizeof sa) == 0 && listen(lfd, 1) == 0);
        chmod(sock, 0);
        check_docker(&dc, sock, &r);
        CHECK_INT(r.status, VG_WARN);
        CHECK_CONTAINS(r.msg, "permission denied");
        close(lfd);
    }
    tmpdir_remove(dir);
}

/* ---- mock TCP/HTTP server on loopback -------------------------------------- */

static void http_server(int lfd, int nconn)
{
    for (int i = 0; i < nconn; i++) {
        int c = accept(lfd, NULL, NULL);
        if (c < 0)
            _exit(1);
        char path[256];
        read_request(c, path, sizeof path);
        if (!strcmp(path, "/ok"))
            say(c, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok");
        else if (!strcmp(path, "/bad"))
            say(c, "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\n\r\n");
        else if (!strcmp(path, "/garbage"))
            say(c, "SSH-2.0-OpenSSH_8.2\r\n\r\n");
        else if (!strcmp(path, "/slow"))
            vg_sleep_ms(1000); /* longer than the client's timeout */
        /* "/close" and plain TCP connects: just hang up */
        close(c);
    }
}

void suite_mock_net(void)
{
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sa;
    socklen_t sl = sizeof sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = 0;
    CHECK(lfd >= 0 && bind(lfd, (struct sockaddr *)&sa, sizeof sa) == 0 && listen(lfd, 8) == 0);
    CHECK(getsockname(lfd, (struct sockaddr *)&sa, &sl) == 0);
    int port = ntohs(sa.sin_port);

    const int nconn = 6;
    pid_t pid = fork();
    if (pid == 0) {
        http_server(lfd, nconn);
        _exit(0);
    }
    close(lfd);

    vg_result r;
    vg_tcp_cfg tc = {"mock", "127.0.0.1", port, 1000, 0, 0};
    check_tcp(&tc, &r);
    CHECK_INT(r.status, VG_OK);
    CHECK(r.d.net.latency_ms >= 0 && r.d.net.latency_ms < 1000);

    vg_http_cfg hc = {"web", "", 200, 1000, 0, 0};
    snprintf(hc.url, sizeof hc.url, "http://127.0.0.1:%d/ok", port);
    check_http(&hc, &r);
    CHECK_INT(r.status, VG_OK);
    CHECK_INT(r.d.net.http_status, 200);

    snprintf(hc.url, sizeof hc.url, "http://127.0.0.1:%d/bad", port);
    check_http(&hc, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_INT(r.d.net.http_status, 503);
    CHECK_CONTAINS(r.msg, "HTTP 503 (expected 200)");

    snprintf(hc.url, sizeof hc.url, "http://127.0.0.1:%d/garbage", port);
    check_http(&hc, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "invalid HTTP response");

    snprintf(hc.url, sizeof hc.url, "http://127.0.0.1:%d/close", port);
    check_http(&hc, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "closed without response");

    snprintf(hc.url, sizeof hc.url, "http://127.0.0.1:%d/slow", port);
    hc.timeout_ms = 300;
    double t0 = vg_now_ms();
    check_http(&hc, &r);
    double took = vg_now_ms() - t0;
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "no response within 300 ms");
    CHECK(took >= 280 && took < 900); /* exact timeout honoured */

    int st = -1;
    CHECK(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);

    /* Nothing listening any more: connection refused, fast. */
    check_tcp(&tc, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "refused");
    snprintf(hc.url, sizeof hc.url, "http://127.0.0.1:%d/ok", port);
    check_http(&hc, &r);
    CHECK_INT(r.status, VG_CRIT);
}

/* ---- daemon cycle: history + state + alert log ----------------------------- */

static vg_config g_dcfg;
static alert_table g_dat;
static hist_marks g_marks;
static vg_result g_res[VG_MAX_RESULTS];

static int file_contains(const char *path, const char *needle)
{
    char buf[8192];
    if (vg_read_file(path, buf, sizeof buf, NULL) != 0)
        return 0;
    return strstr(buf, needle) != NULL;
}

void suite_daemon(void)
{
    char dir[256], bdir[300], p[400];
    CHECK(tmpdir_new(dir, sizeof dir) != NULL);
    snprintf(bdir, sizeof bdir, "%s/backups", dir);
    CHECK_INT(vg_mkdir_p(bdir, 0755), 0);

    config_defaults(&g_dcfg);
    g_dcfg.discover_disks = g_dcfg.discover_docker = 0;
    g_dcfg.host.enabled = 0;
    g_dcfg.systemd.enabled = 0; /* keep the test independent of this machine's units */
    g_dcfg.alert_cooldown_sec = 0;
    vg_strlcpy(g_dcfg.state_dir, dir, sizeof g_dcfg.state_dir);
    vg_strlcpy(g_dcfg.webhook_type, "generic", sizeof g_dcfg.webhook_type);
    vg_strlcpy(g_dcfg.webhook_url, "http://127.0.0.1:1/hook", sizeof g_dcfg.webhook_url);
    g_dcfg.nbackups = 1;
    vg_strlcpy(g_dcfg.backups[0].name, "nightly", VG_NAME_MAX);
    vg_strlcpy(g_dcfg.backups[0].path, bdir, VG_PATH_MAX);
    g_dcfg.backups[0].max_age_hours = 26;

    vg_ctx ctx;
    memset(&ctx, 0, sizeof ctx);
    time_t now = time(NULL);
    CHECK_INT(daemon_cycle(&g_dcfg, &ctx, &g_dat, &g_marks, g_res, now), 1);
    CHECK_INT(g_res[0].status, VG_CRIT);

    snprintf(p, sizeof p, "%s/alerts.log", dir);
    CHECK(file_contains(p, "ALERT\tbackup:nightly\tOK -> CRIT"));
    CHECK(file_contains(p, "WEBHOOK-FAILED")); /* port 1 refuses: logged, not fatal */
    snprintf(p, sizeof p, "%s/state.conf", dir);
    CHECK(file_contains(p, "backup:nightly\t2\t2\t"));
    snprintf(p, sizeof p, "%s/history.tsv", dir);
    CHECK(file_contains(p, "\tbackup:nightly\t2\t"));

    /* Backup appears -> recovery notification. */
    snprintf(p, sizeof p, "%s/full.tar", bdir);
    write_file(p, 4096, 60);
    CHECK_INT(daemon_cycle(&g_dcfg, &ctx, &g_dat, &g_marks, g_res, now + 30), 1);
    CHECK_INT(g_res[0].status, VG_OK);
    snprintf(p, sizeof p, "%s/alerts.log", dir);
    CHECK(file_contains(p, "RECOVER\tbackup:nightly\tCRIT -> OK"));
    snprintf(p, sizeof p, "%s/history.tsv", dir);
    CHECK(file_contains(p, "\tbackup:nightly\t0\t"));

    /* Steady state: nothing new logged. */
    struct stat a, b;
    snprintf(p, sizeof p, "%s/alerts.log", dir);
    CHECK(stat(p, &a) == 0);
    daemon_cycle(&g_dcfg, &ctx, &g_dat, &g_marks, g_res, now + 60);
    CHECK(stat(p, &b) == 0 && a.st_size == b.st_size);
    tmpdir_remove(dir);
}
