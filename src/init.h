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

/* Merge fresh observations into the explicit config before each run. */
void init_merge(vg_config *cfg, const mount_entry *mounts, int nm, char names[][VG_NAME_MAX], int nn);
void init_refresh(vg_config *cfg, char *disk_err, char *docker_err, size_t len);

/* Command entry: out_path NULL -> stdout. Returns process exit code. */
int init_main(const char *out_path, int force);

#endif
