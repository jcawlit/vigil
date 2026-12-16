/*
 * explain.h — attach "how would I check this myself?" shell commands to
 * results, so `vigil` doubles as a guide to the standard Linux tools.
 *
 * Every function is pure: it reads the check's config and finished result and
 * appends VG_CMD_SEE (shows the same data vigil read natively) and VG_CMD_NEXT
 * (where to look when the check is not OK) commands. Commands vigil actually
 * executed are recorded as VG_CMD_RAN by the checks themselves.
 */
#ifndef VIGIL_EXPLAIN_H
#define VIGIL_EXPLAIN_H

#include "config.h"
#include "vigil.h"

const char *explain_insight(const vg_result *r);
void explain_host(vg_result *r);
void explain_disk(const vg_disk_cfg *c, vg_result *r);
void explain_docker(const vg_docker_cfg *c, const char *sock_path, vg_result *r);
void explain_http(const vg_http_cfg *c, vg_result *r);
void explain_tcp(const vg_tcp_cfg *c, vg_result *r);
void explain_backup(const vg_backup_cfg *c, vg_result *r);
void explain_smart(const vg_smart_cfg *c, vg_result *r);

#endif
