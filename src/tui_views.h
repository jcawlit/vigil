/*
 * tui_views.h — internal to the TUI: the screen model and the views that fill
 * it (check rows, alert log, and the "open" views for one section).
 *
 * A view appends lines to tui_screen.body; each line may carry a ref (the
 * result or service index it shows, else -1) so the main loop can keep the
 * cursor's line on screen. panel lines are pinned above the footer.
 */
#ifndef VIGIL_TUI_VIEWS_H
#define VIGIL_TUI_VIEWS_H

#include "config.h"
#include "svc.h"
#include "tui_term.h"
#include "vigil.h"

#define TUI_MAX_LINES 400
#define TUI_PANEL_MAX 5

typedef struct {
    line_t body[TUI_MAX_LINES];
    int ref[TUI_MAX_LINES];
    int nbody;
    line_t panel[TUI_PANEL_MAX];
    int npanel;
    int cols;
    int focus_lo, focus_hi; /* body lines that must stay visible; -1 = none */
} tui_screen;

void tui_screen_reset(tui_screen *s, int cols);
line_t *tui_line(tui_screen *s, int ref);
void tui_focus(tui_screen *s, int lo, int hi);

/* "   OK    name   detail  message      99.9% up"; selected rows get a marker. */
void tui_check_row(tui_screen *s, const vg_result *r, int ref, int namew, int selected);
/* "         see  $ df -h /  # note" lines for r's commands. */
void tui_cmd_lines(tui_screen *s, const vg_result *r);
void tui_section_rule(tui_screen *s, const char *title, const char *right);
void tui_selected_mark(line_t *l, int selected); /* " ▸ " or "   " */
void tui_cmd_line(line_t *l, int indent, const vg_cmd *c);
line_t *tui_panel_line(tui_screen *s);

/* The three header rows: title + clock, gauges, rule. */
void tui_header(line_t hdr[3], int cols, const vg_result *res, int n, const char *host, int countdown, int busy);

void tui_view_alerts(tui_screen *s, const vg_config *cfg);
/* Every check in one section, always with its commands. */
void tui_view_section(tui_screen *s, const vg_result *res, int n, int section, int show_cmds);
/* Service table: yours, failed, system. cursor indexes v[]. (tui_svc.c) */
void tui_view_systemd(tui_screen *s, const vg_result *row, const svc_info *v, int nv, const char *err,
                      int cursor, int show_cmds);

#endif
