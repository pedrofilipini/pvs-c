/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Tiny single-file HTTP/1.0 server on Winsock (one thread per connection). */
#ifndef HTTPD_H
#define HTTPD_H

#include <stddef.h>
#include <stdio.h>

/* growable string buffer */
typedef struct { char *s; size_t n, cap; } sb;
void sb_init(sb *b);
void sb_free(sb *b);
void sb_putn(sb *b, const char *s, size_t n);
void sb_puts(sb *b, const char *s);
void sb_printf(sb *b, const char *fmt, ...) __attribute__((format(__MINGW_PRINTF_FORMAT, 2, 3)));
void sb_json_str(sb *b, const char *s);       /* "escaped" or null */
void sb_json_num(sb *b, double v);            /* number, or null for NaN/inf */

typedef struct {
    const char *method;
    const char *path;      /* without query */
    const char *query;     /* after '?', may be "" */
    const char *host;      /* Host header, may be "" */
    int local;             /* sent from this computer (loopback address) */
    const char *body;      /* POST body (NULL for GET) */
    size_t body_len;
    const char *password;  /* X-Pvsapp-Password header (percent-encoded), may be "": changes need it */
} http_req;

typedef struct {
    int status;
    const char *content_type;
    sb body;
} http_resp;

typedef void (*http_handler)(const http_req *req, http_resp *resp, void *user);

/* Query helpers */
int  http_query_int(const http_req *r, const char *key, int def);
int  http_query_str(const http_req *r, const char *key, char *out, size_t n);

/* Blocks forever serving requests. Static files are served from web_root
 * for paths the handler leaves at status 0. Returns -1 if bind fails. */
int  httpd_run(const char *bind_addr, int port, const char *web_root, http_handler h, void *user);

#endif
