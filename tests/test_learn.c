/* test_learn.c — failed systemd units, shell quoting, and the commands shown
 * under each check. */
#include "test.h"
#include "check_systemd.h"
#include "cmd.h"
#include "config.h"
#include "explain.h"
#include "json.h"
#include "report.h"
#include "runner.h"
#include "tui_views.h"
#include "check_docker.h"
#include "svc.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Read everything written to a tmpfile back as a heap string (caller frees). */
static char *slurp(FILE *f)
{
    long size = ftell(f);
    rewind(f);
    char *buf = calloc(1, (size_t)(size > 0 ? size : 0) + 1);
    if (buf && size > 0 && fread(buf, 1, (size_t)size, f) != (size_t)size)
        buf[0] = '\0';
    fclose(f);
    return buf;
}

static vg_systemd_cfg sd_cfg(const char *ignore, const char *level)
{
    vg_systemd_cfg c;
    memset(&c, 0, sizeof c);
    c.enabled = 1;
    c.timeout_ms = 5000;
    vg_strlcpy(c.ignore, ignore, sizeof c.ignore);
    vg_strlcpy(c.level, level, sizeof c.level);
    return c;
}

void suite_systemd(void)
{
    /* Real systemd 245 output (--state=running,failed --plain --no-legend), plus
     * an older bulleted row and junk. */
    const char *out = "clamav-freshclam.service loaded failed failed ClamAV virus database updater\n"
                      "cron.service             loaded active running Regular background program processing\n"
                      "dbus.service             loaded active running D-Bus System Message Bus\n"
                      "docker.socket            loaded active running Docker Socket for the API\n"
                      "init.scope               loaded active running System and Service Manager\n"
                      "logrotate.service        loaded failed failed Rotate log files             \n"
                      "\xe2\x97\x8f mnt-backup.mount loaded failed failed /mnt/backup\n"
                      "mysql.service            loaded active running MySQL Community Server\n"
                      "systemd-journald.service loaded active running Journal Service\n"
                      "\n"
                      "garbage-without-dot loaded failed failed\n"
                      "short.service loaded\n";
    static sd_unit u[16];
    CHECK_INT(systemd_parse_units(out, u, 16), 9);
    CHECK_STR(u[0].name, "clamav-freshclam.service");
    CHECK_STR(u[0].active, "failed");
    CHECK_STR(u[1].sub, "running");
    CHECK_STR(u[6].name, "mnt-backup.mount");
    CHECK_INT(systemd_parse_units(out, u, 2), 2);
    CHECK_INT(systemd_parse_units("", u, 16), 0);

    CHECK(systemd_in_list("logrotate.service", "logrotate.service"));
    CHECK(systemd_in_list("a.timer, logrotate", "logrotate.service"));
    CHECK(systemd_in_list("  x  logrotate\t", "logrotate.service"));
    CHECK(!systemd_in_list("logrotate", "logrotate.timer"));
    CHECK(!systemd_in_list("logrot", "logrotate.service"));
    CHECK(!systemd_in_list("", "logrotate.service"));
    CHECK(!systemd_in_list("logrotate.service.extra", "logrotate.service"));

    vg_systemd_cfg c = sd_cfg("", "warn");
    CHECK(systemd_is_system(&c, "dbus.service"));
    CHECK(systemd_is_system(&c, "systemd-journald.service"));
    CHECK(systemd_is_system(&c, "user@1000.service"));
    CHECK(systemd_is_system(&c, "snap.canonical-livepatch.canonical-livepatchd.service"));
    CHECK(!systemd_is_system(&c, "mysql.service"));
    CHECK(!systemd_is_system(&c, "syncthing@jcawl.service"));
    CHECK(!systemd_is_system(&c, "dbusx.service"));
    vg_strlcpy(c.watch, "dbus", sizeof c.watch);
    vg_strlcpy(c.ignore, "mysql", sizeof c.ignore);
    CHECK(!systemd_is_system(&c, "dbus.service"));
    CHECK(systemd_is_system(&c, "mysql.service"));

    c = sd_cfg("", "warn");
    vg_result r;
    vg_result_init(&r, VG_K_SYSTEMD, "services");
    systemd_evaluate(&c, "cron.service loaded active running cron\n", 0, &r);
    CHECK_INT(r.status, VG_OK);
    CHECK_INT(r.d.systemd.nrunning, 1);
    CHECK_INT(r.d.systemd.nyours, 1);
    CHECK_INT(r.ncmds, 1);
    CHECK_INT(r.cmds[0].kind, VG_CMD_SEE);

    vg_result_init(&r, VG_K_SYSTEMD, "services");
    systemd_evaluate(&c, out, 0, &r);
    CHECK_INT(r.status, VG_WARN);
    CHECK_INT(r.d.systemd.nrunning, 4); /* sockets and scopes are not services */
    CHECK_INT(r.d.systemd.nyours, 2);   /* cron, mysql */
    CHECK_INT(r.d.systemd.nfailed, 3);
    CHECK_CONTAINS(r.msg, "3 failed: clamav-freshclam.service, logrotate.service, mnt-backup.mount");
    CHECK_INT(r.ncmds, 2);
    CHECK_STR(r.cmds[0].text, "systemctl status clamav-freshclam.service");
    CHECK_STR(r.cmds[1].text, "journalctl -u clamav-freshclam.service -b -n 50 --no-pager");
    CHECK_INT(r.cmds[1].kind, VG_CMD_NEXT);

    c = sd_cfg("clamav-freshclam, logrotate.service", "crit");
    vg_result_init(&r, VG_K_SYSTEMD, "services");
    systemd_evaluate(&c, out, 0, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_INT(r.d.systemd.nfailed, 1);
    CHECK_INT(r.d.systemd.nignored, 2);
    CHECK_CONTAINS(r.msg, "1 failed: mnt-backup.mount");
    CHECK_STR(r.cmds[0].text, "systemctl status mnt-backup.mount");

    /* watch: running -> fine; stopped -> reported; failed -> only in the failed list. */
    c = sd_cfg("clamav-freshclam logrotate mnt-backup.mount", "warn");
    vg_strlcpy(c.watch, "mysql, nginx, logrotate", sizeof c.watch);
    vg_result_init(&r, VG_K_SYSTEMD, "services");
    systemd_evaluate(&c, out, 0, &r);
    CHECK_INT(r.status, VG_WARN);
    CHECK_INT(r.d.systemd.nignored, 3);
    CHECK_CONTAINS(r.msg, "not running: nginx");
    CHECK_STR(r.cmds[0].text, "systemctl status nginx.service");
    CHECK_STR(r.cmds[1].text, "journalctl -u nginx.service -b -n 50 --no-pager");
    CHECK(strstr(r.msg, "mysql") == NULL);
    CHECK(strstr(r.msg, "logrotate") == NULL);

    vg_result_init(&r, VG_K_SYSTEMD, "services");
    systemd_evaluate(&c, "", 127, &r);
    CHECK_INT(r.status, VG_SKIP);
    CHECK_CONTAINS(r.msg, "systemctl not found");
    CHECK_STR(r.cmds[0].text, "ps -p 1 -o comm=");

    vg_result_init(&r, VG_K_SYSTEMD, "services");
    systemd_evaluate(&c, "System has not been booted with systemd as init system (PID 1).\nmore", 1, &r);
    CHECK_INT(r.status, VG_SKIP);
    CHECK_CONTAINS(r.msg, "exit 1: System has not been booted");

    /* Live: whatever this machine says, the check must classify it sanely and
     * record exactly what it executed. */
    c = sd_cfg("", "warn");
    check_systemd(&c, &r);
    CHECK(r.status == VG_OK || r.status == VG_WARN || r.status == VG_SKIP);
    CHECK(r.ncmds >= 1);
    CHECK_INT(r.cmds[0].kind, VG_CMD_RAN);
    CHECK_STR(r.cmds[0].text, "systemctl list-units --state=running,failed --plain --no-legend --no-pager");
}

void suite_svc(void)
{
    static svc_info v[4];
    memset(v, 0, sizeof v);
    const char *names[] = {"mysql.service", "logrotate.service", "dbus.service", "zzz.service"};
    for (int i = 0; i < 4; i++) {
        vg_strlcpy(v[i].name, names[i], sizeof v[i].name);
        v[i].mem_mb = -1;
        v[i].since_sec = -1;
    }
    /* Real `systemctl show` output: keys in systemd's order, not ours. */
    const char *show = "MainPID=1000\n"
                       "MemoryCurrent=135868416\n"
                       "Id=mysql.service\n"
                       "Description=MySQL Community Server\n"
                       "ActiveState=active\n"
                       "SubState=running\n"
                       "UnitFileState=enabled\n"
                       "StateChangeTimestampMonotonic=8925742\n"
                       "\n"
                       "MainPID=0\n"
                       "MemoryCurrent=[not set]\n"
                       "Id=logrotate.service\n"
                       "Description=Rotate log files\n"
                       "ActiveState=failed\n"
                       "SubState=failed\n"
                       "UnitFileState=static\n"
                       "Result=exit-code\n"
                       "ExecMainStatus=1\n"
                       "StateChangeTimestampMonotonic=0\n"
                       "\n"
                       "Id=dbus.service\n"
                       "MemoryCurrent=18446744073709551615\n"
                       "SubState=running\n"
                       "\n"
                       "Id=not-requested.service\n"
                       "MainPID=42\n";
    svc_parse_show(show, v, 4, 108.925742);
    CHECK_INT((int)v[0].pid, 1000);
    CHECK_NEAR(v[0].mem_mb, 129.57, 0.01);
    CHECK_STR(v[0].desc, "MySQL Community Server");
    CHECK_STR(v[0].file_state, "enabled");
    CHECK_NEAR(v[0].since_sec, 100.0, 1e-6);
    CHECK_STR(v[1].active, "failed");
    CHECK_STR(v[1].result, "exit-code");
    CHECK_INT(v[1].exit_status, 1);
    CHECK(v[1].mem_mb < 0);
    CHECK(v[1].since_sec < 0);
    CHECK(v[2].mem_mb < 0); /* UINT64_MAX = accounting off */
    CHECK_STR(v[2].sub, "running");
    CHECK_INT((int)v[3].pid, 0); /* untouched */

    v[0].group = SVC_YOURS;
    v[1].group = SVC_FAILED;
    v[2].group = SVC_SYSTEM;
    v[3].group = SVC_YOURS;
    vg_strlcpy(v[3].name, "Apache.service", sizeof v[3].name);
    svc_sort(v, 4);
    CHECK_STR(v[0].name, "Apache.service"); /* case-insensitive within a group */
    CHECK_STR(v[1].name, "mysql.service");
    CHECK_STR(v[2].name, "logrotate.service");
    CHECK_STR(v[3].name, "dbus.service");

    /* Live collection must succeed on a systemd machine and be grouped. */
    vg_systemd_cfg c = sd_cfg("", "warn");
    static svc_info live[SVC_MAX];
    char err[128] = "";
    int n = svc_collect(&c, live, SVC_MAX, err, sizeof err);
    CHECK(n >= 0 || err[0]);
    for (int i = 1; i < n; i++)
        CHECK(live[i - 1].group <= live[i].group);
}

void suite_cmd(void)
{
    char q[64];
    CHECK_STR(cmd_quote("/mnt/data", q, sizeof q), "/mnt/data");
    CHECK_STR(cmd_quote("/mnt/my disk", q, sizeof q), "'/mnt/my disk'");
    CHECK_STR(cmd_quote("it's", q, sizeof q), "'it'\\''s'");
    CHECK_STR(cmd_quote("", q, sizeof q), "''");
    CHECK_STR(cmd_quote("$(rm -rf /)", q, sizeof q), "'$(rm -rf /)'");
    CHECK_STR(cmd_quote("a;b", q, sizeof q), "'a;b'");
    CHECK_STR(cmd_quote("http://x:8080/a?b=1&c", q, sizeof q), "'http://x:8080/a?b=1&c'");
    char tiny[6];
    CHECK_STR(cmd_quote("abcdef", tiny, sizeof tiny), "");
    CHECK_STR(cmd_quote("a b c", tiny, sizeof tiny), "");
    CHECK_STR(cmd_quote("a b", tiny, sizeof tiny), "'a b'");

    char a0[] = "curl", a1[] = "-w", a2[] = "%{http_code} %{time_total}", a3[] = "--url", a4[] = "https://x/";
    char *argv[] = {a0, a1, a2, a3, a4, NULL};
    char line[128];
    CHECK_INT(cmd_join(argv, line, sizeof line), 0);
    CHECK_STR(line, "curl -w '%{http_code} %{time_total}' --url https://x/");
    CHECK_INT(cmd_join(argv, line, 20), -1);
    CHECK_STR(line, "");

    vg_result r;
    vg_result_init(&r, VG_K_DISK, "/");
    cmd_add(&r, VG_CMD_SEE, "n1", "df -h %s", "/");
    cmd_add_ran(&r, "n2", argv);
    cmd_add(&r, VG_CMD_NEXT, "n3", "x");
    cmd_add(&r, VG_CMD_NEXT, "n4", "overflow");
    CHECK_INT(r.ncmds, VG_MAX_CMDS);
    CHECK_STR(r.cmds[0].text, "df -h /");
    CHECK_INT(r.cmds[1].kind, VG_CMD_RAN);
    CHECK_STR(r.cmds[2].note, "n3");

    /* A command that would be truncated is dropped, never shown cut off. */
    char longarg[VG_CMD_MAX + 10];
    memset(longarg, 'a', sizeof longarg - 1);
    longarg[sizeof longarg - 1] = '\0';
    vg_result_init(&r, VG_K_DISK, "/");
    cmd_add(&r, VG_CMD_SEE, "n", "ls %s", longarg);
    CHECK_INT(r.ncmds, 0);
    CHECK_STR(cmd_kind_str(VG_CMD_NEXT), "next");
}

void suite_explain(void)
{
    vg_result r;
    vg_disk_cfg d;
    memset(&d, 0, sizeof d);
    vg_strlcpy(d.path, "/mnt/my disk", sizeof d.path);
    vg_result_init(&r, VG_K_DISK, d.path);
    explain_disk(&d, &r);
    CHECK_INT(r.ncmds, 1);
    CHECK_STR(r.cmds[0].text, "df -h '/mnt/my disk'");
    CHECK_INT(r.cmds[0].kind, VG_CMD_SEE);

    vg_result_init(&r, VG_K_DISK, d.path);
    vg_result_add(&r, VG_CRIT, "not a mount point (drive not mounted?)");
    explain_disk(&d, &r);
    CHECK_INT(r.ncmds, 3);
    CHECK_STR(r.cmds[1].text, "lsblk -f");
    CHECK_STR(r.cmds[2].text, "findmnt --fstab '/mnt/my disk'");

    vg_result_init(&r, VG_K_DISK, d.path);
    vg_result_add(&r, VG_WARN, "85%% used (warn 80%%)");
    explain_disk(&d, &r);
    CHECK_CONTAINS(r.cmds[1].text, "du -xh -d 1 '/mnt/my disk'");

    vg_result_init(&r, VG_K_HOST, "host");
    vg_result_add(&r, VG_WARN, "memory 85%% used (warn 80%%)");
    vg_result_add(&r, VG_CRIT, "cpu temp 91C (crit 90C)");
    explain_host(&r);
    CHECK_INT(r.ncmds, 3);
    CHECK_STR(r.cmds[1].text, "ps aux --sort=-%mem | head -n 6");
    CHECK_CONTAINS(r.cmds[2].text, "thermal_zone");
    vg_result_init(&r, VG_K_HOST, "host");
    vg_result_add(&r, VG_WARN, "cpu 91%% (warn 85%%)");
    explain_host(&r);
    CHECK_STR(r.cmds[1].text, "ps aux --sort=-%cpu | head -n 6");

    vg_docker_cfg dc;
    memset(&dc, 0, sizeof dc);
    vg_strlcpy(dc.container, "jellyfin", sizeof dc.container);
    vg_result_init(&r, VG_K_DOCKER, "jellyfin");
    vg_result_add(&r, VG_WARN, "/run/d.sock: permission denied (run as root or join the docker group)");
    explain_docker(&dc, "/run/d.sock", &r);
    CHECK_INT(r.ncmds, 3);
    CHECK_STR(r.cmds[0].text, "docker -H unix:///run/d.sock inspect --format '{{.State.Status}} restarts={{.RestartCount}}' jellyfin");
    CHECK_STR(r.cmds[1].text, "ls -l /run/d.sock");
    vg_result_init(&r, VG_K_DOCKER, "jellyfin");
    vg_result_add(&r, VG_CRIT, "exited (code 137)");
    explain_docker(&dc, "/run/d.sock", &r);
    CHECK_STR(r.cmds[1].text, "docker -H unix:///run/d.sock logs --tail 50 jellyfin");

    /* http:// is probed natively -> "see" curl; https:// already has "ran". */
    vg_http_cfg hc;
    memset(&hc, 0, sizeof hc);
    vg_strlcpy(hc.url, "http://127.0.0.1:8096/health", sizeof hc.url);
    vg_result_init(&r, VG_K_HTTP, "jf");
    explain_http(&hc, &r);
    CHECK_INT(r.ncmds, 1);
    CHECK_STR(r.cmds[0].text, "curl -sS -o /dev/null -w '%{http_code} %{time_total}s\\n' http://127.0.0.1:8096/health");
    vg_result_init(&r, VG_K_HTTP, "jf");
    r.cmds[0].kind = VG_CMD_RAN;
    r.ncmds = 1;
    vg_result_add(&r, VG_CRIT, "HTTP 502 (expected 200)");
    explain_http(&hc, &r);
    CHECK_INT(r.ncmds, 2);
    CHECK_INT(r.cmds[1].kind, VG_CMD_NEXT);

    vg_tcp_cfg tc;
    memset(&tc, 0, sizeof tc);
    vg_strlcpy(tc.host, "nas.lan", sizeof tc.host);
    tc.port = 445;
    vg_result_init(&r, VG_K_TCP, "smb");
    explain_tcp(&tc, &r);
    CHECK_STR(r.cmds[0].text, "nc -zv -w 2 nas.lan 445");

    vg_smart_cfg sc;
    memset(&sc, 0, sizeof sc);
    vg_strlcpy(sc.device, "/dev/sda", sizeof sc.device);
    vg_result_init(&r, VG_K_SMART, "/dev/sda");
    vg_result_add(&r, VG_SKIP, "smartctl not installed (apt install smartmontools)");
    explain_smart(&sc, &r);
    CHECK_STR(r.cmds[0].text, "command -v smartctl");
}

void suite_report_cmds(void)
{
    vg_result r[2];
    vg_result_init(&r[0], VG_K_DISK, "/");
    explain_disk(&(vg_disk_cfg){.path = "/"}, &r[0]);
    vg_result_init(&r[1], VG_K_SYSTEMD, "services");
    vg_systemd_cfg c = sd_cfg("", "warn");
    systemd_evaluate(&c, "nginx.service loaded failed failed nginx\n", 0, &r[1]);

    FILE *f = tmpfile();
    CHECK(f != NULL);
    if (!f)
        return;
    report_text(f, r, 2, "box", 1700000000, 0, 1);
    char *txt = slurp(f);
    CHECK_CONTAINS(txt, "        see  $ df -h /  # Avail shows usable space");
    CHECK_CONTAINS(txt, "        next $ journalctl -u nginx.service -b -n 50 --no-pager");
    CHECK_CONTAINS(txt, "[systemd]");
    CHECK_CONTAINS(txt, "1 failed: nginx.service");
    CHECK_CONTAINS(txt, "hide: --no-commands");
    free(txt);

    f = tmpfile();
    CHECK(f != NULL);
    if (!f)
        return;
    report_text(f, r, 2, "box", 1700000000, 0, 0);
    txt = slurp(f);
    CHECK(txt && strstr(txt, "df -h") == NULL && strstr(txt, "--no-commands") == NULL);
    free(txt);

    f = tmpfile();
    CHECK(f != NULL);
    if (!f)
        return;
    report_json(f, r, 2, "box", 1700000000);
    char *js = slurp(f);
    static json_tok toks[512];
    json_doc d;
    CHECK(js && json_parse(&d, js, strlen(js), toks, 512) > 0);
    if (js && json_parse(&d, js, strlen(js), toks, 512) > 0) {
        char s[VG_CMD_MAX];
        int i = json_path(&d, 0, "checks.1.commands.1.command");
        CHECK(i >= 0 && json_str(&d, i, s, sizeof s) == 0);
        CHECK_STR(s, "journalctl -u nginx.service -b -n 50 --no-pager");
        i = json_path(&d, 0, "checks.1.commands.0.kind");
        CHECK(i >= 0 && json_str(&d, i, s, sizeof s) == 0);
        CHECK_STR(s, "next");
        double nf = -1;
        i = json_path(&d, 0, "checks.1.details.failed");
        CHECK(i >= 0 && json_num(&d, i, &nf) == 0);
        CHECK_NEAR(nf, 1, 1e-9);
    }
    free(js);

    /* Config: [systemd] and show_commands. */
    static vg_config cfg;
    char err[256] = "";
    CHECK_INT(config_parse(&cfg, "[general]\nshow_commands = no\n[systemd]\nignore = a, b.timer\nlevel = crit\n",
                           "t", err, sizeof err), 0);
    CHECK_INT(cfg.show_commands, 0);
    CHECK_INT(cfg.systemd.enabled, 1);
    CHECK_STR(cfg.systemd.ignore, "a, b.timer");
    CHECK_STR(cfg.systemd.level, "crit");
    CHECK_INT(config_parse(&cfg, "", "t", err, sizeof err), 0);
    CHECK_INT(cfg.show_commands, -1);
    CHECK_STR(cfg.systemd.level, "warn");
    CHECK_INT(config_parse(&cfg, "[systemd]\nlevel = loud\n", "t", err, sizeof err), -1);
    CHECK_CONTAINS(err, "level must be warn or crit");
    CHECK_INT(config_parse(&cfg, "[systemd x]\n", "t", err, sizeof err), -1);
    CHECK_CONTAINS(err, "does not take a name");
}

void suite_guidance(void)
{
    char dir[256], path[320], err[128];
    static vg_config cfg;
    CHECK(tmpdir_new(dir, sizeof dir) != NULL);
    CHECK_INT(config_parse(&cfg, "[disk /data]\n", "t", err, sizeof err), 0);
    vg_strlcpy(cfg.state_dir, dir, sizeof cfg.state_dir);
    runner_state_path(&cfg, "history.tsv", path, sizeof path);
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    if (!f)
        return;
    fputs("100000\tdisk:/data\t0\t100\n143200\tdisk:/data\t0\t101\n"
          "180000\tdisk:/data\t2\t-1\n186000\tdisk:/data\t0\t102\n"
          "100000\tdocker:web\t0\t1\n100000\tdocker:reset\t0\t8\n"
          "50000\tdocker:old\t0\t0\n", f);
    fclose(f);

    vg_result r[6];
    vg_result_init(&r[0], VG_K_DISK, "/data");
    r[0].has_detail = 1;
    r[0].d.disk.free_gb = 4;
    r[0].metric = r[0].d.disk.used_gb = 102;
    explain_disk(&cfg.disks[0], &r[0]);
    CHECK_INT(r[0].ncmds, 1);
    vg_result_init(&r[1], VG_K_SMART, "/dev/sda");
    vg_result_add(&r[1], VG_SKIP, "no smartctl");
    vg_result_init(&r[2], VG_K_BACKUP, "nightly");
    vg_result_add(&r[2], VG_CRIT, "no backup files found");
    const char *names[] = {"web", "reset", "old"};
    const char *inspect = "{\"State\":{\"Running\":true,\"Status\":\"running\",\"StartedAt\":\"2026-01-01\"},"
                          "\"RestartCount\":2,\"Config\":{\"Image\":\"web:latest\",\"Env\":[\"PRIVATE=1\"]},"
                          "\"Mounts\":[{\"Source\":\"/app/data\",\"Destination\":\"/data\"}],"
                          "\"HostConfig\":{\"RestartPolicy\":{\"Name\":\"always\"}},"
                          "\"NetworkSettings\":{\"Ports\":{\"53/udp\":null,\"80/tcp\":["
                          "{\"HostIp\":\"127.0.0.1\",\"HostPort\":\"8000\"},"
                          "{\"HostIp\":\"::\",\"HostPort\":\"80\"}]}}}";
    for (int i = 0; i < 3; i++) {
        vg_result_init(&r[3+i], VG_K_DOCKER, names[i]);
        CHECK_INT(docker_eval_inspect(inspect, strlen(inspect), 3, &r[3+i]), 0);
    }
    runner_enrich(&cfg, r, 6, 186400);
    CHECK_INT(r[0].status, VG_WARN);
    CHECK_CONTAINS(r[0].msg, "projected full");
    CHECK_INT(r[0].ncmds, 2);
    CHECK_CONTAINS(report_first_cmd(&r[0])->text, "du -xh");
    CHECK_STR(r[0].change, "+2.0 GB used vs yesterday");
    CHECK_STR(r[3].change, "+1 restart vs yesterday");
    CHECK_STR(r[4].change, "");
    CHECK_STR(r[5].change, "");
    CHECK_STR(r[3].d.docker.image, "web:latest");
    CHECK_STR(r[3].d.docker.policy, "always");
    CHECK_STR(r[3].d.docker.started, "2026-01-01");
    CHECK_STR(r[3].d.docker.mounts, "/app/data -> /data");
    CHECK_STR(r[3].d.docker.ports, "127.0.0.1:8000 -> 80/tcp, [::]:80 -> 80/tcp");
    tmpdir_remove(dir);

    int order[6];
    report_order(r, 6, order);
    CHECK_INT(order[0], 2);
    CHECK_INT(order[1], 0);
    CHECK_INT(order[2], 1);
    CHECK_INT(order[3], 3);
    f = tmpfile();
    CHECK(f != NULL);
    if (!f)
        return;
    report_text(f, r, 6, "box", 186400, 0, -1);
    char *text = slurp(f);
    CHECK_CONTAINS(text, "1 crit  1 warn  1 skip  3 ok");
    CHECK_CONTAINS(text, "NEEDS ATTENTION");
    CHECK_CONTAINS(text, "NOT CHECKED");
    CHECK_CONTAINS(text, "4.0 GB free");
    CHECK_CONTAINS(text, "next $ sudo du");
    CHECK(text && !strstr(text, "df -h"));
    free(text);

    static tui_screen screen;
    line_t header[3];
    tui_header(header, 80, r, 6, "box", 1, 0);
    CHECK_CONTAINS(header[2].b, "1 crit  1 warn  1 skip  3 ok");
    tui_screen_reset(&screen, 80);
    tui_check_panel(&screen, &r[0], 1);
    CHECK_CONTAINS(screen.panel[1].b, "stop writes");
    CHECK_CONTAINS(screen.panel[2].b, "du -xh");
    tui_screen_reset(&screen, 32);
    tui_view_check(&screen, &r[0], 1);
    int full = 0, hidden = 1;
    for (int i = 0; i < screen.nbody; i++) {
        CHECK(screen.body[i].cols <= 32);
        full |= strstr(screen.body[i].b, "tail -n 10") != NULL;
    }
    CHECK(full);
    tui_screen_reset(&screen, 80);
    tui_view_check(&screen, &r[0], 0);
    for (int i = 0; i < screen.nbody; i++)
        if (strstr(screen.body[i].b, "$ "))
            hidden = 0;
    CHECK(hidden);

    f = tmpfile();
    CHECK(f != NULL);
    if (!f)
        return;
    report_json(f, &r[3], 1, "box", 186400);
    text = slurp(f);
    json_tok tokens[128];
    json_doc d;
    CHECK(text && json_parse(&d, text, strlen(text), tokens, 128) > 0);
    CHECK_CONTAINS(text, "\"restart_policy\":\"always\"");
    CHECK(text && !strstr(text, "PRIVATE"));
    free(text);
}
