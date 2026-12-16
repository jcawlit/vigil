/* explain.c — the shell commands shown under each check. */
#include "explain.h"
#include "cmd.h"

#include <stdio.h>
#include <string.h>

/* Quoted copies of config values are at most 4x + 2 their raw length. */
#define QMAX (VG_PATH_MAX * 4 + 8)

static int bad(const vg_result *r)
{
    return r->status == VG_WARN || r->status == VG_CRIT;
}

static int has_ran(const vg_result *r)
{
    for (int i = 0; i < r->ncmds; i++)
        if (r->cmds[i].kind == VG_CMD_RAN)
            return 1;
    return 0;
}

/* "cpu 91% (warn 85%)" is a usage problem; "cpu temp 91C" is not. */
static int cpu_usage_msg(const char *msg)
{
    for (const char *p = strstr(msg, "cpu "); p; p = strstr(p + 1, "cpu "))
        if (p[4] >= '0' && p[4] <= '9')
            return 1;
    return 0;
}

/* A single interpretation to go with the selected reading. */
const char *explain_insight(const vg_result *r)
{
    if (r->status == VG_SKIP)
        return "Vigil could not verify this check. Its health is unknown.";
    switch (r->kind) {
    case VG_K_HOST:
        if (strstr(r->msg, "memory") || strstr(r->msg, "swap"))
            return "Low available RAM can force programs to wait for disk I/O.";
        if (strstr(r->msg, "load5"))
            return "Load includes tasks waiting for I/O. Compare it with CPU usage.";
        if (cpu_usage_msg(r->msg))
            return "A brief spike is common. Check whether the same process stays busy.";
        if (strstr(r->msg, "temp"))
            return "Sustained heat can cause the processor to slow down.";
        return "Compare load with the CPU count. High load can include waits for I/O.";
    case VG_K_DISK:
        if (!r->has_detail)
            return strstr(r->msg, "mount point") ? "Writes here may land on the parent filesystem instead."
                                                 : "Verify the path and mount before writing to this disk.";
        return bad(r) ? "A full filesystem can stop writes, including logs and backups."
                      : "Reserved space can make less room available to ordinary users.";
    case VG_K_SYSTEMD:
        if (r->has_detail && r->d.systemd.nfailed)
            return "Check the first error in the unit log before trying a restart.";
        return bad(r) ? "A watched service can be stopped even if no unit failed."
                      : "Running describes now. Enabled describes startup configuration.";
    case VG_K_DOCKER:
        if (!r->has_detail)
            return "Check access to the Docker daemon and the container name.";
        if (r->d.docker.oom_killed)
            return "The container ran out of memory. Check its limit and host RAM.";
        if (!r->d.docker.running)
            return "Check the exit code and the last log entries before it stopped.";
        if (r->d.docker.restarts)
            return "Restarts are cumulative. A rising count suggests repeated exits.";
        return "A running process alone does not confirm the app responds.";
    case VG_K_HTTP:
        return r->has_detail ? "An HTTP response means the server answered. Check its status code."
                             : "Check the address and connection before investigating the app.";
    case VG_K_TCP:
        return "An open port confirms a connection. The app may still return errors.";
    case VG_K_BACKUP:
        if (!r->has_detail)
            return "Vigil needs a readable backup file to check freshness.";
        return bad(r) ? "A recent, complete restore point may be missing. Check the last job."
                      : "Age and size are clues. A test restore verifies the backup.";
    case VG_K_SMART:
        return bad(r) ? "Verify your backups before investigating drive problems."
                      : "Watch for changes in error counts even when health passes.";
    default: return "";
    }
}

void explain_host(vg_result *r)
{
    cmd_add(r, VG_CMD_SEE, "Load averages cover 1, 5 and 15 minutes", "top -bn1 | head -n 5");
    if (!bad(r))
        return;
    if (strstr(r->msg, "memory"))
        cmd_add(r, VG_CMD_NEXT, "Read RSS for resident memory and %MEM for its share of RAM", "ps aux --sort=-%%mem | head -n 6");
    if (cpu_usage_msg(r->msg) || strstr(r->msg, "load5"))
        cmd_add(r, VG_CMD_NEXT, "%CPU averages usage over each process lifetime", "ps aux --sort=-%%cpu | head -n 6");
    if (strstr(r->msg, "swap"))
        cmd_add(r, VG_CMD_NEXT, "Check available RAM alongside swap in use", "free -h");
    if (strstr(r->msg, "temp"))
        cmd_add(r, VG_CMD_NEXT, "raw sensor readings, in thousandths of a degree C",
                "cat /sys/class/thermal/thermal_zone*/temp");
}

