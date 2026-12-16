/*
 * report.h — human (aligned, optionally colored) and JSON renderings of results.
 * The formatting helpers are shared with the TUI.
 */
#ifndef VIGIL_REPORT_H
#define VIGIL_REPORT_H

#include <stddef.h>
#include <stdio.h>
#include <time.h>
#include "vigil.h"

/* Muted "hardware instrument" palette (256-color). */
#define C_RESET "\x1b[0m"
#define C_BOLD  "\x1b[1m"
#define C_DIM   "\x1b[38;5;244m"
#define C_OK    "\x1b[38;5;71m"
#define C_WARN  "\x1b[38;5;179m"
#define C_CRIT  "\x1b[38;5;167m"
#define C_SKIP  "\x1b[38;5;242m"

int report_use_color(int fd); /* isatty && NO_COLOR unset && TERM != dumb */
const char *report_status_color(vg_status s);

/* Section a kind belongs to (http+tcp share "SERVICES"). */
const char *report_section(vg_kind k);
int report_section_index(vg_kind k);

/* Text and top share presentation order. JSON and history keep runner order. */
void report_order(const vg_result *r, int n, int *order);
const char *report_group(const vg_result *r);
void report_summary(char *buf, size_t len, const vg_result *r, int n);
const vg_cmd *report_first_cmd(const vg_result *r);
void report_gauge(char *buf, size_t len, double pct, int width);
void report_size(char *buf, size_t len, double gb);
void report_reading(const vg_result *r, char *b, size_t len);
void report_detail(const vg_result *r, char *buf, size_t len);

/* Print r's commands, one per line: "<indent>see $ df -h /  # note". */
void report_cmds(FILE *f, const vg_result *r, int indent, int color);

void report_text(FILE *f, const vg_result *r, int n, const char *host, time_t now, int color, int show_cmds);
void report_json(FILE *f, const vg_result *r, int n, const char *host, time_t now);

#endif
