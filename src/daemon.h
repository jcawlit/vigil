/*
 * daemon.h — headless loop: check, record history, alert on transitions.
 * SIGHUP reloads the config (keeping the old one if the new one is invalid);
 * SIGTERM/SIGINT finish the current cycle and exit 0.
 */
#ifndef VIGIL_DAEMON_H
#define VIGIL_DAEMON_H

#include <time.h>
#include "alert.h"
#include "config.h"
#include "history.h"
#include "runner.h"

/* One full cycle: run checks, enrich, record history, evaluate + dispatch
 * alerts, persist state. res must hold VG_MAX_RESULTS. Returns result count. */
int daemon_cycle(const vg_config *cfg, vg_ctx *ctx, alert_table *at, hist_marks *marks, vg_result *res,
                 time_t now);

/* Runs until signalled. Returns a process exit code. */
int daemon_main(const char *conf_path);

#endif
