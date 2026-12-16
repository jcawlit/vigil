/* config_validate.c — cross-field checks run after parsing (see config.h). */
#include "config.h"
#include "util.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *src;
    int line; /* section line of the item being checked; 0 for global rules */
    char *err;
    size_t errlen;
} vstate;

static int fail(vstate *ps, const char *fmt, ...) VG_PRINTF(2, 3);
static int fail(vstate *ps, const char *fmt, ...)
{
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    if (ps->line > 0)
        snprintf(ps->err, ps->errlen, "%s:%d: %s", ps->src, ps->line, msg);
    else
        snprintf(ps->err, ps->errlen, "%s: %s", ps->src, msg);
    return -1;
}

int config_valid_container(const char *s)
{
    if (!*s)
        return 0;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') ||
              *s == '_' || *s == '.' || *s == '-'))
            return 0;
    return 1;
}

int config_validate(const vg_config *c, const char *src, char *err, size_t errlen)
{
    vstate vs = {src, 0, err, errlen};
    vstate *ps = &vs;
    const vg_host_cfg *h = &c->host;
    if (h->mem_warn_pct > h->mem_crit_pct || h->cpu_warn_pct > h->cpu_crit_pct)
        return fail(ps, "[host] warn thresholds must not exceed crit thresholds");
    if (h->load_crit > 0 && h->load_warn > h->load_crit)
        return fail(ps, "[host] load_warn must not exceed load_crit");
    if (h->temp_warn_c > h->temp_crit_c)
        return fail(ps, "[host] temp_warn_c must not exceed temp_crit_c");
    if (strcmp(c->systemd.level, "warn") && strcmp(c->systemd.level, "crit"))
        return fail(ps, "[systemd] level must be warn or crit");
    if (strcmp(c->webhook_type, "none") && strcmp(c->webhook_type, "ntfy") &&
        strcmp(c->webhook_type, "discord") && strcmp(c->webhook_type, "generic"))
        return fail(ps, "webhook_type must be none, ntfy, discord or generic");
    if (strcmp(c->webhook_type, "none") != 0 && !vg_starts_with(c->webhook_url, "http://") &&
        !vg_starts_with(c->webhook_url, "https://"))
        return fail(ps, "webhook_type=%s needs webhook_url = http(s)://...", c->webhook_type);
    if (!c->state_dir[0] || c->state_dir[0] != '/')
        return fail(ps, "state_dir must be an absolute path");

    for (int i = 0; i < c->ndisks; i++) {
        ps->line = c->disks[i].line;
        if (c->disks[i].path[0] != '/')
            return fail(ps, "[disk %s] path must be absolute", c->disks[i].path);
        if (c->disks[i].warn_pct > c->disks[i].crit_pct)
            return fail(ps, "[disk %s] warn_pct must not exceed crit_pct", c->disks[i].path);
    }
    for (int i = 0; i < c->ndockers; i++) {
        ps->line = c->dockers[i].line;
        if (!config_valid_container(c->dockers[i].container))
            return fail(ps, "[docker %s] container may only contain letters, digits, '_', '.', '-'",
                        c->dockers[i].name);
    }
    for (int i = 0; i < c->nhttps; i++) {
        ps->line = c->https[i].line;
        const char *u = c->https[i].url;
        if (!vg_starts_with(u, "http://") && !vg_starts_with(u, "https://"))
            return fail(ps, "[http %s] url must start with http:// or https://", c->https[i].name);
        for (const char *p = u; *p; p++)
            if ((unsigned char)*p <= ' ')
                return fail(ps, "[http %s] url must not contain spaces or control characters", c->https[i].name);
    }
    for (int i = 0; i < c->ntcps; i++) {
        ps->line = c->tcps[i].line;
        if (!c->tcps[i].host[0] || c->tcps[i].port == 0)
            return fail(ps, "[tcp %s] needs both host and port", c->tcps[i].name);
    }
    for (int i = 0; i < c->nbackups; i++) {
        ps->line = c->backups[i].line;
        if (c->backups[i].path[0] != '/')
            return fail(ps, "[backup %s] needs an absolute path", c->backups[i].name);
    }
    for (int i = 0; i < c->nsmarts; i++) {
        ps->line = c->smarts[i].line;
        if (!vg_starts_with(c->smarts[i].device, "/dev/"))
            return fail(ps, "[smart %s] device must start with /dev/", c->smarts[i].device);
        if (c->smarts[i].temp_warn_c > c->smarts[i].temp_crit_c)
            return fail(ps, "[smart %s] temp_warn_c must not exceed temp_crit_c", c->smarts[i].device);
    }
    return 0;
}

