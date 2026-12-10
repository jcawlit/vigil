/* daemon.c — the monitoring loop run by systemd. */
#include "daemon.h"
#include "util.h"

#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static volatile sig_atomic_t g_stop, g_reload;

static void on_signal(int sig)
{
    if (sig == SIGHUP)
        g_reload = 1;
    else
        g_stop = 1;
}

static void dlog(const char *fmt, ...) VG_PRINTF(1, 2);
static void dlog(const char *fmt, ...)
{
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    if (getenv("JOURNAL_STREAM")) { /* journald adds its own timestamps */
        fprintf(stderr, "%s\n", msg);
    } else {
        char ts[32];
        vg_fmt_clock(time(NULL), ts, sizeof ts);
        fprintf(stderr, "%s vigil: %s\n", ts, msg);
    }
}

int daemon_cycle(const vg_config *cfg, vg_ctx *ctx, alert_table *at, hist_marks *marks, vg_result *res,
                 time_t now)
{
    char host[128], hist[VG_PATH_MAX + 32], state[VG_PATH_MAX + 32];
    vg_hostname(host, sizeof host);
    runner_state_path(cfg, "history.tsv", hist, sizeof hist);
    runner_state_path(cfg, "state.conf", state, sizeof state);

    int n = runner_run(cfg, ctx, res, VG_MAX_RESULTS);
    runner_enrich(cfg, res, n, now);
    if (history_record(hist, res, n, now, cfg->history_sample_sec, marks) < 0)
        dlog("cannot write %s: %s", hist, strerror(errno));
    if (history_rotate(hist, (size_t)cfg->history_max_kb * 1024) != 0)
        dlog("cannot rotate %s", hist);

    for (int i = 0; i < n; i++) {
        char key[VG_KEY_MAX];
        vg_result_key(&res[i], key, sizeof key);
        alert_state *st = alert_lookup(at, key);
        if (!st)
            continue;
        vg_status prev = st->notified;
        alert_action act = alert_step(st, res[i].status, now, cfg->alert_cooldown_sec);
        if (act == ALERT_NONE)
            continue;
        dlog("%s %s: %s -> %s%s%s", act == ALERT_SUPPRESSED ? "suppressed" : act == ALERT_RECOVER ? "recovered" : "alert",
             key, vg_status_str(prev), vg_status_str(res[i].status), res[i].msg[0] ? " - " : "", res[i].msg);
        if (alert_dispatch(cfg, host, &res[i], prev, act, now) != 0)
            dlog("webhook delivery failed for %s (see alerts.log)", key);
    }
    if (alert_save(at, state) != 0)
        dlog("cannot write %s: %s", state, strerror(errno));
    return n;
}

static void install_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal; /* no SA_RESTART: sleeps wake up early */
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
}

int daemon_main(const char *conf_path)
{
    char err[512];
    /* All three are large, flat blocks; owned here and freed on exit. */
    vg_config *cfg = calloc(1, sizeof *cfg);
    alert_table *at = calloc(1, sizeof *at);
    vg_result *res = calloc(VG_MAX_RESULTS, sizeof *res);
    hist_marks *marks = calloc(1, sizeof *marks);
    int rc = VG_EXIT_OK;
    if (!cfg || !at || !res || !marks) {
        fprintf(stderr, "vigil: out of memory\n");
        rc = VG_EXIT_USAGE;
        goto out;
    }
    if (config_load(cfg, conf_path, err, sizeof err) != 0) {
        fprintf(stderr, "vigil: %s\n", err);
        rc = VG_EXIT_USAGE;
        goto out;
    }
    if (vg_mkdir_p(cfg->state_dir, 0755) != 0)
        dlog("warning: cannot create state_dir %s: %s (history and alerts disabled)", cfg->state_dir,
             strerror(errno));
    char state[VG_PATH_MAX + 32];
    runner_state_path(cfg, "state.conf", state, sizeof state);
    alert_load(at, state);
    install_signals();

    vg_ctx ctx;
    memset(&ctx, 0, sizeof ctx);
    dlog("started (pid %ld): config %s, interval %ds, state %s, webhook %s", (long)getpid(), conf_path,
         cfg->interval_sec, cfg->state_dir, cfg->webhook_type);

    while (!g_stop) {
        if (g_reload) {
            g_reload = 0;
            vg_config *fresh = calloc(1, sizeof *fresh);
            if (fresh && config_load(fresh, conf_path, err, sizeof err) == 0) {
                free(cfg);
                cfg = fresh;
                (void)vg_mkdir_p(cfg->state_dir, 0755);
                dlog("reloaded %s", conf_path);
            } else {
                dlog("reload failed, keeping previous config: %s", fresh ? err : "out of memory");
                free(fresh);
            }
        }
        double t0 = vg_now_ms();
        int n = daemon_cycle(cfg, &ctx, at, marks, res, time(NULL));
        (void)n;
        double next = t0 + cfg->interval_sec * 1000.0;
        while (!g_stop && !g_reload) {
            double left = next - vg_now_ms();
            if (left <= 0)
                break;
            vg_sleep_ms(left > 1000 ? 1000 : (int)left);
        }
    }
    dlog("stopping");
out:
    free(cfg);
    free(at);
    free(res);
    free(marks);
    return rc;
}
