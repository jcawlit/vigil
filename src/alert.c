/* alert.c — transition detection, cooldown, persistence and webhooks. */
#include "alert.h"
#include "exec.h"
#include "json.h"
#include "util.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ALERT_LOG_MAX (256 * 1024)

alert_state *alert_lookup(alert_table *t, const char *key)
{
    for (int i = 0; i < t->n; i++)
        if (strcmp(t->s[i].key, key) == 0) {
            t->s[i].seen = 1;
            return &t->s[i];
        }
    if (t->n >= VG_MAX_RESULTS)
        return NULL;
    alert_state *s = &t->s[t->n++];
    memset(s, 0, sizeof *s);
    vg_strlcpy(s->key, key, sizeof s->key);
    s->status = s->notified = VG_OK;
    s->seen = 1;
    return s;
}

alert_action alert_step(alert_state *s, vg_status cur, time_t now, int cooldown_sec)
{
    if (cur == VG_SKIP)
        return ALERT_NONE;
    int changed = cur != s->status;
    if (changed) {
        s->status = cur;
        s->since = now;
    }
    if (cur == s->notified)
        return ALERT_NONE;
    int escalation = vg_status_rank(cur) > vg_status_rank(s->notified);
    if (escalation || s->last_alert == 0 || now - s->last_alert >= cooldown_sec) {
        s->notified = cur;
        s->last_alert = now;
        return cur == VG_OK ? ALERT_RECOVER : ALERT_FIRE;
    }
    return changed ? ALERT_SUPPRESSED : ALERT_NONE;
}

int alert_load(alert_table *t, const char *path)
{
    memset(t, 0, sizeof *t);
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    char line[VG_KEY_MAX + 96];
    while (fgets(line, sizeof line, f) && t->n < VG_MAX_RESULTS) {
        char *save = NULL;
        char *k = strtok_r(line, "\t\n", &save);
        char *st = strtok_r(NULL, "\t\n", &save);
        char *no = strtok_r(NULL, "\t\n", &save);
        char *la = strtok_r(NULL, "\t\n", &save);
        char *si = strtok_r(NULL, "\t\n", &save);
        long vst, vno, vla, vsi;
        if (!si || vg_parse_long(st, &vst) || vg_parse_long(no, &vno) || vg_parse_long(la, &vla) ||
            vg_parse_long(si, &vsi) || vst < 0 || vst > 3 || vno < 0 || vno > 3)
            continue;
        alert_state *s = &t->s[t->n++];
        vg_strlcpy(s->key, k, sizeof s->key);
        s->status = (vg_status)vst;
        s->notified = (vg_status)vno;
        s->last_alert = (time_t)vla;
        s->since = (time_t)vsi;
    }
    fclose(f);
    return 0;
}

