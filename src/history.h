/*
 * history.h — append-only TSV history with bounded size.
 *
 * Line format:  <epoch>\t<kind:name>\t<status 0-3>\t<value>\n
 *
 * A sample is written per check when its status changes or when
 * history_sample_sec has elapsed since the last sample, so uptime % is
 * computed time-weighted (each sample's status holds until the next one).
 * When the file exceeds the cap it is rewritten keeping the newest half.
 */
#ifndef VIGIL_HISTORY_H
#define VIGIL_HISTORY_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include "vigil.h"

typedef struct {
    time_t t;
    uint32_t key; /* vg_hash("kind:name") */
    int status;
    double value;
} hist_point;

/* Owns pts (heap). Release with history_free(). */
typedef struct {
    hist_point *pts;
    size_t n, cap;
} hist_db;

/* Remembers what was last written per key (daemon-lifetime, no heap). */
typedef struct {
    uint32_t key[VG_MAX_RESULTS];
    time_t t[VG_MAX_RESULTS];
    int status[VG_MAX_RESULTS];
    int n;
} hist_marks;

int history_parse_line(const char *line, time_t *t, char *key, size_t keylen, int *status, double *value);

int history_load(const char *path, time_t since, hist_db *db); /* missing file -> empty db, 0 */
void history_free(hist_db *db);
int history_add(hist_db *db, time_t t, uint32_t key, int status, double value);

/* Time-weighted % of [since, now] the key was not CRIT; -1 if no data. Pure. */
double history_uptime_pct(const hist_point *p, size_t n, uint32_t key, time_t since, time_t now);

/* Append samples that are due (see header comment). Returns lines written or -1. */
int history_record(const char *path, const vg_result *r, int n, time_t now, int sample_sec, hist_marks *m);

/* If the file is larger than max_bytes, keep roughly the newest half. */
int history_rotate(const char *path, size_t max_bytes);

#endif
