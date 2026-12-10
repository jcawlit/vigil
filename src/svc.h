/*
 * svc.h — per-service details for the SYSTEMD open view in `vigil top`.
 *
 * Two commands, both run without a shell:
 *   systemctl list-units --state=running,failed --plain --no-legend --no-pager
 *   systemctl show -p Id,Description,... --no-pager <unit> <unit> ...
 * Parsing is pure and unit-tested; svc_collect() is the only I/O.
 */
#ifndef VIGIL_SVC_H
#define VIGIL_SVC_H

#include "config.h"
#include "vigil.h"

#define SVC_MAX 160

typedef enum { SVC_YOURS = 0, SVC_FAILED, SVC_SYSTEM, SVC_NGROUPS } svc_group;

typedef struct {
    char name[VG_NAME_MAX];
    char desc[80];
    char active[16], sub[16], file_state[24], result[24];
    long pid;          /* 0 when none */
    double mem_mb;     /* < 0 unknown (accounting off, not running) */
    double since_sec;  /* seconds in the current state; < 0 unknown */
    int exit_status;
    svc_group group;
} svc_info;

/* Parse `systemctl show` output (blank-line separated KEY=VALUE blocks) into
 * the entries of s[0..n) whose name matches a block's Id. now_mono_sec is
 * CLOCK_MONOTONIC "now", for the *TimestampMonotonic fields. Pure. */
void svc_parse_show(const char *text, svc_info *s, int n, double now_mono_sec);

/* Order for display: group (yours, failed, system), then name. Pure. */
void svc_sort(svc_info *s, int n);

/* Gather running services + failed units + watched units. Returns the count,
 * or -1 with a reason in err. */
int svc_collect(const vg_systemd_cfg *c, svc_info *out, int max, char *err, size_t errlen);

#endif
