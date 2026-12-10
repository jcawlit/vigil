/* check_backup.c — freshness, minimum size and size-drop detection. */
#include "check_backup.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define MB (1024.0 * 1024.0)

static void consider(backup_scan *s, const char *name, const struct stat *st)
{
    s->files++;
    if (s->files == 1 || st->st_mtime > s->newest_mtime) {
        if (s->files > 1) {
            s->prev_mtime = s->newest_mtime;
            s->prev_bytes = s->newest_bytes;
        }
        s->newest_mtime = st->st_mtime;
        s->newest_bytes = (double)st->st_size;
        vg_strlcpy(s->newest, name, sizeof s->newest);
    } else if (s->prev_bytes < 0 || st->st_mtime > s->prev_mtime) {
        s->prev_mtime = st->st_mtime;
        s->prev_bytes = (double)st->st_size;
    }
}

int backup_scan_path(const char *path, backup_scan *s)
{
    memset(s, 0, sizeof *s);
    s->prev_bytes = -1;
    struct stat st;
    if (stat(path, &st) != 0)
        return -1;
    if (S_ISREG(st.st_mode)) {
        const char *base = strrchr(path, '/');
        consider(s, base ? base + 1 : path, &st);
        return 0;
    }
    if (!S_ISDIR(st.st_mode)) {
        errno = EINVAL;
        return -1;
    }
    DIR *d = opendir(path);
    if (!d)
        return -1;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.')
            continue;
        char full[VG_PATH_MAX + 256];
        int n = snprintf(full, sizeof full, "%s/%s", path, e->d_name);
        if (n < 0 || (size_t)n >= sizeof full)
            continue;
        if (stat(full, &st) == 0 && S_ISREG(st.st_mode))
            consider(s, e->d_name, &st);
    }
    closedir(d);
    return 0;
}

void backup_evaluate(const vg_backup_cfg *c, const backup_scan *s, time_t now, vg_result *r)
{
    vg_backup_detail *b = &r->d.backup;
    b->files = s->files;
    if (s->files == 0) {
        vg_result_add(r, VG_CRIT, "no backup files found");
        return;
    }
    vg_strlcpy(b->newest, s->newest, sizeof b->newest);
    b->age_hours = (double)(now - s->newest_mtime) / 3600.0;
    if (b->age_hours < 0)
        b->age_hours = 0;
    b->size_mb = s->newest_bytes / MB;
    b->prev_size_mb = s->prev_bytes >= 0 ? s->prev_bytes / MB : -1;
    b->drop_pct = 0;
    r->has_detail = 1;
    r->metric = b->age_hours;

    if (b->age_hours > c->max_age_hours)
        vg_result_add(r, VG_CRIT, "newest backup is %.1fh old (max %.0fh)", b->age_hours, c->max_age_hours);
    if (c->min_size_mb > 0 && b->size_mb < c->min_size_mb)
        vg_result_add(r, VG_CRIT, "newest backup is %.1f MB (min %.0f MB)", b->size_mb, c->min_size_mb);
    if (s->prev_bytes > 0) {
        double drop = 100.0 * (s->prev_bytes - s->newest_bytes) / s->prev_bytes;
        b->drop_pct = drop > 0 ? drop : 0;
        if (c->max_drop_pct > 0 && drop > c->max_drop_pct)
            vg_result_add(r, VG_WARN, "size dropped %.0f%% vs previous (max %.0f%%)", drop, c->max_drop_pct);
    }
}

void check_backup(const vg_backup_cfg *c, vg_result *r)
{
    vg_result_init(r, VG_K_BACKUP, c->name);
    backup_scan s;
    if (backup_scan_path(c->path, &s) != 0) {
        vg_result_add(r, VG_CRIT, "%s: %s", c->path, strerror(errno));
        return;
    }
    backup_evaluate(c, &s, time(NULL), r);
}
