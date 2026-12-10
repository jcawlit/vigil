/* runner.c — orchestrates checks in a stable, sectioned order. */
#include "runner.h"
#include "check_backup.h"
#include "check_disk.h"
#include "check_docker.h"
#include "check_net.h"
#include "check_smart.h"
#include "check_systemd.h"
#include "explain.h"
#include "history.h"
#include "util.h"

#include <stdio.h>
#include <string.h>

void runner_state_path(const vg_config *cfg, const char *file, char *buf, size_t len)
{
    snprintf(buf, len, "%s/%s", cfg->state_dir, file);
}

int runner_run(const vg_config *cfg, vg_ctx *ctx, vg_result *out, int max)
{
    int n = 0;
    if (cfg->host.enabled && n < max) {
        check_host(&cfg->host, &ctx->cpu, &out[n]);
        explain_host(&out[n++]);
    }
    if (cfg->systemd.enabled && n < max)
        check_systemd(&cfg->systemd, &out[n++]);
    for (int i = 0; i < cfg->ndisks && n < max; i++, n++) {
        check_disk(&cfg->disks[i], &out[n]);
        explain_disk(&cfg->disks[i], &out[n]);
    }
    for (int i = 0; i < cfg->ndockers && n < max; i++, n++) {
        check_docker(&cfg->dockers[i], cfg->docker_socket, &out[n]);
        explain_docker(&cfg->dockers[i], cfg->docker_socket, &out[n]);
    }
    for (int i = 0; i < cfg->nhttps && n < max; i++, n++) {
        check_http(&cfg->https[i], &out[n]);
        explain_http(&cfg->https[i], &out[n]);
    }
    for (int i = 0; i < cfg->ntcps && n < max; i++, n++) {
        check_tcp(&cfg->tcps[i], &out[n]);
        explain_tcp(&cfg->tcps[i], &out[n]);
    }
    for (int i = 0; i < cfg->nbackups && n < max; i++, n++) {
        check_backup(&cfg->backups[i], &out[n]);
        explain_backup(&cfg->backups[i], &out[n]);
    }
    for (int i = 0; i < cfg->nsmarts && n < max; i++, n++) {
        check_smart(&cfg->smarts[i], &out[n]);
        explain_smart(&cfg->smarts[i], &out[n]);
    }
    return n;
}

static const vg_disk_cfg *disk_cfg_for(const vg_config *cfg, const char *path)
{
    for (int i = 0; i < cfg->ndisks; i++)
        if (strcmp(cfg->disks[i].path, path) == 0)
            return &cfg->disks[i];
    return NULL;
}

void runner_enrich(const vg_config *cfg, vg_result *r, int n, time_t now)
{
    char path[VG_PATH_MAX + 32];
    runner_state_path(cfg, "history.tsv", path, sizeof path);
    hist_db db = {0};
    time_t since = now - VG_HISTORY_WINDOW_SEC;
    if (history_load(path, since, &db) != 0 || db.n == 0) {
        history_free(&db);
        return;
    }
    for (int i = 0; i < n; i++) {
        char key[VG_KEY_MAX];
        vg_result_key(&r[i], key, sizeof key);
        uint32_t h = vg_hash(key);
        r[i].uptime_pct = history_uptime_pct(db.pts, db.n, h, since, now);
        if (r[i].kind == VG_K_DISK && r[i].has_detail) {
            const vg_disk_cfg *dc = disk_cfg_for(cfg, r[i].name);
            if (dc)
                disk_apply_forecast(dc, &r[i], disk_forecast_days(db.pts, db.n, h, r[i].d.disk.free_gb));
        }
    }
    history_free(&db);
}
