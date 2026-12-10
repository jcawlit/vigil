/* report.c — `vigil check` output, plain or --json. */
#include "report.h"
#include "cmd.h"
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

static void detail_host(const vg_host_detail *h, char *b, size_t len)
{
    char cpu[16] = "--", up[32], tmp[24] = "", swp[24] = "";
    if (h->cpu_pct >= 0)
        snprintf(cpu, sizeof cpu, "%.0f%%", h->cpu_pct);
    if (h->temp_c >= 0)
        snprintf(tmp, sizeof tmp, "  %.0fC", h->temp_c);
    if (h->swap_pct >= 0)
        snprintf(swp, sizeof swp, "  swap %.0f%%", h->swap_pct);
    vg_fmt_duration(h->uptime_sec, up, sizeof up);
    snprintf(b, len, "cpu %s  mem %.0f%% %.1f/%.1f GB%s  load %.2f %.2f %.2f%s  up %s", cpu, h->mem_pct,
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
    case VG_K_HOST: detail_host(&r->d.host, b, len); break;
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
        if (s->temp_c >= 0)
            snprintf(t, sizeof t, "%dC", s->temp_c);
        snprintf(b, len, "%s  %s  realloc %ld  pending %ld", s->health == 1 ? "PASSED" : "FAILED", t,
                 s->realloc < 0 ? 0 : s->realloc, s->pending < 0 ? 0 : s->pending);
        break;
    }
    default: break;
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

void report_text(FILE *f, const vg_result *r, int n, const char *host, time_t now, int color, int show_cmds)
{
    char ts[32], detail[256];
    int namew = 8, counts[4] = {0};
    for (int i = 0; i < n; i++) {
        int l = (int)strlen(r[i].name);
        if (l > namew)
            namew = l > 24 ? 24 : l;
        counts[r[i].status]++;
    }
    vg_fmt_clock(now, ts, sizeof ts);
    fprintf(f, "%svigil %s%s  %s  %s%s%s\n", color ? C_BOLD : "", VIGIL_VERSION, color ? C_RESET : "", host,
            color ? C_DIM : "", ts, color ? C_RESET : "");
    rule(f, color);

    int last_section = -1;
    for (int i = 0; i < n; i++) {
        int sec = report_section_index(r[i].kind);
        if (sec != last_section) {
            fprintf(f, "%s%s%s\n", color ? C_DIM : "", report_section(r[i].kind), color ? C_RESET : "");
            last_section = sec;
        }
        const char *sc = color ? report_status_color(r[i].status) : "";
        const char *rs = color ? C_RESET : "";
        report_detail(&r[i], detail, sizeof detail);
        fprintf(f, "  %s%-4s%s  %-*.*s  %s", sc, vg_status_str(r[i].status), rs, namew, namew, r[i].name, detail);
        if (r[i].msg[0])
            fprintf(f, "%s%s%s%s", detail[0] ? "  " : "", sc, r[i].msg, rs);
        fputc('\n', f);
        if (show_cmds)
            report_cmds(f, &r[i], 8, color);
    }
    if (n == 0)
        fputs("  (no checks configured)\n", f);
    rule(f, color);
    vg_status worst = (vg_status)vg_exit_code(r, n);
    fprintf(f, "%d checks  %d ok  %d warn  %d crit  %d skip    status %s%s%s\n", n, counts[VG_OK],
            counts[VG_WARN], counts[VG_CRIT], counts[VG_SKIP], color ? report_status_color(worst) : "",
            vg_status_str(worst), color ? C_RESET : "");
    if (show_cmds && n > 0)
        fprintf(f, "%sran = vigil executed it  see = same data by hand  next = dig into a problem  "
                   "(hide: --no-commands)%s\n", color ? C_DIM : "", color ? C_RESET : "");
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
