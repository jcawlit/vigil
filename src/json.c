/* json.c — tokenizer (see json.h). Recursive descent with a hard depth limit.
 * Accessors and escaping live in json_query.c. */
#include "json.h"

#include <string.h>

typedef struct {
    const char *s;
    size_t len, pos;
    json_tok *t;
    int cap, n;
} parser;

static void skip_ws(parser *p)
{
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
            break;
        p->pos++;
    }
}

static int new_tok(parser *p, json_type type, size_t start)
{
    if (p->n >= p->cap)
        return JSON_ERR_NOMEM;
    json_tok *t = &p->t[p->n];
    t->type = type;
    t->start = (int)start;
    t->end = (int)start;
    t->size = 0;
    return p->n++;
}

static int is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static int parse_string(parser *p)
{
    p->pos++; /* opening quote */
    int idx = new_tok(p, JSON_STRING, p->pos);
    if (idx < 0)
        return idx;
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->s[p->pos];
        if (c == '"') {
            p->t[idx].end = (int)p->pos;
            p->pos++;
            return idx;
        }
        if (c < 0x20)
            return JSON_ERR_INVAL;
        if (c == '\\') {
            if (++p->pos >= p->len)
                return JSON_ERR_PART;
            char e = p->s[p->pos];
            if (e == 'u') {
                for (int k = 0; k < 4; k++) {
                    if (++p->pos >= p->len)
                        return JSON_ERR_PART;
                    if (!is_hex(p->s[p->pos]))
                        return JSON_ERR_INVAL;
                }
            } else if (!strchr("\"\\/bfnrt", e)) {
                return JSON_ERR_INVAL;
            }
        }
        p->pos++;
    }
    return JSON_ERR_PART;
}

static int parse_number(parser *p)
{
    size_t start = p->pos;
    if (p->s[p->pos] == '-')
        p->pos++;
    if (p->pos >= p->len)
        return JSON_ERR_PART;
    if (p->s[p->pos] == '0') {
        p->pos++;
    } else if (is_digit(p->s[p->pos])) {
        while (p->pos < p->len && is_digit(p->s[p->pos]))
            p->pos++;
    } else {
        return JSON_ERR_INVAL;
    }
    if (p->pos < p->len && p->s[p->pos] == '.') {
        p->pos++;
        if (p->pos >= p->len || !is_digit(p->s[p->pos]))
            return p->pos >= p->len ? JSON_ERR_PART : JSON_ERR_INVAL;
        while (p->pos < p->len && is_digit(p->s[p->pos]))
            p->pos++;
    }
    if (p->pos < p->len && (p->s[p->pos] == 'e' || p->s[p->pos] == 'E')) {
        p->pos++;
        if (p->pos < p->len && (p->s[p->pos] == '+' || p->s[p->pos] == '-'))
            p->pos++;
        if (p->pos >= p->len || !is_digit(p->s[p->pos]))
            return p->pos >= p->len ? JSON_ERR_PART : JSON_ERR_INVAL;
        while (p->pos < p->len && is_digit(p->s[p->pos]))
            p->pos++;
    }
    int idx = new_tok(p, JSON_NUMBER, start);
    if (idx >= 0)
        p->t[idx].end = (int)p->pos;
    return idx;
}

static int parse_literal(parser *p, const char *word, json_type type)
{
    size_t wl = strlen(word), avail = p->len - p->pos;
    size_t cmp = avail < wl ? avail : wl;
    if (memcmp(p->s + p->pos, word, cmp) != 0)
        return JSON_ERR_INVAL;
    if (avail < wl)
        return JSON_ERR_PART;
    int idx = new_tok(p, type, p->pos);
    p->pos += wl;
    if (idx >= 0)
        p->t[idx].end = (int)p->pos;
    return idx;
}

static int parse_value(parser *p, int depth);

static int parse_container(parser *p, int depth, int is_obj)
{
    if (depth >= JSON_MAX_DEPTH)
        return JSON_ERR_DEPTH;
    int idx = new_tok(p, is_obj ? JSON_OBJECT : JSON_ARRAY, p->pos);
    if (idx < 0)
        return idx;
    char close = is_obj ? '}' : ']';
    p->pos++;
    skip_ws(p);
    if (p->pos >= p->len)
        return JSON_ERR_PART;
    if (p->s[p->pos] == close) {
        p->pos++;
        p->t[idx].end = (int)p->pos;
        return idx;
    }
    for (;;) {
        skip_ws(p);
        if (p->pos >= p->len)
            return JSON_ERR_PART;
        if (is_obj) {
            if (p->s[p->pos] != '"')
                return JSON_ERR_INVAL;
            int k = parse_string(p);
            if (k < 0)
                return k;
            skip_ws(p);
            if (p->pos >= p->len)
                return JSON_ERR_PART;
            if (p->s[p->pos] != ':')
                return JSON_ERR_INVAL;
            p->pos++;
        }
        int v = parse_value(p, depth + 1);
        if (v < 0)
            return v;
        p->t[idx].size++;
        skip_ws(p);
        if (p->pos >= p->len)
            return JSON_ERR_PART;
        char c = p->s[p->pos++];
        if (c == close)
            break;
        if (c != ',')
            return JSON_ERR_INVAL;
    }
    p->t[idx].end = (int)p->pos;
    return idx;
}

static int parse_value(parser *p, int depth)
{
    skip_ws(p);
    if (p->pos >= p->len)
        return JSON_ERR_PART;
    char c = p->s[p->pos];
    switch (c) {
    case '{': return parse_container(p, depth, 1);
    case '[': return parse_container(p, depth, 0);
    case '"': return parse_string(p);
    case 't': return parse_literal(p, "true", JSON_TRUE);
    case 'f': return parse_literal(p, "false", JSON_FALSE);
    case 'n': return parse_literal(p, "null", JSON_NULL);
    default:
        if (c == '-' || is_digit(c))
            return parse_number(p);
        return JSON_ERR_INVAL;
    }
}

int json_parse(json_doc *doc, const char *js, size_t len, json_tok *toks, int cap)
{
    if (len > (size_t)0x7fffffff)
        return JSON_ERR_NOMEM;
    parser p = {js, len, 0, toks, cap, 0};
    int r = parse_value(&p, 0);
    if (r < 0)
        return r;
    skip_ws(&p);
    if (p.pos != p.len)
        return JSON_ERR_INVAL;
    doc->js = js;
    doc->len = len;
    doc->toks = toks;
    doc->ntok = p.n;
    return p.n;
}
