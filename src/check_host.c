/* check_host.c — memory, CPU, load, uptime, temperature. */
#include "check_host.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int meminfo_field(const char *text, const char *key, double *out)
{
    size_t kl = strlen(key);
    for (const char *p = text; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
        if (strncmp(p, key, kl) == 0 && p[kl] == ':') {
            char *end = NULL;
            double v = strtod(p + kl + 1, &end);
            if (end == p + kl + 1)
                return -1;
            *out = v;
            return 0;
        }
    }
    return -1;
}

int host_parse_meminfo(const char *text, vg_meminfo *m)
{
    memset(m, 0, sizeof *m);
    if (meminfo_field(text, "MemTotal", &m->total_kb) != 0 || m->total_kb <= 0)
        return -1;
    if (meminfo_field(text, "MemAvailable", &m->avail_kb) != 0) {
        /* Kernels < 3.14: approximate. */
        double fr = 0, bu = 0, ca = 0;
        if (meminfo_field(text, "MemFree", &fr) != 0)
            return -1;
        (void)meminfo_field(text, "Buffers", &bu);
        (void)meminfo_field(text, "Cached", &ca);
        m->avail_kb = fr + bu + ca;
    }
    (void)meminfo_field(text, "SwapTotal", &m->swap_total_kb);
    (void)meminfo_field(text, "SwapFree", &m->swap_free_kb);
    if (m->avail_kb > m->total_kb)
        m->avail_kb = m->total_kb;
    return 0;
}

int host_parse_loadavg(const char *text, double *l1, double *l5, double *l15)
{
    return sscanf(text, "%lf %lf %lf", l1, l5, l15) == 3 ? 0 : -1;
}

int host_parse_uptime(const char *text, double *sec)
{
    return sscanf(text, "%lf", sec) == 1 && *sec >= 0 ? 0 : -1;
}

