/*
 * tui_term.h — internal to the TUI: raw termios mode with guaranteed restore,
 * terminal size, and a line builder that counts visible columns (UTF-8 aware,
 * escape sequences are zero-width) so rows are clipped to the screen exactly.
 */
#ifndef VIGIL_TUI_TERM_H
#define VIGIL_TUI_TERM_H

#include <stddef.h>
#include "util.h"

#define LINE_BYTES 1024
#define RULE "\xe2\x94\x80" /* ─ */

typedef struct {
    char b[LINE_BYTES];
    size_t len;
    int cols, max;
} line_t;

void term_set_color(int on);
int term_raw(void);       /* enter raw mode + alternate screen; registers atexit restore */
void term_restore(void);  /* idempotent */
void term_size(int *rows, int *cols);
void term_write(const char *s, size_t n);

void ln_init(line_t *l, int max);
void ln_esc(line_t *l, const char *esc); /* no-op when color is off */
void ln_text(line_t *l, const char *s);
void ln_fmt(line_t *l, const char *fmt, ...) VG_PRINTF(2, 3);
void ln_pad(line_t *l, int col);
void ln_rule(line_t *l);

#endif
