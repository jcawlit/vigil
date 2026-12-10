/* main.c — command-line entry point: init | check | top | daemon. */
#include "config.h"
#include "daemon.h"
#include "init.h"
#include "report.h"
#include "runner.h"
#include "tui.h"
#include "util.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(FILE *f)
{
    fputs("vigil " VIGIL_VERSION " - tiny watchdog for self-hosted Linux servers\n\n"
          "usage:\n"
          "  vigil        [-c <conf>] [--json]        check everything once (same as `vigil check`)\n"
          "  vigil top    [-c <conf>] [--interval s]  live terminal dashboard\n"
          "               [--no-commands]             hide the shell command shown under each check\n"
          "  vigil init   [-o <path>] [--force]       write a starter config for this host\n"
          "  vigil daemon [-c <conf>]                 monitor, record history, send alerts\n"
          "  vigil version\n\n"
          "config: -c <path>, ./vigil.conf, ~/.config/vigil/vigil.conf, /etc/vigil/vigil.conf;\n"
          "        with none, vigil auto-detects disks and containers on this host\n"
          "exit codes: 0 OK, 1 WARN, 2 CRIT, 3 config/usage error\n",
          f);
}

typedef struct {
    const char *conf, *out;
    int json, force, interval;
    int commands; /* -1 config decides, 0 --no-commands, 1 --commands */
} opts;

static int show_cmds(const opts *o, const vg_config *cfg)
{
    return o->commands >= 0 ? o->commands : cfg->show_commands;
}

static int parse_opts(int argc, char **argv, int first, opts *o)
{
    for (int i = first; i < argc; i++) {
        const char *a = argv[i];
        int has_val = i + 1 < argc;
        if ((!strcmp(a, "-c") || !strcmp(a, "--config")) && has_val) {
            o->conf = argv[++i];
        } else if ((!strcmp(a, "-o") || !strcmp(a, "--output")) && has_val) {
            o->out = argv[++i];
        } else if ((!strcmp(a, "-i") || !strcmp(a, "--interval")) && has_val) {
            long v;
            if (vg_parse_long(argv[++i], &v) != 0 || v < 1 || v > 3600) {
                fprintf(stderr, "vigil: --interval must be 1..3600 seconds\n");
                return -1;
            }
            o->interval = (int)v;
        } else if (!strcmp(a, "--json")) {
            o->json = 1;
        } else if (!strcmp(a, "--no-commands")) {
            o->commands = 0;
        } else if (!strcmp(a, "--commands")) {
            o->commands = 1;
        } else if (!strcmp(a, "--force")) {
            o->force = 1;
        } else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout);
            exit(VG_EXIT_OK);
        } else {
            fprintf(stderr, "vigil: unknown or incomplete option '%s'\n", a);
            return -1;
        }
    }
    return 0;
}

/* Load config into a heap block owned by the caller (free()). NULL on error.
 * With no config file anywhere, fall back to auto-detection so vigil works
 * the moment you ssh in. */
static vg_config *load_config(const char *explicit_path)
{
    vg_config *cfg = calloc(1, sizeof *cfg);
    char err[512];
    if (!cfg) {
        fprintf(stderr, "vigil: out of memory\n");
        return NULL;
    }
    const char *path = config_find(explicit_path);
    int rc = path ? config_load(cfg, path, err, sizeof err) : init_autoconfig(cfg, err, sizeof err);
    if (rc != 0) {
        fprintf(stderr, "vigil: %s\n", err);
        free(cfg);
        return NULL;
    }
    if (!path && isatty(STDERR_FILENO))
        fprintf(stderr, "vigil: no config file, using auto-detected checks "
                        "(customize: vigil init -o ~/.config/vigil/vigil.conf)\n");
    if (!path && access(cfg->docker_socket, F_OK) == 0 && access(cfg->docker_socket, R_OK | W_OK) != 0)
        fprintf(stderr, "vigil: containers not checked: %s is not accessible to you "
                        "(run sudo vigil, or join the docker group)\n", cfg->docker_socket);
    return cfg;
}

static int cmd_check(const opts *o)
{
    vg_config *cfg = load_config(o->conf);
    if (!cfg)
        return VG_EXIT_USAGE;
    vg_result *res = calloc(VG_MAX_RESULTS, sizeof *res); /* owned here */
    if (!res) {
        free(cfg);
        return VG_EXIT_USAGE;
    }
    vg_ctx ctx;
    memset(&ctx, 0, sizeof ctx);
    int n = runner_run(cfg, &ctx, res, VG_MAX_RESULTS);
    time_t now = time(NULL);
    runner_enrich(cfg, res, n, now);

    char host[128];
    vg_hostname(host, sizeof host);
    if (o->json)
        report_json(stdout, res, n, host, now);
    else
        report_text(stdout, res, n, host, now, report_use_color(STDOUT_FILENO), show_cmds(o, cfg));
    int code = vg_exit_code(res, n);
    if (fflush(stdout) != 0)
        code = VG_EXIT_USAGE;
    free(res);
    free(cfg);
    return code;
}

static int cmd_top(const opts *o)
{
    vg_config *cfg = load_config(o->conf);
    if (!cfg)
        return VG_EXIT_USAGE;
    int rc = tui_main(cfg, o->interval > 0 ? o->interval : (cfg->interval_sec < 5 ? cfg->interval_sec : 5),
                      show_cmds(o, cfg));
    free(cfg);
    return rc;
}

static int cmd_daemon(const opts *o)
{
    const char *path = config_find(o->conf);
    if (!path) {
        fprintf(stderr, "vigil: no config found; create one with: vigil init -o /etc/vigil/vigil.conf\n");
        return VG_EXIT_USAGE;
    }
    return daemon_main(path);
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN); /* broken sockets/pipes surface as EPIPE instead */
    /* No subcommand (or only flags) means `check`. */
    const char *cmd = argc < 2 || argv[1][0] == '-' ? "check" : argv[1];
    int first = argc < 2 || argv[1][0] == '-' ? 1 : 2;
    if (argc >= 2 && (!strcmp(argv[1], "version") || !strcmp(argv[1], "--version") || !strcmp(argv[1], "-V"))) {
        puts("vigil " VIGIL_VERSION);
        return VG_EXIT_OK;
    }
    if (argc >= 2 && (!strcmp(argv[1], "help") || !strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        usage(stdout);
        return VG_EXIT_OK;
    }
    opts o = {NULL, NULL, 0, 0, 0, -1};
    if (parse_opts(argc, argv, first, &o) != 0)
        return VG_EXIT_USAGE;
    if (!strcmp(cmd, "check"))
        return cmd_check(&o);
    if (!strcmp(cmd, "top"))
        return cmd_top(&o);
    if (!strcmp(cmd, "daemon"))
        return cmd_daemon(&o);
    if (!strcmp(cmd, "init"))
        return init_main(o.out, o.force);
    fprintf(stderr, "vigil: unknown command '%s'\n\n", cmd);
    usage(stderr);
    return VG_EXIT_USAGE;
}
