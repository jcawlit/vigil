/*
 * tui.h — `vigil top`: an SSH-friendly live dashboard using raw termios and
 * ANSI escapes only. The terminal is always restored (q, SIGINT, SIGTERM,
 * SIGHUP, normal exit).
 */
#ifndef VIGIL_TUI_H
#define VIGIL_TUI_H

#include <stddef.h>
#include "config.h"

/* Visible width of a UTF-8 string (continuation bytes don't count). Pure. */
int tui_text_width(const char *s);

int tui_main(const vg_config *cfg, int interval_sec, int show_cmds);

#endif
