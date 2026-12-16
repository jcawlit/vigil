/* test_main.c — runner, temp-dir helpers, and config / JSON / util suites. */
#include "test.h"
#include "config.h"
#include "json.h"
#include "util.h"

#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

int t_pass, t_fail;

const char *tmpdir_new(char *buf, size_t len)
{
    const char *base = getenv("TMPDIR");
    snprintf(buf, len, "%s/vigil-test-XXXXXX", base && *base ? base : "/tmp");
    return mkdtemp(buf);
}

void tmpdir_remove(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st;
        if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode))
            tmpdir_remove(p);
        else
            unlink(p);
    }
    closedir(d);
    rmdir(dir);
}

void write_file(const char *path, size_t bytes, long age_sec)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0)
        return;
    char block[4096];
    memset(block, 'x', sizeof block);
    while (bytes > 0) {
        size_t n = bytes < sizeof block ? bytes : sizeof block;
        if (write(fd, block, n) != (ssize_t)n)
            break;
        bytes -= n;
    }
    close(fd);
    struct timespec ts[2];
    ts[0].tv_sec = ts[1].tv_sec = time(NULL) - age_sec;
    ts[0].tv_nsec = ts[1].tv_nsec = 0;
    utimensat(AT_FDCWD, path, ts, 0);
}

/* ---- config -------------------------------------------------------------- */

static const char *SAMPLE =
    "[general]\n"
    "interval_sec = 30\n"
    "state_dir = /var/lib/vigil\n"
    "alert_cooldown_sec = 1800\n"
    "# Optional webhook:\n"
    "webhook_type = ntfy\n"
    "webhook_url = https://ntfy.sh/my-home-server   # inline comment\n"
    "\n"
    "[host]\n"
    "mem_warn_pct = 80\n"
    "mem_crit_pct = 92\n"
    "cpu_warn_pct = 85\n"
    "load_warn = 4.0\n"
    "\n"
    "[disk /]\n"
    "warn_pct = 80\n"
    "crit_pct = 90\n"
    "\n"
    "; semicolon comment\n"
    "[docker audiobookshelf]\n"
    "container = audiobookshelf\n"
    "max_restarts = 3\n"
    "\n"
    "[http audiobookshelf]\n"
    "url = http://127.0.0.1:13378/status#frag\n"
    "expect_status = 200\n"
    "timeout_ms = 3000\n"
    "\n"
    "[tcp smb]\n"
    "host = 127.0.0.1\n"
    "port = 445\n"
    "timeout_ms = 2000\n"
    "\n"
    "[backup audiobooks]\n"
    "path = /mnt/backups/audiobooks\n"
    "max_age_hours = 26\n"
    "min_size_mb = 10\n"
    "max_drop_pct = 50\n"
    "\n"
    "[smart /dev/sda]\n";

static vg_config g_cfg; /* ~90 KB: keep off the stack */

static void expect_error(const char *text, const char *needle)
{
    char err[512] = "";
    int rc = config_parse(&g_cfg, text, "t.conf", err, sizeof err);
    CHECK_INT(rc, -1);
    CHECK_CONTAINS(err, needle);
}

