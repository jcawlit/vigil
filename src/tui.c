/* tui.c — `vigil top`: header gauges, cursor over checks, open views, key loop. */
#include "tui.h"
#include "tui_term.h"
#include "tui_views.h"
#include "report.h"
#include "runner.h"
#include "svc.h"
#include "util.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SECTION_SYSTEMD 6 /* report_section_index(VG_K_SYSTEMD) */

static volatile sig_atomic_t g_quit, g_resize;
static line_t g_hdr[3], g_ftr;
static tui_screen g_scr;
static vg_result g_res[VG_MAX_RESULTS];
static int g_nres;
static svc_info g_svc[SVC_MAX];
static int g_nsvc;
static char g_svc_err[128];

typedef enum { V_MAIN, V_ALERTS, V_OPEN } view_t;

typedef struct {
    view_t view;
    int filter, show_cmds, scroll;
    int cursor;     /* result index selected in V_MAIN */
    int open_sec;   /* section shown in V_OPEN */
    int svc_cursor; /* service selected in the SYSTEMD open view */
} ui_t;

static void on_signal(int sig)
{
    if (sig == SIGWINCH)
        g_resize = 1;
    else
        g_quit = 1;
}

/* ---- footer ---------------------------------------------------------------- */

static void build_footer(int cols, const ui_t *u)
{
    int c[4] = {0};
    for (int i = 0; i < g_nres; i++)
        c[g_res[i].status]++;
    line_t *l = &g_ftr;
    ln_init(l, cols);
    ln_esc(l, C_DIM);
    const char *cmds = u->show_cmds ? "hide" : "show";
    if (u->view == V_MAIN)
        ln_fmt(l, " [j/k] move  [o] open  [f] %s  [a] alerts  [c] %s commands  [r] refresh  [q] quit",
               u->filter ? "show all" : "only issues", cmds);
    else
        ln_fmt(l, " [j/k] move  [c] %s commands  [r] refresh  [q] close", cmds);
    ln_esc(l, C_RESET);
    char sum[64];
    snprintf(sum, sizeof sum, "%d ok  %d warn  %d crit", c[VG_OK] + c[VG_SKIP], c[VG_WARN], c[VG_CRIT]);
    if (l->cols + tui_text_width(sum) + 2 < cols) {
        ln_pad(l, cols - tui_text_width(sum) - 1);
        ln_esc(l, c[VG_CRIT] ? C_CRIT : c[VG_WARN] ? C_WARN : C_OK);
        ln_text(l, sum);
        ln_esc(l, C_RESET);
    }
}

/* ---- main view ------------------------------------------------------------- */

static int visible(const ui_t *u, int i)
{
    return !(u->filter && (g_res[i].status == VG_OK || g_res[i].status == VG_SKIP));
}

/* Move the cursor to the next (dir +1) or previous (-1) visible check. */
static void move_cursor(ui_t *u, int dir)
{
    for (int i = u->cursor + dir; i >= 0 && i < g_nres; i += dir)
        if (visible(u, i)) {
            u->cursor = i;
            return;
        }
}

static void fix_cursor(ui_t *u)
{
    if (u->cursor >= g_nres)
        u->cursor = g_nres - 1;
    if (u->cursor < 0)
        u->cursor = 0;
    if (g_nres > 0 && !visible(u, u->cursor)) {
        move_cursor(u, 1);
        if (!visible(u, u->cursor))
            move_cursor(u, -1);
    }
}

static void build_main(const ui_t *u)
{
    int namew = 8, last_sec = -1, shown = 0;
    for (int i = 0; i < g_nres; i++) {
        int w = tui_text_width(g_res[i].name);
        if (w > namew)
            namew = w > 22 ? 22 : w;
    }
    for (int i = 0; i < g_nres; i++) {
        if (!visible(u, i))
            continue;
        int sec = report_section_index(g_res[i].kind);
        if (sec != last_sec) {
            if (last_sec >= 0)
                tui_line(&g_scr, -1);
            tui_section_rule(&g_scr, report_section(g_res[i].kind), NULL);
            last_sec = sec;
        }
        int at = g_scr.nbody;
        tui_check_row(&g_scr, &g_res[i], i, namew, i == u->cursor);
        if (u->show_cmds)
            tui_cmd_lines(&g_scr, &g_res[i]);
        if (i == u->cursor)
            tui_focus(&g_scr, at > 0 && g_scr.ref[at - 1] < 0 ? at - 1 : at, g_scr.nbody - 1);
        shown++;
    }
    if (shown == 0) {
        line_t *l = tui_line(&g_scr, -1);
        ln_esc(l, C_OK);
        ln_text(l, u->filter ? "   all clear - no issues" : "   no checks configured");
        ln_esc(l, C_RESET);
    }
}

