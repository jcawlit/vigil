/* util.c — see util.h. */
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

size_t vg_strlcpy(char *dst, const char *src, size_t size)
{
    size_t n = strlen(src);
    if (size > 0) {
        size_t c = n < size - 1 ? n : size - 1;
        memcpy(dst, src, c);
        dst[c] = '\0';
    }
    return n;
}

char *vg_trim(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
        s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
        s[--n] = '\0';
    return s;
}

int vg_starts_with(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

const char *vg_memfind(const char *hay, size_t hlen, const char *needle)
{
    size_t nlen = strlen(needle);
    if (nlen == 0 || hlen < nlen)
        return NULL;
    for (size_t i = 0; i + nlen <= hlen; i++)
        if (hay[i] == needle[0] && memcmp(hay + i, needle, nlen) == 0)
            return hay + i;
    return NULL;
}

int vg_parse_long(const char *s, long *out)
{
    char *end = NULL;
    if (!s || !*s)
        return -1;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0')
        return -1;
    *out = v;
    return 0;
}

int vg_parse_double(const char *s, double *out)
{
    char *end = NULL;
    if (!s || !*s)
        return -1;
    errno = 0;
    double v = strtod(s, &end);
    if (errno != 0 || end == s || *end != '\0' || !isfinite(v))
        return -1;
    *out = v;
    return 0;
}

uint32_t vg_hash(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (unsigned char)*s;
        h *= 16777619u;
    }
    return h;
}

int vg_read_file(const char *path, char *buf, size_t cap, size_t *len_out)
{
    if (cap == 0)
        return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    size_t used = 0;
    while (used < cap - 1) {
        ssize_t n = read(fd, buf + used, cap - 1 - used);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            int e = errno;
            close(fd);
            errno = e;
            return -1;
        }
        if (n == 0)
            break;
        used += (size_t)n;
    }
    buf[used] = '\0';
    close(fd);
    if (len_out)
        *len_out = used;
    return 0;
}

int vg_write_all(int fd, const void *buf, size_t len)
{
    const char *p = buf;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

int vg_mkdir_p(const char *path, mode_t mode)
{
    char tmp[VG_PATH_MAX];
    if (vg_strlcpy(tmp, path, sizeof tmp) >= sizeof tmp)
        return -1;
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = '\0';
        if (mkdir(tmp, mode) != 0 && errno != EEXIST)
            return -1;
        *p = '/';
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST)
        return -1;
    return 0;
}

int vg_set_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0)
        return -1;
    int fdfl = fcntl(fd, F_GETFD);
    if (fdfl < 0 || fcntl(fd, F_SETFD, fdfl | FD_CLOEXEC) < 0)
        return -1;
    return 0;
}

double vg_now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0.0;
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

void vg_sleep_ms(int ms)
{
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
    /* Interrupted sleeps return early on purpose: callers re-check flags. */
    (void)nanosleep(&ts, NULL);
}

void vg_fmt_duration(double sec, char *buf, size_t len)
{
    if (sec < 0)
        sec = 0;
    long s = (long)sec;
    if (s >= 86400)
        snprintf(buf, len, "%ldd %ldh", s / 86400, (s % 86400) / 3600);
    else if (s >= 3600)
        snprintf(buf, len, "%ldh %ldm", s / 3600, (s % 3600) / 60);
    else if (s >= 60)
        snprintf(buf, len, "%ldm %lds", s / 60, s % 60);
    else
        snprintf(buf, len, "%lds", s);
}

void vg_fmt_clock(time_t t, char *buf, size_t len)
{
    struct tm tm;
    if (localtime_r(&t, &tm) == NULL || strftime(buf, len, "%Y-%m-%d %H:%M:%S", &tm) == 0)
        snprintf(buf, len, "%lld", (long long)t);
}

const char *vg_status_str(vg_status s)
{
    switch (s) {
    case VG_OK: return "OK";
    case VG_WARN: return "WARN";
    case VG_CRIT: return "CRIT";
    case VG_SKIP: return "SKIP";
    }
    return "?";
}

const char *vg_kind_str(vg_kind k)
{
    static const char *names[VG_K_COUNT] = {"host", "disk", "docker", "http", "tcp", "backup", "smart", "systemd"};
    return (unsigned)k < VG_K_COUNT ? names[k] : "?";
}

int vg_status_rank(vg_status s)
{
    return s == VG_CRIT ? 2 : s == VG_WARN ? 1 : 0;
}

vg_status vg_worse(vg_status a, vg_status b)
{
    if (vg_status_rank(a) != vg_status_rank(b))
        return vg_status_rank(a) > vg_status_rank(b) ? a : b;
    return a == VG_OK ? a : b; /* OK beats SKIP when equal rank */
}

int vg_exit_code(const vg_result *r, int n)
{
    int worst = 0;
    for (int i = 0; i < n; i++)
        if (vg_status_rank(r[i].status) > worst)
            worst = vg_status_rank(r[i].status);
    return worst; /* 0 OK, 1 WARN, 2 CRIT */
}

void vg_result_init(vg_result *r, vg_kind kind, const char *name)
{
    memset(r, 0, sizeof *r);
    r->kind = kind;
    r->status = VG_OK;
    r->uptime_pct = -1.0;
    vg_strlcpy(r->name, name, sizeof r->name);
}

void vg_result_add(vg_result *r, vg_status st, const char *fmt, ...)
{
    char part[VG_MSG_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(part, sizeof part, fmt, ap);
    va_end(ap);

    /* SKIP only applies when nothing worse was found. */
    if (st == VG_SKIP)
        r->status = (r->status == VG_OK) ? VG_SKIP : r->status;
    else
        r->status = vg_worse(r->status, st);

    size_t used = strlen(r->msg);
    if (used > 0 && used + 2 < sizeof r->msg) {
        memcpy(r->msg + used, "; ", 3);
        used += 2;
    }
    if (used < sizeof r->msg)
        vg_strlcpy(r->msg + used, part, sizeof r->msg - used);
}

void vg_result_key(const vg_result *r, char *buf, size_t len)
{
    snprintf(buf, len, "%s:%s", vg_kind_str(r->kind), r->name);
}

void vg_hostname(char *buf, size_t len)
{
    if (len == 0)
        return;
    if (gethostname(buf, len) != 0)
        vg_strlcpy(buf, "localhost", len);
    buf[len - 1] = '\0';
}
