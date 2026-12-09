/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "httpd.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <ctype.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

/* ---------------- string builder ---------------- */
void sb_init(sb *b) { b->s = NULL; b->n = b->cap = 0; }
void sb_free(sb *b) { free(b->s); sb_init(b); }

void sb_putn(sb *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 1024;
        while (b->n + n + 1 > nc) nc *= 2;
        char *ns = realloc(b->s, nc);
        if (!ns) return;
        b->s = ns;
        b->cap = nc;
    }
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = 0;
}

void sb_puts(sb *b, const char *s) { sb_putn(b, s, strlen(s)); }

void sb_printf(sb *b, const char *fmt, ...)
{
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof tmp) { sb_putn(b, tmp, (size_t)n); return; }
    char *big = malloc((size_t)n + 1);
    if (!big) return;
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    sb_putn(b, big, (size_t)n);
    free(big);
}

void sb_json_str(sb *b, const char *s)
{
    if (!s) { sb_puts(b, "null"); return; }
    sb_putn(b, "\"", 1);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"' || *p == '\\') { char e[2] = { '\\', (char)*p }; sb_putn(b, e, 2); }
        else if (*p < 0x20) sb_printf(b, "\\u%04x", *p);
        else sb_putn(b, (const char *)p, 1);
    }
    sb_putn(b, "\"", 1);
}

void sb_json_num(sb *b, double v)
{
    if (isnan(v) || isinf(v)) sb_puts(b, "null");
    else sb_printf(b, "%.10g", v);
}

/* ---------------- query parsing ---------------- */
int http_query_str(const http_req *r, const char *key, char *out, size_t n)
{
    size_t kl = strlen(key);
    const char *q = r->query;
    while (q && *q) {
        if (!strncmp(q, key, kl) && q[kl] == '=') {
            q += kl + 1;
            size_t i = 0;
            while (*q && *q != '&' && i + 1 < n) {
                if (*q == '+') out[i++] = ' ';
                else if (*q == '%' && q[1] && q[2]) {
                    char h[3] = { q[1], q[2], 0 };
                    out[i++] = (char)strtol(h, NULL, 16);
                    q += 2;
                } else out[i++] = *q;
                q++;
            }
            out[i] = 0;
            return 1;
        }
        q = strchr(q, '&');
        if (q) q++;
    }
    return 0;
}

int http_query_int(const http_req *r, const char *key, int def)
{
    char buf[32];
    return http_query_str(r, key, buf, sizeof buf) ? atoi(buf) : def;
}

/* ---------------- server ---------------- */
typedef struct { int s; const char *root; http_handler h; void *user; } conn_arg;

static const char *mime(const char *path)
{
    const char *ext = strrchr(path, '.');
    if (!ext) return "application/octet-stream";
    if (!strcasecmp(ext, ".html")) return "text/html; charset=utf-8";
    if (!strcasecmp(ext, ".js")) return "text/javascript; charset=utf-8";
    if (!strcasecmp(ext, ".css")) return "text/css; charset=utf-8";
    if (!strcasecmp(ext, ".json")) return "application/json";
    if (!strcasecmp(ext, ".svg")) return "image/svg+xml";
    if (!strcasecmp(ext, ".png")) return "image/png";
    if (!strcasecmp(ext, ".ico")) return "image/x-icon";
    if (!strcasecmp(ext, ".apk")) return "application/vnd.android.package-archive";
    return "application/octet-stream";
}

static void send_all(int s, const char *d, size_t n)
{
    while (n) {
        ssize_t w = send(s, d, n, 0);   /* SO_NOSIGPIPE is set on the socket */
        if (w <= 0) return;
        d += w;
        n -= (size_t)w;
    }
}

static void serve_static(const char *root, const char *path, http_resp *resp)
{
    if (strstr(path, "..")) { resp->status = 403; return; }
    char fp[4096];
    snprintf(fp, sizeof fp, "%s%s", root, strcmp(path, "/") ? path : "/index.html");
    FILE *f = fopen(fp, "rb");
    if (!f) { resp->status = 404; sb_puts(&resp->body, "not found"); resp->content_type = "text/plain"; return; }
    char buf[65536];
    size_t r;
    while ((r = fread(buf, 1, sizeof buf, f)) > 0) sb_putn(&resp->body, buf, r);
    fclose(f);
    resp->status = 200;
    resp->content_type = mime(fp);
}

