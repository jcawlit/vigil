/* tui_views.c — row rendering, alert log, and the open-section views. */
#include "tui_views.h"
#include "tui.h"
#include "cmd.h"
#include "report.h"
#include "runner.h"
#include "util.h"

#include <fcntl.h>
#include <time.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SEL_MARK "\xe2\x96\xb8" /* ▸ */

void tui_screen_reset(tui_screen *s, int cols)
{
    s->nbody = 0;
    s->npanel = 0;
    s->cols = cols;
    s->focus_lo = s->focus_hi = -1;
}

line_t *tui_line(tui_screen *s, int ref)
{
    static line_t scratch;
    line_t *l = &scratch;
    if (s->nbody < TUI_MAX_LINES) {
        s->ref[s->nbody] = ref;
        l = &s->body[s->nbody++];
    }
    ln_init(l, s->cols);
    return l;
}

line_t *tui_panel_line(tui_screen *s)
{
    static line_t scratch;
    line_t *l = s->npanel < TUI_PANEL_MAX ? &s->panel[s->npanel++] : &scratch;
    ln_init(l, s->cols);
    return l;
}

void tui_focus(tui_screen *s, int lo, int hi)
{
    s->focus_lo = lo;
    s->focus_hi = hi;
}

void tui_section_rule(tui_screen *s, const char *title, const char *right)
{
    line_t *h = tui_line(s, -1);
    ln_esc(h, C_DIM);
    ln_fmt(h, " %s ", title);
    if (right) {
        int w = tui_text_width(right);
        while (h->cols < s->cols - w - 2)
            ln_text(h, RULE);
        ln_fmt(h, " %s", right);
    } else {
        ln_rule(h);
    }
    ln_esc(h, C_RESET);
}

void tui_selected_mark(line_t *l, int selected)
{
    if (selected) {
        ln_text(l, " ");
        ln_esc(l, C_BOLD);
        ln_text(l, SEL_MARK);
        ln_esc(l, C_RESET);
        ln_text(l, " ");
    } else {
        ln_text(l, "   ");
    }
}

void tui_check_row(tui_screen *s, const vg_result *r, int ref, int namew, int selected)
{
    char detail[256], name[VG_NAME_MAX];
    report_detail(r, detail, sizeof detail);
    snprintf(name, sizeof name, "%.*s", namew, r->name);
    line_t *l = tui_line(s, ref);
    tui_selected_mark(l, selected);
    ln_esc(l, report_status_color(r->status));
    ln_text(l, vg_status_str(r->status));
    ln_esc(l, C_RESET);
    ln_pad(l, 9);
    if (selected)
        ln_esc(l, C_BOLD);
    ln_text(l, name);
    if (selected)
        ln_esc(l, C_RESET);
    ln_pad(l, 9 + namew + 2);
    ln_text(l, detail);
    if (r->msg[0]) {
        ln_text(l, detail[0] ? "  " : "");
        ln_esc(l, report_status_color(r->status));
        ln_text(l, r->msg);
        ln_esc(l, C_RESET);
    }
    if (r->uptime_pct >= 0) {
        char up[24];
        snprintf(up, sizeof up, "%.1f%% up", r->uptime_pct);
        if (l->cols + tui_text_width(up) + 3 < s->cols) {
            ln_pad(l, s->cols - tui_text_width(up) - 1);
            ln_esc(l, C_DIM);
            ln_text(l, up);
            ln_esc(l, C_RESET);
        }
    }
}

void tui_cmd_line(line_t *l, int indent, const vg_cmd *c)
{
    ln_pad(l, indent);
    ln_esc(l, C_DIM);
    ln_fmt(l, "%-4s $ ", cmd_kind_str(c->kind));
    ln_esc(l, C_RESET);
    ln_text(l, c->text);
    if (c->note) {
        ln_esc(l, C_DIM);
        ln_fmt(l, "  # %s", c->note);
        ln_esc(l, C_RESET);
    }
}

void tui_cmd_lines(tui_screen *s, const vg_result *r)
{
    for (int i = 0; i < r->ncmds; i++)
        tui_cmd_line(tui_line(s, -1), 9, &r->cmds[i]);
}

/* ---- header ---------------------------------------------------------------- */

