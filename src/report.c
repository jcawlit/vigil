/* report.c — `vigil check` output, plain or --json. */
#include "report.h"
#include "cmd.h"
#include "explain.h"
#include "json.h"
#include "util.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define RULE_W 78

int report_use_color(int fd)
{
    const char *nc = getenv("NO_COLOR");
    const char *term = getenv("TERM");
    if (nc && nc[0])
        return 0;
    if (term && strcmp(term, "dumb") == 0)
        return 0;
    return isatty(fd);
}

const char *report_status_color(vg_status s)
{
    switch (s) {
    case VG_OK: return C_OK;
    case VG_WARN: return C_WARN;
    case VG_CRIT: return C_CRIT;
    case VG_SKIP: return C_SKIP;
    }
    return "";
}

static const char *const section_names[] = {"HOST", "DISKS", "DOCKER", "SERVICES", "BACKUPS", "SMART", "SYSTEMD"};

int report_section_index(vg_kind k)
{
    static const int idx[VG_K_COUNT] = {0, 1, 2, 3, 3, 4, 5, 6};
    return (unsigned)k < VG_K_COUNT ? idx[k] : 0;
}

const char *report_section(vg_kind k)
{
    return section_names[report_section_index(k)];
}

void report_gauge(char *buf, size_t len, double pct, int width)
{
    if (len < (size_t)width + 3) {
        if (len)
            buf[0] = '\0';
        return;
    }
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int fill = (int)lround(pct / 100.0 * width);
    buf[0] = '[';
    for (int i = 0; i < width; i++)
        buf[1 + i] = i < fill ? '#' : '.';
    buf[width + 1] = ']';
    buf[width + 2] = '\0';
}

void report_size(char *buf, size_t len, double gb)
{
    if (gb >= 1024)
        snprintf(buf, len, "%.2f TB", gb / 1024.0);
    else if (gb >= 1)
        snprintf(buf, len, "%.1f GB", gb);
    else if (gb * 1024.0 >= 10)
        snprintf(buf, len, "%.0f MB", gb * 1024.0);
    else
        snprintf(buf, len, "%.1f MB", gb * 1024.0);
}

static void detail_host(const vg_host_detail *h, char *b, size_t len, int compact)
{
    char cpu[16] = "--", up[32], tmp[24] = "", swp[24] = "";
    if (h->cpu_pct >= 0)
        snprintf(cpu, sizeof cpu, "%.0f%%", h->cpu_pct);
    if (h->temp_c >= 0)
        snprintf(tmp, sizeof tmp, "  %.0fC", h->temp_c);
    if (h->swap_pct >= 0)
        snprintf(swp, sizeof swp, "  swap %.0f%%", h->swap_pct);
    vg_fmt_duration(h->uptime_sec, up, sizeof up);
    if (compact) {
        snprintf(b, len, "cpu %s  mem %.0f%%%s  load5 %.2f%s  up %s", cpu, h->mem_pct, swp, h->load5, tmp, up);
        return;
    }
    snprintf(b, len, "cpu %s (%d CPUs)  mem %.0f%% %.1f/%.1f GB%s  load %.2f %.2f %.2f%s  up %s", cpu, h->ncpu, h->mem_pct,
             h->mem_used_gb, h->mem_total_gb, swp, h->load1, h->load5, h->load15, tmp, up);
}

static void detail_disk(const vg_disk_detail *d, char *b, size_t len)
{
    char g[24], used[24], tot[24], fr[24], fc[32] = "";
    report_gauge(g, sizeof g, d->pct, 10);
    report_size(used, sizeof used, d->used_gb);
    report_size(tot, sizeof tot, d->total_gb);
    report_size(fr, sizeof fr, d->free_gb);
    if (d->days_to_full > 365)
        snprintf(fc, sizeof fc, "  full >1y");
    else if (d->days_to_full >= 0)
        snprintf(fc, sizeof fc, "  full ~%.0fd", d->days_to_full);
    snprintf(b, len, "%s %3.0f%%  %s / %s  %s free%s", g, d->pct, used, tot, fr, fc);
}