int alert_save(alert_table *t, const char *path)
{
    char tmp[VG_PATH_MAX + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return -1;
    int w = 0;
    for (int i = 0; i < t->n; i++) {
        if (!t->s[i].seen)
            continue;
        t->s[w] = t->s[i];
        t->s[w].seen = 0;
        const alert_state *s = &t->s[w++];
        fprintf(f, "%s\t%d\t%d\t%lld\t%lld\n", s->key, (int)s->status, (int)s->notified,
                (long long)s->last_alert, (long long)s->since);
    }
    t->n = w;
    if (fclose(f) != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* Header values must not contain CR/LF. */
static void flatten(char *s)
{
    for (; *s; s++)
        if (*s == '\r' || *s == '\n')
            *s = ' ';
}

int alert_build_cmd(const vg_config *cfg, const char *host, const vg_result *r, vg_status prev,
                    alert_action act, alert_cmd *cmd)
{
    memset(cmd, 0, sizeof *cmd);
    const char *type = cfg->webhook_type;
    if (strcmp(type, "none") == 0 || !cfg->webhook_url[0])
        return -1;
    const char *now_s = vg_status_str(r->status);
    snprintf(cmd->title, sizeof cmd->title, "%s: %s %s %s", host, vg_kind_str(r->kind), r->name,
             act == ALERT_RECOVER ? "recovered" : now_s);
    snprintf(cmd->body, sizeof cmd->body, "%s %s/%s: %s -> %s%s%s", host, vg_kind_str(r->kind), r->name,
             vg_status_str(prev), now_s, r->msg[0] ? " - " : "", r->msg);
    flatten(cmd->title);
    flatten(cmd->body);

    static char a_curl[] = "curl", a_s[] = "-sS", a_f[] = "-f", a_m[] = "--max-time", a_10[] = "10",
                a_H[] = "-H", a_X[] = "-X", a_post[] = "POST", a_d[] = "--data-raw", a_url[] = "--url",
                a_ct[] = "Content-Type: application/json";
    int n = 0;
    char **v = cmd->argv;
    v[n++] = a_curl; v[n++] = a_s; v[n++] = a_f; v[n++] = a_m; v[n++] = a_10; v[n++] = a_X; v[n++] = a_post;

    char eb[600], eh[256], et[400];
    json_escape(cmd->body, eb, sizeof eb);
    json_escape(host, eh, sizeof eh);
    if (strcmp(type, "ntfy") == 0) {
        snprintf(cmd->hdr, sizeof cmd->hdr, "Title: vigil %s", cmd->title);
        snprintf(cmd->prio, sizeof cmd->prio, "Priority: %s",
                 r->status == VG_CRIT ? "high" : r->status == VG_WARN ? "default" : "low");
        v[n++] = a_H; v[n++] = cmd->hdr;
        v[n++] = a_H; v[n++] = cmd->prio;
        v[n++] = a_d; v[n++] = cmd->body;
    } else if (strcmp(type, "discord") == 0) {
        snprintf(cmd->json, sizeof cmd->json, "{\"content\":\"**vigil** %s\"}", eb);
        v[n++] = a_H; v[n++] = a_ct;
        v[n++] = a_d; v[n++] = cmd->json;
    } else {
        char en[VG_NAME_MAX * 2], em[VG_MSG_MAX * 2];
        json_escape(r->name, en, sizeof en);
        json_escape(r->msg, em, sizeof em);
        json_escape(cmd->title, et, sizeof et);
        snprintf(cmd->json, sizeof cmd->json,
                 "{\"host\":\"%s\",\"kind\":\"%s\",\"name\":\"%s\",\"status\":\"%s\",\"previous\":\"%s\","
                 "\"recovered\":%s,\"message\":\"%s\",\"title\":\"%s\"}",
                 eh, vg_kind_str(r->kind), en, now_s, vg_status_str(prev),
                 act == ALERT_RECOVER ? "true" : "false", em, et);
        v[n++] = a_H; v[n++] = a_ct;
        v[n++] = a_d; v[n++] = cmd->json;
    }
    v[n++] = a_url;
    vg_strlcpy(cmd->url, cfg->webhook_url, sizeof cmd->url);
    v[n++] = cmd->url;
    v[n] = NULL;
    return n;
}

static void log_line(const char *state_dir, const char *line)
{
    char path[VG_PATH_MAX + 16], old[VG_PATH_MAX + 24];
    snprintf(path, sizeof path, "%s/alerts.log", state_dir);
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size > ALERT_LOG_MAX) {
        snprintf(old, sizeof old, "%s.1", path);
        (void)rename(path, old);
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0)
        return;
    (void)vg_write_all(fd, line, strlen(line));
    close(fd);
}

int alert_dispatch(const vg_config *cfg, const char *host, const vg_result *r, vg_status prev,
                   alert_action act, time_t now)
{
    if (act == ALERT_NONE)
        return 0;
    char ts[32], line[VG_MSG_MAX + VG_KEY_MAX + 96];
    vg_fmt_clock(now, ts, sizeof ts);
    const char *what = act == ALERT_RECOVER ? "RECOVER" : act == ALERT_SUPPRESSED ? "SUPPRESSED" : "ALERT";
    snprintf(line, sizeof line, "%s\t%s\t%s:%s\t%s -> %s\t%s\n", ts, what, vg_kind_str(r->kind), r->name,
             vg_status_str(prev), vg_status_str(r->status), r->msg);
    log_line(cfg->state_dir, line);
    if (act == ALERT_SUPPRESSED)
        return 0;

    alert_cmd cmd;
    if (alert_build_cmd(cfg, host, r, prev, act, &cmd) < 0)
        return 0; /* no webhook configured */
    char out[512];
    int status = 0;
    int rc = vg_run(cmd.argv, 15000, out, sizeof out, &status);
    if (rc != VG_RUN_OK || status != 0) {
        char *nl = strchr(out, '\n');
        if (nl)
            *nl = '\0';
        snprintf(line, sizeof line, "%s\tWEBHOOK-FAILED\t%s:%s\t%.160s\n", ts, vg_kind_str(r->kind), r->name,
                 status == 127 ? "curl not installed" : rc == VG_RUN_TIMEOUT ? "timeout" : out);
        log_line(cfg->state_dir, line);
        return -1;
    }
    return 0;
}
