/* check_systemd.c — running services and failed units. */
#include "check_systemd.h"
#include "cmd.h"
#include "exec.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Distro services almost nobody manages by hand. Matched against the unit name
 * without ".service"; a trailing '*' matches any suffix. */
static const char *const k_system[] = {
    "systemd-*", "dbus", "dbus-broker", "polkit", "accounts-daemon", "acpid", "apport", "atd", "auditd",
    "avahi-daemon", "bluetooth", "colord", "containerd", "cups", "cups-browsed", "fwupd", "gdm", "gdm3",
    "getty@*", "serial-getty@*", "user@*", "irqbalance", "iscsid", "kerneloops", "lightdm", "lvm2-*",
    "ModemManager", "multipathd", "NetworkManager", "networkd-dispatcher", "packagekit", "power-profiles-daemon",
    "rsyslog", "rtkit-daemon", "sddm", "snapd", "snap.canonical-livepatch.*", "switcheroo-control", "thermald",
    "udisks2", "unattended-upgrades", "upower", "whoopsie", "wpa_supplicant", "chronyd", "ntp", "haveged",
    "qemu-guest-agent", "open-vm-tools", "vgauth", "cloud-init*", "setroubleshootd", "firewalld", "tuned",
    "gssproxy", "rpcbind", "nfs-*", "blk-availability", "plymouth*", "console-setup", "keyboard-setup",
    "kmod-static-nodes", "dm-event", "mdmonitor", "smartd", "anacron", "geoclue", "fprintd", "rngd",
};

int systemd_in_list(const char *list, const char *unit)
{
    const char *p = list;
    size_t ulen = strlen(unit);
    while (*p) {
        while (*p == ',' || *p == ' ' || *p == '\t')
            p++;
        size_t n = strcspn(p, ", \t");
        if (n == 0)
            break;
        if (n == ulen && strncmp(p, unit, n) == 0)
            return 1;
        /* "nginx" also matches "nginx.service" */
        if (!memchr(p, '.', n) && ulen == n + 8 && strncmp(p, unit, n) == 0 &&
            strcmp(unit + n, ".service") == 0)
            return 1;
        p += n;
    }
    return 0;
}

int systemd_is_system(const vg_systemd_cfg *c, const char *unit)
{
    if (systemd_in_list(c->watch, unit))
        return 0;
    if (systemd_in_list(c->ignore, unit))
        return 1;
    char base[VG_NAME_MAX];
    vg_strlcpy(base, unit, sizeof base);
    size_t n = strlen(base);
    if (n > 8 && strcmp(base + n - 8, ".service") == 0)
        base[n - 8] = '\0';
    for (size_t i = 0; i < VG_ARRAY_LEN(k_system); i++) {
        const char *pat = k_system[i];
        size_t pl = strlen(pat);
        if (pl && pat[pl - 1] == '*' ? strncmp(base, pat, pl - 1) == 0 : strcmp(base, pat) == 0)
            return 1;
    }
    return 0;
}

/* Copy the next whitespace-delimited word of [*p, end) into out. */
static int next_word(const char **p, const char *end, char *out, size_t cap)
{
    const char *s = *p;
    while (s < end && (*s == ' ' || *s == '\t'))
        s++;
    size_t w = 0;
    while (s + w < end && s[w] != ' ' && s[w] != '\t')
        w++;
    *p = s + w;
    if (w == 0 || w >= cap)
        return -1;
    memcpy(out, s, w);
    out[w] = '\0';
    return 0;
}

int systemd_parse_units(const char *text, sd_unit *out, int max)
{
    int n = 0;
    const char *line = text;
    while (line && *line && n < max) {
        const char *nl = strchr(line, '\n');
        const char *p = line, *end = nl ? nl : line + strlen(line);
        line = nl ? nl + 1 : NULL;
        while (p < end && (*p == ' ' || *p == '\t'))
            p++;
        if (end - p >= 3 && memcmp(p, "\xe2\x97\x8f", 3) == 0) /* ● bullet on some versions */
            p += 3;
        sd_unit *u = &out[n];
        char load[24];
        if (next_word(&p, end, u->name, sizeof u->name) != 0 || !strchr(u->name, '.'))
            continue; /* unit names always contain a '.' */
        if (next_word(&p, end, load, sizeof load) != 0 || next_word(&p, end, u->active, sizeof u->active) != 0 ||
            next_word(&p, end, u->sub, sizeof u->sub) != 0)
            continue;
        n++;
    }
    return n;
}

static int is_running_service(const sd_unit *u)
{
    size_t n = strlen(u->name);
    return n > 8 && strcmp(u->name + n - 8, ".service") == 0 && strcmp(u->sub, "running") == 0;
}

/* Append ", name" to a message list; keeps whatever fits. */
static void list_add(char *list, size_t cap, const char *name)
{
    size_t used = strlen(list);
    int w = snprintf(list + used, cap - used, "%s%s", used ? ", " : "", name);
    if (w < 0 || (size_t)w >= cap - used)
        list[used] = '\0';
}