int host_parse_stat(const char *text, vg_cpu_sample *s, int *ncpu)
{
    unsigned long long v[8] = {0};
    memset(s, 0, sizeof *s);
    if (strncmp(text, "cpu ", 4) != 0)
        return -1;
    int n = sscanf(text + 4, "%llu %llu %llu %llu %llu %llu %llu %llu",
                   &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
    if (n < 4)
        return -1;
    /* user nice system idle iowait irq softirq steal */
    for (int i = 0; i < 8; i++)
        s->total += v[i];
    s->idle = v[3] + v[4];
    s->valid = 1;
    if (ncpu) {
        int c = 0;
        for (const char *p = strchr(text, '\n'); p; p = strchr(p + 1, '\n'))
            if (strncmp(p + 1, "cpu", 3) == 0 && p[4] >= '0' && p[4] <= '9')
                c++;
        *ncpu = c > 0 ? c : 1;
    }
    return 0;
}

double host_cpu_pct(const vg_cpu_sample *prev, const vg_cpu_sample *cur)
{
    if (!prev->valid || !cur->valid || cur->total <= prev->total || cur->idle < prev->idle)
        return -1.0;
    double dt = (double)(cur->total - prev->total);
    double di = (double)(cur->idle - prev->idle);
    double pct = 100.0 * (dt - di) / dt;
    return pct < 0 ? 0 : pct > 100 ? 100 : pct;
}

/* Hottest plausible thermal zone, in °C; -1 if none. */
static double read_temp(void)
{
    double best = -1;
    for (int z = 0; z < 32; z++) {
        char path[64], buf[32];
        snprintf(path, sizeof path, "/sys/class/thermal/thermal_zone%d/temp", z);
        if (vg_read_file(path, buf, sizeof buf, NULL) != 0)
            continue;
        double milli = strtod(buf, NULL);
        double c = milli / 1000.0;
        if (c > 0 && c < 150 && c > best)
            best = c;
    }
    return best;
}

void host_evaluate(const vg_host_cfg *c, vg_result *r)
{
    const vg_host_detail *h = &r->d.host;
    double lw = c->load_warn > 0 ? c->load_warn : 1.5 * h->ncpu;
    double lc = c->load_crit > 0 ? c->load_crit : 3.0 * h->ncpu;

    if (h->mem_pct >= c->mem_crit_pct && c->mem_crit_pct > 0)
        vg_result_add(r, VG_CRIT, "memory %.0f%% used (crit %.0f%%)", h->mem_pct, c->mem_crit_pct);
    else if (h->mem_pct >= c->mem_warn_pct && c->mem_warn_pct > 0)
        vg_result_add(r, VG_WARN, "memory %.0f%% used (warn %.0f%%)", h->mem_pct, c->mem_warn_pct);

    if (h->cpu_pct >= 0) {
        if (c->cpu_crit_pct > 0 && h->cpu_pct >= c->cpu_crit_pct)
            vg_result_add(r, VG_CRIT, "cpu %.0f%% (crit %.0f%%)", h->cpu_pct, c->cpu_crit_pct);
        else if (c->cpu_warn_pct > 0 && h->cpu_pct >= c->cpu_warn_pct)
            vg_result_add(r, VG_WARN, "cpu %.0f%% (warn %.0f%%)", h->cpu_pct, c->cpu_warn_pct);
    }

    if (h->load5 >= lc)
        vg_result_add(r, VG_CRIT, "load5 %.2f (crit %.2f)", h->load5, lc);
    else if (h->load5 >= lw)
        vg_result_add(r, VG_WARN, "load5 %.2f (warn %.2f)", h->load5, lw);

    if (h->swap_pct >= 0 && c->swap_warn_pct > 0 && h->swap_pct >= c->swap_warn_pct)
        vg_result_add(r, VG_WARN, "swap %.0f%% used", h->swap_pct);

    if (h->temp_c >= 0) {
        if (c->temp_crit_c > 0 && h->temp_c >= c->temp_crit_c)
            vg_result_add(r, VG_CRIT, "cpu temp %.0fC (crit %.0fC)", h->temp_c, c->temp_crit_c);
        else if (c->temp_warn_c > 0 && h->temp_c >= c->temp_warn_c)
            vg_result_add(r, VG_WARN, "cpu temp %.0fC (warn %.0fC)", h->temp_c, c->temp_warn_c);
    }
}

void check_host(const vg_host_cfg *c, vg_cpu_sample *prev, vg_result *r)
{
    char buf[16384];
    vg_result_init(r, VG_K_HOST, "host");
    vg_host_detail *h = &r->d.host;
    h->cpu_pct = h->swap_pct = h->temp_c = -1;
    h->ncpu = 1;

    vg_meminfo m;
    if (vg_read_file("/proc/meminfo", buf, sizeof buf, NULL) != 0 || host_parse_meminfo(buf, &m) != 0) {
        vg_result_add(r, VG_WARN, "cannot read /proc/meminfo");
        return;
    }
    h->mem_total_gb = m.total_kb / (1024.0 * 1024.0);
    h->mem_used_gb = (m.total_kb - m.avail_kb) / (1024.0 * 1024.0);
    h->mem_pct = 100.0 * (m.total_kb - m.avail_kb) / m.total_kb;
    if (m.swap_total_kb > 0)
        h->swap_pct = 100.0 * (m.swap_total_kb - m.swap_free_kb) / m.swap_total_kb;

    if (vg_read_file("/proc/loadavg", buf, sizeof buf, NULL) == 0)
        (void)host_parse_loadavg(buf, &h->load1, &h->load5, &h->load15);
    if (vg_read_file("/proc/uptime", buf, sizeof buf, NULL) == 0)
        (void)host_parse_uptime(buf, &h->uptime_sec);

    vg_cpu_sample cur;
    if (vg_read_file("/proc/stat", buf, sizeof buf, NULL) == 0 && host_parse_stat(buf, &cur, &h->ncpu) == 0) {
        if (!prev->valid) {
            *prev = cur;
            vg_sleep_ms(250);
            if (vg_read_file("/proc/stat", buf, sizeof buf, NULL) != 0 || host_parse_stat(buf, &cur, NULL) != 0)
                cur.valid = 0;
        }
        h->cpu_pct = host_cpu_pct(prev, &cur);
        if (cur.valid)
            *prev = cur;
    }
    h->temp_c = read_temp();
    r->has_detail = 1;
    r->metric = h->mem_pct;
    host_evaluate(c, r);
}
