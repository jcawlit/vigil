/* test_checks.c — host/disk/backup/SMART/history with fixtures and temp dirs. */
#include "test.h"
#include "alert.h"
#include "check_backup.h"
#include "check_disk.h"
#include "check_docker.h"
#include "check_host.h"
#include "check_smart.h"
#include "exec.h"
#include "history.h"
#include "init.h"
#include "json.h"
#include "report.h"
#include "sock.h"
#include "tui.h"
#include "util.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- host ---------------------------------------------------------------- */

void suite_host(void)
{
    vg_meminfo m;
    const char *mi = "MemTotal:        8000000 kB\nMemFree:          200000 kB\n"
                     "MemAvailable:    6000000 kB\nBuffers: 1 kB\nSwapTotal:       2000000 kB\n"
                     "SwapFree:        1500000 kB\n";
    CHECK_INT(host_parse_meminfo(mi, &m), 0);
    CHECK_NEAR(m.total_kb, 8000000, 0);
    CHECK_NEAR(m.avail_kb, 6000000, 0);
    CHECK_NEAR(m.swap_free_kb, 1500000, 0);
    /* Old kernels without MemAvailable. */
    CHECK_INT(host_parse_meminfo("MemTotal: 1000 kB\nMemFree: 100 kB\nBuffers: 50 kB\nCached: 250 kB\n", &m), 0);
    CHECK_NEAR(m.avail_kb, 400, 0);
    CHECK_INT(host_parse_meminfo("garbage", &m), -1);
    CHECK_INT(host_parse_meminfo("", &m), -1);

    double a, b, c;
    CHECK_INT(host_parse_loadavg("0.52 0.40 0.31 1/123 4567\n", &a, &b, &c), 0);
    CHECK_NEAR(a, 0.52, 1e-9);
    CHECK_NEAR(c, 0.31, 1e-9);
    CHECK_INT(host_parse_loadavg("0.5", &a, &b, &c), -1);

    double up;
    CHECK_INT(host_parse_uptime("2523456.78 9876543.21\n", &up), 0);
    CHECK_NEAR(up, 2523456.78, 1e-6);
    CHECK_INT(host_parse_uptime("x", &up), -1);

    vg_cpu_sample s1, s2;
    int ncpu = 0;
    const char *st1 = "cpu  100 0 100 700 100 0 0 0 0 0\ncpu0 50 0 50 350 50 0 0 0 0 0\n"
                      "cpu1 50 0 50 350 50 0 0 0 0 0\nintr 12345\n";
    const char *st2 = "cpu  200 0 200 1300 300 0 0 0 0 0\ncpu0 1\ncpu1 1\n";
    CHECK_INT(host_parse_stat(st1, &s1, &ncpu), 0);
    CHECK_INT(ncpu, 2);
    CHECK_INT(s1.total, 1000);
    CHECK_INT(s1.idle, 800);
    CHECK_INT(host_parse_stat(st2, &s2, NULL), 0);
    /* delta total 1000, delta idle 800 -> 20% busy */
    CHECK_NEAR(host_cpu_pct(&s1, &s2), 20.0, 1e-9);
    CHECK_NEAR(host_cpu_pct(&s2, &s1), -1, 0); /* counters went backwards */
    CHECK_INT(host_parse_stat("intr 1 2 3", &s1, NULL), -1);

    vg_host_cfg hc = {1, 80, 92, 85, 97, 80, 4.0, 8.0, 80, 90};
    vg_result r;
    vg_result_init(&r, VG_K_HOST, "host");
    r.d.host = (vg_host_detail){10, 50, 4, 8, 10, 0.5, 0.5, 0.5, 100, 40, 4};
    host_evaluate(&hc, &r);
    CHECK_INT(r.status, VG_OK);
    vg_result_init(&r, VG_K_HOST, "host");
    r.d.host = (vg_host_detail){90, 85, 4, 8, 10, 1, 5, 1, 100, 85, 4};
    host_evaluate(&hc, &r);
    CHECK_INT(r.status, VG_WARN);
    CHECK_CONTAINS(r.msg, "memory 85% used");
    CHECK_CONTAINS(r.msg, "cpu 90%");
    CHECK_CONTAINS(r.msg, "load5 5.00");
    CHECK_CONTAINS(r.msg, "cpu temp 85C");
    vg_result_init(&r, VG_K_HOST, "host");
    r.d.host = (vg_host_detail){10, 95, 4, 8, -1, 1, 1, 1, 100, -1, 4};
    host_evaluate(&hc, &r);
    CHECK_INT(r.status, VG_CRIT);
    /* Auto load thresholds: 1.5x / 3x CPUs. */
    hc.load_warn = hc.load_crit = 0;
    vg_result_init(&r, VG_K_HOST, "host");
    r.d.host = (vg_host_detail){10, 10, 1, 8, -1, 1, 6.5, 1, 100, -1, 4};
    host_evaluate(&hc, &r);
    CHECK_INT(r.status, VG_WARN);

    /* Live read must work on any Linux box. */
    vg_cpu_sample prev = {0, 0, 0};
    hc = (vg_host_cfg){1, 100, 100, 100, 100, 0, 1e4, 1e4, 0, 0};
    check_host(&hc, &prev, &r);
    CHECK(r.has_detail);
    CHECK(r.d.host.mem_total_gb > 0);
    CHECK(r.d.host.ncpu >= 1);
    CHECK(prev.valid);
}

