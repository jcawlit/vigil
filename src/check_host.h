/*
 * check_host.h — host vitals from /proc and /sys.
 * Parsers are pure (text in, numbers out) so they are unit-tested with fixtures.
 */
#ifndef VIGIL_CHECK_HOST_H
#define VIGIL_CHECK_HOST_H

#include "config.h"
#include "vigil.h"

typedef struct {
    unsigned long long total, idle;
    int valid;
} vg_cpu_sample;

typedef struct {
    double total_kb, avail_kb, swap_total_kb, swap_free_kb;
} vg_meminfo;

int host_parse_meminfo(const char *text, vg_meminfo *m);
int host_parse_loadavg(const char *text, double *l1, double *l5, double *l15);
int host_parse_uptime(const char *text, double *sec);
int host_parse_stat(const char *text, vg_cpu_sample *s, int *ncpu);
double host_cpu_pct(const vg_cpu_sample *prev, const vg_cpu_sample *cur); /* -1 if unknown */

/* Apply thresholds to an already-populated detail. Pure. */
void host_evaluate(const vg_host_cfg *c, vg_result *r);

/* Gather everything. `prev` carries the CPU sample between runs; when it is not
 * yet valid a short 250 ms sampling window is used. */
void check_host(const vg_host_cfg *c, vg_cpu_sample *prev, vg_result *r);

#endif
