/*
 * runner.h — run every configured check once, then enrich the results with
 * history (uptime %, disk days-to-full). Shared by check, top and daemon.
 */
#ifndef VIGIL_RUNNER_H
#define VIGIL_RUNNER_H

#include <stddef.h>
#include <time.h>
#include "check_host.h"
#include "config.h"
#include "vigil.h"

#define VG_HISTORY_WINDOW_SEC (7 * 86400)

typedef struct {
    vg_cpu_sample cpu; /* carried between runs for CPU % */
} vg_ctx;

int runner_run(const vg_config *cfg, vg_ctx *ctx, vg_result *out, int max);
void runner_enrich(const vg_config *cfg, vg_result *r, int n, time_t now);
void runner_state_path(const vg_config *cfg, const char *file, char *buf, size_t len);

#endif