/* ---- screen ---------------------------------------------------------------- */

static void flush_screen(int rows, ui_t *u)
{
    static char out[512 * 1024];
    size_t o = 0;
    int body_rows = rows - 4 - g_scr.npanel;
    if (body_rows < 1)
        body_rows = 1;
    if (g_scr.focus_lo >= 0) { /* keep the cursor's lines on screen */
        if (g_scr.focus_hi >= u->scroll + body_rows)
            u->scroll = g_scr.focus_hi - body_rows + 1;
        if (g_scr.focus_lo < u->scroll)
            u->scroll = g_scr.focus_lo;
    }
    int max_scroll = g_scr.nbody > body_rows ? g_scr.nbody - body_rows : 0;
    if (u->scroll > max_scroll)
        u->scroll = max_scroll;
    if (u->scroll < 0)
        u->scroll = 0;

#define EMIT(s, n) do { if (o + (n) < sizeof out) { memcpy(out + o, s, n); o += (n); } } while (0)
    EMIT("\x1b[H", 3);
    for (int r = 0; r < rows; r++) {
        const line_t *l = NULL;
        int panel_at = rows - 1 - g_scr.npanel;
        if (r < 3)
            l = &g_hdr[r];
        else if (r == rows - 1)
            l = &g_ftr;
        else if (r >= panel_at)
            l = &g_scr.panel[r - panel_at];
        else if (u->scroll + r - 3 < g_scr.nbody)
            l = &g_scr.body[u->scroll + r - 3];
        if (l)
            EMIT(l->b, l->len);
        EMIT("\x1b[0m\x1b[K", 7);
        if (r < rows - 1)
            EMIT("\r\n", 2);
    }
#undef EMIT
    term_write(out, o);
}

static const vg_result *systemd_row(void)
{
    for (int i = 0; i < g_nres; i++)
        if (g_res[i].kind == VG_K_SYSTEMD)
            return &g_res[i];
    return NULL;
}

static void draw(const vg_config *cfg, const char *host, int countdown, int busy, ui_t *u)
{
    int rows, cols;
    term_size(&rows, &cols);
    tui_header(g_hdr, cols, g_res, g_nres, host, countdown, busy);
    tui_screen_reset(&g_scr, cols);
    if (u->view == V_ALERTS)
        tui_view_alerts(&g_scr, cfg);
    else if (u->view == V_OPEN && u->open_sec == SECTION_SYSTEMD)
        tui_view_systemd(&g_scr, systemd_row(), g_svc, g_nsvc, g_svc_err, u->svc_cursor, u->show_cmds);
    else if (u->view == V_OPEN)
        tui_view_section(&g_scr, g_res, g_nres, u->open_sec, u->show_cmds);
    else
        build_main(u);
    build_footer(cols, u);
    flush_screen(rows, u);
}

/* ---- data ------------------------------------------------------------------ */

static void load_services(const vg_config *cfg, ui_t *u)
{
    char keep[VG_NAME_MAX] = "";
    if (u->svc_cursor >= 0 && u->svc_cursor < g_nsvc)
        vg_strlcpy(keep, g_svc[u->svc_cursor].name, sizeof keep);
    g_svc_err[0] = '\0';
    g_nsvc = svc_collect(&cfg->systemd, g_svc, SVC_MAX, g_svc_err, sizeof g_svc_err);
    if (g_nsvc < 0)
        g_nsvc = 0;
    u->svc_cursor = 0;
    for (int i = 0; i < g_nsvc; i++) /* stay on the same service across refreshes */
        if (strcmp(g_svc[i].name, keep) == 0)
            u->svc_cursor = i;
}

static void refresh(const vg_config *cfg, vg_ctx *ctx, ui_t *u)
{
    g_nres = runner_run(cfg, ctx, g_res, VG_MAX_RESULTS);
    runner_enrich(cfg, g_res, g_nres, time(NULL));
    fix_cursor(u);
    if (u->view == V_OPEN && u->open_sec == SECTION_SYSTEMD)
        load_services(cfg, u);
}

/* ---- keys ------------------------------------------------------------------ */