/* ---- disk ---------------------------------------------------------------- */

void suite_disk(void)
{
    uint32_t k = vg_hash("disk:/"), other = vg_hash("disk:/home");
    hist_point p[10];
    /* +1 GB/day over 3 days with 10 GB free -> 10 days */
    for (int i = 0; i < 4; i++)
        p[i] = (hist_point){1000000 + i * 86400, k, 0, 100.0 + i};
    p[4] = (hist_point){1000000, other, 0, 999};
    p[5] = (hist_point){1000000 + 86400 * 3, other, 0, 1};
    CHECK_NEAR(disk_forecast_days(p, 6, k, 10.0), 10.0, 1e-6);
    /* Shrinking or flat usage -> no forecast. */
    for (int i = 0; i < 4; i++)
        p[i].value = 100.0 - i;
    CHECK_NEAR(disk_forecast_days(p, 4, k, 10.0), -1, 0);
    for (int i = 0; i < 4; i++)
        p[i].value = 50;
    CHECK_NEAR(disk_forecast_days(p, 4, k, 10.0), -1, 0);
    /* Too few samples or too short a span. */
    CHECK_NEAR(disk_forecast_days(p, 2, k, 10.0), -1, 0);
    for (int i = 0; i < 4; i++)
        p[i] = (hist_point){1000000 + i * 60, k, 0, 100.0 + i};
    CHECK_NEAR(disk_forecast_days(p, 4, k, 10.0), -1, 0);
    CHECK_NEAR(disk_forecast_days(p, 0, k, 10.0), -1, 0);

    vg_disk_cfg dc = {"/", 80, 90, 0, 7, 0};
    vg_result r;
    check_disk(&dc, &r);
    CHECK(r.has_detail);
    CHECK(r.d.disk.total_gb > 0);
    CHECK(r.d.disk.pct >= 0 && r.d.disk.pct <= 100);
    vg_status before = r.status;
    disk_apply_forecast(&dc, &r, 3.0);
    CHECK_INT(r.status, vg_worse(before, VG_WARN));
    CHECK_CONTAINS(r.msg, "projected full in 3.0 days");
    check_disk(&dc, &r);
    disk_apply_forecast(&dc, &r, 30.0);
    CHECK_NEAR(r.d.disk.days_to_full, 30.0, 0);

    vg_disk_cfg missing = {"/definitely/not/here", 80, 90, 0, 7, 0};
    check_disk(&missing, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "not available");

    /* A plain directory is not a mount point. */
    char dir[256];
    CHECK(tmpdir_new(dir, sizeof dir) != NULL);
    vg_disk_cfg unmounted = {"", 80, 90, 1, 7, 0};
    vg_strlcpy(unmounted.path, dir, sizeof unmounted.path);
    check_disk(&unmounted, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "not a mount point");
    tmpdir_remove(dir);
}