void suite_config(void)
{
    char err[512] = "";
    CHECK_INT(config_parse(&g_cfg, SAMPLE, "t.conf", err, sizeof err), 0);
    CHECK_STR(err, "");
    CHECK_INT(g_cfg.interval_sec, 30);
    CHECK_INT(g_cfg.alert_cooldown_sec, 1800);
    CHECK_STR(g_cfg.webhook_type, "ntfy");
    CHECK_STR(g_cfg.webhook_url, "https://ntfy.sh/my-home-server");
    CHECK_NEAR(g_cfg.host.load_warn, 4.0, 1e-9);
    CHECK_NEAR(g_cfg.host.mem_crit_pct, 92, 1e-9);
    CHECK_INT(g_cfg.ndisks, 1);
    CHECK_STR(g_cfg.disks[0].path, "/");
    CHECK_INT(g_cfg.disks[0].crit_pct, 90);
    CHECK_INT(g_cfg.ndockers, 1);
    CHECK_STR(g_cfg.dockers[0].container, "audiobookshelf");
    CHECK_INT(g_cfg.nhttps, 1);
    CHECK_STR(g_cfg.https[0].url, "http://127.0.0.1:13378/status#frag");
    CHECK_INT(g_cfg.ntcps, 1);
    CHECK_INT(g_cfg.tcps[0].port, 445);
    CHECK_INT(g_cfg.nbackups, 1);
    CHECK_NEAR(g_cfg.backups[0].max_drop_pct, 50, 1e-9);
    CHECK_INT(g_cfg.nsmarts, 1);
    CHECK_INT(g_cfg.smarts[0].temp_warn_c, 55); /* default */

    /* Defaults when sections are missing; docker container defaults to the name. */
    CHECK_INT(config_parse(&g_cfg, "[docker jellyfin]\n", "t.conf", err, sizeof err), 0);
    CHECK_STR(g_cfg.dockers[0].container, "jellyfin");
    CHECK_INT(g_cfg.dockers[0].max_restarts, 3);
    CHECK_INT(g_cfg.host.enabled, 1);
    CHECK_STR(g_cfg.state_dir, "/var/lib/vigil");
    CHECK_INT(config_parse(&g_cfg, "", "t.conf", err, sizeof err), 0);
    CHECK_INT(config_parse(&g_cfg, "[host]\nenabled = no\n", "t.conf", err, sizeof err), 0);
    CHECK_INT(g_cfg.host.enabled, 0);

    /* Errors carry file:line. */
    expect_error("[general]\ninterval_sec = 30\nbogus = 1\n", "t.conf:3: unknown key 'bogus'");
    expect_error("[nope]\n", "t.conf:1: unknown section [nope]");
    expect_error("\n\n[host]\nmem_warn_pct = lots\n", "t.conf:4: mem_warn_pct: expected a number");
    expect_error("[general]\ninterval_sec = 0\n", "t.conf:2: interval_sec: 0 out of range");
    expect_error("[general]\ninterval_sec = 3.5\n", "expected an integer");
    expect_error("[tcp a]\nhost=x\nport=1\n[tcp a]\n", "t.conf:4: duplicate section [tcp a]");
    expect_error("interval_sec = 5\n", "t.conf:1: 'interval_sec' appears before any [section]");
    expect_error("[general\n", "unterminated section header");
    expect_error("[general] junk\n", "unexpected text after section header");
    expect_error("[disk]\n", "needs a name");
    expect_error("[host x]\n", "does not take a name");
    expect_error("[general]\njust words\n", "expected 'key = value'");
    expect_error("[host]\n= 5\n", "missing key");
    expect_error("[http web]\ntimeout_ms = 100\n", "t.conf:1: [http web] url must start with http");
    expect_error("[http web]\nurl = ftp://x\n", "url must start with http");
    expect_error("[tcp db]\nhost = 127.0.0.1\n", "[tcp db] needs both host and port");
    expect_error("[tcp db]\nhost = h\nport = 70000\n", "port: 70000 out of range");
    expect_error("[disk /]\nwarn_pct = 95\ncrit_pct = 90\n", "warn_pct must not exceed crit_pct");
    expect_error("[disk relative]\n", "path must be absolute");
    expect_error("[docker x]\ncontainer = ../../etc\n", "container may only contain");
    expect_error("[backup b]\n", "needs an absolute path");
    expect_error("[smart sda]\n", "device must start with /dev/");
    expect_error("[general]\nwebhook_type = slack\n", "webhook_type must be");
    expect_error("[general]\nwebhook_type = discord\n", "needs webhook_url");
    expect_error("[host]\nmem_warn_pct = 95\nmem_crit_pct = 90\n", "warn thresholds");
    expect_error("[host]\nenabled = maybe\n", "expected yes/no");

    char longline[1500];
    memset(longline, 'a', sizeof longline - 1);
    longline[sizeof longline - 1] = '\0';
    expect_error(longline, "line too long");

    /* Too many items of one type. */
    char many[8192];
    size_t off = 0;
    for (int i = 0; i <= VG_MAX_ITEMS; i++)
        off += (size_t)snprintf(many + off, sizeof many - off, "[docker c%d]\n", i);
    expect_error(many, "too many [docker] sections");

    /* Loading a missing file is an error, not a crash. */
    CHECK_INT(config_load(&g_cfg, "/nonexistent/vigil.conf", err, sizeof err), -1);
    CHECK_CONTAINS(err, "cannot read config");
    CHECK_STR(config_find("/x/explicit.conf"), "/x/explicit.conf");
}

/* ---- JSON ---------------------------------------------------------------- */

static json_tok g_toks[512];

static int parse(json_doc *d, const char *s)
{
    return json_parse(d, s, strlen(s), g_toks, (int)(sizeof g_toks / sizeof g_toks[0]));
}