/* value of request header `name` (case-insensitive), "" if absent */
static void header_value(const char *req, const char *name, char *out, size_t n)
{
    size_t nl = strlen(name);
    out[0] = 0;
    for (const char *l = strstr(req, "\r\n"); l && l[2] && !(l[2] == '\r' && l[3] == '\n'); l = strstr(l + 2, "\r\n")) {
        const char *h = l + 2;
        size_t i = 0;
        while (i < nl && h[i] && tolower((unsigned char)h[i]) == tolower((unsigned char)name[i])) i++;
        if (i < nl || h[nl] != ':') continue;
        h += nl + 1;
        while (*h == ' ' || *h == '\t') h++;
        size_t k = 0;
        while (h[k] && h[k] != '\r' && k + 1 < n) { out[k] = h[k]; k++; }
        while (k && (out[k - 1] == ' ' || out[k - 1] == '\t')) k--;
        out[k] = 0;
        return;
    }
}

/* A POST's body (Content-Length bytes, at most HTTP_MAX_BODY): the part already in `req`
 * after the headers, then the rest from the socket. NULL (and *too_big) if it can't be read. */
#define HTTP_MAX_BODY (16u * 1024 * 1024)   /* a history CSV: the largest the dashboard downloads fits */
static char *read_body(int s, const char *req, size_t n, size_t *len, int *too_big)
{
    char cl[32];
    header_value(req, "Content-Length", cl, sizeof cl);
    const char *end = strstr(req, "\r\n\r\n");
    unsigned long want = strtoul(cl, NULL, 10);
    *len = 0;
    *too_big = want > HTTP_MAX_BODY;
    if (!end || *too_big) return NULL;          /* no Content-Length: an empty body */
    char *b = malloc(want + 1);
    if (!b) return NULL;
    size_t have = n - (size_t)(end + 4 - req);
    if (have > want) have = want;
    memcpy(b, end + 4, have);
    while (have < want) {
        ssize_t r = recv(s, b + have, want - have, 0);
        if (r <= 0) { free(b); return NULL; }
        have += (size_t)r;
    }
    b[want] = 0;
    *len = want;
    return b;
}

static void *conn_thread(void *p)
{
    conn_arg a = *(conn_arg *)p;
    free(p);
    char req[8192];
    size_t n = 0;
    struct timeval tmo = { 10, 0 };
    setsockopt(a.s, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof tmo);
    setsockopt(a.s, SOL_SOCKET, SO_SNDTIMEO, &tmo, sizeof tmo);
    while (n < sizeof req - 1) {
        ssize_t r = recv(a.s, req + n, sizeof req - 1 - n, 0);
        if (r <= 0) break;
        n += (size_t)r;
        req[n] = 0;
        if (strstr(req, "\r\n\r\n")) break;
    }
    req[n] = 0;
    char method[16] = "", target[2048] = "";
    if (sscanf(req, "%15s %2047s", method, target) == 2) {
        char *q = strchr(target, '?');
        char host[256];
        header_value(req, "Host", host, sizeof host);
        http_req hr = { method, target, "", host, NULL, 0, "" };
        char pw[300];
        header_value(req, "X-Pvsapp-Password", pw, sizeof pw);
        hr.password = pw;
        if (q) { *q = 0; hr.query = q + 1; }
        http_resp resp = { 0, "application/json", { 0 } };
        sb_init(&resp.body);
        int post = !strcmp(method, "POST") && !strncmp(target, "/api/", 5), too_big = 0;
        char *body = post ? read_body(a.s, req, n, &hr.body_len, &too_big) : NULL;
        hr.body = body;
        if (too_big) resp.status = 413;
        else if (strcmp(method, "GET") && !(post && body)) {
            resp.status = post ? 400 : 405;
            sb_puts(&resp.body, post ? "{\"error\":\"the request could not be read\"}" : "{\"error\":\"use GET\"}");
        }
        else {
            a.h(&hr, &resp, a.user);
            if (!resp.status) serve_static(a.root, hr.path, &resp);
        }
        char hdr[512];
        int hl = snprintf(hdr, sizeof hdr,
                          "HTTP/1.0 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                          "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                          resp.status, resp.status == 200 ? "OK" : "Error", resp.content_type, resp.body.n);
        send_all(a.s, hdr, (size_t)hl);
        if (resp.body.n) send_all(a.s, resp.body.s, resp.body.n);
        sb_free(&resp.body);
        free(body);
    }
    shutdown(a.s, SHUT_WR);
    close(a.s);
    return NULL;
}