/* ---- backup -------------------------------------------------------------- */

void suite_backup(void)
{
    char dir[256], p[512];
    CHECK(tmpdir_new(dir, sizeof dir) != NULL);
    vg_backup_cfg bc;
    memset(&bc, 0, sizeof bc);
    vg_strlcpy(bc.name, "nightly", sizeof bc.name);
    vg_strlcpy(bc.path, dir, sizeof bc.path);
    bc.max_age_hours = 26;
    bc.min_size_mb = 1;
    bc.max_drop_pct = 50;
    vg_result r;

    check_backup(&bc, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "no backup files");

    /* Healthy: newest 2h old, 2 MB; previous 2 MB. Hidden files ignored. */
    snprintf(p, sizeof p, "%s/db-1.tar", dir);
    write_file(p, 2 << 20, 26 * 3600);
    snprintf(p, sizeof p, "%s/db-2.tar", dir);
    write_file(p, 2 << 20, 2 * 3600);
    snprintf(p, sizeof p, "%s/.partial", dir);
    write_file(p, 10, 0);
    check_backup(&bc, &r);
    CHECK_INT(r.status, VG_OK);
    CHECK_STR(r.d.backup.newest, "db-2.tar");
    CHECK_INT(r.d.backup.files, 2);
    CHECK_NEAR(r.d.backup.age_hours, 2.0, 0.05);
    CHECK_NEAR(r.d.backup.size_mb, 2.0, 1e-9);

    /* Truncated newest: 0.5 MB after 2 MB -> too small (CRIT) + 75% drop (WARN). */
    snprintf(p, sizeof p, "%s/db-3.tar", dir);
    write_file(p, 512 << 10, 60);
    check_backup(&bc, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "min 1 MB");
    CHECK_CONTAINS(r.msg, "size dropped 75%");
    bc.min_size_mb = 0;
    check_backup(&bc, &r);
    CHECK_INT(r.status, VG_WARN);
    CHECK_NEAR(r.d.backup.drop_pct, 75, 1e-6);

    /* Stale: everything older than max age. */
    write_file(p, 2 << 20, 30 * 3600);
    snprintf(p, sizeof p, "%s/db-1.tar", dir);
    write_file(p, 2 << 20, 28 * 3600);
    snprintf(p, sizeof p, "%s/db-2.tar", dir);
    write_file(p, 2 << 20, 29 * 3600);
    check_backup(&bc, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "old (max 26h)");
    CHECK_STR(r.d.backup.newest, "db-1.tar");

    /* Single file path mode. */
    snprintf(p, sizeof p, "%s/db-1.tar", dir);
    vg_strlcpy(bc.path, p, sizeof bc.path);
    check_backup(&bc, &r);
    CHECK_INT(r.d.backup.files, 1);
    CHECK_NEAR(r.d.backup.prev_size_mb, -1, 0);

    /* Pure evaluator with a synthetic scan. */
    backup_scan s = {3, "x", 1000, 900, 100.0 * 1024 * 1024, 300.0 * 1024 * 1024};
    vg_result_init(&r, VG_K_BACKUP, "x");
    bc.max_age_hours = 1;
    backup_evaluate(&bc, &s, 1000 + 1800, &r);
    CHECK_INT(r.status, VG_WARN); /* 67% drop, fresh */

    vg_strlcpy(bc.path, "/no/such/backup/dir", sizeof bc.path);
    check_backup(&bc, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "No such file");
    tmpdir_remove(dir);
}

/* ---- SMART ---------------------------------------------------------------- */

