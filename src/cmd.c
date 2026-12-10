/* cmd.c — shell-quoted display commands attached to results. */
#include "cmd.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int safe_char(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           strchr("_@%+=:,./-", c) != NULL;
}

const char *cmd_quote(const char *s, char *out, size_t len)
{
    if (len == 0)
        return "";
    int bare = s[0] != '\0';
    for (const char *p = s; *p && bare; p++)
        bare = safe_char((unsigned char)*p);
    if (bare) {
        if (vg_strlcpy(out, s, len) >= len)
            out[0] = '\0';
        return out;
    }
    size_t o = 0;
    out[o++] = '\'';
    for (const char *p = s; *p; p++) {
        const char *piece = *p == '\'' ? "'\\''" : NULL;
        size_t n = piece ? 4 : 1;
        if (o + n + 2 > len) {
            out[0] = '\0';
            return out;
        }
        if (piece)
            memcpy(out + o, piece, n);
        else
            out[o] = *p;
        o += n;
    }
    if (o + 2 > len) {
        out[0] = '\0';
        return out;
    }
    out[o++] = '\'';
    out[o] = '\0';
    return out;
}

int cmd_join(char *const argv[], char *out, size_t len)
{
    size_t o = 0;
    if (len == 0)
        return -1;
    out[0] = '\0';
    for (int i = 0; argv[i]; i++) {
        char word[VG_CMD_MAX];
        cmd_quote(argv[i], word, sizeof word);
        size_t n = strlen(word);
        if (n == 0 || o + n + (i ? 1 : 0) + 1 > len) {
            out[0] = '\0';
            return -1;
        }
        if (i)
            out[o++] = ' ';
        memcpy(out + o, word, n + 1);
        o += n;
    }
    return 0;
}

static vg_cmd *slot(vg_result *r)
{
    return r->ncmds < VG_MAX_CMDS ? &r->cmds[r->ncmds] : NULL;
}

void cmd_add(vg_result *r, vg_cmd_kind kind, const char *note, const char *fmt, ...)
{
    vg_cmd *c = slot(r);
    if (!c)
        return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(c->text, sizeof c->text, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof c->text)
        return; /* not committed: ncmds unchanged */
    c->kind = kind;
    c->note = note;
    r->ncmds++;
}

void cmd_add_ran(vg_result *r, const char *note, char *const argv[])
{
    vg_cmd *c = slot(r);
    if (!c || cmd_join(argv, c->text, sizeof c->text) != 0)
        return;
    c->kind = VG_CMD_RAN;
    c->note = note;
    r->ncmds++;
}

const char *cmd_kind_str(vg_cmd_kind k)
{
    switch (k) {
    case VG_CMD_RAN: return "ran";
    case VG_CMD_SEE: return "see";
    case VG_CMD_NEXT: return "next";
    }
    return "?";
}
