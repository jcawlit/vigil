/* explain.c — the shell commands shown under each check. */
#include "explain.h"
#include "cmd.h"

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

void explain_host(vg_result *r)
{
    cmd_add(r, VG_CMD_SEE, "load, CPU, memory and swap in one screen", "top -bn1 | head -n 5");
    if (!bad(r))
        return;
    if (strstr(r->msg, "memory"))
        cmd_add(r, VG_CMD_NEXT, "processes using the most memory", "ps aux --sort=-%%mem | head -n 6");
    if (cpu_usage_msg(r->msg) || strstr(r->msg, "load5"))
        cmd_add(r, VG_CMD_NEXT, "processes using the most CPU", "ps aux --sort=-%%cpu | head -n 6");
    if (strstr(r->msg, "swap"))
        cmd_add(r, VG_CMD_NEXT, "memory and swap totals", "free -h");
    if (strstr(r->msg, "temp"))
        cmd_add(r, VG_CMD_NEXT, "raw sensor readings, in thousandths of a degree C",
                "cat /sys/class/thermal/thermal_zone*/temp");
}

void explain_disk(const vg_disk_cfg *c, vg_result *r)
{
    char q[QMAX];
    cmd_quote(c->path, q, sizeof q);
    cmd_add(r, VG_CMD_SEE, "size, used and free space of this filesystem", "df -h %s", q);
    if (!bad(r))
        return;
    if (strstr(r->msg, "not a mount point")) {
        cmd_add(r, VG_CMD_NEXT, "drives and partitions, and where each is mounted", "lsblk -f");
        cmd_add(r, VG_CMD_NEXT, "how /etc/fstab says it should be mounted", "findmnt --fstab %s", q);
    } else if (strstr(r->msg, "not available")) {
        cmd_add(r, VG_CMD_NEXT, "does the path exist, and who owns it", "ls -ld %s", q);
    } else {
        cmd_add(r, VG_CMD_NEXT, "biggest directories on this filesystem",
                "sudo du -xh -d 1 %s 2>/dev/null | sort -h | tail -n 10", q);
    }
}

void explain_docker(const vg_docker_cfg *c, const char *sock_path, vg_result *r)
{
    char q[QMAX], qs[QMAX];
    cmd_quote(c->container, q, sizeof q);
    cmd_add(r, VG_CMD_SEE, "the state fields vigil reads from the Docker API",
            "docker inspect --format '{{.State.Status}} restarts={{.RestartCount}}' %s", q);
    if (!bad(r))
        return;
    if (strstr(r->msg, "permission denied")) {
        cmd_add(r, VG_CMD_NEXT, "who may use the Docker socket", "ls -l %s", cmd_quote(sock_path, qs, sizeof qs));
        cmd_add(r, VG_CMD_NEXT, "join that group (root-equivalent; log in again after)",
                "sudo usermod -aG docker \"$USER\"");
    } else if (strstr(r->msg, "is docker running")) {
        cmd_add(r, VG_CMD_NEXT, "is the Docker daemon running", "systemctl status docker");
    } else if (strstr(r->msg, "not found")) {
        cmd_add(r, VG_CMD_NEXT, "every container and its exact name", "docker ps -a");
    } else {
        cmd_add(r, VG_CMD_NEXT, "its last 50 log lines", "docker logs --tail 50 %s", q);
    }
}

void explain_http(const vg_http_cfg *c, vg_result *r)
{
    char q[QMAX];
    cmd_quote(c->url, q, sizeof q);
    if (!has_ran(r))
        cmd_add(r, VG_CMD_SEE, "status code and seconds taken, like vigil's probe",
                "curl -sS -o /dev/null -w '%%{http_code} %%{time_total}s\\n' %s", q);
    if (bad(r))
        cmd_add(r, VG_CMD_NEXT, "the whole exchange: connect, TLS, headers", "curl -sSv -o /dev/null %s", q);
}

void explain_tcp(const vg_tcp_cfg *c, vg_result *r)
{
    char q[QMAX];
    cmd_quote(c->host, q, sizeof q);
    cmd_add(r, VG_CMD_SEE, "can a TCP connection be opened", "nc -zv -w 2 %s %d", q, c->port);
    if (bad(r))
        cmd_add(r, VG_CMD_NEXT, "what is listening on this machine (sudo adds process names)",
                "sudo ss -ltnp");
}

void explain_backup(const vg_backup_cfg *c, vg_result *r)
{
    char q[QMAX];
    cmd_quote(c->path, q, sizeof q);
    cmd_add(r, VG_CMD_SEE, "newest files first, with sizes", "ls -lht %s | head -n 5", q);
    if (!bad(r))
        return;
    cmd_add(r, VG_CMD_NEXT, "when scheduled jobs last ran and run next", "systemctl list-timers --all");
    cmd_add(r, VG_CMD_NEXT, "root's cron jobs", "sudo crontab -l");
}

void explain_smart(const vg_smart_cfg *c, vg_result *r)
{
    char q[QMAX];
    cmd_quote(c->device, q, sizeof q);
    if (strstr(r->msg, "not installed")) {
        cmd_add(r, VG_CMD_NEXT, "install the SMART tools", "sudo apt install smartmontools");
        return;
    }
    if (bad(r) || r->status == VG_SKIP)
        cmd_add(r, VG_CMD_NEXT, "full report: attributes, error log, self-tests", "sudo smartctl -a %s", q);
}