static const char *ATA_OK =
    "smartctl 7.1 2019-12-30 r5022\n=== START OF READ SMART DATA SECTION ===\n"
    "SMART overall-health self-assessment test result: PASSED\n\n"
    "ID# ATTRIBUTE_NAME          FLAG     VALUE WORST THRESH TYPE      UPDATED  WHEN_FAILED RAW_VALUE\n"
    "  5 Reallocated_Sector_Ct   0x0033   100   100   010    Pre-fail  Always       -       8\n"
    "190 Airflow_Temperature_Cel 0x0022   066   050   000    Old_age   Always       -       34\n"
    "194 Temperature_Celsius     0x0022   064   050   000    Old_age   Always       -       36 (Min/Max 18/50)\n"
    "197 Current_Pending_Sector  0x0012   100   100   000    Old_age   Always       -       0\n";

static const char *NVME_OK = "=== START OF SMART DATA SECTION ===\n"
                             "SMART overall-health self-assessment test result: PASSED\n\n"
                             "Critical Warning:                   0x00\nTemperature:                        41 Celsius\n"
                             "Media and Data Integrity Errors:    0\n";

static const char *SCSI_BAD = "SMART Health Status: FAILURE PREDICTION THRESHOLD EXCEEDED\n"
                              "Current Drive Temperature:     70 C\n";

void suite_smart(void)
{
    vg_smart_detail d;
    smart_parse(ATA_OK, &d);
    CHECK_INT(d.health, 1);
    CHECK_INT(d.temp_c, 36);
    CHECK_INT(d.realloc, 8);
    CHECK_INT(d.pending, 0);
    smart_parse(NVME_OK, &d);
    CHECK_INT(d.health, 1);
    CHECK_INT(d.temp_c, 41);
    CHECK_INT(d.realloc, -1);
    smart_parse(SCSI_BAD, &d);
    CHECK_INT(d.health, 0);
    CHECK_INT(d.temp_c, 70);
    smart_parse("", &d);
    CHECK_INT(d.health, -1);

    vg_smart_cfg sc = {"/dev/sda", 55, 65, 1, 1000, 0};
    vg_result r;
    vg_result_init(&r, VG_K_SMART, "/dev/sda");
    smart_evaluate(&sc, ATA_OK, 0, &r);
    CHECK_INT(r.status, VG_WARN); /* 8 reallocated sectors */
    CHECK_CONTAINS(r.msg, "8 reallocated");
    vg_result_init(&r, VG_K_SMART, "/dev/nvme0");
    smart_evaluate(&sc, NVME_OK, 0, &r);
    CHECK_INT(r.status, VG_OK);
    vg_result_init(&r, VG_K_SMART, "/dev/sdb");
    smart_evaluate(&sc, SCSI_BAD, 8, &r);
    CHECK_INT(r.status, VG_CRIT);
    CHECK_CONTAINS(r.msg, "FAILED");
    vg_result_init(&r, VG_K_SMART, "/dev/sdc");
    smart_evaluate(&sc, "", 127, &r);
    CHECK_INT(r.status, VG_SKIP);
    CHECK_CONTAINS(r.msg, "smartmontools");
    vg_result_init(&r, VG_K_SMART, "/dev/sdc");
    smart_evaluate(&sc, "Smartctl open device: /dev/sdc failed: Permission denied\n", 2, &r);
    CHECK_INT(r.status, VG_WARN);
    CHECK_CONTAINS(r.msg, "check read permissions");
}

/* ---- history ------------------------------------------------------------- */

