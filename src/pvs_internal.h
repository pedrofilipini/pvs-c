/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef PVS_INTERNAL_H
#define PVS_INTERNAL_H

#include "pvs.h"
#include <stdarg.h>

/* error helpers: set thread-local message and return the code */
pvs_err pvs_raise(pvs_err code, const char *fmt, ...);
void    pvs_log(pvs_log_level level, const char *logger, const char *fmt, ...);

char   *pvs_strdup(const char *s);
char   *pvs_strndup(const char *s, size_t n);
void    pvs_strlcpy(char *dst, const char *src, size_t n);
int64_t pvs_now_utc(void);
double  pvs_monotonic(void);

/* Python float()/int() string parsing semantics; 0 on success */
int     pvs__py_float(const char *s, double *out);
int     pvs__py_int(const char *s, long long *out);

double *pvs__ld_num(pvs_live_data_t *ld, const char *attr);
int     pvs__validate_ts(double ts, int64_t *out);

/* base64 (standard alphabet, padded). Caller frees. */
char   *pvs_base64(const unsigned char *data, size_t len);

/* ---- HTTP (WinHTTP) ---- */
typedef struct pvs_http pvs_http;
typedef struct {
    int    status;
    char  *body;  size_t body_len;
    char **set_cookies; size_t n_set_cookies;   /* raw Set-Cookie values */
} pvs_http_response;

pvs_http *pvs_http_new(void);
void      pvs_http_free(pvs_http *h);
/* returns 0 on success (any HTTP status), -1 on transport error (message set) */
int       pvs_http_request(pvs_http *h, const char *method, const char *url,
                           const char *headers, const char *body, size_t body_len,
                           int ignore_tls, pvs_http_response *out);
void      pvs_http_response_free(pvs_http_response *r);

/* ---- WebSocket transport (WinHTTP) ---- */
typedef struct pvs_wsconn pvs_wsconn;
pvs_wsconn *pvs_wsconn_open(const char *host, int port, int connect_timeout_ms, int total_timeout_ms);
/* Receive one full message. Returns 1 text, 2 binary, 0 closed, -1 error.
 * *out is malloc'd and NUL terminated. */
int         pvs_wsconn_recv(pvs_wsconn *c, char **out, size_t *len);
/* Abort a blocking recv from another thread. */
void        pvs_wsconn_abort(pvs_wsconn *c);
void        pvs_wsconn_close(pvs_wsconn *c);

#endif
