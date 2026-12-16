/* test.h — a deliberately tiny assertion framework. */
#ifndef VIGIL_TEST_H
#define VIGIL_TEST_H

#include <math.h>
#include <stdio.h>
#include <string.h>

extern int t_pass, t_fail;

#define CHECK(c)                                                                       \
    do {                                                                               \
        if (c) {                                                                       \
            t_pass++;                                                                  \
        } else {                                                                       \
            t_fail++;                                                                  \
            fprintf(stderr, "    FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);           \
        }                                                                              \
    } while (0)

#define CHECK_INT(a, b)                                                                \
    do {                                                                               \
        long long a_ = (long long)(a), b_ = (long long)(b);                            \
        if (a_ == b_) {                                                                \
            t_pass++;                                                                  \
        } else {                                                                       \
            t_fail++;                                                                  \
            fprintf(stderr, "    FAIL %s:%d: %s == %lld, expected %lld\n", __FILE__,   \
                    __LINE__, #a, a_, b_);                                             \
        }                                                                              \
    } while (0)

#define CHECK_NEAR(a, b, eps)                                                          \
    do {                                                                               \
        double a_ = (a), b_ = (b);                                                     \
        if (fabs(a_ - b_) <= (eps)) {                                                  \
            t_pass++;                                                                  \
        } else {                                                                       \
            t_fail++;                                                                  \
            fprintf(stderr, "    FAIL %s:%d: %s == %g, expected %g\n", __FILE__,       \
                    __LINE__, #a, a_, b_);                                             \
        }                                                                              \
    } while (0)

#define CHECK_STR(a, b)                                                                \
    do {                                                                               \
        const char *a_ = (a), *b_ = (b);                                               \
        if (a_ && b_ && strcmp(a_, b_) == 0) {                                         \
            t_pass++;                                                                  \
        } else {                                                                       \
            t_fail++;                                                                  \
            fprintf(stderr, "    FAIL %s:%d: %s == \"%s\", expected \"%s\"\n",         \
                    __FILE__, __LINE__, #a, a_ ? a_ : "(null)", b_ ? b_ : "(null)");   \
        }                                                                              \
    } while (0)

#define CHECK_CONTAINS(hay, needle)                                                    \
    do {                                                                               \
        const char *h_ = (hay), *n_ = (needle);                                        \
        if (h_ && strstr(h_, n_)) {                                                    \
            t_pass++;                                                                  \
        } else {                                                                       \
            t_fail++;                                                                  \
            fprintf(stderr, "    FAIL %s:%d: \"%s\" does not contain \"%s\"\n",        \
                    __FILE__, __LINE__, h_ ? h_ : "(null)", n_);                       \
        }                                                                              \
    } while (0)

/* Temp directory helpers (tests/test_main.c). */
const char *tmpdir_new(char *buf, size_t len);
void tmpdir_remove(const char *dir);
void write_file(const char *path, size_t bytes, long age_sec);

/* Suites. */
void suite_config(void);
void suite_json(void);
void suite_util(void);
void suite_host(void);
void suite_disk(void);
void suite_backup(void);
void suite_smart(void);
void suite_history(void);
void suite_alert(void);
void suite_http_parse(void);
void suite_docker_eval(void);
void suite_report(void);
void suite_init(void);
void suite_config_find(void);
void suite_systemd(void);
void suite_svc(void);
void suite_cmd(void);
void suite_explain(void);
void suite_report_cmds(void);
void suite_guidance(void);
void suite_exec(void);
void suite_mock_docker(void);
void suite_mock_net(void);
void suite_daemon(void);

#endif
