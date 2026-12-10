/*
 * json.h — minimal, bounded, non-allocating JSON tokenizer (jsmn-style).
 *
 * The caller supplies the token array; the parser never allocates. Tokens are
 * stored in pre-order: a container token is followed by its children. For
 * objects, `size` counts key/value pairs; each key token is immediately
 * followed by its value subtree. Nesting depth is limited to JSON_MAX_DEPTH.
 */
#ifndef VIGIL_JSON_H
#define VIGIL_JSON_H

#include <stddef.h>

#define JSON_MAX_DEPTH 64

typedef enum {
    JSON_OBJECT = 1,
    JSON_ARRAY,
    JSON_STRING,
    JSON_NUMBER,
    JSON_TRUE,
    JSON_FALSE,
    JSON_NULL
} json_type;

enum { JSON_ERR_NOMEM = -1, JSON_ERR_INVAL = -2, JSON_ERR_PART = -3, JSON_ERR_DEPTH = -4 };

typedef struct {
    json_type type;
    int start, end; /* byte range; strings exclude the quotes */
    int size;       /* children (arrays) or pairs (objects) */
} json_tok;

typedef struct {
    const char *js;
    size_t len;
    json_tok *toks;
    int ntok;
} json_doc;

/* Returns number of tokens (>0) or a JSON_ERR_* code. */
int json_parse(json_doc *doc, const char *js, size_t len, json_tok *toks, int cap);

int json_skip(const json_doc *d, int i);                       /* index after subtree */
int json_get(const json_doc *d, int obj, const char *key);     /* value index or -1 */
int json_path(const json_doc *d, int root, const char *path);  /* "State.Health.Status", "Names.0" */
int json_index(const json_doc *d, int arr, int idx);

int json_str(const json_doc *d, int i, char *out, size_t cap); /* unescaped, truncated safely */
int json_num(const json_doc *d, int i, double *out);
int json_bool(const json_doc *d, int i, int *out);

/* Escape `in` for inclusion inside a JSON string literal (no quotes added). */
size_t json_escape(const char *in, char *out, size_t cap);

#endif
