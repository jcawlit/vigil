/* tui_svc.c — the SYSTEMD open view: every service, grouped yours / failed / system. */
#include "tui_views.h"
#include "cmd.h"
#include "report.h"
#include "tui.h"
#include "util.h"

#include <stdio.h>
#include <string.h>

static const char *const k_group_title[SVC_NGROUPS] = {"YOURS", "FAILED", "SYSTEM"};

static void svc_row(tui_screen *s, const svc_info *v, int ref, int selected)
{
    char up[32] = "--", mem[24] = "--", pid[24] = "--";
    if (v->since_sec >= 0)
        vg_fmt_duration(v->since_sec, up, sizeof up);
    if (v->mem_mb >= 0)
        snprintf(mem, sizeof mem, v->mem_mb >= 1024 ? "%.1f GB" : v->mem_mb < 1 ? "<1 MB" : "%.0f MB",
                 v->mem_mb >= 1024 ? v->mem_mb / 1024 : v->mem_mb);
    if (v->pid > 0)
        snprintf(pid, sizeof pid, "%ld", v->pid);
    line_t *l = tui_line(s, ref);
    tui_selected_mark(l, selected);
    int failed = strcmp(v->active, "failed") == 0, running = strcmp(v->sub, "running") == 0;
    ln_esc(l, failed ? C_CRIT : running ? C_OK : C_WARN);
    ln_text(l, v->sub[0] ? v->sub : "unknown");
    ln_esc(l, C_RESET);
    ln_pad(l, 13);
    if (selected)
        ln_esc(l, C_BOLD);
    ln_fmt(l, "%.36s", v->name);
    if (selected)
        ln_esc(l, C_RESET);
    ln_pad(l, 51);
    ln_text(l, up);
    ln_pad(l, 61);
    ln_text(l, mem);
    ln_pad(l, 71);
    ln_text(l, pid);
    ln_pad(l, 80);
    ln_esc(l, C_DIM);
    ln_text(l, v->file_state);
    ln_pad(l, 91);
    if (failed && v->result[0])
        ln_fmt(l, "%s (status %d) - ", v->result, v->exit_status);
    ln_text(l, v->desc);
    ln_esc(l, C_RESET);
}

static void svc_panel(tui_screen *s, const svc_info *v)
{
    vg_result tmp; /* only used as a command list */
    memset(&tmp, 0, sizeof tmp);
    char q[VG_NAME_MAX * 4 + 8];
    cmd_quote(v->name, q, sizeof q);
    cmd_add(&tmp, VG_CMD_SEE, "state, recent log lines, process tree", "systemctl status %s", q);
    cmd_add(&tmp, VG_CMD_SEE, "its last 50 log lines", "journalctl -u %s -n 50 --no-pager", q);
    if (strcmp(v->active, "failed") == 0)
        cmd_add(&tmp, VG_CMD_NEXT, "once fixed: clear the failed state", "sudo systemctl reset-failed %s", q);
    else
        cmd_add(&tmp, VG_CMD_SEE, "the raw fields behind this row",
                "systemctl show -p ActiveState,SubState,MainPID,MemoryCurrent %s", q);
    line_t *h = tui_panel_line(s);
    ln_esc(h, C_DIM);
    ln_fmt(h, " %s ", v->name);
    ln_rule(h);
    ln_esc(h, C_RESET);
    for (int i = 0; i < tmp.ncmds; i++)
        tui_cmd_line(tui_panel_line(s), 3, &tmp.cmds[i]);
}

void tui_view_systemd(tui_screen *s, const vg_result *row, const svc_info *v, int nv, const char *err,
                      int cursor, int show_cmds)
{
    char title[96];
    int count[SVC_NGROUPS] = {0};
    for (int i = 0; i < nv; i++)
        count[v[i].group]++;
    snprintf(title, sizeof title, "SYSTEMD  %d running (%d yours)  %d failed", count[SVC_YOURS] + count[SVC_SYSTEM],
             count[SVC_YOURS], count[SVC_FAILED]);
    tui_section_rule(s, title, "[q] close");
    if (show_cmds && row) {
        for (int i = 0; i < row->ncmds; i++)
            if (row->cmds[i].kind == VG_CMD_RAN)
                tui_cmd_line(tui_line(s, -1), 3, &row->cmds[i]);
        vg_cmd show = {VG_CMD_RAN, "one call for every unit listed here", ""};
        snprintf(show.text, sizeof show.text, "systemctl show -p <fields> --no-pager UNIT...");
        tui_cmd_line(tui_line(s, -1), 3, &show);
    }
    if (nv <= 0) {
        line_t *l = tui_line(s, -1);
        ln_esc(l, C_DIM);
        ln_fmt(l, "   %s", err && err[0] ? err : "no services found");
        ln_esc(l, C_RESET);
        return;
    }
    line_t *h = tui_line(s, -1);
    ln_esc(h, C_DIM);
    ln_text(h, "   STATE");
    ln_pad(h, 13); ln_text(h, "SERVICE");
    ln_pad(h, 51); ln_text(h, "FOR");
    ln_pad(h, 61); ln_text(h, "MEM");
    ln_pad(h, 71); ln_text(h, "PID");
    ln_pad(h, 80); ln_text(h, "ENABLED");
    ln_pad(h, 91); ln_text(h, "DESCRIPTION");
    ln_esc(h, C_RESET);
    for (int g = 0; g < SVC_NGROUPS; g++) {
        if (count[g] == 0)
            continue;
        char gt[32];
        snprintf(gt, sizeof gt, "%s (%d)", k_group_title[g], count[g]);
        tui_line(s, -1);
        tui_section_rule(s, gt, NULL);
        for (int i = 0; i < nv; i++) {
            if ((int)v[i].group != g)
                continue;
            if (i == cursor)
                tui_focus(s, s->nbody, s->nbody);
            svc_row(s, &v[i], i, i == cursor);
        }
    }
    if (show_cmds && cursor >= 0 && cursor < nv)
        svc_panel(s, &v[cursor]);
}