static void on_key(const vg_config *cfg, ui_t *u, char k, int *want_refresh)
{
    int systemd_open = u->view == V_OPEN && u->open_sec == SECTION_SYSTEMD;
    switch (k) {
    case 'q': case 'Q':
        if (u->view == V_MAIN)
            g_quit = 1;
        u->view = V_MAIN;
        u->scroll = 0;
        break;
    case '\x1b':
        u->view = V_MAIN;
        u->scroll = 0;
        break;
    case 'o': case 'O': case '\r': case '\n':
        if (u->view == V_MAIN && g_nres > 0) {
            u->view = V_OPEN;
            u->open_sec = report_section_index(g_res[u->cursor].kind);
            u->scroll = 0;
            if (u->open_sec == SECTION_SYSTEMD) {
                u->svc_cursor = 0;
                g_nsvc = 0;
                load_services(cfg, u);
            }
        }
        break;
    case 'j':
        if (u->view == V_MAIN)
            move_cursor(u, 1);
        else if (systemd_open && u->svc_cursor + 1 < g_nsvc)
            u->svc_cursor++;
        else if (!systemd_open)
            u->scroll++;
        break;
    case 'k':
        if (u->view == V_MAIN)
            move_cursor(u, -1);
        else if (systemd_open && u->svc_cursor > 0)
            u->svc_cursor--;
        else if (!systemd_open)
            u->scroll--;
        break;
    case 'g':
        u->scroll = 0;
        if (u->view == V_MAIN) {
            u->cursor = 0;
            fix_cursor(u);
        }
        u->svc_cursor = 0;
        break;
    case 'G':
        u->scroll = TUI_MAX_LINES;
        if (u->view == V_MAIN) {
            u->cursor = g_nres - 1;
            fix_cursor(u);
        }
        u->svc_cursor = g_nsvc > 0 ? g_nsvc - 1 : 0;
        break;
    case 'r': case 'R': *want_refresh = 1; break;
    case 'c': case 'C': u->show_cmds = !u->show_cmds; break;
    case 'f': case 'F':
        if (u->view == V_MAIN) {
            u->filter = !u->filter;
            fix_cursor(u);
        }
        break;
    case 'a': case 'A':
        u->view = u->view == V_ALERTS ? V_MAIN : V_ALERTS;
        u->scroll = 0;
        break;
    default: break;
    }
}

int tui_main(const vg_config *cfg, int interval_sec, int show_cmds)
{
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        fprintf(stderr, "vigil top: needs an interactive terminal (try `vigil check`)\n");
        return VG_EXIT_USAGE;
    }
    term_set_color(report_use_color(STDOUT_FILENO));
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    sigaction(SIGWINCH, &sa, NULL);
    signal(SIGTSTP, SIG_IGN); /* suspending would leave the tty raw */
    if (term_raw() != 0) {
        fprintf(stderr, "vigil top: cannot configure terminal: %s\n", strerror(errno));
        return VG_EXIT_USAGE;
    }

    char host[128];
    vg_hostname(host, sizeof host);
    vg_ctx ctx;
    memset(&ctx, 0, sizeof ctx);
    ui_t u = {V_MAIN, 0, show_cmds, 0, 0, 0, 0};
    int want_refresh = 1;
    double last = 0;

    while (!g_quit) {
        if (want_refresh) {
            draw(cfg, host, 0, 1, &u);
            refresh(cfg, &ctx, &u);
            last = vg_now_ms();
            want_refresh = 0;
        }
        double elapsed = vg_now_ms() - last;
        int countdown = interval_sec - (int)(elapsed / 1000.0);
        if (countdown <= 0) {
            want_refresh = 1;
            continue;
        }
        g_resize = 0;
        draw(cfg, host, countdown, 0, &u);

        struct pollfd p = {STDIN_FILENO, POLLIN, 0};
        int wait = 1000 - ((int)elapsed % 1000);
        if (poll(&p, 1, wait) <= 0)
            continue; /* tick, signal or resize */
        char keys[32];
        ssize_t n = read(STDIN_FILENO, keys, sizeof keys);
        for (ssize_t i = 0; i < n && !g_quit; i++) {
            char k = keys[i];
            if (k == '\x1b' && i + 2 < n && keys[i + 1] == '[') { /* arrow keys */
                k = keys[i + 2] == 'A' ? 'k' : keys[i + 2] == 'B' ? 'j' : 0;
                i += 2;
            }
            on_key(cfg, &u, k, &want_refresh);
        }
    }
    term_restore();
    return VG_EXIT_OK;
}
