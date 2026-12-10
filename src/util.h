/*
 * util.h — small, dependency-free helpers: bounded strings, files, time,
 * status arithmetic. No function here allocates heap memory.
 */
#ifndef VIGIL_UTIL_H
#define VIGIL_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include "vigil.h"

#if defined(__GNUC__) || defined(__clang__)
#define VG_PRINTF(a, b) __attribute__((format(printf, a, b)))
#else
#define VG_PRINTF(a, b)
#endif

#define VG_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* Strings (always NUL-terminate, never overflow). */
size_t vg_strlcpy(char *dst, const char *src, size_t size);
char *vg_trim(char *s);
int vg_starts_with(const char *s, const char *prefix);
const char *vg_memfind(const char *hay, size_t hlen, const char *needle);
int vg_parse_long(const char *s, long *out);     /* strict, whole string */
int vg_parse_double(const char *s, double *out); /* strict, finite */
uint32_t vg_hash(const char *s);                 /* FNV-1a */

/* Files and fds. */
int vg_read_file(const char *path, char *buf, size_t cap, size_t *len_out);
int vg_write_all(int fd, const void *buf, size_t len);
int vg_mkdir_p(const char *path, mode_t mode);
int vg_set_nonblock(int fd);

/* Time. */
double vg_now_ms(void); /* monotonic milliseconds */
void vg_sleep_ms(int ms);
void vg_fmt_duration(double sec, char *buf, size_t len);
void vg_fmt_clock(time_t t, char *buf, size_t len);

/* Status helpers. */
const char *vg_status_str(vg_status s);
const char *vg_kind_str(vg_kind k);
int vg_status_rank(vg_status s); /* SKIP ranks with OK */
vg_status vg_worse(vg_status a, vg_status b);
int vg_exit_code(const vg_result *r, int n);

/* Results. */
void vg_result_init(vg_result *r, vg_kind kind, const char *name);
void vg_result_add(vg_result *r, vg_status st, const char *fmt, ...) VG_PRINTF(3, 4);
void vg_result_key(const vg_result *r, char *buf, size_t len);

void vg_hostname(char *buf, size_t len);

#endif