void tui_header(line_t hdr[3], int cols, const vg_result *res, int n, const char *host, int countdown, int busy)
{
    const vg_host_detail *h = NULL;
    for (int i = 0; i < n; i++)
        if (res[i].kind == VG_K_HOST && res[i].has_detail)
            h = &res[i].d.host;

    line_t *l = &hdr[0];
    ln_init(l, cols);
    char right[64], clock[32], up[32] = "";
    time_t now = time(NULL);
    struct tm tm;
    if (localtime_r(&now, &tm) == NULL || strftime(clock, sizeof clock, "%H:%M:%S", &tm) == 0)
        clock[0] = '\0';
    if (busy)
        snprintf(right, sizeof right, "checking...  %s", clock);
    else
        snprintf(right, sizeof right, "next %2ds  %s", countdown, clock);
    if (h)
        vg_fmt_duration(h->uptime_sec, up, sizeof up);
    ln_esc(l, C_BOLD);
    ln_text(l, " VIGIL");
    ln_esc(l, C_RESET);
    ln_fmt(l, "  %s", host);
    if (up[0]) {
        ln_esc(l, C_DIM);
        ln_fmt(l, "   up %s", up);
        ln_esc(l, C_RESET);
    }
    ln_pad(l, cols - tui_text_width(right) - 1);
    ln_esc(l, C_DIM);
    ln_text(l, right);
    ln_esc(l, C_RESET);

    l = &hdr[1];
    ln_init(l, cols);
    if (h) {
        char g1[24], g2[24];
        report_gauge(g1, sizeof g1, h->cpu_pct, 10);
        report_gauge(g2, sizeof g2, h->mem_pct, 10);
        ln_esc(l, C_DIM); ln_text(l, " CPU "); ln_esc(l, C_RESET);
        ln_fmt(l, "%s %3.0f%%", g1, h->cpu_pct < 0 ? 0 : h->cpu_pct);
        ln_esc(l, C_DIM); ln_text(l, "   MEM "); ln_esc(l, C_RESET);
        ln_fmt(l, "%s %3.0f%%  %.1f/%.1f GB", g2, h->mem_pct, h->mem_used_gb, h->mem_total_gb);
        ln_esc(l, C_DIM); ln_text(l, "   LOAD "); ln_esc(l, C_RESET);
        ln_fmt(l, "%.2f %.2f %.2f", h->load1, h->load5, h->load15);
        if (h->temp_c >= 0) {
            ln_esc(l, C_DIM); ln_text(l, "   TEMP "); ln_esc(l, C_RESET);
            ln_fmt(l, "%.0fC", h->temp_c);
        }
    } else {
        ln_esc(l, C_DIM);
        ln_text(l, busy ? " gathering first sample..." : " host vitals disabled");
        ln_esc(l, C_RESET);
    }
    ln_init(&hdr[2], cols);
    ln_rule(&hdr[2]);
}

/* ---- alert log ----------------------------------------------------------- */

void tui_view_alerts(tui_screen *s, const vg_config *cfg)
{
    char path[VG_PATH_MAX + 32], title[VG_PATH_MAX + 64];
    runner_state_path(cfg, "alerts.log", path, sizeof path);
    snprintf(title, sizeof title, "ALERTS  %s  (newest first)", path);
    tui_section_rule(s, title, "[q] close");

    static char buf[65536];
    size_t len = 0;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        struct stat st;
        if (fstat(fd, &st) == 0 && st.st_size > (off_t)(sizeof buf - 1))
            (void)lseek(fd, st.st_size - (off_t)(sizeof buf - 1), SEEK_SET);
        ssize_t n;
        while (len < sizeof buf - 1 && (n = read(fd, buf + len, sizeof buf - 1 - len)) > 0)
            len += (size_t)n;
        close(fd);
    }
    buf[len] = '\0';
    if (len == 0) {
        ln_text(tui_line(s, -1), "   no alerts logged yet (the daemon writes them)");
        return;
    }
    /* Walk lines backwards so the newest alert is on top. */
    char *end = buf + len;
    while (end > buf && s->nbody < TUI_MAX_LINES) {
        if (end[-1] == '\n')
            *--end = '\0';
        char *start = end;
        while (start > buf && start[-1] != '\n')
            start--;
        if (start < end) {
            line_t *l = tui_line(s, -1);
            const char *col = strstr(start, "\tRECOVER") ? C_OK : strstr(start, "\tALERT") ? C_CRIT : C_DIM;
            if (strstr(start, "-> WARN"))
                col = C_WARN;
            for (char *p = start; *p; p++)
                if (*p == '\t')
                    *p = ' ';
            ln_text(l, "   ");
            ln_esc(l, col);
            ln_text(l, start);
            ln_esc(l, C_RESET);
        }
        end = start;
    }
}

/* ---- open: any section ----------------------------------------------------- */

void tui_view_section(tui_screen *s, const vg_result *res, int n, int section, int show_cmds)
{
    const vg_result *first = NULL;
    int namew = 8;
    for (int i = 0; i < n; i++)
        if (report_section_index(res[i].kind) == section) {
            first = first ? first : &res[i];
            int w = tui_text_width(res[i].name);
            namew = w > namew ? (w > 40 ? 40 : w) : namew;
        }
    tui_section_rule(s, first ? report_section(first->kind) : "SECTION", "[q] close");
    for (int i = 0; i < n; i++) {
        if (report_section_index(res[i].kind) != section)
            continue;
        tui_check_row(s, &res[i], i, namew, 0);
        if (show_cmds)
            tui_cmd_lines(s, &res[i]);
        tui_line(s, -1);
    }
}