void suite_json(void)
{
    json_doc d;
    const char *doc = "{ \"State\": {\"Status\":\"running\",\"Running\":true,\"OOMKilled\":false,"
                      "\"ExitCode\":0,\"Health\":{\"Status\":\"healthy\",\"Log\":[1,2,{\"x\":null}]}},"
                      "\"RestartCount\": 12, \"Name\":\"/caf\\u00e9 \\\"q\\\"\\n\", \"Neg\": -1.5e3,"
                      "\"Emoji\":\"\\ud83d\\ude00\", \"Names\":[\"/a\",\"/b\"], \"Empty\":{}, \"E2\":[] }";
    int n = parse(&d, doc);
    CHECK(n > 20);
    char s[64];
    int b = -1;
    double v = 0;
    CHECK_INT(json_str(&d, json_path(&d, 0, "State.Status"), s, sizeof s), 0);
    CHECK_STR(s, "running");
    CHECK_INT(json_str(&d, json_path(&d, 0, "State.Health.Status"), s, sizeof s), 0);
    CHECK_STR(s, "healthy");
    CHECK_INT(json_bool(&d, json_path(&d, 0, "State.Running"), &b), 0);
    CHECK_INT(b, 1);
    CHECK_INT(json_bool(&d, json_path(&d, 0, "State.OOMKilled"), &b), 0);
    CHECK_INT(b, 0);
    CHECK_INT(json_num(&d, json_path(&d, 0, "RestartCount"), &v), 0);
    CHECK_NEAR(v, 12, 0);
    CHECK_INT(json_num(&d, json_path(&d, 0, "Neg"), &v), 0);
    CHECK_NEAR(v, -1500, 0);
    CHECK_INT(json_str(&d, json_path(&d, 0, "Name"), s, sizeof s), 0);
    CHECK_STR(s, "/caf\xc3\xa9 \"q\"\n");
    CHECK_INT(json_str(&d, json_path(&d, 0, "Emoji"), s, sizeof s), 0);
    CHECK_STR(s, "\xf0\x9f\x98\x80");
    CHECK_INT(json_str(&d, json_path(&d, 0, "Names.1"), s, sizeof s), 0);
    CHECK_STR(s, "/b");
    CHECK_INT(d.toks[json_path(&d, 0, "State.Health.Log.2.x")].type, JSON_NULL);
    CHECK_INT(json_path(&d, 0, "State.Missing"), -1);
    CHECK_INT(json_path(&d, 0, "Names.7"), -1);
    CHECK_INT(json_str(&d, json_path(&d, 0, "RestartCount"), s, sizeof s), -1); /* wrong type */
    CHECK_INT(d.toks[json_path(&d, 0, "Empty")].size, 0);

    /* Truncating output buffers never splits a UTF-8 sequence. */
    char tiny[6];
    CHECK_INT(json_str(&d, json_path(&d, 0, "Name"), tiny, sizeof tiny), 0);
    CHECK_STR(tiny, "/caf");

    /* Scalars at top level. */
    CHECK_INT(parse(&d, " 42 "), 1);
    CHECK_INT(parse(&d, "\"x\""), 1);
    CHECK_INT(parse(&d, "null"), 1);

    /* Malformed / truncated input must be rejected cleanly. */
    const char *bad[] = {"", "{", "{\"a\":}", "[1,]", "{\"a\" 1}", "tru", "01", "\"abc", "\"\\x\"",
                         "\"a\x01\"", "{} x", "[1 2]", "{\"a\":1,}", "-", "1.", "1e", "[", "{\"a\"",
                         "\"\\u12\"", "nul", "{1:2}", "[\"a\",]"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        int rc = parse(&d, bad[i]);
        if (rc >= 0)
            fprintf(stderr, "    accepted bad json #%zu: %s\n", i, bad[i]);
        CHECK(rc < 0);
    }
    CHECK_INT(parse(&d, "\"abc"), JSON_ERR_PART);
    CHECK_INT(parse(&d, "{\"a\":1,}"), JSON_ERR_INVAL);

    /* Depth limit. */
    char deep[200];
    memset(deep, '[', 100);
    memset(deep + 100, ']', 99);
    deep[199] = '\0';
    CHECK_INT(parse(&d, deep), JSON_ERR_DEPTH);

    /* Token capacity. */
    json_tok few[3];
    CHECK_INT(json_parse(&d, "[1,2,3,4]", 9, few, 3), JSON_ERR_NOMEM);

    /* Fuzz: every truncated prefix fails; random corruption never crashes. */
    size_t len = strlen(doc);
    int prefix_ok = 1;
    for (size_t cut = 0; cut < len; cut++)
        if (json_parse(&d, doc, cut, g_toks, 512) >= 0)
            prefix_ok = 0;
    CHECK(prefix_ok);
    char mut[1024];
    unsigned seed = 12345;
    for (int iter = 0; iter < 5000; iter++) {
        memcpy(mut, doc, len);
        for (int k = 0; k < 1 + iter % 4; k++) {
            seed = seed * 1103515245u + 12345u;
            size_t pos = (seed >> 8) % len;
            seed = seed * 1103515245u + 12345u;
            mut[pos] = (char)(seed >> 16);
        }
        int rc = json_parse(&d, mut, len, g_toks, 512);
        if (rc > 0) { /* if it still parses, every accessor must be safe */
            (void)json_str(&d, json_path(&d, 0, "Name"), s, sizeof s);
            (void)json_skip(&d, 0);
        }
    }
    CHECK(1);

    /* Escaping. */
    char e[64];
    json_escape("a\"b\\c\n\x01", e, sizeof e);
    CHECK_STR(e, "a\\\"b\\\\c\\n\\u0001");
    json_escape("abcdef", e, 4);
    CHECK_STR(e, "abc");
}

