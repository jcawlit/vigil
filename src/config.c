/* config.c — table-driven INI parser with line-numbered errors. */
#include "config.h"
#include "util.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define CONF_MAX_BYTES (256 * 1024)
#define LINE_MAX_LEN 1024

/* ---- field tables ------------------------------------------------------ */

typedef enum { F_INT, F_DBL, F_STR, F_BOOL } ftype;

typedef struct {
    const char *key;
    ftype type;
    size_t off, size;
    double lo, hi;
} field;

#define FLD(st, k, t, lo, hi) { #k, t, offsetof(st, k), sizeof(((st *)0)->k), lo, hi }

static const field general_fields[] = {
    FLD(vg_config, interval_sec, F_INT, 1, 86400),
    FLD(vg_config, alert_cooldown_sec, F_INT, 0, 7 * 86400),
    FLD(vg_config, history_max_kb, F_INT, 16, 65536),
    FLD(vg_config, history_sample_sec, F_INT, 10, 86400),
    FLD(vg_config, state_dir, F_STR, 0, 0),
    FLD(vg_config, webhook_type, F_STR, 0, 0),
    FLD(vg_config, webhook_url, F_STR, 0, 0),
    FLD(vg_config, docker_socket, F_STR, 0, 0),
    FLD(vg_config, discover_disks, F_BOOL, 0, 1),
    FLD(vg_config, discover_docker, F_BOOL, 0, 1),
    FLD(vg_config, show_commands, F_BOOL, 0, 1),
};

static const field host_fields[] = {
    FLD(vg_host_cfg, enabled, F_BOOL, 0, 1),
    FLD(vg_host_cfg, mem_warn_pct, F_DBL, 0, 100),
    FLD(vg_host_cfg, mem_crit_pct, F_DBL, 0, 100),
    FLD(vg_host_cfg, cpu_warn_pct, F_DBL, 0, 100),
    FLD(vg_host_cfg, cpu_crit_pct, F_DBL, 0, 100),
    FLD(vg_host_cfg, swap_warn_pct, F_DBL, 0, 100),
    FLD(vg_host_cfg, load_warn, F_DBL, 0, 10000),
    FLD(vg_host_cfg, load_crit, F_DBL, 0, 10000),
    FLD(vg_host_cfg, temp_warn_c, F_DBL, 0, 150),
    FLD(vg_host_cfg, temp_crit_c, F_DBL, 0, 150),
};

static const field disk_fields[] = {
    FLD(vg_disk_cfg, warn_pct, F_INT, 1, 100),
    FLD(vg_disk_cfg, crit_pct, F_INT, 1, 100),
    FLD(vg_disk_cfg, require_mount, F_BOOL, 0, 1),
    FLD(vg_disk_cfg, full_warn_days, F_INT, 0, 3650),
};

static const field docker_fields[] = {
    FLD(vg_docker_cfg, container, F_STR, 0, 0),
    FLD(vg_docker_cfg, max_restarts, F_INT, 0, 1000000),
};

static const field http_fields[] = {
    FLD(vg_http_cfg, url, F_STR, 0, 0),
    FLD(vg_http_cfg, expect_status, F_INT, 100, 599),
    FLD(vg_http_cfg, timeout_ms, F_INT, 1, 60000),
    FLD(vg_http_cfg, warn_ms, F_INT, 0, 60000),
};

static const field tcp_fields[] = {
    FLD(vg_tcp_cfg, host, F_STR, 0, 0),
    FLD(vg_tcp_cfg, port, F_INT, 1, 65535),
    FLD(vg_tcp_cfg, timeout_ms, F_INT, 1, 60000),
    FLD(vg_tcp_cfg, warn_ms, F_INT, 0, 60000),
};

static const field backup_fields[] = {
    FLD(vg_backup_cfg, path, F_STR, 0, 0),
    FLD(vg_backup_cfg, max_age_hours, F_DBL, 0.01, 24 * 3650),
    FLD(vg_backup_cfg, min_size_mb, F_DBL, 0, 1e9),
    FLD(vg_backup_cfg, max_drop_pct, F_DBL, 0, 100),
};

static const field smart_fields[] = {
    FLD(vg_smart_cfg, temp_warn_c, F_INT, 0, 150),
    FLD(vg_smart_cfg, temp_crit_c, F_INT, 0, 150),
    FLD(vg_smart_cfg, realloc_warn, F_INT, 0, 1000000),
    FLD(vg_smart_cfg, timeout_ms, F_INT, 100, 120000),
};

