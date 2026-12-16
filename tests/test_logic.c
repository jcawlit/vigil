/* test_logic.c — alert state machine, HTTP/docker/report/init logic, exec. */
#include "test.h"
#include "alert.h"
#include "check_backup.h"
#include "check_disk.h"
#include "check_docker.h"
#include "check_host.h"
#include "check_smart.h"
#include "exec.h"
#include "history.h"
#include "init.h"
#include "json.h"
#include "report.h"
#include "sock.h"
#include "tui.h"
#include "util.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- alerts ---------------------------------------------------------------- */

static alert_table g_at;

void suite_alert(void)
{
    alert_state s;
    memset(&s, 0, sizeof s);
    s.status = s.notified = VG_OK;
    const int cd = 1800;
    CHECK_INT(alert_step(&s, VG_OK, 100, cd), ALERT_NONE);
    CHECK_INT(alert_step(&s, VG_WARN, 200, cd), ALERT_FIRE);        /* OK -> WARN */
    CHECK_INT(alert_step(&s, VG_WARN, 230, cd), ALERT_NONE);        /* steady */
    CHECK_INT(alert_step(&s, VG_CRIT, 260, cd), ALERT_FIRE);        /* escalation ignores cooldown */
    CHECK_INT(alert_step(&s, VG_OK, 290, cd), ALERT_SUPPRESSED);    /* recovery inside cooldown */
    CHECK_INT(alert_step(&s, VG_OK, 320, cd), ALERT_NONE);
    CHECK_INT(alert_step(&s, VG_SKIP, 330, cd), ALERT_NONE);        /* SKIP ignored */
    CHECK_INT(s.status, VG_OK);
    CHECK_INT(alert_step(&s, VG_OK, 260 + cd, cd), ALERT_RECOVER);  /* held recovery delivered */
    CHECK_INT(s.notified, VG_OK);
    CHECK_INT(s.last_alert, 260 + cd);

    /* Flapping WARN/OK inside the cooldown produces one alert. */
    memset(&s, 0, sizeof s);
    int fired = 0;
    for (int i = 0; i < 20; i++) {
        alert_action a = alert_step(&s, i % 2 ? VG_OK : VG_WARN, 1000 + i * 30, cd);
        fired += a == ALERT_FIRE || a == ALERT_RECOVER;
    }
    CHECK_INT(fired, 1);

    /* Straight OK -> CRIT and CRIT -> OK after cooldown. */
    memset(&s, 0, sizeof s);
    CHECK_INT(alert_step(&s, VG_CRIT, 50, 0), ALERT_FIRE);
    CHECK_INT(alert_step(&s, VG_OK, 51, 0), ALERT_RECOVER);

    /* Table + persistence + pruning. */
    char dir[256], path[400];
    CHECK(tmpdir_new(dir, sizeof dir) != NULL);
    snprintf(path, sizeof path, "%s/state.conf", dir);
    memset(&g_at, 0, sizeof g_at);
    alert_state *a = alert_lookup(&g_at, "disk:/");
    alert_state *b = alert_lookup(&g_at, "tcp:old");
    CHECK(a && b);
    CHECK(alert_lookup(&g_at, "disk:/") == a);
    alert_step(a, VG_CRIT, 777, cd);
    CHECK_INT(alert_save(&g_at, path), 0);
    CHECK_INT(alert_load(&g_at, path), 0);
    CHECK_INT(g_at.n, 2);
    a = alert_lookup(&g_at, "disk:/");
    CHECK_INT(a->notified, VG_CRIT);
    CHECK_INT(a->last_alert, 777);
    CHECK_INT(alert_save(&g_at, path), 0); /* tcp:old not seen this cycle */
    CHECK_INT(alert_load(&g_at, path), 0);
    CHECK_INT(g_at.n, 1);
    CHECK_STR(g_at.s[0].key, "disk:/");

    /* Webhook argv: no shell, data passed verbatim, url after --url. */
    static vg_config cfg;
    config_defaults(&cfg);
    vg_result r;
    vg_result_init(&r, VG_K_DISK, "/srv \"data\"");
    vg_result_add(&r, VG_CRIT, "95%% used; $(rm -rf /)");
    alert_cmd cmd;
    CHECK_INT(alert_build_cmd(&cfg, "box", &r, VG_OK, ALERT_FIRE, &cmd), -1); /* none configured */

    vg_strlcpy(cfg.webhook_type, "generic", sizeof cfg.webhook_type);
    vg_strlcpy(cfg.webhook_url, "http://hook.local/x", sizeof cfg.webhook_url);
    int argc = alert_build_cmd(&cfg, "box", &r, VG_OK, ALERT_FIRE, &cmd);
    CHECK(argc > 4);
    CHECK_STR(cmd.argv[0], "curl");
    CHECK_STR(cmd.argv[argc - 2], "--url");
    CHECK_STR(cmd.argv[argc - 1], "http://hook.local/x");
    CHECK(cmd.argv[argc] == NULL);
    json_tok toks[64];
    json_doc d;
    CHECK(json_parse(&d, cmd.json, strlen(cmd.json), toks, 64) > 0);
    char val[256];
    CHECK_INT(json_str(&d, json_get(&d, 0, "name"), val, sizeof val), 0);
    CHECK_STR(val, "/srv \"data\"");
    CHECK_INT(json_str(&d, json_get(&d, 0, "status"), val, sizeof val), 0);
    CHECK_STR(val, "CRIT");
    CHECK_INT(json_str(&d, json_get(&d, 0, "message"), val, sizeof val), 0);
    CHECK_STR(val, "95% used; $(rm -rf /)");

    vg_strlcpy(cfg.webhook_type, "discord", sizeof cfg.webhook_type);
    argc = alert_build_cmd(&cfg, "box", &r, VG_WARN, ALERT_FIRE, &cmd);
    CHECK(json_parse(&d, cmd.json, strlen(cmd.json), toks, 64) > 0);
    CHECK_INT(json_str(&d, json_get(&d, 0, "content"), val, sizeof val), 0);
    CHECK_CONTAINS(val, "WARN -> CRIT");

    vg_strlcpy(cfg.webhook_type, "ntfy", sizeof cfg.webhook_type);
    r.status = VG_OK;
    r.msg[0] = '\0';
    argc = alert_build_cmd(&cfg, "box\nInjected: 1", &r, VG_CRIT, ALERT_RECOVER, &cmd);
    int saw_title = 0;
    for (int i = 0; i < argc; i++)
        if (vg_starts_with(cmd.argv[i], "Title: ")) {
            saw_title = 1;
            CHECK(strchr(cmd.argv[i], '\n') == NULL); /* header injection neutralised */
            CHECK_CONTAINS(cmd.argv[i], "recovered");
        }
    CHECK(saw_title);
    tmpdir_remove(dir);
}