/* ---- util ---------------------------------------------------------------- */

void suite_util(void)
{
    char b[8];
    CHECK_INT(vg_strlcpy(b, "hello world", sizeof b), 11);
    CHECK_STR(b, "hello w");
    char t[] = "  \tx y \r\n";
    CHECK_STR(vg_trim(t), "x y");
    long l;
    double dv;
    CHECK_INT(vg_parse_long("42", &l), 0);
    CHECK_INT(vg_parse_long("42x", &l), -1);
    CHECK_INT(vg_parse_long("", &l), -1);
    CHECK_INT(vg_parse_double("2.5", &dv), 0);
    CHECK_INT(vg_parse_double("nan", &dv), -1);
    CHECK_INT(vg_parse_double("1e999", &dv), -1);
    char dur[32];
    vg_fmt_duration(29 * 86400 + 3 * 3600 + 5, dur, sizeof dur);
    CHECK_STR(dur, "29d 3h");
    vg_fmt_duration(125, dur, sizeof dur);
    CHECK_STR(dur, "2m 5s");
    CHECK_INT(vg_worse(VG_OK, VG_WARN), VG_WARN);
    CHECK_INT(vg_worse(VG_CRIT, VG_WARN), VG_CRIT);
    CHECK_INT(vg_worse(VG_SKIP, VG_OK), VG_OK);
    CHECK_INT(vg_worse(VG_SKIP, VG_WARN), VG_WARN);

    vg_result r[3];
    vg_result_init(&r[0], VG_K_DISK, "/");
    vg_result_init(&r[1], VG_K_TCP, "db");
    vg_result_init(&r[2], VG_K_SMART, "/dev/sda");
    CHECK_INT(vg_exit_code(r, 3), 0);
    vg_result_add(&r[2], VG_SKIP, "no smartctl");
    CHECK_INT(r[2].status, VG_SKIP);
    CHECK_INT(vg_exit_code(r, 3), 0);
    vg_result_add(&r[1], VG_WARN, "slow");
    vg_result_add(&r[1], VG_CRIT, "down");
    vg_result_add(&r[1], VG_WARN, "x");
    CHECK_INT(r[1].status, VG_CRIT);
    CHECK_STR(r[1].msg, "slow; down; x");
    CHECK_INT(vg_exit_code(r, 3), 2);
    char key[VG_KEY_MAX];
    vg_result_key(&r[0], key, sizeof key);
    CHECK_STR(key, "disk:/");
    CHECK(vg_hash("disk:/") != vg_hash("disk:/home"));

    char dir[256];
    CHECK(tmpdir_new(dir, sizeof dir) != NULL);
    char deep[400];
    snprintf(deep, sizeof deep, "%s/a/b/c", dir);
    CHECK_INT(vg_mkdir_p(deep, 0755), 0);
    struct stat st;
    CHECK(stat(deep, &st) == 0 && S_ISDIR(st.st_mode));
    tmpdir_remove(dir);
}

/* ---- runner ---------------------------------------------------------------- */

typedef struct {
    const char *name;
    void (*fn)(void);
} suite;

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    const suite suites[] = {
        {"config", suite_config},         {"json", suite_json},
        {"util", suite_util},             {"host /proc parsers", suite_host},
        {"disk + forecast", suite_disk},  {"backup", suite_backup},
        {"smart", suite_smart},           {"history", suite_history},
        {"alert state machine", suite_alert}, {"http parsing", suite_http_parse},
        {"docker inspect eval", suite_docker_eval}, {"report", suite_report},
        {"init discovery", suite_init}, {"config lookup", suite_config_find},   {"exec (fork/execvp)", suite_exec},
        {"systemd services", suite_systemd}, {"service details", suite_svc}, {"shell quoting", suite_cmd},
        {"explain commands", suite_explain},     {"report commands", suite_report_cmds}, {"guided checks", suite_guidance},
        {"mock docker unix socket", suite_mock_docker},
        {"mock tcp/http server", suite_mock_net},
        {"daemon cycle", suite_daemon},
    };
    for (size_t i = 0; i < sizeof suites / sizeof suites[0]; i++) {
        int before_fail = t_fail, before_pass = t_pass;
        suites[i].fn();
        printf("  %-28s %4d checks  %s\n", suites[i].name, (t_pass - before_pass) + (t_fail - before_fail),
               t_fail == before_fail ? "ok" : "FAILED");
    }
    printf("\n%d passed, %d failed\n", t_pass, t_fail);
    return t_fail ? 1 : 0;
}