static const field systemd_fields[] = {
    FLD(vg_systemd_cfg, enabled, F_BOOL, 0, 1),
    FLD(vg_systemd_cfg, watch, F_STR, 0, 0),
    FLD(vg_systemd_cfg, ignore, F_STR, 0, 0),
    FLD(vg_systemd_cfg, level, F_STR, 0, 0),
    FLD(vg_systemd_cfg, timeout_ms, F_INT, 100, 60000),
};

typedef struct {
    const char *name;
    const field *fields;
    size_t nfields;
} section_def;

enum { S_NONE, S_GENERAL, S_HOST, S_DISK, S_DOCKER, S_HTTP, S_TCP, S_BACKUP, S_SMART, S_SYSTEMD };

static const section_def sections[] = {
    [S_NONE] = {"", NULL, 0},
    [S_GENERAL] = {"general", general_fields, VG_ARRAY_LEN(general_fields)},
    [S_HOST] = {"host", host_fields, VG_ARRAY_LEN(host_fields)},
    [S_DISK] = {"disk", disk_fields, VG_ARRAY_LEN(disk_fields)},
    [S_DOCKER] = {"docker", docker_fields, VG_ARRAY_LEN(docker_fields)},
    [S_HTTP] = {"http", http_fields, VG_ARRAY_LEN(http_fields)},
    [S_TCP] = {"tcp", tcp_fields, VG_ARRAY_LEN(tcp_fields)},
    [S_BACKUP] = {"backup", backup_fields, VG_ARRAY_LEN(backup_fields)},
    [S_SMART] = {"smart", smart_fields, VG_ARRAY_LEN(smart_fields)},
    [S_SYSTEMD] = {"systemd", systemd_fields, VG_ARRAY_LEN(systemd_fields)},
};

/* ---- defaults ------------------------------------------------------------ */

void config_defaults(vg_config *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    cfg->interval_sec = 30;
    cfg->alert_cooldown_sec = 1800;
    cfg->history_max_kb = 512;
    cfg->history_sample_sec = 900;
    vg_strlcpy(cfg->state_dir, "/var/lib/vigil", sizeof cfg->state_dir);
    vg_strlcpy(cfg->webhook_type, "none", sizeof cfg->webhook_type);
    vg_strlcpy(cfg->docker_socket, "/var/run/docker.sock", sizeof cfg->docker_socket);
    cfg->discover_disks = cfg->discover_docker = 1;
    cfg->show_commands = -1; /* compact report, commands on selection in top */
    cfg->host = (vg_host_cfg){1, 80, 92, 85, 97, 80, 0, 0, 80, 90};
    cfg->systemd.enabled = 1;
    cfg->systemd.timeout_ms = 5000;
    vg_strlcpy(cfg->systemd.level, "warn", sizeof cfg->systemd.level);
}

/* ---- parsing ------------------------------------------------------------- */

typedef struct {
    vg_config *cfg;
    const char *src;
    int line;
    int sec;
    void *base; /* struct the current section writes into */
    char *err;
    size_t errlen;
} pstate;

static int fail(pstate *ps, const char *fmt, ...) VG_PRINTF(2, 3);
static int fail(pstate *ps, const char *fmt, ...)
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

static int parse_bool(const char *v, int *out)
{
    if (!strcasecmp(v, "yes") || !strcasecmp(v, "true") || !strcasecmp(v, "on") || !strcmp(v, "1"))
        *out = 1;
    else if (!strcasecmp(v, "no") || !strcasecmp(v, "false") || !strcasecmp(v, "off") || !strcmp(v, "0"))
        *out = 0;
    else
        return -1;
    return 0;
}

static int set_field(pstate *ps, const field *f, const char *val)
{
    char *dst = (char *)ps->base + f->off;
    switch (f->type) {
    case F_INT: {
        long v;
        if (vg_parse_long(val, &v) != 0)
            return fail(ps, "%s: expected an integer, got '%s'", f->key, val);
        if (v < (long)f->lo || v > (long)f->hi)
            return fail(ps, "%s: %ld out of range [%ld..%ld]", f->key, v, (long)f->lo, (long)f->hi);
        int iv = (int)v;
        memcpy(dst, &iv, sizeof iv);
        return 0;
    }
    case F_DBL: {
        double v;
        if (vg_parse_double(val, &v) != 0)
            return fail(ps, "%s: expected a number, got '%s'", f->key, val);
        if (v < f->lo || v > f->hi)
            return fail(ps, "%s: %g out of range [%g..%g]", f->key, v, f->lo, f->hi);
        memcpy(dst, &v, sizeof v);
        return 0;
    }
    case F_BOOL: {
        int b;
        if (parse_bool(val, &b) != 0)
            return fail(ps, "%s: expected yes/no, got '%s'", f->key, val);
        memcpy(dst, &b, sizeof b);
        return 0;
    }
    case F_STR:
        if (strlen(val) >= f->size)
            return fail(ps, "%s: value too long (max %zu chars)", f->key, f->size - 1);
        vg_strlcpy(dst, val, f->size);
        return 0;
    }
    return -1;
}

