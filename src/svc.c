/* svc.c — gather and parse per-service details from systemctl. */
#include "svc.h"
#include "check_systemd.h"
#include "exec.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SHOW_PROPS "Id,Description,ActiveState,SubState,UnitFileState,Result,MainPID,MemoryCurrent," \
                   "ExecMainStatus,StateChangeTimestampMonotonic"

static svc_info *find(svc_info *s, int n, const char *name)
{
    for (int i = 0; i < n; i++)
        if (strcmp(s[i].name, name) == 0)
            return &s[i];
    return NULL;
}

static void apply(svc_info *v, const char *key, const char *val, double now)
{
    if (!strcmp(key, "Description"))
        vg_strlcpy(v->desc, val, sizeof v->desc);
    else if (!strcmp(key, "ActiveState"))
        vg_strlcpy(v->active, val, sizeof v->active);
    else if (!strcmp(key, "SubState"))
        vg_strlcpy(v->sub, val, sizeof v->sub);
    else if (!strcmp(key, "UnitFileState"))
        vg_strlcpy(v->file_state, val, sizeof v->file_state);
    else if (!strcmp(key, "Result"))
        vg_strlcpy(v->result, val, sizeof v->result);
    else if (!strcmp(key, "MainPID"))
        v->pid = strtol(val, NULL, 10);
    else if (!strcmp(key, "ExecMainStatus"))
        v->exit_status = (int)strtol(val, NULL, 10);
    else if (!strcmp(key, "MemoryCurrent")) {
        /* "[not set]" or UINT64_MAX when memory accounting is off. */
        double b;
        if (vg_parse_double(val, &b) == 0 && b >= 0 && b < 1e15)
            v->mem_mb = b / (1024.0 * 1024.0);
    } else if (!strcmp(key, "StateChangeTimestampMonotonic")) {
        double us;
        if (vg_parse_double(val, &us) == 0 && us > 0 && now >= us / 1e6)
            v->since_sec = now - us / 1e6;
    }
}

void svc_parse_show(const char *text, svc_info *s, int n, double now_mono_sec)
{
    /* Keys can come in any order, and Id is not always first: buffer one block. */
    const char *block = text;
    while (block && *block) {
        const char *end = strstr(block, "\n\n");
        size_t blen = end ? (size_t)(end - block) : strlen(block);
        const char *id = NULL;
        for (const char *l = block; l && l < block + blen; l = strchr(l, '\n'), l = l ? l + 1 : NULL)
            if (strncmp(l, "Id=", 3) == 0) {
                id = l + 3;
                break;
            }
        svc_info *v = NULL;
        if (id) {
            char name[VG_NAME_MAX];
            size_t w = strcspn(id, "\n");
            snprintf(name, sizeof name, "%.*s", (int)(w < sizeof name ? w : sizeof name - 1), id);
            v = find(s, n, name);
        }
        for (const char *l = block; v && l < block + blen;) {
            const char *nl = memchr(l, '\n', (size_t)(block + blen - l));
            size_t ll = nl ? (size_t)(nl - l) : (size_t)(block + blen - l);
            const char *eq = memchr(l, '=', ll);
            if (eq) {
                char key[48], val[160];
                snprintf(key, sizeof key, "%.*s", (int)((size_t)(eq - l) < sizeof key ? eq - l : 47), l);
                size_t vl = ll - (size_t)(eq - l) - 1;
                snprintf(val, sizeof val, "%.*s", (int)(vl < sizeof val ? vl : sizeof val - 1), eq + 1);
                apply(v, key, val, now_mono_sec);
            }
            l = nl ? nl + 1 : block + blen;
        }
        block = end ? end + 2 : NULL;
    }
}

static int cmp_svc(const void *a, const void *b)
{
    const svc_info *x = a, *y = b;
    if (x->group != y->group)
        return (int)x->group - (int)y->group;
    return strcasecmp(x->name, y->name);
}

void svc_sort(svc_info *s, int n)
{
    qsort(s, (size_t)n, sizeof *s, cmp_svc);
}

static void add(svc_info *out, int *n, int max, const char *name)
{
    if (*n >= max || find(out, *n, name))
        return;
    svc_info *v = &out[(*n)++];
    memset(v, 0, sizeof *v);
    vg_strlcpy(v->name, name, sizeof v->name);
    v->mem_mb = -1;
    v->since_sec = -1;
}

int svc_collect(const vg_systemd_cfg *c, svc_info *out, int max, char *err, size_t errlen)
{
    char *buf = malloc(SYSTEMD_OUT_MAX); /* owned here */
    sd_unit *units = calloc(SYSTEMD_MAX_UNITS, sizeof *units); /* owned here */
    char **argv = calloc((size_t)max + 8, sizeof *argv); /* owned here; entries point into out[] */
    int n = -1, status = 0;
    if (!buf || !units || !argv) {
        snprintf(err, errlen, "out of memory");
        goto done;
    }
    char a0[] = "systemctl", a1[] = "list-units", a2[] = "--state=running,failed", a3[] = "--plain",
         a4[] = "--no-legend", a5[] = "--no-pager";
    char *list_argv[] = {a0, a1, a2, a3, a4, a5, NULL};
    if (vg_run(list_argv, c->timeout_ms, buf, SYSTEMD_OUT_MAX, &status) != VG_RUN_OK || status != 0) {
        snprintf(err, errlen, status == 127 ? "systemctl not found" : "systemctl list-units failed");
        goto done;
    }
    n = 0;
    int nu = systemd_parse_units(buf, units, SYSTEMD_MAX_UNITS);
    for (int i = 0; i < nu; i++) {
        size_t l = strlen(units[i].name);
        int svc = l > 8 && strcmp(units[i].name + l - 8, ".service") == 0;
        if ((svc && strcmp(units[i].sub, "running") == 0) || strcmp(units[i].active, "failed") == 0)
            add(out, &n, max, units[i].name);
    }
    /* Watched services appear even when stopped. */
    for (const char *p = c->watch; *p;) {
        while (*p == ',' || *p == ' ' || *p == '\t')
            p++;
        size_t len = strcspn(p, ", \t");
        if (len == 0)
            break;
        char name[VG_NAME_MAX];
        int dot = memchr(p, '.', len) != NULL;
        snprintf(name, sizeof name, "%.*s%s", (int)(len < 80 ? len : 80), p, dot ? "" : ".service");
        add(out, &n, max, name);
        p += len;
    }
    if (n == 0)
        goto done;

    char s0[] = "systemctl", s1[] = "show", s2[] = "-p", s3[] = SHOW_PROPS, s4[] = "--no-pager";
    int k = 0;
    argv[k++] = s0; argv[k++] = s1; argv[k++] = s2; argv[k++] = s3; argv[k++] = s4;
    for (int i = 0; i < n; i++)
        argv[k++] = out[i].name;
    argv[k] = NULL;
    if (vg_run(argv, c->timeout_ms, buf, SYSTEMD_OUT_MAX, &status) == VG_RUN_OK && status == 0)
        svc_parse_show(buf, out, n, vg_now_ms() / 1000.0);
    for (int i = 0; i < n; i++)
        out[i].group = strcmp(out[i].active, "failed") == 0 ? SVC_FAILED
                       : systemd_is_system(c, out[i].name) ? SVC_SYSTEM : SVC_YOURS;
    svc_sort(out, n);
done:
    free(argv);
    free(units);
    free(buf);
    return n;
}