static void detail_backup(const vg_backup_detail *k, char *b, size_t len)
{
    char sz[24], drop[24] = "", age[24];
    report_size(sz, sizeof sz, k->size_mb / 1024.0);
    if (k->age_hours < 48)
        snprintf(age, sizeof age, "%.1fh ago", k->age_hours);
    else
        snprintf(age, sizeof age, "%.0fd ago", k->age_hours / 24.0);
    if (k->prev_size_mb > 0)
        snprintf(drop, sizeof drop, "  %+.0f%% vs prev",
                 100.0 * (k->size_mb - k->prev_size_mb) / k->prev_size_mb);
    snprintf(b, len, "%s  %s  %s%s", k->newest, age, sz, drop);
}

void report_detail(const vg_result *r, char *b, size_t len)
{
    b[0] = '\0';
    if (!r->has_detail)
        return;
    switch (r->kind) {
    case VG_K_HOST: detail_host(&r->d.host, b, len, 0); break;
    case VG_K_DISK: detail_disk(&r->d.disk, b, len); break;
    case VG_K_DOCKER: {
        const vg_docker_detail *c = &r->d.docker;
        snprintf(b, len, "%s%s%s  %d restart%s", c->state, c->health[0] ? "  " : "", c->health, c->restarts,
                 c->restarts == 1 ? "" : "s");
        break;
    }
    case VG_K_HTTP: snprintf(b, len, "HTTP %d  %.0f ms", r->d.net.http_status, r->d.net.latency_ms); break;
    case VG_K_TCP: snprintf(b, len, "open  %.1f ms", r->d.net.latency_ms); break;
    case VG_K_BACKUP: detail_backup(&r->d.backup, b, len); break;
    case VG_K_SYSTEMD: {
        const vg_systemd_detail *s = &r->d.systemd;
        char ign[32] = "";
        if (s->nignored)
            snprintf(ign, sizeof ign, "  %d ignored", s->nignored);
        snprintf(b, len, "%d running (%d yours)%s%s", s->nrunning, s->nyours, s->nfailed ? "" : "  none failed", ign);
        break;
    }
    case VG_K_SMART: {
        const vg_smart_detail *s = &r->d.smart;
        char t[16] = "--";
        char realloc_count[24] = "--", pending[24] = "--";
        if (s->temp_c >= 0)
            snprintf(t, sizeof t, "%dC", s->temp_c);
        if (s->realloc >= 0)
            snprintf(realloc_count, sizeof realloc_count, "%ld", s->realloc);
        if (s->pending >= 0)
            snprintf(pending, sizeof pending, "%ld", s->pending);
        snprintf(b, len, "%s  %s  realloc %s  pending %s", s->health == 1 ? "PASSED" : "FAILED", t,
                 realloc_count, pending);
        break;
    }
    default: break;
    }
}

/* Keep the reason visible ahead of long rows in narrow terminals. */
void report_reading(const vg_result *r, char *b, size_t len)
{
    if (r->has_detail && r->kind == VG_K_DISK && r->msg[0]) {
        char fr[24];
        report_size(fr, sizeof fr, r->d.disk.free_gb);
        snprintf(b, len, "%s free  %s", fr, r->msg);
    } else if (r->msg[0]) {
        vg_strlcpy(b, r->msg, len);
    } else if (r->has_detail && r->kind == VG_K_HOST) {
        detail_host(&r->d.host, b, len, 1);
    } else {
        report_detail(r, b, len);
    }
}

static void rule(FILE *f, int color)
{
    fputs(color ? C_DIM : "", f);
    for (int i = 0; i < RULE_W; i++)
        fputs("\xe2\x94\x80", f); /* ─ */
    fputs(color ? C_RESET "\n" : "\n", f);
}