/* ---- HTTP parsing ---------------------------------------------------------- */

void suite_http_parse(void)
{
    http_url u;
    CHECK_INT(http_parse_url("http://127.0.0.1:13378/status", &u), 0);
    CHECK_STR(u.host, "127.0.0.1");
    CHECK_INT(u.port, 13378);
    CHECK_STR(u.path, "/status");
    CHECK_INT(http_parse_url("http://example.com", &u), 0);
    CHECK_INT(u.port, 80);
    CHECK_STR(u.path, "/");
    CHECK_INT(http_parse_url("https://h/x?y=1#frag", &u), 0);
    CHECK_INT(u.tls, 1);
    CHECK_INT(u.port, 443);
    CHECK_STR(u.path, "/x?y=1");
    CHECK_INT(http_parse_url("http://[::1]:8080/p", &u), 0);
    CHECK_STR(u.host, "::1");
    CHECK_STR(u.hostport, "[::1]:8080");
    CHECK_INT(u.port, 8080);
    CHECK_INT(http_parse_url("http://h?q", &u), 0);
    CHECK_STR(u.path, "/?q");
    CHECK_INT(http_parse_url("ftp://h/", &u), -1);
    CHECK_INT(http_parse_url("http://h:0/", &u), -1);
    CHECK_INT(http_parse_url("http://h:99999/", &u), -1);
    CHECK_INT(http_parse_url("http:///x", &u), -1);
    CHECK_INT(http_parse_url("http://user@h/", &u), -1);

    CHECK_INT(http_status_code("HTTP/1.1 200 OK\r\n", 17), 200);
    CHECK_INT(http_status_code("HTTP/1.0 503\r\n", 14), 503);
    CHECK_INT(http_status_code("SSH-2.0-OpenSSH\r\n", 17), -1);
    CHECK_INT(http_status_code("HTTP/1.1 2x0", 12), -1);

    char *body;
    size_t blen;
    int code;
    char r1[] = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhelloEXTRA";
    CHECK_INT(http_parse_response(r1, strlen(r1), &code, &body, &blen), 0);
    CHECK_INT(code, 200);
    CHECK_STR(body, "hello");
    char r2[] = "HTTP/1.1 200 OK\r\ntransfer-encoding: chunked\r\n\r\n4\r\nWiki\r\n5;ext\r\npedia\r\n0\r\n\r\n";
    CHECK_INT(http_parse_response(r2, strlen(r2), &code, &body, &blen), 0);
    CHECK_STR(body, "Wikipedia");
    CHECK_INT(blen, 9);
    char r3[] = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nff\r\nshort";
    CHECK_INT(http_parse_response(r3, strlen(r3), &code, &body, &blen), -1);
    char r4[] = "HTTP/1.1 200 OK\r\nContent-Length: 50\r\n\r\nshort";
    CHECK_INT(http_parse_response(r4, strlen(r4), &code, &body, &blen), -1);
    char r5[] = "HTTP/1.1 404 Not Found\r\n\r\n{\"message\":\"x\"}";
    CHECK_INT(http_parse_response(r5, strlen(r5), &code, &body, &blen), 0);
    CHECK_INT(code, 404);
    CHECK_STR(body, "{\"message\":\"x\"}");
    char r6[] = "HTTP/1.1 200 OK\r\nNo-End: x\r\n";
    CHECK_INT(http_parse_response(r6, strlen(r6), &code, &body, &blen), -1);
}

