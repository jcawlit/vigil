/*
 * check_backup.h — is the newest backup fresh, big enough, and not suspiciously
 * smaller than the one before it?
 */
#ifndef VIGIL_CHECK_BACKUP_H
#define VIGIL_CHECK_BACKUP_H

#include <time.h>
#include "config.h"
#include "vigil.h"

typedef struct {
    int files;              /* non-hidden regular files seen */
    char newest[128];
    time_t newest_mtime, prev_mtime;
    double newest_bytes, prev_bytes; /* prev_bytes < 0 when only one file */
} backup_scan;

/* Scan a directory (non-recursive) or a single file. 0 ok, -1 with errno. */
int backup_scan_path(const char *path, backup_scan *s);

/* Apply thresholds. Pure. */
void backup_evaluate(const vg_backup_cfg *c, const backup_scan *s, time_t now, vg_result *r);

void check_backup(const vg_backup_cfg *c, vg_result *r);

#endif
