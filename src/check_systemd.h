/*
 * check_systemd.h — systemd services: how many are running, which of them are
 * "yours" (not OS plumbing), and which units have failed. One call:
 *   systemctl list-units --state=running,failed --plain --no-legend --no-pager
 * executed with fork()/execvp() (no shell) and a timeout.
 */
#ifndef VIGIL_CHECK_SYSTEMD_H
#define VIGIL_CHECK_SYSTEMD_H

#include "config.h"
#include "vigil.h"

#define SYSTEMD_MAX_UNITS 512
#define SYSTEMD_OUT_MAX   (256 * 1024)

typedef struct {
    char name[VG_NAME_MAX]; /* nginx.service, mnt-data.mount, ... */
    char active[16];        /* active | failed | ... */
    char sub[16];           /* running | exited | failed | ... */
} sd_unit;

/* True if unit is in a list like "a.service, b" (commas or spaces; an entry
 * without a '.' also matches "<entry>.service"). Pure. */
int systemd_in_list(const char *list, const char *unit);

/* Is this service OS/desktop plumbing rather than something the admin runs?
 * `watch` forces "yours", `ignore` forces "system", then a built-in list of
 * well-known distro services decides. Pure. */
int systemd_is_system(const vg_systemd_cfg *c, const char *unit);

/* Parse list-units output (unit load active sub description; a leading
 * status bullet is skipped). Returns the number stored (<= max). Pure. */
int systemd_parse_units(const char *text, sd_unit *out, int max);

/* Classify a finished systemctl run into r (already initialised). Pure. */
void systemd_evaluate(const vg_systemd_cfg *c, const char *output, int exit_status, vg_result *r);

void check_systemd(const vg_systemd_cfg *c, vg_result *r);

#endif