void suite_history(void)
{
    time_t t;
    char key[VG_KEY_MAX];
    int st;
    double v;
    CHECK_INT(history_parse_line("1700000000\tdisk:/mnt/my disk\t1\t12.5\n", &t, key, sizeof key, &st, &v), 0);
    CHECK_INT(t, 1700000000);
    CHECK_STR(key, "disk:/mnt/my disk");
    CHECK_INT(st, 1);
    CHECK_NEAR(v, 12.5, 0);
    CHECK_INT(history_parse_line("garbage\n", &t, key, sizeof key, &st, &v), -1);
    CHECK_INT(history_parse_line("1700000000\tk\t9\t1\n", &t, key, sizeof key, &st, &v), -1);
    CHECK_INT(history_parse_line("1700000000\tk\t1\n", &t, key, sizeof key, &st, &v), -1);

    /* Time-weighted uptime: OK 0..75, CRIT 75..100, now=100 -> 75%. */
    uint32_t k = vg_hash("tcp:db");
    hist_point p[] = {{1000, k, VG_OK, 0}, {1050, k, VG_WARN, 0}, {1075, k, VG_CRIT, 0},
                      {1080, vg_hash("x"), VG_CRIT, 0}};
    CHECK_NEAR(history_uptime_pct(p, 4, k, 0, 1100), 75.0, 1e-9);
    CHECK_NEAR(history_uptime_pct(p, 1, k, 0, 1000), -1, 0); /* zero-length window */
    CHECK_NEAR(history_uptime_pct(p, 4, k, 1060, 1100), 100.0 * 15 / 40, 1e-9); /* WARN carried into window */
    CHECK_NEAR(history_uptime_pct(p, 4, vg_hash("none"), 0, 1100), -1, 0);

    char dir[256], path[400];
    CHECK(tmpdir_new(dir, sizeof dir) != NULL);
    snprintf(path, sizeof path, "%s/history.tsv", dir);
    vg_result r[2];
    vg_result_init(&r[0], VG_K_DISK, "/");
    r[0].metric = 100.5;
    vg_result_init(&r[1], VG_K_TCP, "db");
    hist_marks *m = calloc(1, sizeof *m);
    CHECK(m != NULL);
    CHECK_INT(history_record(path, r, 2, 5000, 900, m), 2);
    CHECK_INT(history_record(path, r, 2, 5030, 900, m), 0); /* not due yet */
    r[1].status = VG_CRIT;
    CHECK_INT(history_record(path, r, 2, 5060, 900, m), 1); /* status change */
    CHECK_INT(history_record(path, r, 2, 5960, 900, m), 2); /* interval elapsed */
    free(m);

    hist_db db = {0};
    CHECK_INT(history_load(path, 0, &db), 0);
    CHECK_INT(db.n, 5);
    CHECK_INT(db.pts[0].key, vg_hash("disk:/"));
    CHECK_NEAR(db.pts[0].value, 100.5, 1e-9);
    CHECK_NEAR(history_uptime_pct(db.pts, db.n, vg_hash("tcp:db"), 0, 6000), 100.0 * 60 / 1000, 1e-9);
    history_free(&db);
    CHECK_INT(history_load(path, 5500, &db), 0); /* since filter */
    CHECK_INT(db.n, 2);
    history_free(&db);
    char missing[420];
    snprintf(missing, sizeof missing, "%s/none.tsv", dir);
    CHECK_INT(history_load(missing, 0, &db), 0);
    CHECK_INT(db.n, 0);
    history_free(&db);

    /* Rotation keeps the newest half on a line boundary. */
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    for (int i = 0; i < 2000; i++)
        fprintf(f, "%d\tdisk:/\t0\t%d.000\n", 1700000000 + i, i);
    fclose(f);
    CHECK_INT(history_rotate(path, 16384), 0);
    struct stat sb;
    CHECK(stat(path, &sb) == 0 && sb.st_size <= 8192 && sb.st_size > 4096);
    CHECK_INT(history_load(path, 0, &db), 0);
    CHECK(db.n > 100);
    CHECK_NEAR(db.pts[db.n - 1].value, 1999, 0);
    CHECK_INT(db.pts[db.n - 1].t - db.pts[0].t, (long long)db.n - 1); /* contiguous, no torn line */
    history_free(&db);
    CHECK_INT(history_rotate(path, 1 << 20), 0); /* under cap: untouched */
    tmpdir_remove(dir);
}
