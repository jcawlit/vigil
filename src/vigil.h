/*
 * vigil.h — core types shared by every module.
 *
 * Everything here is plain data: fixed-size structs, no heap ownership.
 * A vg_result is produced by one check and consumed by report/tui/history/alert.
 */
#ifndef VIGIL_H
#define VIGIL_H

#include <stddef.h>
#include <time.h>

#define VIGIL_VERSION "1.0.0"

#define VG_NAME_MAX    96   /* check names, container names, mount paths */
#define VG_MSG_MAX     224  /* one-line human explanation of a problem */
#define VG_PATH_MAX    512  /* filesystem paths and URLs */
#define VG_KEY_MAX     (VG_NAME_MAX + 16)
#define VG_MAX_ITEMS   32   /* max sections per check type */
#define VG_MAX_RESULTS (4 + 6 * VG_MAX_ITEMS) /* host, systemd, two discovery errors */
#define VG_CMD_MAX     200  /* one shell command line shown to the user */
#define VG_MAX_CMDS    3    /* commands attached to one result */

/* Process exit codes (Nagios-style). */
enum { VG_EXIT_OK = 0, VG_EXIT_WARN = 1, VG_EXIT_CRIT = 2, VG_EXIT_USAGE = 3 };

typedef enum { VG_OK = 0, VG_WARN = 1, VG_CRIT = 2, VG_SKIP = 3 } vg_status;

typedef enum {
    VG_K_HOST = 0,
    VG_K_DISK,
    VG_K_DOCKER,
    VG_K_HTTP,
    VG_K_TCP,
    VG_K_BACKUP,
    VG_K_SMART,
    VG_K_SYSTEMD,
    VG_K_COUNT
} vg_kind;

typedef struct {
    double cpu_pct;       /* < 0 when unknown */
    double mem_pct, mem_used_gb, mem_total_gb;
    double swap_pct;      /* < 0 when no swap */
    double load1, load5, load15;
    double uptime_sec;
    double temp_c;        /* < 0 when no sensor */
    int ncpu;
} vg_host_detail;

typedef struct {
    double total_gb, used_gb, free_gb, pct;
    double days_to_full;  /* < 0 when unknown / not growing */
} vg_disk_detail;

typedef struct {
    char state[24];       /* running, exited, restarting, ... */
    char health[24];      /* healthy, unhealthy, starting, or "" */
    int running, oom_killed, restarts, exit_code;
    char image[128], policy[32], started[40];
    char ports[160], mounts[256];
} vg_docker_detail;

typedef struct {
    double latency_ms;
    int http_status;      /* 0 for tcp */
} vg_net_detail;

typedef struct {
    char newest[128];
    double age_hours, size_mb, prev_size_mb, drop_pct;
    int files;
} vg_backup_detail;

typedef struct {
    int health;           /* 1 passed, 0 failed, -1 unknown */
    int temp_c;           /* -1 unknown */
    long realloc, pending;/* -1 unknown */
} vg_smart_detail;

typedef struct {
    int nrunning;         /* running services */
    int nyours;           /* ... of which are not OS plumbing */
    int nfailed;          /* failed units not on the ignore list */
    int nignored;
} vg_systemd_detail;

/* A shell command shown next to a result so the user can learn to get the
 * same answer by hand. Display only: vigil never passes these to a shell. */
typedef enum {
    VG_CMD_RAN = 0,  /* vigil executed exactly this argv */
    VG_CMD_SEE,      /* vigil read the data natively; this command shows the same */
    VG_CMD_NEXT      /* investigate a problem (shown only when not OK) */
} vg_cmd_kind;

typedef struct {
    vg_cmd_kind kind;
    const char *note;      /* static string literal: what the command tells you */
    char text[VG_CMD_MAX];
} vg_cmd;

typedef struct {
    vg_kind kind;
    vg_status status;
    char name[VG_NAME_MAX];
    char msg[VG_MSG_MAX];  /* why it is not OK (empty when OK) */
    char change[80];       /* optional comparison with a reading near 24h ago */
    int has_detail;        /* detail union below is populated */
    double metric;         /* primary value recorded to history */
    double uptime_pct;     /* from history; < 0 when unknown */
    union {
        vg_host_detail host;
        vg_disk_detail disk;
        vg_docker_detail docker;
        vg_net_detail net;
        vg_backup_detail backup;
        vg_smart_detail smart;
        vg_systemd_detail systemd;
    } d;
    vg_cmd cmds[VG_MAX_CMDS];
    int ncmds;
} vg_result;

#endif