/* ---- docker evaluation ----------------------------------------------------- */

static vg_status eval(const char *json, vg_result *r)
{
    vg_result_init(r, VG_K_DOCKER, "c");
    CHECK_INT(docker_eval_inspect(json, strlen(json), 3, r), 0);
    return r->status;
}

void suite_docker_eval(void)
{
    vg_result r;
    CHECK_INT(eval("{\"State\":{\"Status\":\"running\",\"Running\":true,\"OOMKilled\":false,\"ExitCode\":0,"
                   "\"Health\":{\"Status\":\"healthy\"}},\"RestartCount\":0}", &r), VG_OK);
    CHECK_STR(r.d.docker.health, "healthy");
    CHECK_INT(eval("{\"State\":{\"Status\":\"exited\",\"Running\":false,\"ExitCode\":137},\"RestartCount\":0}", &r),
              VG_CRIT);
    CHECK_CONTAINS(r.msg, "exited (code 137)");
    CHECK_INT(eval("{\"State\":{\"Status\":\"running\",\"Running\":true,\"Health\":{\"Status\":\"unhealthy\"}}}", &r),
              VG_CRIT);
    CHECK_INT(eval("{\"State\":{\"Status\":\"running\",\"Running\":true},\"RestartCount\":9}", &r), VG_WARN);
    CHECK_CONTAINS(r.msg, "9 restarts total");
    CHECK_INT(eval("{\"State\":{\"Status\":\"exited\",\"Running\":false,\"OOMKilled\":true,\"ExitCode\":137}}", &r),
              VG_CRIT);
    CHECK_CONTAINS(r.msg, "OOM-killed");
    CHECK_INT(eval("{\"State\":{\"Status\":\"restarting\",\"Running\":true}}", &r), VG_CRIT);
    CHECK_INT(eval("{\"State\":{\"Status\":\"paused\",\"Running\":true,\"Paused\":true}}", &r), VG_WARN);
    vg_result_init(&r, VG_K_DOCKER, "c");
    CHECK_INT(docker_eval_inspect("{\"State\":", 9, 3, &r), -1);
    CHECK_INT(docker_eval_inspect("[]", 2, 3, &r), -1);
}

/* ---- report ---------------------------------------------------------------- */