static int valid_name(const char *s)
{
    for (; *s; s++)
        if (*s == '\t' || *s == '\n' || *s == '\r' || *s == '"' || *s == '[' || *s == ']')
            return 0;
    return 1;
}

/* Find or create the item for an [type name] header. */
static int open_item(pstate *ps, int sec, const char *name)
{
    vg_config *c = ps->cfg;
    int *count = NULL;
    void *slot = NULL;
    const char *existing = NULL;
    size_t stride = 0, name_off = 0;
    char *array = NULL;

    switch (sec) {
    case S_DISK: count = &c->ndisks; array = (char *)c->disks; stride = sizeof c->disks[0]; name_off = offsetof(vg_disk_cfg, path); break;
    case S_DOCKER: count = &c->ndockers; array = (char *)c->dockers; stride = sizeof c->dockers[0]; name_off = offsetof(vg_docker_cfg, name); break;
    case S_HTTP: count = &c->nhttps; array = (char *)c->https; stride = sizeof c->https[0]; name_off = offsetof(vg_http_cfg, name); break;
    case S_TCP: count = &c->ntcps; array = (char *)c->tcps; stride = sizeof c->tcps[0]; name_off = offsetof(vg_tcp_cfg, name); break;
    case S_BACKUP: count = &c->nbackups; array = (char *)c->backups; stride = sizeof c->backups[0]; name_off = offsetof(vg_backup_cfg, name); break;
    case S_SMART: count = &c->nsmarts; array = (char *)c->smarts; stride = sizeof c->smarts[0]; name_off = offsetof(vg_smart_cfg, device); break;
    default: return -1;
    }
    if (!*name)
        return fail(ps, "[%s] needs a name, e.g. [%s myname]", sections[sec].name, sections[sec].name);
    if (strlen(name) >= VG_NAME_MAX)
        return fail(ps, "section name too long (max %d chars)", VG_NAME_MAX - 1);
    if (!valid_name(name))
        return fail(ps, "section name contains invalid characters");
    for (int i = 0; i < *count; i++) {
        existing = array + (size_t)i * stride + name_off;
        if (strcmp(existing, name) == 0)
            return fail(ps, "duplicate section [%s %s]", sections[sec].name, name);
    }
    if (*count >= VG_MAX_ITEMS)
        return fail(ps, "too many [%s] sections (max %d)", sections[sec].name, VG_MAX_ITEMS);
    slot = array + (size_t)(*count)++ * stride;
    ps->base = slot;
    vg_strlcpy((char *)slot + name_off, name, VG_NAME_MAX);

    /* Per-type defaults. */
    switch (sec) {
    case S_DISK: { vg_disk_cfg *d = slot; d->warn_pct = 80; d->crit_pct = 90; d->full_warn_days = 7; d->line = ps->line; break; }
    case S_DOCKER: { vg_docker_cfg *d = slot; vg_strlcpy(d->container, name, sizeof d->container); d->max_restarts = 3; d->line = ps->line; break; }
    case S_HTTP: { vg_http_cfg *h = slot; h->expect_status = 200; h->timeout_ms = 3000; h->line = ps->line; break; }
    case S_TCP: { vg_tcp_cfg *t = slot; t->timeout_ms = 2000; t->line = ps->line; break; }
    case S_BACKUP: { vg_backup_cfg *b = slot; b->max_age_hours = 26; b->line = ps->line; break; }
    case S_SMART: { vg_smart_cfg *s = slot; s->temp_warn_c = 55; s->temp_crit_c = 65; s->realloc_warn = 1; s->timeout_ms = 15000; s->line = ps->line; break; }
    default: break;
    }
    return 0;
}