/* Each watch entry that is not running (and not already reported as failed). */
static void check_watched(const vg_systemd_cfg *c, const sd_unit *u, int n, char *missing, size_t cap, int *count)
{
    const char *p = c->watch;
    while (*p) {
        while (*p == ',' || *p == ' ' || *p == '\t')
            p++;
        size_t len = strcspn(p, ", \t");
        if (len == 0)
            break;
        char want[VG_NAME_MAX];
        snprintf(want, sizeof want, "%.*s", (int)(len < sizeof want ? len : sizeof want - 1), p);
        int seen = 0;
        for (int i = 0; i < n && !seen; i++)
            seen = systemd_in_list(want, u[i].name) &&
                   (is_running_service(&u[i]) || strcmp(u[i].active, "failed") == 0);
        if (!seen) {
            list_add(missing, cap, want);
            (*count)++;
        }
        p += len;
    }
}

void systemd_evaluate(const vg_systemd_cfg *c, const char *output, int exit_status, vg_result *r)
{
    if (exit_status == 127) {
        vg_result_add(r, VG_SKIP, "systemctl not found");
        cmd_add(r, VG_CMD_NEXT, "Check which program started the system", "ps -p 1 -o comm=");
        return;
    }
    if (exit_status != 0) {
        size_t n = strcspn(output, "\n");
        vg_result_add(r, VG_SKIP, "systemctl exit %d%s%.*s", exit_status, n ? ": " : "", (int)(n > 120 ? 120 : n),
                      output);
        cmd_add(r, VG_CMD_NEXT, "Check whether PID 1 is systemd", "ps -p 1 -o comm=");
        return;
    }
    static sd_unit units[SYSTEMD_MAX_UNITS];
    int n = systemd_parse_units(output, units, SYSTEMD_MAX_UNITS);
    vg_systemd_detail *d = &r->d.systemd;
    char failed[VG_MSG_MAX] = "", missing[VG_MSG_MAX] = "";
    int first_failed = -1, nmissing = 0;
    for (int i = 0; i < n; i++) {
        if (is_running_service(&units[i])) {
            d->nrunning++;
            d->nyours += !systemd_is_system(c, units[i].name);
        } else if (strcmp(units[i].active, "failed") == 0) {
            if (systemd_in_list(c->ignore, units[i].name)) {
                d->nignored++;
                continue;
            }
            if (first_failed < 0)
                first_failed = i;
            d->nfailed++;
            list_add(failed, sizeof failed, units[i].name);
        }
    }
    check_watched(c, units, n, missing, sizeof missing, &nmissing);
    r->has_detail = 1;
    r->metric = d->nfailed + nmissing;
    vg_status st = strcmp(c->level, "crit") == 0 ? VG_CRIT : VG_WARN;
    if (d->nfailed > 0)
        vg_result_add(r, st, "%d failed: %s", d->nfailed, failed);
    if (nmissing > 0)
        vg_result_add(r, st, "not running: %s", missing);
    if (d->nfailed > 0 || nmissing > 0) {
        char q[(VG_NAME_MAX + 8) * 4 + 8], name[VG_NAME_MAX + 8];
        if (first_failed >= 0)
            vg_strlcpy(name, units[first_failed].name, sizeof name);
        else {
            size_t len = strcspn(missing, ",");
            snprintf(name, sizeof name, "%.*s%s", (int)len, missing, memchr(missing, '.', len) ? "" : ".service");
        }
        cmd_quote(name, q, sizeof q);
        cmd_add(r, VG_CMD_NEXT, "Read Active and the last exit status", "systemctl status %s", q);
        cmd_add(r, VG_CMD_NEXT, "-u selects the unit and -b limits logs to this boot",
                "journalctl -u %s -b -n 50 --no-pager", q);
    } else {
        cmd_add(r, VG_CMD_SEE, "just the running services", "systemctl list-units --type=service --state=running");
    }
}

void check_systemd(const vg_systemd_cfg *c, vg_result *r)
{
    vg_result_init(r, VG_K_SYSTEMD, "services");
    char a0[] = "systemctl", a1[] = "list-units", a2[] = "--state=running,failed", a3[] = "--plain",
         a4[] = "--no-legend", a5[] = "--no-pager";
    char *argv[] = {a0, a1, a2, a3, a4, a5, NULL};
    cmd_add_ran(r, "running and failed units, one per line", argv);

    char *out = malloc(SYSTEMD_OUT_MAX); /* owned here */
    if (!out) {
        vg_result_add(r, VG_WARN, "out of memory");
        return;
    }
    int status = 0;
    int rc = vg_run(argv, c->timeout_ms, out, SYSTEMD_OUT_MAX, &status);
    if (rc == VG_RUN_TIMEOUT)
        vg_result_add(r, VG_WARN, "systemctl timed out after %d ms", c->timeout_ms);
    else if (rc != VG_RUN_OK)
        vg_result_add(r, VG_WARN, "could not run systemctl");
    else
        systemd_evaluate(c, out, status, r);
    free(out);
}