void explain_disk(const vg_disk_cfg *c, vg_result *r)
{
    char q[QMAX];
    cmd_quote(c->path, q, sizeof q);
    cmd_add(r, VG_CMD_SEE, "Avail shows usable space and Use% shows how full it is", "df -h %s", q);
    if (!bad(r))
        return;
    if (strstr(r->msg, "not a mount point")) {
        cmd_add(r, VG_CMD_NEXT, "drives and partitions, and where each is mounted", "lsblk -f");
        cmd_add(r, VG_CMD_NEXT, "how /etc/fstab says it should be mounted", "findmnt --fstab %s", q);
    } else if (strstr(r->msg, "not available")) {
        cmd_add(r, VG_CMD_NEXT, "does the path exist, and who owns it", "ls -ld %s", q);
    } else {
        cmd_add(r, VG_CMD_NEXT, "-x stays on this disk, -d 1 lists one level. Largest entries come last",
                "sudo du -xh -d 1 %s | sort -h | tail -n 10", q);
    }
}

void explain_docker(const vg_docker_cfg *c, const char *sock_path, vg_result *r)
{
    char q[QMAX], qs[QMAX], cli[QMAX + 32] = "docker";
    cmd_quote(c->container, q, sizeof q);
    cmd_quote(sock_path, qs, sizeof qs);
    if (strcmp(sock_path, "/var/run/docker.sock"))
        snprintf(cli, sizeof cli, "docker -H unix://%s", qs);
    cmd_add(r, VG_CMD_SEE, "Compare the current state with the total restart count",
            "%s inspect --format '{{.State.Status}} restarts={{.RestartCount}}' %s", cli, q);
    if (!bad(r)) {
        cmd_add(r, VG_CMD_SEE, "Check current CPU and memory use with a single sample",
                "%s stats --no-stream %s", cli, q);
        cmd_add(r, VG_CMD_SEE, "Read the last 50 lines of application output", "%s logs --tail 50 %s", cli, q);
        return;
    }
    if (strstr(r->msg, "permission denied")) {
        cmd_add(r, VG_CMD_NEXT, "who may use the Docker socket", "ls -l %s", qs);
        cmd_add(r, VG_CMD_NEXT, "Compare your groups with the socket group", "id -nG");
    } else if (strstr(r->msg, "is docker running")) {
        cmd_add(r, VG_CMD_NEXT, "is the Docker daemon running", "systemctl status docker");
    } else if (strstr(r->msg, "not found")) {
        cmd_add(r, VG_CMD_NEXT, "every container and its exact name", "%s ps -a", cli);
    } else {
        cmd_add(r, VG_CMD_NEXT, "Look for the first error before each exit", "%s logs --tail 50 %s", cli, q);
    }
}

void explain_http(const vg_http_cfg *c, vg_result *r)
{
    char q[QMAX];
    cmd_quote(c->url, q, sizeof q);
    if (!has_ran(r))
        cmd_add(r, VG_CMD_SEE, "Read the HTTP status first, then the elapsed seconds",
                "curl -sS -o /dev/null -w '%%{http_code} %%{time_total}s\\n' %s", q);
    if (bad(r))
        cmd_add(r, VG_CMD_NEXT, "Look for connection errors or an unexpected response header", "curl -sSv -o /dev/null %s", q);
}

void explain_tcp(const vg_tcp_cfg *c, vg_result *r)
{
    char q[QMAX];
    cmd_quote(c->host, q, sizeof q);
    cmd_add(r, VG_CMD_SEE, "-z tests a connection without sending application data",
            "nc -zv -w %d %s %d", c->timeout_ms ? (c->timeout_ms + 999) / 1000 : 2, q, c->port);
    if (bad(r))
        cmd_add(r, VG_CMD_NEXT, "On the server, check the listening address and process",
                "sudo ss -ltnp 'sport = :%d'", c->port);
}

void explain_backup(const vg_backup_cfg *c, vg_result *r)
{
    char q[QMAX];
    cmd_quote(c->path, q, sizeof q);
    cmd_add(r, VG_CMD_SEE, "-t lists newest first. Check the size and modification time", "ls -lht %s | head -n 5", q);
    if (!bad(r))
        return;
    if (!r->has_detail && !strstr(r->msg, "no backup files")) {
        cmd_add(r, VG_CMD_NEXT, "Check which path component is missing or inaccessible", "namei -l %s", q);
        return;
    }
    cmd_add(r, VG_CMD_NEXT, "Check LAST and NEXT for your backup timer", "systemctl list-timers --all");
    cmd_add(r, VG_CMD_NEXT, "Check your schedule if you use cron", "crontab -l");
}

void explain_smart(const vg_smart_cfg *c, vg_result *r)
{
    char q[QMAX];
    cmd_quote(c->device, q, sizeof q);
    if (strstr(r->msg, "not installed")) {
        cmd_add(r, VG_CMD_NEXT, "Check whether smartctl is on your PATH", "command -v smartctl");
        return;
    }
    if (bad(r) || r->status == VG_SKIP)
        cmd_add(r, VG_CMD_NEXT, "Check the error and self-test logs for recent failures", "sudo smartctl -a %s", q);
}
