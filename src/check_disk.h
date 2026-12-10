/*
 * check_disk.h — statvfs() usage + linear fill-rate forecast from history.
 */
#ifndef VIGIL_CHECK_DISK_H
#define VIGIL_CHECK_DISK_H

#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "history.h"
#include "vigil.h"

void check_disk(const vg_disk_cfg *c, vg_result *r);

/* Least-squares growth rate over the samples matching `key` (value = used GB),
 * projected against free_gb. Needs >= 3 samples spanning >= 6 h.
 * Returns days until full, or -1 when unknown or not growing. Pure. */
double disk_forecast_days(const hist_point *p, size_t n, uint32_t key, double free_gb);

/* Store forecast in the result and WARN if full within c->full_warn_days. */
void disk_apply_forecast(const vg_disk_cfg *c, vg_result *r, double days);

#endif
