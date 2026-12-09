/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "httpd.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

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
typedef struct { SOCKET s; const char *root; http_handler h; void *user; } conn_arg;

static const char *mime(const char *path)
{
    const char *ext = strrchr(path, '.');
    if (!ext) return "application/octet-stream";
    if (!_stricmp(ext, ".html")) return "text/html; charset=utf-8";
    if (!_stricmp(ext, ".js")) return "text/javascript; charset=utf-8";
    if (!_stricmp(ext, ".css")) return "text/css; charset=utf-8";
    if (!_stricmp(ext, ".json")) return "application/json";
    if (!_stricmp(ext, ".svg")) return "image/svg+xml";
    if (!_stricmp(ext, ".png")) return "image/png";
    if (!_stricmp(ext, ".ico")) return "image/x-icon";
    if (!_stricmp(ext, ".apk")) return "application/vnd.android.package-archive";
    return "application/octet-stream";
}

static void send_all(SOCKET s, const char *d, size_t n)
{
    while (n) {
        int w = send(s, d, n > 65536 ? 65536 : (int)n, 0);
        if (w <= 0) return;
        d += w;
        n -= (size_t)w;
    }
}

static void serve_static(const char *root, const char *path, http_resp *resp)
{
    if (strstr(path, "..") || strchr(path, ':')) { resp->status = 403; return; }
    char fp[MAX_PATH];
    snprintf(fp, sizeof fp, "%s%s", root, strcmp(path, "/") ? path : "/index.html");
    for (char *c = fp; *c; c++) if (*c == '/') *c = '\\';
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

/* 1 if the connection comes from this computer: 127.x.x.x, ::1 or ::ffff:127.x.x.x */
static int is_loopback_peer(SOCKET s)
{
    struct sockaddr_storage ss;
    int len = sizeof ss;
    if (getpeername(s, (struct sockaddr *)&ss, &len)) return 0;
    if (ss.ss_family == AF_INET) return ((struct sockaddr_in *)&ss)->sin_addr.s_addr == htonl(INADDR_LOOPBACK)
                                        || (ntohl(((struct sockaddr_in *)&ss)->sin_addr.s_addr) >> 24) == 127;
    if (ss.ss_family == AF_INET6) {
        const unsigned char *b = ((struct sockaddr_in6 *)&ss)->sin6_addr.s6_addr;
        static const unsigned char lo[16] = { [15] = 1 }, v4m[12] = { [10] = 0xff, [11] = 0xff };
        return !memcmp(b, lo, 16) || (!memcmp(b, v4m, 12) && b[12] == 127);
    }
    return 0;
}

/* A POST's body (Content-Length bytes, at most HTTP_MAX_BODY): the part already in `req`
 * after the headers, then the rest from the socket. NULL (and *too_big) if it can't be read. */
#define HTTP_MAX_BODY (16u * 1024 * 1024)   /* a history CSV: the largest the dashboard downloads fits */
static char *read_body(SOCKET s, const char *req, size_t n, size_t *len, int *too_big)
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
        int r = recv(s, b + have, (int)(want - have), 0);
        if (r <= 0) { free(b); return NULL; }
        have += (size_t)r;
    }
    b[want] = 0;
    *len = want;
    return b;
}

