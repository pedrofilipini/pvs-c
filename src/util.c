/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Ported from pypvs 0.2.9 (https://github.com/SunStrong-Management/pypvs),
 * Copyright (c) 2025 SunStrong Management, MIT License. See THIRD_PARTY_NOTICES.md. */
/* errors, logging, var dictionaries, varserver_coerce.py, misc helpers */
#include "pvs_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "compat.h"

const char *const PVS_PHASENAMES[3] = { PVS_PHASE_1, PVS_PHASE_2, PVS_PHASE_3 };

/* ------------------------------------------------------------------ */
/* errors                                                             */
/* ------------------------------------------------------------------ */
static __thread char g_last_error[1024];

const char *pvs_last_error(void) { return g_last_error; }

pvs_err pvs_raise(pvs_err code, const char *fmt, ...)
{
    /* Format into a temporary first: callers often pass pvs_last_error()
     * itself as an argument to wrap the previous message, and formatting
     * straight into g_last_error would read and write the same buffer. */
    char tmp[sizeof g_last_error];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    memcpy(g_last_error, tmp, sizeof tmp);
    return code;
}

const char *pvs_err_name(pvs_err e)
{
    switch (e) {
    case PVS_OK: return "OK";
    case PVS_ERR: return "PVSError";
    case PVS_ERR_FIRMWARE_CHECK: return "PVSFirmwareCheckError";
    case PVS_ERR_AUTHENTICATION: return "PVSAuthenticationError";
    case PVS_ERR_PROBE_FAILED: return "PVSProbeFailed";
    case PVS_ERR_COMMUNICATION: return "PVSCommunicationError";
    case PVS_ERR_DATA_FORMAT: return "PVSDataFormatError";
    case PVS_ERR_FCGI_LOGIN: return "PVSFCGIClientLoginError";
    case PVS_ERR_FCGI_POST: return "PVSFCGIClientPostError";
    case PVS_ERR_KEY: return "KeyError";
    case PVS_ERR_INDEX: return "IndexError";
    case PVS_ERR_TYPE: return "TypeError";
    case PVS_ERR_VALUE: return "ValueError";
    case PVS_ERR_ATTRIBUTE: return "AttributeError";
    case PVS_ERR_NOMEM: return "MemoryError";
    }
    return "UnknownError";
}

int pvs_err_is_endpoint_probe(pvs_err e)
{
    return e == PVS_ERR_DATA_FORMAT || e == PVS_ERR_AUTHENTICATION ||
           e == PVS_ERR_PROBE_FAILED || e == PVS_ERR_COMMUNICATION || e == PVS_ERR_KEY;
}

int pvs_err_is_pvs_error(pvs_err e)
{
    return e == PVS_ERR || e == PVS_ERR_FIRMWARE_CHECK || e == PVS_ERR_AUTHENTICATION ||
           e == PVS_ERR_PROBE_FAILED || e == PVS_ERR_COMMUNICATION || e == PVS_ERR_DATA_FORMAT;
}

/* ------------------------------------------------------------------ */
/* logging                                                            */
/* ------------------------------------------------------------------ */
static pvs_log_fn g_log_fn;
static void *g_log_user;
static pvs_log_level g_log_level = PVS_LOG_INFO;

void pvs_set_log_handler(pvs_log_fn fn, void *user) { g_log_fn = fn; g_log_user = user; }
void pvs_set_log_level(pvs_log_level lvl) { g_log_level = lvl; }

void pvs_log(pvs_log_level level, const char *logger, const char *fmt, ...)
{
    if (level < g_log_level) return;
    char msg[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    if (g_log_fn) { g_log_fn(level, logger, msg, g_log_user); return; }
    const char *ln = level >= PVS_LOG_ERROR ? "ERROR" : level >= PVS_LOG_WARNING ? "WARNING"
                   : level >= PVS_LOG_INFO ? "INFO" : "DEBUG";
    fprintf(stderr, "%s:%s:%s\n", ln, logger, msg);
}

/* ------------------------------------------------------------------ */
/* strings / time                                                     */
/* ------------------------------------------------------------------ */
char *pvs_strdup(const char *s)
{
    if (!s) return NULL;
    size_t n = strlen(s);
    char *r = malloc(n + 1);
    if (r) memcpy(r, s, n + 1);
    return r;
}

char *pvs_strndup(const char *s, size_t n)
{
    char *r = malloc(n + 1);
    if (!r) return NULL;
    memcpy(r, s, n);
    r[n] = 0;
    return r;
}

void pvs_strlcpy(char *dst, const char *src, size_t n)
{
    if (!n) return;
    if (!src) src = "";
    size_t l = strlen(src);
    if (l >= n) l = n - 1;
    memcpy(dst, src, l);
    dst[l] = 0;
}

static int read_digits(const char **p, int maxd, int *out)
{
    int v = 0, n = 0;
    while (n < maxd && isdigit((unsigned char)**p)) { v = v * 10 + (**p - '0'); (*p)++; n++; }
    if (!n) return -1;
    *out = v;
    return 0;
}

/* datetime.strptime(s, "%Y-%m-%dT%H:%M:%SZ") then .timestamp() as UTC */
int pvs_parse_iso_utc(const char *s, int64_t *out)
{
    if (!s) return -1;
    const char *p = s;
    int Y, M, D, h, m, sec;
    if (read_digits(&p, 4, &Y) || *p++ != '-') return -1;
    if (read_digits(&p, 2, &M) || *p++ != '-') return -1;
    if (read_digits(&p, 2, &D) || *p++ != 'T') return -1;
    if (read_digits(&p, 2, &h) || *p++ != ':') return -1;
    if (read_digits(&p, 2, &m) || *p++ != ':') return -1;
    if (read_digits(&p, 2, &sec) || *p++ != 'Z' || *p) return -1;
    static const int mdays[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    int leap = (Y % 4 == 0 && Y % 100 != 0) || Y % 400 == 0;
    if (Y < 1 || M < 1 || M > 12 || D < 1 || D > mdays[M - 1] + (M == 2 && leap) ||
        h > 23 || m > 59 || sec > 61)
        return -1;
    /* days from civil (Howard Hinnant) */
    int y = Y - (M <= 2);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (unsigned)(M + (M > 2 ? -3 : 9)) + 2) / 5 + (unsigned)D - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = (int64_t)era * 146097 + (int64_t)doe - 719468;
    *out = days * 86400 + h * 3600 + m * 60 + sec;
    return 0;
}

int64_t pvs_now_utc(void) { return (int64_t)time(NULL); }

double pvs_monotonic(void) { return pvs_monotonic_s(); }

char *pvs_base64(const unsigned char *d, size_t len)
{
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *o = malloc(((len + 2) / 3) * 4 + 1), *p = o;
    if (!o) return NULL;
    for (size_t i = 0; i < len; i += 3) {
        unsigned v = (unsigned)d[i] << 16;
        if (i + 1 < len) v |= (unsigned)d[i + 1] << 8;
        if (i + 2 < len) v |= d[i + 2];
        *p++ = t[(v >> 18) & 63];
        *p++ = t[(v >> 12) & 63];
        *p++ = i + 1 < len ? t[(v >> 6) & 63] : '=';
        *p++ = i + 2 < len ? t[v & 63] : '=';
    }
    *p = 0;
    return o;
}

/* ------------------------------------------------------------------ */
/* pvs_vars: ordered dict[str, str|None]                              */
/* ------------------------------------------------------------------ */
void pvs_vars_init(pvs_vars *v) { v->items = NULL; v->count = v->cap = 0; }

void pvs_vars_free(pvs_vars *v)
{
    if (!v) return;
    for (size_t i = 0; i < v->count; i++) { free(v->items[i].name); free(v->items[i].value); }
    free(v->items);
    pvs_vars_init(v);
}

static pvs_var *vars_find(const pvs_vars *v, const char *name)
{
    for (size_t i = 0; i < v->count; i++)
        if (strcmp(v->items[i].name, name) == 0) return &v->items[i];
    return NULL;
}

int pvs_vars_set(pvs_vars *v, const char *name, const char *value)
{
    pvs_var *e = vars_find(v, name);
    if (e) {
        char *nv = value ? pvs_strdup(value) : NULL;
        if (value && !nv) return -1;
        free(e->value);
        e->value = nv;
        return 0;
    }
    if (v->count == v->cap) {
        size_t nc = v->cap ? v->cap * 2 : 16;
        pvs_var *ni = realloc(v->items, nc * sizeof *ni);
        if (!ni) return -1;
        v->items = ni;
        v->cap = nc;
    }
    e = &v->items[v->count];
    e->name = pvs_strdup(name);
    e->value = value ? pvs_strdup(value) : NULL;
    if (!e->name || (value && !e->value)) { free(e->name); free(e->value); return -1; }
    v->count++;
    return 0;
}

const char *pvs_vars_get(const pvs_vars *v, const char *name, int *found)
{
    pvs_var *e = v ? vars_find(v, name) : NULL;
    if (found) *found = e != NULL;
    return e ? e->value : NULL;
}

int pvs_vars_copy(pvs_vars *dst, const pvs_vars *src)
{
    pvs_vars_init(dst);
    for (size_t i = 0; i < src->count; i++)
        if (pvs_vars_set(dst, src->items[i].name, src->items[i].value)) { pvs_vars_free(dst); return -1; }
    return 0;
}

/* Python dict equality: same keys & values, order irrelevant */
int pvs_vars_equal(const pvs_vars *a, const pvs_vars *b)
{
    if (a->count != b->count) return 0;
    for (size_t i = 0; i < a->count; i++) {
        int found;
        const char *bv = pvs_vars_get(b, a->items[i].name, &found);
        const char *av = a->items[i].value;
        if (!found) return 0;
        if ((av == NULL) != (bv == NULL)) return 0;
        if (av && strcmp(av, bv)) return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* models/varserver_coerce.py                                         */
/* ------------------------------------------------------------------ */

/* Python float(str): surrounding whitespace allowed, nan/inf allowed,
 * hex floats not allowed, '_' allowed between digits. */
static int py_float(const char *s, double *out)
{
    char buf[256];
    size_t n = 0;
    while (isspace((unsigned char)*s)) s++;
    for (const char *p = s; *p && n < sizeof buf - 1; p++) {
        if (*p == '_') {
            if (p == s || !isdigit((unsigned char)p[-1]) || !isdigit((unsigned char)p[1])) return -1;
            continue;
        }
        if (*p == 'x' || *p == 'X') return -1;
        buf[n++] = *p;
    }
    while (n && isspace((unsigned char)buf[n - 1])) n--;
    buf[n] = 0;
    if (!n) return -1;
    char *end;
    double d = strtod(buf, &end);
    if (*end) return -1;
    *out = d;
    return 0;
}

/* Python int(str): base 10, whitespace, sign, '_' between digits */
static int py_int(const char *s, long long *out)
{
    while (isspace((unsigned char)*s)) s++;
    int neg = 0;
    if (*s == '+' || *s == '-') neg = *s++ == '-';
    if (!isdigit((unsigned char)*s)) return -1;
    long long v = 0;
    while (isdigit((unsigned char)*s) || (*s == '_' && isdigit((unsigned char)s[1]) && isdigit((unsigned char)s[-1]))) {
        if (*s != '_') v = v * 10 + (*s - '0');
        s++;
    }
    while (isspace((unsigned char)*s)) s++;
    if (*s) return -1;
    *out = neg ? -v : v;
    return 0;
}

double pvs_float_var(const pvs_vars *d, const char *key, double def)
{
    const char *v = pvs_vars_get(d, key, NULL);
    double r;
    if (!v) return def;
    return py_float(v, &r) ? def : r;
}

long long pvs_int_var(const pvs_vars *d, const char *key, long long def)
{
    const char *v = pvs_vars_get(d, key, NULL);
    long long r;
    if (!v) return def;
    return py_int(v, &r) ? def : r;
}

const char *pvs_str_var(const pvs_vars *d, const char *key, const char *def)
{
    const char *v = pvs_vars_get(d, key, NULL);
    return v ? v : def;
}

/* exported for livedata */
int pvs__py_float(const char *s, double *out) { return py_float(s, out); }
int pvs__py_int(const char *s, long long *out) { return py_int(s, out); }