void report_cmds(FILE *f, const vg_result *r, int indent, int color)
{
    const char *dim = color ? C_DIM : "", *rs = color ? C_RESET : "";
    for (int i = 0; i < r->ncmds; i++) {
        const vg_cmd *c = &r->cmds[i];
        fprintf(f, "%*s%s%-4s $%s %s", indent, "", dim, cmd_kind_str(c->kind), rs, c->text);
        if (c->note)
            fprintf(f, "  %s# %s%s", dim, c->note, rs);
        fputc('\n', f);
    }
}

void report_order(const vg_result *r, int n, int *order)
{
    static const vg_status priority[] = {VG_CRIT, VG_WARN, VG_SKIP, VG_OK};
    int k = 0;
    for (size_t j = 0; j < VG_ARRAY_LEN(priority); j++)
        for (int i = 0; i < n; i++)
            if (r[i].status == priority[j])
                order[k++] = i;
}

const char *report_group(const vg_result *r)
{
    if (r->status == VG_SKIP)
        return "NOT CHECKED";
    return r->status == VG_OK ? report_section(r->kind) : "NEEDS ATTENTION";
}

void report_summary(char *buf, size_t len, const vg_result *r, int n)
{
    int count[4] = {0};
    for (int i = 0; i < n; i++)
        count[r[i].status]++;
    snprintf(buf, len, "%d crit  %d warn  %d skip  %d ok",
             count[VG_CRIT], count[VG_WARN], count[VG_SKIP], count[VG_OK]);
}

const vg_cmd *report_first_cmd(const vg_result *r)
{
    for (int i = 0; i < r->ncmds; i++)
        if (r->cmds[i].kind == VG_CMD_NEXT)
            return &r->cmds[i];
    if (r->status == VG_OK)
        for (int i = 0; i < r->ncmds; i++)
            if (r->cmds[i].kind == VG_CMD_SEE)
                return &r->cmds[i];
    return r->ncmds ? &r->cmds[0] : NULL;
}

void report_text(FILE *f, const vg_result *r, int n, const char *host, time_t now, int color, int show_cmds)
{
    char ts[32], detail[256], summary[96];
    const char *dim = color ? C_DIM : "", *rs = color ? C_RESET : "";
    int order[VG_MAX_RESULTS];
    report_order(r, n, order);
    report_summary(summary, sizeof summary, r, n);
    vg_fmt_clock(now, ts, sizeof ts);
    fprintf(f, "%svigil %s%s  %s  %s%s%s\n", color ? C_BOLD : "", VIGIL_VERSION, rs, host, dim, ts, rs);
    vg_status worst = (vg_status)vg_exit_code(r, n);
    fputs(summary, f);
    if (worst != VG_OK)
        fprintf(f, "    status %s%s%s", color ? report_status_color(worst) : "", vg_status_str(worst), rs);
    fputc('\n', f);
    rule(f, color);

    const char *last = "";
    int namew = 0;
    for (int j = 0; j < n; j++) {
        const vg_result *v = &r[order[j]];
        const char *group = report_group(v);
        if (strcmp(last, group)) {
            fprintf(f, "%s%s%s\n", dim, group, rs);
            last = group;
            namew = 0;
            for (int k = j; k < n && !strcmp(group, report_group(&r[order[k]])); k++) {
                int w = (int)strlen(r[order[k]].name);
                if (w > namew)
                    namew = w > 24 ? 24 : w;
            }
        }
        const char *sc = color ? report_status_color(v->status) : "";
        if (show_cmds > 0 && v->status == VG_OK)
            report_detail(v, detail, sizeof detail);
        else
            report_reading(v, detail, sizeof detail);
        fprintf(f, "  %s%-4s%s  %-*s  ", sc, vg_status_str(v->status), rs, namew, v->name);
        if (v->status != VG_OK)
            fprintf(f, "%s[%s]%s  ", dim, vg_kind_str(v->kind), rs);
        fprintf(f, "%s\n", detail);
        if (v->change[0])
            fprintf(f, "        %s\n", v->change);
        if (show_cmds > 0) {
            if (v->msg[0] && v->has_detail) {
                report_detail(v, detail, sizeof detail);
                fprintf(f, "        %s\n", detail);
            }
            if (v->kind == VG_K_DOCKER && v->has_detail) {
                const vg_docker_detail *c = &v->d.docker;
                if (c->image[0]) fprintf(f, "        image    %s\n", c->image);
                if (c->policy[0]) fprintf(f, "        restart  %s\n", c->policy);
                if (c->started[0]) fprintf(f, "        started  %s\n", c->started);
                if (c->ports[0]) fprintf(f, "        ports    %s\n", c->ports);
                if (c->mounts[0]) fprintf(f, "        mounts   %s\n", c->mounts);
            }
            fprintf(f, "        %s%s%s\n", dim, explain_insight(v), rs);
            report_cmds(f, v, 8, color);
        } else if (show_cmds < 0 && v->status != VG_OK) {
            const vg_cmd *c = report_first_cmd(v);
            if (c && c->kind == VG_CMD_NEXT) {
                fprintf(f, "        next $ %s\n", c->text);
                if (c->note)
                    fprintf(f, "               %s%s%s\n", dim, c->note, rs);
            }
        }
    }
    if (n == 0)
        fputs("  (no checks configured)\n", f);
    if (show_cmds && n > 0) {
        rule(f, color);
        fprintf(f, "%s%s%s\n", dim, show_cmds > 0
                ? "ran = executed by vigil  see = check by hand  next = investigate  (hide: --no-commands)"
                : "vigil top  explore a check     vigil --commands  learn the commands", rs);
    }
}

