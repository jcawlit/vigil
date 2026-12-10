/*
 * cmd.h — build the shell commands vigil shows next to each result.
 *
 * These strings are for people to read and copy; vigil itself never hands
 * them to a shell (external programs run via vg_run()'s argv arrays).
 * Words are POSIX-shell quoted so a pasted command does what it says even
 * when a path contains spaces or quotes.
 */
#ifndef VIGIL_CMD_H
#define VIGIL_CMD_H

#include <stddef.h>
#include "util.h"
#include "vigil.h"

/* Quote s as one shell word into out: bare when it only contains safe
 * characters, otherwise single-quoted with ' written as '\''.
 * Returns out; out is "" if the quoted word did not fit. */
const char *cmd_quote(const char *s, char *out, size_t len);

/* Join argv into one display line, quoting each word. 0 ok, -1 truncated. */
int cmd_join(char *const argv[], char *out, size_t len);

/* Attach a command to r. Silently skipped when r already has VG_MAX_CMDS or
 * the text does not fit (a truncated command would be wrong to show).
 * note must be a string literal (stored by pointer). */
void cmd_add(vg_result *r, vg_cmd_kind kind, const char *note, const char *fmt, ...) VG_PRINTF(4, 5);

/* Attach the exact argv vigil executed (kind VG_CMD_RAN). */
void cmd_add_ran(vg_result *r, const char *note, char *const argv[]);

const char *cmd_kind_str(vg_cmd_kind k); /* "ran", "see", "next" */

#endif
