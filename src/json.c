/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Minimal JSON parser (RFC 8259) producing a small DOM. */
#include "pvs_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *s, *e; int depth; } jp;

static void ws(jp *p) { while (p->s < p->e && (*p->s == ' ' || *p->s == '\t' || *p->s == '\n' || *p->s == '\r')) p->s++; }

static pvs_json *jnew(pvs_json_type t)
{
    pvs_json *j = calloc(1, sizeof *j);
    if (j) j->type = t;
    return j;
}

static pvs_json *parse_value(jp *p);

static int hex4(const char *s, unsigned *out)
{
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else return -1;
    }
    *out = v;
    return 0;
}

static char *parse_string(jp *p)
{
    if (p->s >= p->e || *p->s != '"') return NULL;
    p->s++;
    size_t cap = 32, n = 0;
    char *o = malloc(cap);
    if (!o) return NULL;
    while (p->s < p->e && *p->s != '"') {
        unsigned char c = (unsigned char)*p->s++;
        char tmp[4];
        size_t tl = 0;
        if (c == '\\') {
            if (p->s >= p->e) goto fail;
            char esc = *p->s++;
            switch (esc) {
            case '"': tmp[tl++] = '"'; break;
            case '\\': tmp[tl++] = '\\'; break;
            case '/': tmp[tl++] = '/'; break;
            case 'b': tmp[tl++] = '\b'; break;
            case 'f': tmp[tl++] = '\f'; break;
            case 'n': tmp[tl++] = '\n'; break;
            case 'r': tmp[tl++] = '\r'; break;
            case 't': tmp[tl++] = '\t'; break;
            case 'u': {
                unsigned cp;
                if (p->e - p->s < 4 || hex4(p->s, &cp)) goto fail;
                p->s += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF && p->e - p->s >= 6 && p->s[0] == '\\' && p->s[1] == 'u') {
                    unsigned lo;
                    if (!hex4(p->s + 2, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        p->s += 6;
                    }
                }
                if (cp < 0x80) tmp[tl++] = (char)cp;
                else if (cp < 0x800) { tmp[tl++] = (char)(0xC0 | cp >> 6); tmp[tl++] = (char)(0x80 | (cp & 63)); }
                else if (cp < 0x10000) { tmp[tl++] = (char)(0xE0 | cp >> 12); tmp[tl++] = (char)(0x80 | ((cp >> 6) & 63)); tmp[tl++] = (char)(0x80 | (cp & 63)); }
                else { tmp[tl++] = (char)(0xF0 | cp >> 18); tmp[tl++] = (char)(0x80 | ((cp >> 12) & 63)); tmp[tl++] = (char)(0x80 | ((cp >> 6) & 63)); tmp[tl++] = (char)(0x80 | (cp & 63)); }
                break;
            }
            default: goto fail;
            }
        } else {
            tmp[tl++] = (char)c;
        }
        if (n + tl + 1 > cap) {
            while (n + tl + 1 > cap) cap *= 2;
            char *no = realloc(o, cap);
            if (!no) goto fail;
            o = no;
        }
        memcpy(o + n, tmp, tl);
        n += tl;
    }
    if (p->s >= p->e) goto fail;
    p->s++;
    o[n] = 0;
    return o;
fail:
    free(o);
    return NULL;
}

static int push(pvs_json *j, char *key, pvs_json *v, size_t *cap)
{
    if (j->count == *cap) {
        size_t nc = *cap ? *cap * 2 : 8;
        pvs_json **ni = realloc(j->items, nc * sizeof *ni);
        if (!ni) return -1;
        j->items = ni;
        if (j->type == PVS_JSON_OBJECT) {
            char **nk = realloc(j->keys, nc * sizeof *nk);
            if (!nk) return -1;
            j->keys = nk;
        }
        *cap = nc;
    }
    if (j->type == PVS_JSON_OBJECT) {
        /* duplicate keys: last one wins, like Python's json */
        for (size_t i = 0; i < j->count; i++)
            if (!strcmp(j->keys[i], key)) { pvs_json_free(j->items[i]); j->items[i] = v; free(key); return 0; }
        j->keys[j->count] = key;
    }
    j->items[j->count++] = v;
    return 0;
}

