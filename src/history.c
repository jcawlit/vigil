/* history.c — see history.h. */
#include "history.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define HIST_LINE_MAX 256

int history_parse_line(const char *line, time_t *t, char *key, size_t keylen, int *status, double *value)
{
    char buf[HIST_LINE_MAX];
    if (vg_strlcpy(buf, line, sizeof buf) >= sizeof buf)
        return -1;
    char *save = NULL;
    char *f_t = strtok_r(buf, "\t\n", &save);
    char *f_k = strtok_r(NULL, "\t\n", &save);
    char *f_s = strtok_r(NULL, "\t\n", &save);
    char *f_v = strtok_r(NULL, "\t\n", &save);
    long lt, ls;
    double v;
    if (!f_v || vg_parse_long(f_t, &lt) != 0 || vg_parse_long(f_s, &ls) != 0 || vg_parse_double(f_v, &v) != 0)
        return -1;
    if (lt <= 0 || ls < 0 || ls > 3)
        return -1;
    *t = (time_t)lt;
    *status = (int)ls;
    *value = v;
    vg_strlcpy(key, f_k, keylen);
    return 0;
}

int history_add(hist_db *db, time_t t, uint32_t key, int status, double value)
{
    if (db->n == db->cap) {
        size_t nc = db->cap ? db->cap * 2 : 1024;
        hist_point *np = realloc(db->pts, nc * sizeof *np);
        if (!np)
            return -1;
        db->pts = np;
        db->cap = nc;
    }
    db->pts[db->n++] = (hist_point){t, key, status, value};
    return 0;
}

void history_free(hist_db *db)
{
    free(db->pts);
    db->pts = NULL;
    db->n = db->cap = 0;
}

int history_load(const char *path, time_t since, hist_db *db)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return errno == ENOENT ? 0 : -1;
    char line[HIST_LINE_MAX], key[VG_KEY_MAX];
    int rc = 0;
    while (fgets(line, sizeof line, f)) {
        time_t t;
        int st;
        double v;
        if (history_parse_line(line, &t, key, sizeof key, &st, &v) != 0 || t < since)
            continue; /* skip corrupt / old lines */
        if (history_add(db, t, vg_hash(key), st, v) != 0) {
            rc = -1;
            break;
        }
    }
    fclose(f);
    return rc;
}

double history_uptime_pct(const hist_point *p, size_t n, uint32_t key, time_t since, time_t now)
{
    /* Each sample's status holds until the next sample (or now). A sample taken
     * before `since` still defines the state at the start of the window. */
    double up = 0, total = 0;
    const hist_point *prev = NULL;
    for (size_t i = 0; i <= n; i++) {
        const hist_point *cur = NULL;
        if (i < n) {
            if (p[i].key != key)
                continue;
            cur = &p[i];
        }
        if (prev && prev->status != VG_SKIP) {
            time_t start = prev->t > since ? prev->t : since;
            time_t end = cur ? cur->t : now;
            double span = end > start ? (double)(end - start) : 0;
            total += span;
            if (prev->status != VG_CRIT)
                up += span;
        }
        prev = cur;
    }
    if (total <= 0)
        return -1;
    return 100.0 * up / total;
}

static int mark_find(hist_marks *m, uint32_t key)
{
    for (int i = 0; i < m->n; i++)
        if (m->key[i] == key)
            return i;
    if (m->n >= VG_MAX_RESULTS)
        return -1;
    m->key[m->n] = key;
    m->t[m->n] = 0;
    m->status[m->n] = -1;
    return m->n++;
}

int history_record(const char *path, const vg_result *r, int n, time_t now, int sample_sec, hist_marks *m)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0)
        return -1;
    int written = 0;
    for (int i = 0; i < n; i++) {
        char key[VG_KEY_MAX], line[HIST_LINE_MAX];
        vg_result_key(&r[i], key, sizeof key);
        int mi = mark_find(m, vg_hash(key));
        if (mi >= 0 && m->status[mi] == (int)r[i].status && now - m->t[mi] < sample_sec)
            continue;
        int len = snprintf(line, sizeof line, "%lld\t%s\t%d\t%.3f\n", (long long)now, key,
                           (int)r[i].status, r[i].metric);
        if (len <= 0 || (size_t)len >= sizeof line)
            continue;
        if (vg_write_all(fd, line, (size_t)len) != 0) {
            close(fd);
            return -1;
        }
        if (mi >= 0) {
            m->t[mi] = now;
            m->status[mi] = (int)r[i].status;
        }
        written++;
    }
    if (close(fd) != 0)
        return -1;
    return written;
}

int history_rotate(const char *path, size_t max_bytes)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return errno == ENOENT ? 0 : -1;
    if ((size_t)st.st_size <= max_bytes)
        return 0;

    size_t size = (size_t)st.st_size;
    char *buf = malloc(size + 1); /* owned here */
    if (!buf)
        return -1;
    size_t len = 0;
    if (vg_read_file(path, buf, size + 1, &len) != 0) {
        free(buf);
        return -1;
    }
    /* Keep the newest ~half, starting at a line boundary. */
    size_t start = len > max_bytes / 2 ? len - max_bytes / 2 : 0;
    while (start < len && start > 0 && buf[start - 1] != '\n')
        start++;

    char tmp[VG_PATH_MAX + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    int rc = -1;
    if (fd >= 0) {
        rc = vg_write_all(fd, buf + start, len - start);
        if (close(fd) != 0)
            rc = -1;
        if (rc == 0 && rename(tmp, path) != 0)
            rc = -1;
        if (rc != 0)
            unlink(tmp);
    }
    free(buf);
    return rc;
}