void suite_report(void)
{
    char g[32];
    report_gauge(g, sizeof g, 62, 10);
    CHECK_STR(g, "[######....]");
    report_gauge(g, sizeof g, 150, 4);
    CHECK_STR(g, "[####]");
    report_gauge(g, sizeof g, -3, 4);
    CHECK_STR(g, "[....]");
    report_size(g, sizeof g, 0.5);
    CHECK_STR(g, "512 MB");
    report_size(g, sizeof g, 2048);
    CHECK_STR(g, "2.00 TB");
    CHECK_INT(tui_text_width("\xe2\x94\x80\xe2\x94\x80" "ab"), 4);

    vg_result r[3];
    vg_result_init(&r[0], VG_K_DISK, "/");
    r[0].has_detail = 1;
    r[0].d.disk = (vg_disk_detail){100, 62, 38, 62, 12};
    vg_result_init(&r[1], VG_K_TCP, "smb \"share\"");
    vg_result_add(&r[1], VG_CRIT, "127.0.0.1:445 Connection refused");
    vg_result_init(&r[2], VG_K_HTTP, "web");
    r[2].has_detail = 1;
    r[2].d.net = (vg_net_detail){12.4, 200};
    r[2].uptime_pct = 99.5;

    char detail[256];
    report_detail(&r[0], detail, sizeof detail);
    CHECK_CONTAINS(detail, "[######....]  62%");
    CHECK_CONTAINS(detail, "full ~12d");

    FILE *f = tmpfile();
    CHECK(f != NULL);
    if (!f)
        return;
    report_text(f, r, 3, "box", 1700000000, 0, 1);
    report_json(f, r, 3, "box", 1700000000);
    long size = ftell(f);
    rewind(f);
    char *buf = calloc(1, (size_t)size + 1);
    CHECK(buf != NULL && fread(buf, 1, (size_t)size, f) == (size_t)size);
    fclose(f);
    if (!buf)
        return;
    CHECK_CONTAINS(buf, "DISKS");
    CHECK_CONTAINS(buf, "SERVICES");
    CHECK_CONTAINS(buf, "CRIT  smb \"share\"");
    CHECK_CONTAINS(buf, "status CRIT");
    CHECK(strstr(buf, "\x1b[") == NULL); /* no color when disabled */

    char *json = strstr(buf, "{\"vigil\"");
    CHECK(json != NULL);
    if (json) {
        json_tok *toks = calloc(512, sizeof *toks);
        json_doc d;
        CHECK(toks && json_parse(&d, json, strlen(json), toks, 512) > 0);
        char v[64];
        double num;
        CHECK_INT(json_str(&d, json_get(&d, 0, "status"), v, sizeof v), 0);
        CHECK_STR(v, "CRIT");
        CHECK_INT(json_num(&d, json_get(&d, 0, "exit_code"), &num), 0);
        CHECK_NEAR(num, 2, 0);
        CHECK_INT(json_str(&d, json_path(&d, 0, "checks.1.name"), v, sizeof v), 0);
        CHECK_STR(v, "smb \"share\"");
        CHECK_INT(d.toks[json_path(&d, 0, "checks.1.details")].type, JSON_NULL);
        CHECK_INT(json_num(&d, json_path(&d, 0, "checks.0.details.days_to_full"), &num), 0);
        CHECK_NEAR(num, 12, 0);
        CHECK_INT(json_num(&d, json_path(&d, 0, "checks.2.uptime_pct"), &num), 0);
        CHECK_NEAR(num, 99.5, 1e-9);
        free(toks);
    }
    free(buf);
}

/* ---- init ------------------------------------------------------------------ */

void suite_init(void)
{
    const char *mounts = "sysfs /sys sysfs rw 0 0\n"
                         "/dev/nvme0n1p2 / ext4 rw,relatime 0 0\n"
                         "/dev/loop3 /snap/core/1 squashfs ro 0 0\n"
                         "tmpfs /run tmpfs rw 0 0\n"
                         "/dev/nvme0n1p1 /boot/efi vfat rw 0 0\n"
                         "/dev/sdb1 /mnt/my\\040disk ext4 rw 0 0\n"
                         "/dev/sdb1 /srv/bind ext4 rw 0 0\n"
                         "/dev/md0 /data xfs rw 0 0\n"
                         "nas:/vol /mnt/nas nfs4 rw 0 0";
    mount_entry m[8];
    int n = init_parse_mounts(mounts, m, 8);
    CHECK_INT(n, 4);
    CHECK_STR(m[0].mnt, "/");
    CHECK_STR(m[1].mnt, "/mnt/my disk");
    CHECK_STR(m[2].mnt, "/data");
    CHECK_STR(m[3].mnt, "/mnt/nas");
    CHECK_INT(init_parse_mounts(mounts, m, 2), 2);

    /* Generated config must parse back cleanly. */
    char names[2][VG_NAME_MAX] = {"jellyfin", "audiobookshelf"};
    FILE *f = tmpfile();
    CHECK(f != NULL);
    if (!f)
        return;
    init_write_config(f, m, n, names, 2, "", 4);
    long size = ftell(f);
    rewind(f);
    char *buf = calloc(1, (size_t)size + 1);
    CHECK(buf && fread(buf, 1, (size_t)size, f) == (size_t)size);
    fclose(f);
    static vg_config cfg;
    char err[256] = "";
    CHECK_INT(config_parse(&cfg, buf ? buf : "", "generated", err, sizeof err), 0);
    CHECK_STR(err, "");
    CHECK_INT(cfg.ndisks, 4);
    CHECK_INT(cfg.disks[1].require_mount, 1);
    CHECK_INT(cfg.disks[0].require_mount, 0);
    CHECK_INT(cfg.ndockers, 2);
    CHECK_NEAR(cfg.host.load_warn, 6.0, 1e-9);
    free(buf);

    CHECK_INT(cfg.discover_disks, 1);
    CHECK_INT(cfg.discover_docker, 1);
    CHECK_INT(config_parse(&cfg, "[disk /]\nwarn_pct = 64\n[docker books]\ncontainer = audiobookshelf\n"
                          "max_restarts = 9\n[backup nightly]\npath = /mnt/nightly\n", "t", err, sizeof err), 0);
    init_merge(&cfg, m, n, names, 2);
    CHECK_INT(cfg.ndisks, 4);
    CHECK_INT(cfg.disks[0].warn_pct, 64);
    CHECK_INT(cfg.disks[1].require_mount, 1);
    CHECK_INT(cfg.ndockers, 2);
    CHECK_STR(cfg.dockers[0].name, "books");
    CHECK_INT(cfg.dockers[0].max_restarts, 9);
    CHECK_STR(cfg.dockers[1].name, "jellyfin");
    CHECK_INT(cfg.nbackups, 1);
    init_merge(&cfg, NULL, 0, NULL, 0);
    CHECK_INT(cfg.ndisks, 1);
    CHECK_INT(cfg.ndockers, 1);
    CHECK_INT(config_parse(&cfg, "[general]\ndiscover_docker=no\ndiscover_disks=no\n", "t", err, sizeof err), 0);
    char de[64], ce[64];
    init_refresh(&cfg, de, ce, sizeof de);
    CHECK_INT(cfg.ndisks + cfg.ndockers, 0);
    config_defaults(&cfg);
    init_refresh(&cfg, de, ce, sizeof de);
    CHECK_INT(config_validate(&cfg, "live", err, sizeof err), 0);
}

