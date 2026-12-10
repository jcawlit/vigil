/* json_query.c — navigating parsed tokens, decoding values, escaping output. */
#include "json.h"

#include <stdlib.h>
#include <string.h>

int json_skip(const json_doc *d, int i)
{
    int pending = 1;
    while (pending > 0 && i < d->ntok) {
        const json_tok *t = &d->toks[i];
        pending--;
        if (t->type == JSON_OBJECT)
            pending += 2 * t->size;
        else if (t->type == JSON_ARRAY)
            pending += t->size;
        i++;
    }
    return i;
}

static int key_equals(const json_doc *d, int i, const char *key)
{
    const json_tok *t = &d->toks[i];
    size_t klen = strlen(key), tlen = (size_t)(t->end - t->start);
    if (!memchr(d->js + t->start, '\\', tlen))
        return tlen == klen && memcmp(d->js + t->start, key, klen) == 0;
    char buf[256];
    if (json_str(d, i, buf, sizeof buf) != 0)
        return 0;
    return strcmp(buf, key) == 0;
}

int json_get(const json_doc *d, int obj, const char *key)
{
    if (obj < 0 || obj >= d->ntok || d->toks[obj].type != JSON_OBJECT)
        return -1;
    int i = obj + 1;
    for (int k = 0; k < d->toks[obj].size && i + 1 < d->ntok; k++) {
        if (key_equals(d, i, key))
            return i + 1;
        i = json_skip(d, i + 1);
    }
    return -1;
}

int json_index(const json_doc *d, int arr, int idx)
{
    if (arr < 0 || arr >= d->ntok || d->toks[arr].type != JSON_ARRAY || idx < 0 || idx >= d->toks[arr].size)
        return -1;
    int i = arr + 1;
    for (int k = 0; k < idx; k++)
        i = json_skip(d, i);
    return i < d->ntok ? i : -1;
}

int json_path(const json_doc *d, int root, const char *path)
{
    char seg[128];
    int cur = root;
    while (cur >= 0 && *path) {
        size_t n = strcspn(path, ".");
        if (n == 0 || n >= sizeof seg)
            return -1;
        memcpy(seg, path, n);
        seg[n] = '\0';
        path += n;
        if (*path == '.')
            path++;
        if (d->toks[cur].type == JSON_ARRAY) {
            char *end = NULL;
            long idx = strtol(seg, &end, 10);
            cur = (*end == '\0') ? json_index(d, cur, (int)idx) : -1;
        } else {
            cur = json_get(d, cur, seg);
        }
    }
    return cur;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return c - 'A' + 10;
}

static unsigned read_u4(const char *s)
{
    return (unsigned)(hexval(s[0]) << 12 | hexval(s[1]) << 8 | hexval(s[2]) << 4 | hexval(s[3]));
}

/* Append bytes only if they all fit, so multi-byte characters are never split. */
static int put_bytes(char *out, size_t cap, size_t *o, const char *b, size_t n)
{
    if (*o + n >= cap)
        return -1;
    memcpy(out + *o, b, n);
    *o += n;
    return 0;
}

static size_t utf8_encode(unsigned cp, char *b)
{
    if (cp < 0x80) { b[0] = (char)cp; return 1; }
    if (cp < 0x800) { b[0] = (char)(0xC0 | (cp >> 6)); b[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        b[0] = (char)(0xE0 | (cp >> 12)); b[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b[2] = (char)(0x80 | (cp & 0x3F)); return 3;
    }
    b[0] = (char)(0xF0 | (cp >> 18)); b[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    b[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); b[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

int json_str(const json_doc *d, int i, char *out, size_t cap)
{
    if (cap == 0 || i < 0 || i >= d->ntok || d->toks[i].type != JSON_STRING)
        return -1;
    const char *s = d->js + d->toks[i].start, *end = d->js + d->toks[i].end;
    size_t o = 0;
    while (s < end) {
        char b[4];
        size_t bl = 1;
        if (*s != '\\') {
            b[0] = *s++;
        } else {
            s++; /* tokenizer guaranteed a valid escape */
            char e = *s++;
            switch (e) {
            case 'b': b[0] = '\b'; break;
            case 'f': b[0] = '\f'; break;
            case 'n': b[0] = '\n'; break;
            case 'r': b[0] = '\r'; break;
            case 't': b[0] = '\t'; break;
            case 'u': {
                unsigned cp = read_u4(s);
                s += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && end - s >= 6 && s[0] == '\\' && s[1] == 'u') {
                    unsigned lo = read_u4(s + 2);
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        s += 6;
                    }
                }
                if (cp >= 0xD800 && cp <= 0xDFFF)
                    cp = '?'; /* lone surrogate */
                bl = utf8_encode(cp, b);
                break;
            }
            default: b[0] = e; break; /* \" \\ \/ */
            }
        }
        if (put_bytes(out, cap, &o, b, bl) != 0)
            break; /* truncated at a character boundary */
    }
    out[o] = '\0';
    return 0;
}

int json_num(const json_doc *d, int i, double *out)
{
    if (i < 0 || i >= d->ntok || d->toks[i].type != JSON_NUMBER)
        return -1;
    char buf[64];
    int n = d->toks[i].end - d->toks[i].start;
    if (n <= 0 || n >= (int)sizeof buf)
        return -1;
    memcpy(buf, d->js + d->toks[i].start, (size_t)n);
    buf[n] = '\0';
    *out = strtod(buf, NULL);
    return 0;
}

int json_bool(const json_doc *d, int i, int *out)
{
    if (i < 0 || i >= d->ntok)
        return -1;
    if (d->toks[i].type == JSON_TRUE) { *out = 1; return 0; }
    if (d->toks[i].type == JSON_FALSE) { *out = 0; return 0; }
    return -1;
}

size_t json_escape(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    if (cap == 0)
        return 0;
    for (; *in; in++) {
        unsigned char c = (unsigned char)*in;
        char b[8];
        size_t bl;
        switch (c) {
        case '"': memcpy(b, "\\\"", 2); bl = 2; break;
        case '\\': memcpy(b, "\\\\", 2); bl = 2; break;
        case '\n': memcpy(b, "\\n", 2); bl = 2; break;
        case '\r': memcpy(b, "\\r", 2); bl = 2; break;
        case '\t': memcpy(b, "\\t", 2); bl = 2; break;
        default:
            if (c < 0x20) {
                static const char hx[] = "0123456789abcdef";
                memcpy(b, "\\u00", 4);
                b[4] = hx[c >> 4];
                b[5] = hx[c & 15];
                bl = 6;
            } else {
                /* Copy a whole UTF-8 sequence at once so truncation never splits it. */
                bl = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
                for (size_t k = 0; k < bl; k++) {
                    if (k > 0 && in[k] == '\0') {
                        bl = k;
                        break;
                    }
                    b[k] = in[k];
                }
                in += bl - 1;
            }
        }
        if (o + bl >= cap)
            break;
        memcpy(out + o, b, bl);
        o += bl;
    }
    out[o] = '\0';
    return o;
}