static DWORD WINAPI conn_thread(LPVOID p)
{
    conn_arg a = *(conn_arg *)p;
    free(p);
    char req[8192];
    int n = 0;
    DWORD tmo = 10000;
    setsockopt(a.s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tmo, sizeof tmo);
    while (n < (int)sizeof req - 1) {
        int r = recv(a.s, req + n, (int)sizeof req - 1 - n, 0);
        if (r <= 0) break;
        n += r;
        req[n] = 0;
        if (strstr(req, "\r\n\r\n")) break;
    }
    req[n] = 0;
    char method[16] = "", target[2048] = "";
    if (sscanf(req, "%15s %2047s", method, target) == 2) {
        char *q = strchr(target, '?');
        char host[256];
        header_value(req, "Host", host, sizeof host);
        http_req hr = { method, target, "", host, is_loopback_peer(a.s), NULL, 0, "" };
        char pw[300];
        header_value(req, "X-Pvsapp-Password", pw, sizeof pw);
        hr.password = pw;
        if (q) { *q = 0; hr.query = q + 1; }
        http_resp resp = { 0, "application/json", { 0 } };
        sb_init(&resp.body);
        int post = !strcmp(method, "POST") && !strncmp(target, "/api/", 5), too_big = 0;
        char *body = post ? read_body(a.s, req, (size_t)n, &hr.body_len, &too_big) : NULL;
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
    shutdown(a.s, SD_SEND);
    closesocket(a.s);
    return 0;
}

/* Open a listening socket on an IPv4 or IPv6 address; INVALID_SOCKET on failure. */
static SOCKET listen_on(int family, const char *addr, int port)
{
    struct sockaddr_storage ss;
    int len;
    memset(&ss, 0, sizeof ss);
    if (family == AF_INET6) {
        struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)&ss;
        s6->sin6_family = AF_INET6;
        s6->sin6_port = htons((u_short)port);
        if (inet_pton(AF_INET6, addr, &s6->sin6_addr) != 1) return INVALID_SOCKET;
        len = sizeof *s6;
    } else {
        struct sockaddr_in *s4 = (struct sockaddr_in *)&ss;
        s4->sin_family = AF_INET;
        s4->sin_port = htons((u_short)port);
        if (inet_pton(AF_INET, addr, &s4->sin_addr) != 1) return INVALID_SOCKET;
        len = sizeof *s4;
    }
    SOCKET ls = socket(family, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) return INVALID_SOCKET;
    BOOL excl = TRUE;
    setsockopt(ls, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof excl);
    if (family == AF_INET6) {
        /* IPv6 only: the IPv4 side has its own socket */
        DWORD v6only = 1;
        setsockopt(ls, IPPROTO_IPV6, IPV6_V6ONLY, (const char *)&v6only, sizeof v6only);
    }
    if (bind(ls, (struct sockaddr *)&ss, len) || listen(ls, 16)) { closesocket(ls); return INVALID_SOCKET; }
    return ls;
}

typedef struct { SOCKET ls; const char *root; http_handler h; void *user; } listener_arg;

static void accept_loop(SOCKET ls, const char *web_root, http_handler h, void *user);

static DWORD WINAPI listener_thread(LPVOID p)
{
    listener_arg a = *(listener_arg *)p;
    free(p);
    accept_loop(a.ls, a.root, a.h, a.user);
    return 0;
}

int httpd_run(const char *bind_addr, int port, const char *web_root, http_handler h, void *user)
{
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    int primary_v6 = strchr(bind_addr, ':') != NULL;
    SOCKET ls = listen_on(primary_v6 ? AF_INET6 : AF_INET, bind_addr, port);
    if (ls == INVALID_SOCKET) return -1;

    /* "localhost" resolves to ::1 first on Windows. Listening on IPv4 only made
     * every browser/curl connection to http://localhost wait for the IPv6
     * attempt to fail (~200 ms) before falling back. So the IPv4 loopback and
     * wildcard addresses also get their IPv6 twin. Optional: if IPv6 is off,
     * IPv4 keeps working as before. */
    const char *twin = primary_v6 ? NULL : !strcmp(bind_addr, "127.0.0.1") ? "::1" : !strcmp(bind_addr, "0.0.0.0") ? "::" : NULL;
    if (twin) {
        SOCKET l6 = listen_on(AF_INET6, twin, port);
        listener_arg *a = l6 != INVALID_SOCKET ? malloc(sizeof *a) : NULL;
        if (a) {
            a->ls = l6; a->root = web_root; a->h = h; a->user = user;
            HANDLE t = CreateThread(NULL, 0, listener_thread, a, 0, NULL);
            if (t) CloseHandle(t);
            else { free(a); closesocket(l6); }
        } else if (l6 != INVALID_SOCKET) closesocket(l6);
    }
    accept_loop(ls, web_root, h, user);
    return 0;
}

static void accept_loop(SOCKET ls, const char *web_root, http_handler h, void *user)
{
    for (;;) {
        SOCKET c = accept(ls, NULL, NULL);
        if (c == INVALID_SOCKET) continue;
        conn_arg *a = malloc(sizeof *a);
        if (!a) { closesocket(c); continue; }
        a->s = c; a->root = web_root; a->h = h; a->user = user;
        HANDLE t = CreateThread(NULL, 0, conn_thread, a, 0, NULL);
        if (t) CloseHandle(t);
        else { free(a); closesocket(c); }
    }
}