static pvs_json *parse_value(jp *p)
{
    ws(p);
    if (p->s >= p->e || ++p->depth > 200) return NULL;
    pvs_json *j = NULL;
    char c = *p->s;
    if (c == '{' || c == '[') {
        int obj = c == '{';
        size_t cap = 0;
        j = jnew(obj ? PVS_JSON_OBJECT : PVS_JSON_ARRAY);
        if (!j) return NULL;
        p->s++;
        ws(p);
        if (p->s < p->e && *p->s == (obj ? '}' : ']')) { p->s++; p->depth--; return j; }
        for (;;) {
            char *key = NULL;
            ws(p);
            if (obj) {
                key = parse_string(p);
                if (!key) goto fail;
                ws(p);
                if (p->s >= p->e || *p->s != ':') { free(key); goto fail; }
                p->s++;
            }
            pvs_json *v = parse_value(p);
            if (!v || push(j, key, v, &cap)) { free(key); pvs_json_free(v); goto fail; }
            ws(p);
            if (p->s >= p->e) goto fail;
            if (*p->s == ',') { p->s++; continue; }
            if (*p->s == (obj ? '}' : ']')) { p->s++; break; }
            goto fail;
        }
    } else if (c == '"') {
        j = jnew(PVS_JSON_STRING);
        if (!j || !(j->string = parse_string(p))) goto fail;
    } else if (c == 't' && p->e - p->s >= 4 && !memcmp(p->s, "true", 4)) {
        j = jnew(PVS_JSON_BOOL); if (!j) return NULL; j->boolean = 1; p->s += 4;
    } else if (c == 'f' && p->e - p->s >= 5 && !memcmp(p->s, "false", 5)) {
        j = jnew(PVS_JSON_BOOL); if (!j) return NULL; p->s += 5;
    } else if (c == 'n' && p->e - p->s >= 4 && !memcmp(p->s, "null", 4)) {
        j = jnew(PVS_JSON_NULL); if (!j) return NULL; p->s += 4;
    } else if (c == 'N' && p->e - p->s >= 3 && !memcmp(p->s, "NaN", 3)) {
        /* Python's json accepts NaN / Infinity */
        j = jnew(PVS_JSON_NUMBER); if (!j) return NULL; j->number = NAN; j->string = pvs_strdup("NaN"); p->s += 3;
    } else if (c == '-' || isdigit((unsigned char)c) || c == 'I') {
        const char *st = p->s;
        if (*p->s == '-') p->s++;
        if (p->e - p->s >= 8 && !memcmp(p->s, "Infinity", 8)) {
            p->s += 8;
        } else {
            while (p->s < p->e && (isdigit((unsigned char)*p->s) || *p->s == '.' || *p->s == 'e' ||
                                   *p->s == 'E' || *p->s == '+' || *p->s == '-'))
                p->s++;
        }
        j = jnew(PVS_JSON_NUMBER);
        if (!j || !(j->string = pvs_strndup(st, (size_t)(p->s - st)))) goto fail;
        if (strstr(j->string, "Infinity")) j->number = j->string[0] == '-' ? -INFINITY : INFINITY;
        else {
            char *end;
            j->number = strtod(j->string, &end);
            if (*end || end == j->string) goto fail;
        }
    } else {
        return NULL;
    }
    p->depth--;
    return j;
fail:
    pvs_json_free(j);
    return NULL;
}

pvs_json *pvs_json_parse(const char *text, size_t len)
{
    if (!text) return NULL;
    jp p = { text, text + len, 0 };
    /* skip UTF-8 BOM */
    if (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) p.s += 3;
    pvs_json *j = parse_value(&p);
    if (!j) return NULL;
    ws(&p);
    if (p.s != p.e) { pvs_json_free(j); return NULL; }
    return j;
}

void pvs_json_free(pvs_json *j)
{
    if (!j) return;
    for (size_t i = 0; i < j->count; i++) {
        pvs_json_free(j->items[i]);
        if (j->keys) free(j->keys[i]);
    }
    free(j->items);
    free(j->keys);
    free(j->string);
    free(j);
}

const pvs_json *pvs_json_get(const pvs_json *o, const char *key)
{
    if (!o || o->type != PVS_JSON_OBJECT) return NULL;
    for (size_t i = 0; i < o->count; i++)
        if (!strcmp(o->keys[i], key)) return o->items[i];
    return NULL;
}

const pvs_json *pvs_json_at(const pvs_json *a, size_t i)
{
    if (!a || (a->type != PVS_JSON_ARRAY && a->type != PVS_JSON_OBJECT) || i >= a->count) return NULL;
    return a->items[i];
}

/* str(x) with Python formatting for scalars */
char *pvs_json_to_pystr(const pvs_json *j)
{
    char buf[64];
    if (!j || j->type == PVS_JSON_NULL) return NULL;
    switch (j->type) {
    case PVS_JSON_STRING: return pvs_strdup(j->string);
    case PVS_JSON_BOOL: return pvs_strdup(j->boolean ? "True" : "False");
    case PVS_JSON_NUMBER: {
        const char *s = j->string;
        int is_int = s && !strpbrk(s, ".eEN") && !strstr(s, "Infinity");
        if (is_int) return pvs_strdup(s);  /* Python int: literal digits */
        if (isnan(j->number)) return pvs_strdup("nan");
        if (isinf(j->number)) return pvs_strdup(j->number < 0 ? "-inf" : "inf");
        /* float repr: shortest round-trip */
        for (int prec = 1; prec <= 17; prec++) {
            snprintf(buf, sizeof buf, "%.*g", prec, j->number);
            if (strtod(buf, NULL) == j->number) break;
        }
        if (!strpbrk(buf, ".en")) strcat(buf, ".0");
        return pvs_strdup(buf);
    }
    default: break;
    }
    /* containers: not expected for varserver values; emit a placeholder */
    return pvs_strdup(j->type == PVS_JSON_ARRAY ? "[...]" : "{...}");
}
