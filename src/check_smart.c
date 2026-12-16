/* check_smart.c — parse smartctl health, temperature and sector counters. */
#include "check_smart.h"
#include "cmd.h"
#include "exec.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SMART_OUT_MAX 32768

/* ATA attribute table row: "  5 Reallocated_Sector_Ct 0x0033 100 100 010 Pre-fail Always - 0".
 * The raw value is the 10th column. */
static long ata_raw(const char *line)
{
    char col[10][48];
    int n = sscanf(line, "%47s %47s %47s %47s %47s %47s %47s %47s %47s %47s", col[0], col[1], col[2],
                   col[3], col[4], col[5], col[6], col[7], col[8], col[9]);
    if (n < 10)
        return -1;
    return strtol(col[9], NULL, 10);
}

static const char *after(const char *line, const char *label)
{
    const char *p = strstr(line, label);
    return p ? p + strlen(label) : NULL;
}

void smart_parse(const char *text, vg_smart_detail *d)
{
    d->health = -1;
    d->temp_c = -1;
    d->realloc = -1;
    d->pending = -1;
    const char *line = text;
    while (line && *line) {
        const char *nl = strchr(line, '\n');
        char buf[256];
        size_t n = nl ? (size_t)(nl - line) : strlen(line);
        if (n >= sizeof buf)
            n = sizeof buf - 1;
        memcpy(buf, line, n);
        buf[n] = '\0';
        line = nl ? nl + 1 : NULL;

        const char *v;
        if ((v = after(buf, "self-assessment test result:")) || (v = after(buf, "SMART Health Status:"))) {
            if (strstr(v, "PASSED") || strstr(v, "OK"))
                d->health = 1;
            else
                d->health = 0;
        } else if ((v = after(buf, "Current Drive Temperature:")) || (v = after(buf, "Temperature:"))) {
            if (d->temp_c < 0)
                d->temp_c = atoi(v);
        } else if (strstr(buf, "Temperature_Celsius") || strstr(buf, "Airflow_Temperature_Cel")) {
            long t = ata_raw(buf);
            if (t > 0 && t < 150 && (d->temp_c < 0 || strstr(buf, "Temperature_Celsius")))
                d->temp_c = (int)t;
        } else if (strstr(buf, "Reallocated_Sector_Ct")) {
            d->realloc = ata_raw(buf);
        } else if (strstr(buf, "Current_Pending_Sector")) {
            d->pending = ata_raw(buf);
        } else if ((v = after(buf, "Media and Data Integrity Errors:"))) {
            d->pending = strtol(v, NULL, 10);
        }
    }
}

void smart_evaluate(const vg_smart_cfg *c, const char *output, int exit_status, vg_result *r)
{
    if (exit_status == 127) {
        vg_result_add(r, VG_SKIP, "smartctl not installed (part of smartmontools)");
        return;
    }
    vg_smart_detail *d = &r->d.smart;
    smart_parse(output, d);
    /* smartctl exit bit 1: device open failed (usually permissions). */
    if (d->health < 0 && ((exit_status & 2) || strstr(output, "Permission denied"))) {
        vg_result_add(r, VG_WARN, "cannot open device (check read permissions)");
        return;
    }
    if (d->health < 0) {
        vg_result_add(r, VG_WARN, "no SMART health in smartctl output (exit %d)", exit_status);
        return;
    }
    r->has_detail = 1;
    if (exit_status & 8)
        d->health = 0;
    r->metric = d->temp_c;
    if (d->health == 0)
        vg_result_add(r, VG_CRIT, "SMART health FAILED - replace drive");
    if (d->temp_c >= 0 && c->temp_crit_c > 0 && d->temp_c >= c->temp_crit_c)
        vg_result_add(r, VG_CRIT, "drive temp %dC (crit %dC)", d->temp_c, c->temp_crit_c);
    else if (d->temp_c >= 0 && c->temp_warn_c > 0 && d->temp_c >= c->temp_warn_c)
        vg_result_add(r, VG_WARN, "drive temp %dC (warn %dC)", d->temp_c, c->temp_warn_c);
    if (c->realloc_warn > 0 && d->realloc >= c->realloc_warn)
        vg_result_add(r, VG_WARN, "%ld reallocated sectors", d->realloc);
    if (d->pending > 0)
        vg_result_add(r, VG_WARN, "%ld pending/media errors", d->pending);
}

void check_smart(const vg_smart_cfg *c, vg_result *r)
{
    vg_result_init(r, VG_K_SMART, c->device);
    char dev[VG_NAME_MAX];
    vg_strlcpy(dev, c->device, sizeof dev);
    char a0[] = "smartctl", a1[] = "-H", a2[] = "-A";
    char *argv[] = {a0, a1, a2, dev, NULL};
    cmd_add_ran(r, "-H shows drive health and -A lists device attributes", argv);

    char *out = malloc(SMART_OUT_MAX); /* owned here */
    if (!out) {
        vg_result_add(r, VG_WARN, "out of memory");
        return;
    }
    int status = 0;
    int rc = vg_run(argv, c->timeout_ms, out, SMART_OUT_MAX, &status);
    if (rc == VG_RUN_TIMEOUT)
        vg_result_add(r, VG_WARN, "smartctl timed out after %d ms", c->timeout_ms);
    else if (rc != VG_RUN_OK)
        vg_result_add(r, VG_WARN, "could not run smartctl");
    else
        smart_evaluate(c, out, status, r);
    free(out);
}
