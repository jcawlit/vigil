/*
 * config.h — INI-style vigil.conf parser.
 *
 * vg_config is one flat struct with fixed-size arrays (no heap inside), so it
 * can be copied, zeroed and freed as a single block. It is ~90 KB; callers
 * typically allocate it once with calloc() or keep it static.
 */
#ifndef VIGIL_CONFIG_H
#define VIGIL_CONFIG_H

#include <stddef.h>
#include "vigil.h"

typedef struct {
    int enabled;
    double mem_warn_pct, mem_crit_pct;
    double cpu_warn_pct, cpu_crit_pct;
    double swap_warn_pct;
    double load_warn, load_crit; /* 0 = auto from CPU count */
    double temp_warn_c, temp_crit_c;
} vg_host_cfg;

typedef struct {
    char path[VG_NAME_MAX];
    int warn_pct, crit_pct, require_mount, full_warn_days, line;
} vg_disk_cfg;

typedef struct {
    char name[VG_NAME_MAX], container[VG_NAME_MAX];
    int max_restarts, line;
} vg_docker_cfg;

typedef struct {
    char name[VG_NAME_MAX], url[VG_PATH_MAX];
    int expect_status, timeout_ms, warn_ms, line;
} vg_http_cfg;

typedef struct {
    char name[VG_NAME_MAX], host[256];
    int port, timeout_ms, warn_ms, line;
} vg_tcp_cfg;

typedef struct {
    char name[VG_NAME_MAX], path[VG_PATH_MAX];
    double max_age_hours, min_size_mb, max_drop_pct;
    int line;
} vg_backup_cfg;

typedef struct {
    char device[VG_NAME_MAX];
    int temp_warn_c, temp_crit_c, realloc_warn, timeout_ms, line;
} vg_smart_cfg;

typedef struct {
    int enabled;
    char watch[VG_PATH_MAX];  /* always "yours"; not running -> level */
    char ignore[VG_PATH_MAX]; /* failures ignored; counted as system */
    char level[8];            /* warn | crit */
    int timeout_ms;
} vg_systemd_cfg;

typedef struct {
    int interval_sec, alert_cooldown_sec, history_max_kb, history_sample_sec;
    char state_dir[VG_PATH_MAX];
    char webhook_type[16]; /* none | ntfy | discord | generic */
    char webhook_url[VG_PATH_MAX];
    char docker_socket[VG_PATH_MAX];
    int discover_disks, discover_docker;
    int show_commands; /* -1 contextual, 0 hidden, 1 all */

    vg_host_cfg host;
    vg_systemd_cfg systemd;
    vg_disk_cfg disks[VG_MAX_ITEMS];
    vg_docker_cfg dockers[VG_MAX_ITEMS];
    vg_http_cfg https[VG_MAX_ITEMS];
    vg_tcp_cfg tcps[VG_MAX_ITEMS];
    vg_backup_cfg backups[VG_MAX_ITEMS];
    vg_smart_cfg smarts[VG_MAX_ITEMS];
    int ndisks, ndockers, nhttps, ntcps, nbackups, nsmarts;
} vg_config;

int config_valid_container(const char *s);
void config_defaults(vg_config *cfg);

/* Parse text (NUL-terminated). `src` names the file in error messages.
 * Returns 0, or -1 with "src:line: message" in err. */
int config_parse(vg_config *cfg, const char *text, const char *src, char *err, size_t errlen);

/* Cross-field rules (thresholds ordered, required keys, safe names). Called by
 * config_parse(); errors point at the offending section's line. */
int config_validate(const vg_config *cfg, const char *src, char *err, size_t errlen);

int config_load(vg_config *cfg, const char *path, char *err, size_t errlen);

/* Resolve the config path: explicit, ./vigil.conf, $XDG_CONFIG_HOME/vigil/
 * vigil.conf (or ~/.config/vigil/vigil.conf), /etc/vigil/vigil.conf. NULL if
 * none. May return a pointer to static storage (not thread-safe). */
const char *config_find(const char *explicit_path);

#endif