/* Open a listening socket on an IPv4 or IPv6 address; -1 on failure. */
static int listen_on(int family, const char *addr, int port)
{
    struct sockaddr_storage ss;
    socklen_t len;
    memset(&ss, 0, sizeof ss);
    if (family == AF_INET6) {
        struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)&ss;
        s6->sin6_family = AF_INET6;
        s6->sin6_port = htons((unsigned short)port);
        if (inet_pton(AF_INET6, addr, &s6->sin6_addr) != 1) return -1;
        len = sizeof *s6;
    } else {
        struct sockaddr_in *s4 = (struct sockaddr_in *)&ss;
        s4->sin_family = AF_INET;
        s4->sin_port = htons((unsigned short)port);
        if (inet_pton(AF_INET, addr, &s4->sin_addr) != 1) return -1;
        len = sizeof *s4;
    }
    int ls = socket(family, SOCK_STREAM, 0);
    if (ls < 0) return -1;
    fcntl(ls, F_SETFD, FD_CLOEXEC);
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);  /* restart without waiting for TIME_WAIT */
    if (family == AF_INET6) setsockopt(ls, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one);  /* IPv4 has its own socket */
    if (bind(ls, (struct sockaddr *)&ss, len) || listen(ls, 16)) { close(ls); return -1; }
    return ls;
}

typedef struct { int ls; const char *root; http_handler h; void *user; } listener_arg;

static void *accept_loop(void *p)
{
    listener_arg a = *(listener_arg *)p;
    free(p);
    for (;;) {
        int c = accept(a.ls, NULL, NULL);   /* macOS has no accept4 */
        if (c < 0) { usleep(10000); continue; }
        int one = 1;
        fcntl(c, F_SETFD, FD_CLOEXEC);
        setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);   /* no MSG_NOSIGNAL on macOS */
        conn_arg *ca = malloc(sizeof *ca);
        pthread_t t;
        if (!ca) { close(c); continue; }
        ca->s = c; ca->root = a.root; ca->h = a.h; ca->user = a.user;
        if (pthread_create(&t, NULL, conn_thread, ca)) { free(ca); close(c); continue; }
        pthread_detach(t);
    }
    return NULL;
}

static int start_listener(int ls, const char *web_root, http_handler h, void *user)
{
    listener_arg *a = malloc(sizeof *a);
    pthread_t t;
    if (!a) return -1;
    a->ls = ls; a->root = web_root; a->h = h; a->user = user;
    if (pthread_create(&t, NULL, accept_loop, a)) { free(a); return -1; }
    pthread_detach(t);
    return 0;
}

int httpd_start(const char *bind_addr, int port, const char *web_root, http_handler h, void *user)
{
    int primary_v6 = strchr(bind_addr, ':') != NULL;
    int ls = listen_on(primary_v6 ? AF_INET6 : AF_INET, bind_addr, port);
    if (ls < 0) return -1;
    /* the IPv4 loopback and wildcard addresses also get their IPv6 twin, so
     * http://localhost doesn't stall on an IPv6 attempt. Optional: if IPv6 is
     * off, IPv4 keeps working. */
    const char *twin = primary_v6 ? NULL : !strcmp(bind_addr, "127.0.0.1") ? "::1" : !strcmp(bind_addr, "0.0.0.0") ? "::" : NULL;
    if (twin) {
        int l6 = listen_on(AF_INET6, twin, port);
        if (l6 >= 0 && start_listener(l6, web_root, h, user)) close(l6);
    }
    if (start_listener(ls, web_root, h, user)) { close(ls); return -1; }
    return 0;
}