void suite_config_find(void)
{
    char dir[256], sub[320], path[384];
    CHECK(tmpdir_new(dir, sizeof dir) != NULL);
    char *old_xdg = getenv("XDG_CONFIG_HOME") ? strdup(getenv("XDG_CONFIG_HOME")) : NULL; /* owned */

    CHECK_STR(config_find("/explicit.conf"), "/explicit.conf");
    CHECK_INT(setenv("XDG_CONFIG_HOME", dir, 1), 0);
    snprintf(sub, sizeof sub, "%s/vigil", dir);
    snprintf(path, sizeof path, "%s/vigil.conf", sub);
    const char *found = config_find(NULL);
    CHECK(found == NULL || strcmp(found, path) != 0); /* not there yet */
    CHECK_INT(mkdir(sub, 0700), 0);
    write_file(path, 10, 0);
    found = config_find(NULL);
    CHECK_STR(found ? found : "(null)", path);
    CHECK_INT(setenv("XDG_CONFIG_HOME", "relative/ignored", 1), 0);
    found = config_find(NULL);
    CHECK(found == NULL || strcmp(found, path) != 0);

    if (old_xdg)
        setenv("XDG_CONFIG_HOME", old_xdg, 1);
    else
        unsetenv("XDG_CONFIG_HOME");
    free(old_xdg);
    tmpdir_remove(dir);
}

/* ---- exec ------------------------------------------------------------------ */

void suite_exec(void)
{
    char out[64];
    int st = -1;
    char a0[] = "echo", a1[] = "hello; $(whoami)";
    char *argv1[] = {a0, a1, NULL};
    CHECK_INT(vg_run(argv1, 2000, out, sizeof out, &st), VG_RUN_OK);
    CHECK_INT(st, 0);
    CHECK_STR(out, "hello; $(whoami)\n"); /* no shell interpretation */

    char b0[] = "vigil-no-such-binary-xyz";
    char *argv2[] = {b0, NULL};
    CHECK_INT(vg_run(argv2, 2000, out, sizeof out, &st), VG_RUN_OK);
    CHECK_INT(st, 127);

    char c0[] = "sleep", c1[] = "5";
    char *argv3[] = {c0, c1, NULL};
    double t0 = vg_now_ms();
    CHECK_INT(vg_run(argv3, 200, out, sizeof out, &st), VG_RUN_TIMEOUT);
    CHECK(vg_now_ms() - t0 < 2000);

    char d0[] = "head", d1[] = "-c", d2[] = "100000", d3[] = "/dev/zero";
    char *argv4[] = {d0, d1, d2, d3, NULL};
    CHECK_INT(vg_run(argv4, 3000, out, sizeof out, &st), VG_RUN_OK); /* drains, truncates */
    CHECK_INT(st, 0);

    char e0[] = "sh", e1[] = "-c", e2[] = "exit 3";
    char *argv5[] = {e0, e1, e2, NULL};
    CHECK_INT(vg_run(argv5, 2000, out, sizeof out, &st), VG_RUN_OK);
    CHECK_INT(st, 3);
}