/* ---- JSON ---------------------------------------------------------------- */

static void jstr(FILE *f, const char *s)
{
    char buf[1024];
    json_escape(s, buf, sizeof buf);
    fprintf(f, "\"%s\"", buf);
}

static void jnum(FILE *f, double v)
{
    if (isfinite(v))
        fprintf(f, "%.10g", v);
    else
        fputs("null", f);
}

static void jkv(FILE *f, const char *k, double v, int last)
{
    fprintf(f, "\"%s\":", k);
    jnum(f, v);
    fputs(last ? "" : ",", f);
}

/* Optional metric: negative values mean "unknown" and render as null. */
static void jopt(FILE *f, const char *k, double v, int last)
{
    jkv(f, k, v < 0 ? NAN : v, last);
}

static void jdetails(FILE *f, const vg_result *r)
{
    fputs("{", f);
    switch (r->kind) {
    case VG_K_HOST: {
        const vg_host_detail *h = &r->d.host;
        jopt(f, "cpu_pct", h->cpu_pct, 0); jkv(f, "mem_pct", h->mem_pct, 0);
        jkv(f, "mem_used_gb", h->mem_used_gb, 0); jkv(f, "mem_total_gb", h->mem_total_gb, 0);
        jopt(f, "swap_pct", h->swap_pct, 0); jkv(f, "load1", h->load1, 0); jkv(f, "load5", h->load5, 0);
        jkv(f, "load15", h->load15, 0); jkv(f, "uptime_sec", h->uptime_sec, 0);
        jopt(f, "temp_c", h->temp_c, 0); jkv(f, "ncpu", h->ncpu, 1);
        break;
    }
    case VG_K_DISK: {
        const vg_disk_detail *d = &r->d.disk;
        jkv(f, "total_gb", d->total_gb, 0); jkv(f, "used_gb", d->used_gb, 0); jkv(f, "free_gb", d->free_gb, 0);
        jkv(f, "used_pct", d->pct, 0); jopt(f, "days_to_full", d->days_to_full, 1);
        break;
    }
    case VG_K_DOCKER: {
        const vg_docker_detail *c = &r->d.docker;
        fputs("\"state\":", f); jstr(f, c->state);
        fputs(",\"health\":", f); jstr(f, c->health);
        fprintf(f, ",\"running\":%s,\"oom_killed\":%s,", c->running ? "true" : "false",
                c->oom_killed ? "true" : "false");
        fputs("\"image\":", f); jstr(f, c->image);
        fputs(",\"restart_policy\":", f); jstr(f, c->policy);
        fputs(",\"started_at\":", f); jstr(f, c->started);
        fputs(",\"ports\":", f); jstr(f, c->ports);
        fputs(",\"mounts\":", f); jstr(f, c->mounts);
        fputc(',', f);
        jkv(f, "restarts", c->restarts, 0); jkv(f, "exit_code", c->exit_code, 1);
        break;
    }
    case VG_K_HTTP:
    case VG_K_TCP:
        if (r->kind == VG_K_HTTP)
            jkv(f, "http_status", r->d.net.http_status, 0);
        jkv(f, "latency_ms", r->d.net.latency_ms, 1);
        break;
    case VG_K_BACKUP: {
        const vg_backup_detail *b = &r->d.backup;
        fputs("\"newest\":", f); jstr(f, b->newest); fputc(',', f);
        jkv(f, "age_hours", b->age_hours, 0); jkv(f, "size_mb", b->size_mb, 0);
        jopt(f, "prev_size_mb", b->prev_size_mb, 0); jkv(f, "drop_pct", b->drop_pct, 0);
        jkv(f, "files", b->files, 1);
        break;
    }
    case VG_K_SYSTEMD:
        jkv(f, "running", r->d.systemd.nrunning, 0);
        jkv(f, "yours", r->d.systemd.nyours, 0);
        jkv(f, "failed", r->d.systemd.nfailed, 0);
        jkv(f, "ignored", r->d.systemd.nignored, 1);
        break;
    case VG_K_SMART: {
        const vg_smart_detail *s = &r->d.smart;
        fprintf(f, "\"passed\":%s,", s->health == 1 ? "true" : s->health == 0 ? "false" : "null");
        jopt(f, "temp_c", s->temp_c, 0); jopt(f, "reallocated", (double)s->realloc, 0);
        jopt(f, "pending", (double)s->pending, 1);
        break;
    }
    default: break;
    }
    fputs("}", f);
}

