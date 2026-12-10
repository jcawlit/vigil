/*
 * init.h — `vigil init`: inspect this machine and write a starter vigil.conf.
 */
#ifndef VIGIL_INIT_H
#define VIGIL_INIT_H

#include <stdio.h>
#include "vigil.h"
#include "config.h"

typedef struct {
    char dev[128];
    char mnt[VG_NAME_MAX];
    char fstype[32];
} mount_entry;

/* Keep real, local-ish filesystems from /proc/mounts text; dedupe devices.
 * Returns number of entries. Pure. */
int init_parse_mounts(const char *text, mount_entry *out, int max);

/* Write a config to f. names may be NULL when docker is unreachable. */
void init_write_config(FILE *f, const mount_entry *m, int nm, char names[][VG_NAME_MAX], int nn,
                       const char *docker_note, int ncpu);

/* Build a config for this machine in memory (what `vigil init` would write)
 * and parse it into cfg. Lets vigil run with zero setup. 0 ok, -1 + err. */
int init_autoconfig(vg_config *cfg, char *err, size_t errlen);

/* Command entry: out_path NULL -> stdout. Returns process exit code. */
int init_main(const char *out_path, int force);

#endif
