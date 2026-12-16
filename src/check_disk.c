/* check_disk.c — filesystem usage, mount verification, days-to-full. */
#include "check_disk.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#define GB (1024.0 * 1024.0 * 1024.0)
#define MIN_SPAN_SEC (6 * 3600.0)

/* 1 if path is the root of a mounted filesystem, 0 if not, -1 on error. */
static int is_mountpoint(const char *path)
{
    if (strcmp(path, "/") == 0)
        return 1;
    char parent[VG_NAME_MAX + 4];
    snprintf(parent, sizeof parent, "%s/..", path);
    struct stat a, b;
    if (stat(path, &a) != 0 || stat(parent, &b) != 0)
        return -1;
    return (a.st_dev != b.st_dev || a.st_ino == b.st_ino) ? 1 : 0;
}

void check_disk(const vg_disk_cfg *c, vg_result *r)
{
    vg_result_init(r, VG_K_DISK, c->path);
    r->metric = -1; /* unavailable measurements must not look like empty disks */
    r->d.disk.days_to_full = -1;

    struct statvfs sv;
    if (statvfs(c->path, &sv) != 0) {
        vg_result_add(r, VG_CRIT, "not available (%s)", strerror(errno));
        return;
    }
    if (c->require_mount && is_mountpoint(c->path) != 1) {
        vg_result_add(r, VG_CRIT, "not a mount point (drive not mounted?)");
        return;
    }
    double frsize = sv.f_frsize ? (double)sv.f_frsize : (double)sv.f_bsize;
    double total = (double)sv.f_blocks * frsize;
    double used = (double)(sv.f_blocks - sv.f_bfree) * frsize;
    double avail = (double)sv.f_bavail * frsize;
    vg_disk_detail *d = &r->d.disk;
    d->total_gb = total / GB;
    d->used_gb = used / GB;
    d->free_gb = avail / GB;
    /* Same formula as df(1): reserved root blocks don't count as usable. */
    d->pct = (used + avail) > 0 ? 100.0 * used / (used + avail) : 0;
    r->has_detail = 1;
    r->metric = d->used_gb;

    if (total <= 0) {
        vg_result_add(r, VG_WARN, "filesystem reports zero size");
        return;
    }
    if (d->pct >= c->crit_pct)
        vg_result_add(r, VG_CRIT, "%.0f%% used (crit %d%%)", d->pct, c->crit_pct);
    else if (d->pct >= c->warn_pct)
        vg_result_add(r, VG_WARN, "%.0f%% used (warn %d%%)", d->pct, c->warn_pct);
}

static int valid_sample(const hist_point *p, uint32_t key)
{
    /* Earlier history files recorded a missing mount as CRIT with zero used. */
    return p->key == key && p->value >= 0 && p->status != VG_SKIP && !(p->status == VG_CRIT && p->value == 0);
}

double disk_forecast_days(const hist_point *p, size_t n, uint32_t key, double free_gb)
{
    double st = 0, su = 0, tmin = 0, tmax = 0;
    size_t m = 0;
    for (size_t i = 0; i < n; i++) {
        if (!valid_sample(&p[i], key))
            continue;
        double t = (double)p[i].t;
        if (m == 0 || t < tmin) tmin = t;
        if (m == 0 || t > tmax) tmax = t;
        st += t;
        su += p[i].value;
        m++;
    }
    if (m < 3 || tmax - tmin < MIN_SPAN_SEC)
        return -1;
    double tm = st / (double)m, um = su / (double)m, num = 0, den = 0;
    for (size_t i = 0; i < n; i++) {
        if (!valid_sample(&p[i], key))
            continue;
        double dt = (double)p[i].t - tm;
        num += dt * (p[i].value - um);
        den += dt * dt;
    }
    if (den <= 0)
        return -1;
    double gb_per_day = num / den * 86400.0;
    if (gb_per_day <= 1e-6)
        return -1;
    double days = free_gb / gb_per_day;
    return days < 0 ? 0 : days;
}

void disk_apply_forecast(const vg_disk_cfg *c, vg_result *r, double days)
{
    if (!r->has_detail)
        return;
    r->d.disk.days_to_full = days;
    if (days >= 0 && c->full_warn_days > 0 && days < c->full_warn_days)
        vg_result_add(r, VG_WARN, "projected full in %.1f days", days);
}
