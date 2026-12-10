/*
 * check_smart.h — optional drive health via `smartctl -H -A <device>`.
 * smartctl is executed with fork()/execvp() (no shell) and a timeout.
 */
#ifndef VIGIL_CHECK_SMART_H
#define VIGIL_CHECK_SMART_H

#include "config.h"
#include "vigil.h"

/* Parse smartctl text output (ATA, NVMe and SCSI formats). Pure. */
void smart_parse(const char *text, vg_smart_detail *d);

/* Classify a finished smartctl run. Pure. */
void smart_evaluate(const vg_smart_cfg *c, const char *output, int exit_status, vg_result *r);

void check_smart(const vg_smart_cfg *c, vg_result *r);

#endif