void report_json(FILE *f, const vg_result *r, int n, const char *host, time_t now)
{
    int code = vg_exit_code(r, n);
    fputs("{\"vigil\":\"" VIGIL_VERSION "\",\"host\":", f);
    jstr(f, host);
    fprintf(f, ",\"time\":%lld,\"status\":\"%s\",\"exit_code\":%d,\"checks\":[", (long long)now,
            vg_status_str((vg_status)code), code);
    for (int i = 0; i < n; i++) {
        fprintf(f, "%s\n  {\"kind\":\"%s\",\"name\":", i ? "," : "", vg_kind_str(r[i].kind));
        jstr(f, r[i].name);
        fprintf(f, ",\"status\":\"%s\",\"message\":", vg_status_str(r[i].status));
        jstr(f, r[i].msg);
        if (r[i].change[0]) {
            fputs(",\"change\":", f);
            jstr(f, r[i].change);
        }
        fputs(",\"uptime_pct\":", f);
        if (r[i].uptime_pct >= 0)
            jnum(f, r[i].uptime_pct);
        else
            fputs("null", f);
        fputs(",\"details\":", f);
        if (r[i].has_detail)
            jdetails(f, &r[i]);
        else
            fputs("null", f);
        fputs(",\"commands\":[", f);
        for (int c = 0; c < r[i].ncmds; c++) {
            fprintf(f, "%s{\"kind\":\"%s\",\"command\":", c ? "," : "", cmd_kind_str(r[i].cmds[c].kind));
            jstr(f, r[i].cmds[c].text);
            fputs(",\"note\":", f);
            jstr(f, r[i].cmds[c].note ? r[i].cmds[c].note : "");
            fputc('}', f);
        }
        fputs("]}", f);
    }
    fputs("\n]}\n", f);
}