static int parse_header(pstate *ps, char *line)
{
    char *close = strchr(line, ']');
    if (!close)
        return fail(ps, "unterminated section header");
    char *rest = vg_trim(close + 1);
    if (*rest && *rest != '#' && *rest != ';')
        return fail(ps, "unexpected text after section header");
    *close = '\0';
    char *inner = vg_trim(line + 1);
    char *sp = inner + strcspn(inner, " \t");
    char *name = "";
    if (*sp) {
        *sp = '\0';
        name = vg_trim(sp + 1);
    }
    for (int s = S_GENERAL; s <= S_SYSTEMD; s++) {
        if (strcmp(inner, sections[s].name) != 0)
            continue;
        ps->sec = s;
        if (s == S_GENERAL || s == S_HOST || s == S_SYSTEMD) {
            if (*name)
                return fail(ps, "[%s] does not take a name", inner);
            ps->base = s == S_GENERAL ? (void *)ps->cfg : s == S_HOST ? (void *)&ps->cfg->host
                                                                       : (void *)&ps->cfg->systemd;
            return 0;
        }
        return open_item(ps, s, name);
    }
    return fail(ps, "unknown section [%s] (expected general, host, systemd, disk, docker, http, tcp, backup, smart)", inner);
}

/* Strip a trailing " # comment" (only when the # follows whitespace, so URLs keep fragments). */
static void strip_comment(char *v)
{
    for (char *p = v; *p; p++)
        if ((*p == '#' || *p == ';') && p > v && (p[-1] == ' ' || p[-1] == '\t')) {
            *p = '\0';
            return;
        }
}

static int parse_kv(pstate *ps, char *line)
{
    char *eq = strchr(line, '=');
    if (!eq)
        return fail(ps, "expected 'key = value' or '[section]'");
    *eq = '\0';
    char *key = vg_trim(line), *val = eq + 1;
    strip_comment(val);
    val = vg_trim(val);
    if (ps->sec == S_NONE)
        return fail(ps, "'%s' appears before any [section]", key);
    if (!*key)
        return fail(ps, "missing key before '='");
    const section_def *sd = &sections[ps->sec];
    for (size_t i = 0; i < sd->nfields; i++)
        if (strcmp(sd->fields[i].key, key) == 0)
            return set_field(ps, &sd->fields[i], val);
    return fail(ps, "unknown key '%s' in [%s]", key, sd->name);
}

int config_parse(vg_config *cfg, const char *text, const char *src, char *err, size_t errlen)
{
    pstate ps = {cfg, src, 0, S_NONE, NULL, err, errlen};
    config_defaults(cfg);
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        ps.line++;
        if (n >= LINE_MAX_LEN)
            return fail(&ps, "line too long (max %d chars)", LINE_MAX_LEN - 1);
        char buf[LINE_MAX_LEN];
        memcpy(buf, p, n);
        buf[n] = '\0';
        p += n + (nl ? 1 : 0);

        char *line = vg_trim(buf);
        if (!*line || *line == '#' || *line == ';')
            continue;
        int rc = (*line == '[') ? parse_header(&ps, line) : parse_kv(&ps, line);
        if (rc != 0)
            return -1;
    }
    return config_validate(cfg, src, err, errlen);
}

int config_load(vg_config *cfg, const char *path, char *err, size_t errlen)
{
    char *buf = malloc(CONF_MAX_BYTES); /* owned here, freed below */
    size_t len = 0;
    if (!buf) {
        snprintf(err, errlen, "%s: out of memory", path);
        return -1;
    }
    if (vg_read_file(path, buf, CONF_MAX_BYTES, &len) != 0) {
        snprintf(err, errlen, "%s: cannot read config (%s)", path, strerror(errno));
        free(buf);
        return -1;
    }
    if (len >= CONF_MAX_BYTES - 1) {
        snprintf(err, errlen, "%s: config larger than %d KB", path, CONF_MAX_BYTES / 1024);
        free(buf);
        return -1;
    }
    int rc = config_parse(cfg, buf, path, err, errlen);
    free(buf);
    return rc;
}

const char *config_find(const char *explicit_path)
{
    static char user_path[512];
    if (explicit_path)
        return explicit_path;
    if (access("vigil.conf", R_OK) == 0)
        return "vigil.conf";
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    int n = -1;
    if (xdg && xdg[0] == '/')
        n = snprintf(user_path, sizeof user_path, "%s/vigil/vigil.conf", xdg);
    else if (home && home[0] == '/')
        n = snprintf(user_path, sizeof user_path, "%s/.config/vigil/vigil.conf", home);
    if (n > 0 && (size_t)n < sizeof user_path && access(user_path, R_OK) == 0)
        return user_path;
    if (access("/etc/vigil/vigil.conf", R_OK) == 0)
        return "/etc/vigil/vigil.conf";
    return NULL;
}
