/* tui_term.c — raw-mode terminal handling and a width-aware line builder. */
#include "tui_term.h"
#include "report.h"
#include "tui.h"
#include "util.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

static struct termios g_orig;
static int g_raw, g_color;

void term_set_color(int on)
{
    g_color = on;
}

int tui_text_width(const char *s)
{
    int w = 0;
    for (; *s; s++)
        if (((unsigned char)*s & 0xC0) != 0x80)
            w++;
    return w;
}

void ln_init(line_t *l, int max)
{
    l->len = 0;
    l->cols = 0;
    l->max = max;
    l->b[0] = '\0';
}

void ln_esc(line_t *l, const char *esc)
{
    size_t n = strlen(esc);
    if (!g_color || l->len + n + 8 >= sizeof l->b) /* keep room for a reset */
        return;
    memcpy(l->b + l->len, esc, n + 1);
    l->len += n;
}

void ln_text(line_t *l, const char *s)
{
    for (; *s; s++) {
        int lead = ((unsigned char)*s & 0xC0) != 0x80;
        if (lead && l->cols >= l->max)
            break;
        if (l->len + 12 >= sizeof l->b)
            break;
        l->b[l->len++] = *s;
        l->cols += lead;
    }
    l->b[l->len] = '\0';
}

void ln_fmt(line_t *l, const char *fmt, ...)
{
    char tmp[LINE_BYTES];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    ln_text(l, tmp);
}

void ln_pad(line_t *l, int col)
{
    while (l->cols < col && l->cols < l->max)
        ln_text(l, " ");
}

void ln_rule(line_t *l)
{
    ln_esc(l, C_DIM);
    while (l->cols < l->max)
        ln_text(l, RULE);
    ln_esc(l, C_RESET);
}

void term_write(const char *s, size_t n)
{
    (void)vg_write_all(STDOUT_FILENO, s, n);
}

void term_restore(void)
{
    if (!g_raw)
        return;
    const char *seq = "\x1b[0m\x1b[?25h\x1b[?1049l";
    term_write(seq, strlen(seq));
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig);
    g_raw = 0;
}

int term_raw(void)
{
    if (tcgetattr(STDIN_FILENO, &g_orig) != 0)
        return -1;
    struct termios t = g_orig;
    t.c_lflag &= (tcflag_t) ~(ECHO | ICANON | IEXTEN); /* keep ISIG: Ctrl-C -> SIGINT */
    t.c_iflag &= (tcflag_t) ~(IXON | ICRNL);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &t) != 0)
        return -1;
    g_raw = 1;
    atexit(term_restore);
    const char *seq = "\x1b[?1049h\x1b[?25l\x1b[2J";
    term_write(seq, strlen(seq));
    return 0;
}

void term_size(int *rows, int *cols)
{
    struct winsize ws;
    *rows = 24;
    *cols = 80;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0 && ws.ws_col > 0) {
        *rows = ws.ws_row;
        *cols = ws.ws_col;
    }
    if (*cols > LINE_BYTES / 4)
        *cols = LINE_BYTES / 4;
}
