/*
 * exec.h — run an external helper (curl, smartctl) without a shell.
 *
 * argv is passed straight to execvp(); config strings are never interpreted
 * by /bin/sh. stdout+stderr are captured into a caller-owned buffer, stdin is
 * /dev/null, and the child is SIGKILLed when the timeout expires.
 */
#ifndef VIGIL_EXEC_H
#define VIGIL_EXEC_H

#include <stddef.h>

enum { VG_RUN_OK = 0, VG_RUN_ERR = -1, VG_RUN_TIMEOUT = -2 };

/* Exit status 127 means the program could not be executed (not installed).
 * Output beyond cap-1 bytes is drained and discarded. */
int vg_run(char *const argv[], int timeout_ms, char *out, size_t cap, int *exit_status);

#endif
