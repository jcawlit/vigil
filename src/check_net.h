/*
 * check_net.h — TCP connect and HTTP status probes with millisecond latency.
 * Plain http:// is spoken natively; https:// is delegated to curl via execvp.
 */
#ifndef VIGIL_CHECK_NET_H
#define VIGIL_CHECK_NET_H

#include "config.h"
#include "vigil.h"

void check_tcp(const vg_tcp_cfg *c, vg_result *r);
void check_http(const vg_http_cfg *c, vg_result *r);

#endif
