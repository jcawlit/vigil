/*
 * check_docker.h — Docker Engine API over the Unix socket, raw HTTP/1.1.
 */
#ifndef VIGIL_CHECK_DOCKER_H
#define VIGIL_CHECK_DOCKER_H

#include <stddef.h>
#include "config.h"
#include "vigil.h"

/* A response. `raw` is heap-owned; `body` points inside it. Free with docker_resp_free(). */
typedef struct {
    char *raw;
    char *body;
    size_t body_len;
    int status;
} docker_resp;

int docker_get(const char *sock_path, const char *path, int timeout_ms, size_t max_bytes,
               docker_resp *out, char *err, size_t errlen);
void docker_resp_free(docker_resp *r);

/* Interpret a /containers/<name>/json body. Pure. 0 ok, -1 unparseable. */
int docker_eval_inspect(const char *json, size_t len, int max_restarts, vg_result *r);

/* Fill names[] from /containers/json?all=1. Returns count or -1. */
int docker_list_names(const char *sock_path, char names[][VG_NAME_MAX], int max, char *err, size_t errlen);

void check_docker(const vg_docker_cfg *c, const char *sock_path, vg_result *r);

#endif
