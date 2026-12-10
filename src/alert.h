/*
 * alert.h — alert state machine + webhook dispatch.
 *
 * Each check key remembers the status the user was last *notified* about.
 * A notification fires when the observed status differs from that, and either
 *   - it is an escalation (worse than what was notified), or
 *   - alert_cooldown_sec has passed since the last notification.
 * Flapping inside the cooldown is therefore absorbed, escalations are never
 * delayed, and a recovery that was held back is still sent once the cooldown
 * expires. SKIP results are ignored.
 */
#ifndef VIGIL_ALERT_H
#define VIGIL_ALERT_H

#include <stddef.h>
#include <time.h>
#include "config.h"
#include "vigil.h"

typedef struct {
    char key[VG_KEY_MAX];
    vg_status status;   /* last observed */
    vg_status notified; /* last status the user was told about */
    time_t last_alert;  /* when we last notified */
    time_t since;       /* when `status` began */
    int seen;           /* touched this cycle (for pruning) */
} alert_state;

typedef struct {
    alert_state s[VG_MAX_RESULTS];
    int n;
} alert_table;

typedef enum { ALERT_NONE, ALERT_FIRE, ALERT_RECOVER, ALERT_SUPPRESSED } alert_action;

alert_state *alert_lookup(alert_table *t, const char *key); /* creates OK entry; NULL if full */
alert_action alert_step(alert_state *s, vg_status cur, time_t now, int cooldown_sec);

int alert_load(alert_table *t, const char *path);       /* missing file -> empty, 0 */
int alert_save(alert_table *t, const char *path);       /* atomic; drops unseen keys */

/* Build the curl argv for a webhook. `store` holds argument strings.
 * Returns argc (argv NULL-terminated) or -1. Pure. */
typedef struct {
    char title[192], body[512], json[1400], hdr[224], prio[24], url[VG_PATH_MAX];
    char *argv[24];
} alert_cmd;
int alert_build_cmd(const vg_config *cfg, const char *host, const vg_result *r, vg_status prev,
                    alert_action act, alert_cmd *cmd);

/* Log to <state_dir>/alerts.log and send the webhook (if configured). */
int alert_dispatch(const vg_config *cfg, const char *host, const vg_result *r, vg_status prev,
                   alert_action act, time_t now);

#endif
