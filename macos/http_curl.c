/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* macOS network transport for libpvs: HTTPS with libcurl (part of macOS), and a small WebSocket
 * client on a plain TCP socket (the PVS's live data is unencrypted ws://<host>:9002/).
 *
 * Implements the functions declared in src/pvs_internal.h, the same ones
 * windows/http_win.c implements with WinHTTP. Behaviour kept from the Windows
 * version (see docs/PORTING.md, section 1):
 *   - the PVS's self-signed certificate is accepted when ignore_tls is set;
 *   - every Set-Cookie header is returned raw; libcurl does not manage cookies;
 *   - a request that fails before any response arrives (the PVS drops idle
 *     keep-alive connections) is resent once on a fresh connection;
 *   - errors are reported as "<method> <url>: <reason>". */
#include "pvs_internal.h"

#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef PVS_HTTP_RETRY_LOGLEVEL
#define PVS_HTTP_RETRY_LOGLEVEL PVS_LOG_DEBUG
#endif

/* ------------------------------------------------------------------ */
/* HTTP(S)                                                            */
/* ------------------------------------------------------------------ */
struct pvs_http { CURL *curl; };

static pthread_once_t g_curl_once = PTHREAD_ONCE_INIT;
static void curl_init_once(void) { curl_global_init(CURL_GLOBAL_DEFAULT); }

pvs_http *pvs_http_new(void)
{
    pthread_once(&g_curl_once, curl_init_once);
    pvs_http *h = calloc(1, sizeof *h);
    if (!h) return NULL;
    h->curl = curl_easy_init();   /* kept for the client's lifetime: connections are reused */
    if (!h->curl) { free(h); return NULL; }
    return h;
}

void pvs_http_free(pvs_http *h)
{
    if (!h) return;
    curl_easy_cleanup(h->curl);
    free(h);
}

void pvs_http_response_free(pvs_http_response *r)
{
    if (!r) return;
    free(r->body);
    for (size_t i = 0; i < r->n_set_cookies; i++) free(r->set_cookies[i]);
    free(r->set_cookies);
    memset(r, 0, sizeof *r);
}

typedef struct { char *s; size_t n, cap; int oom; } membuf;

static size_t on_body(char *p, size_t sz, size_t nm, void *u)
{
    membuf *b = u;
    size_t n = sz * nm;
    if (b->n + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 4096;
        while (b->n + n + 1 > nc) nc *= 2;
        char *ns = realloc(b->s, nc);
        if (!ns) { b->oom = 1; return 0; }
        b->s = ns;
        b->cap = nc;
    }
    memcpy(b->s + b->n, p, n);
    b->n += n;
    b->s[b->n] = 0;
    return n;
}

static size_t on_header(char *p, size_t sz, size_t nm, void *u)
{
    pvs_http_response *out = u;
    size_t n = sz * nm;
    if (n > 11 && !strncasecmp(p, "Set-Cookie:", 11)) {
        const char *v = p + 11;
        size_t l = n - 11;
        while (l && (*v == ' ' || *v == '\t')) { v++; l--; }
        while (l && (v[l - 1] == '\r' || v[l - 1] == '\n' || v[l - 1] == ' ')) l--;
        char **nc = realloc(out->set_cookies, (out->n_set_cookies + 1) * sizeof *nc);
        if (nc) {
            out->set_cookies = nc;
            out->set_cookies[out->n_set_cookies++] = pvs_strndup(v, l);
        }
    } else if (n >= 5 && !strncmp(p, "HTTP/", 5)) {
        /* a new response (e.g. after "100 Continue"): only its cookies count */
        for (size_t i = 0; i < out->n_set_cookies; i++) free(out->set_cookies[i]);
        out->n_set_cookies = 0;
    }
    return n;
}

/* "Name: value\r\nName: value\r\n" -> curl header list */
static struct curl_slist *header_list(const char *headers)
{
    struct curl_slist *l = NULL;
    while (headers && *headers) {
        const char *e = strstr(headers, "\r\n");
        size_t n = e ? (size_t)(e - headers) : strlen(headers);
        if (n) {
            char *line = pvs_strndup(headers, n);
            if (line) { l = curl_slist_append(l, line); free(line); }
        }
        headers = e ? e + 2 : headers + n;
    }
    return l;
}

int pvs_http_request(pvs_http *h, const char *method, const char *url, const char *headers,
                     const char *body, size_t body_len, int ignore_tls, pvs_http_response *out)
{
    memset(out, 0, sizeof *out);
    struct curl_slist *hl = header_list(headers);
    /* no "Expect: 100-continue" pause, and no default form content type */
    hl = curl_slist_append(hl, "Expect:");
    CURLcode rc = CURLE_OK;
    membuf b = { 0 };
    for (int attempt = 0; attempt < 2; attempt++) {
        CURL *c = h->curl;
        curl_easy_reset(c);           /* keeps the connection cache */
        free(b.s);
        memset(&b, 0, sizeof b);
        pvs_http_response_free(out);
        curl_easy_setopt(c, CURLOPT_URL, url);
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
        curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, 60000L);
        curl_easy_setopt(c, CURLOPT_USERAGENT, "libpvs/" PVS_VERSION);
        curl_easy_setopt(c, CURLOPT_HTTPHEADER, hl);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_body);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &b);
        curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, on_header);
        curl_easy_setopt(c, CURLOPT_HEADERDATA, out);
        if (!strcmp(method, "POST")) {
            curl_easy_setopt(c, CURLOPT_POST, 1L);
            curl_easy_setopt(c, CURLOPT_POSTFIELDS, body ? body : "");
            curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE, (curl_off_t)body_len);
        } else if (strcmp(method, "GET")) {
            curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method);
        }
        if (ignore_tls) {
            /* ssl=False in aiohttp: accept the PVS's self-signed certificate */
            curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
        }
        if (attempt) {
            /* the retry must not pick the stale connection again */
            curl_easy_setopt(c, CURLOPT_FRESH_CONNECT, 1L);
            curl_easy_setopt(c, CURLOPT_FORBID_REUSE, 1L);
        }
        rc = curl_easy_perform(c);
        if (rc == CURLE_OK) break;
        /* The PVS's web server closes idle keep-alive connections; when that races
         * with our next request, it fails before any response arrives. Resend once. */
        if (attempt == 0 && (rc == CURLE_GOT_NOTHING || rc == CURLE_SEND_ERROR || rc == CURLE_RECV_ERROR)) {
            pvs_log(PVS_HTTP_RETRY_LOGLEVEL, "pvs_http", "%s %s: %s, retrying once", method, url, curl_easy_strerror(rc));
            continue;
        }
        break;
    }
    curl_slist_free_all(hl);
    if (rc != CURLE_OK || b.oom) {
        free(b.s);
        pvs_http_response_free(out);
        pvs_raise(PVS_ERR, "%s %s: %s", method, url, b.oom ? "out of memory" : curl_easy_strerror(rc));
        return -1;
    }
    long status = 0;
    curl_easy_getinfo(h->curl, CURLINFO_RESPONSE_CODE, &status);
    out->status = (int)status;
    out->body = b.s ? b.s : calloc(1, 1);
    out->body_len = b.n;
    return 0;
}

/* ------------------------------------------------------------------ */
/* WebSocket (RFC 6455 client, plain TCP)                             */
/* ------------------------------------------------------------------ */
struct pvs_wsconn {
    int fd;
    volatile int aborted;
    unsigned char pre[4096];    /* bytes received after the handshake headers */
    size_t pre_n, pre_off;
};

static void rand_bytes(unsigned char *p, size_t n)
{
    FILE *f = fopen("/dev/urandom", "rb");
    size_t got = f ? fread(p, 1, n, f) : 0;
    if (f) fclose(f);
    for (size_t i = got; i < n; i++) p[i] = (unsigned char)rand();
}

/* macOS has no SOCK_CLOEXEC or MSG_NOSIGNAL: close the socket in child processes
 * with FD_CLOEXEC, and turn off SIGPIPE for this socket with SO_NOSIGPIPE */
static void no_inherit_no_sigpipe(int fd)
{
    int one = 1;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
}

/* connect with a timeout; -1 on failure (message set) */
static int tcp_connect(const char *host, int port, int timeout_ms)
{
    char ps[16];
    snprintf(ps, sizeof ps, "%d", port);
    struct addrinfo hints = { 0 }, *res = NULL;
    hints.ai_socktype = SOCK_STREAM;
    int gai = getaddrinfo(host, ps, &hints, &res);
    if (gai) { pvs_raise(PVS_ERR, "websocket ws://%s:%d: %s", host, port, gai_strerror(gai)); return -1; }
    int fd = -1, err = 0;
    for (struct addrinfo *a = res; a; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) { err = errno; continue; }
        no_inherit_no_sigpipe(fd);
        int fl = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        int r = connect(fd, a->ai_addr, a->ai_addrlen);
        if (r && errno == EINPROGRESS) {
            struct pollfd p = { fd, POLLOUT, 0 };
            r = poll(&p, 1, timeout_ms);
            if (r == 1) {
                socklen_t l = sizeof err;
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &l);
                r = err ? -1 : 0;
            } else { err = r == 0 ? ETIMEDOUT : errno; r = -1; }
        } else if (r) err = errno;
        if (!r) { fcntl(fd, F_SETFL, fl); break; }   /* back to blocking */
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) pvs_raise(PVS_ERR, "websocket ws://%s:%d: %s", host, port, strerror(err ? err : ECONNREFUSED));
    return fd;
}

static void set_rcv_timeout(int fd, int ms)
{
    struct timeval tv = { ms / 1000, (ms % 1000) * 1000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

static int send_all(int fd, const void *d, size_t n)
{
    const char *p = d;
    while (n) {
        ssize_t w = send(fd, p, n, 0);   /* SO_NOSIGPIPE is set on the socket */
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

pvs_wsconn *pvs_wsconn_open(const char *host, int port, int connect_timeout_ms, int total_timeout_ms)
{
    int fd = tcp_connect(host, port, connect_timeout_ms);
    if (fd < 0) return NULL;
    set_rcv_timeout(fd, total_timeout_ms);       /* applies to the handshake only */
    unsigned char key[16];
    rand_bytes(key, sizeof key);
    char *k64 = pvs_base64(key, sizeof key), req[512];
    int rl = snprintf(req, sizeof req,
                      "GET / HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                      "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nUser-Agent: libpvs/" PVS_VERSION "\r\n\r\n",
                      host, port, k64 ? k64 : "");
    free(k64);
    if (send_all(fd, req, (size_t)rl)) {
        pvs_raise(PVS_ERR, "websocket ws://%s:%d: send: %s", host, port, strerror(errno));
        close(fd);
        return NULL;
    }
    /* read the response headers */
    char buf[4096];
    size_t n = 0;
    char *end = NULL;
    while (!end && n < sizeof buf - 1) {
        ssize_t r = recv(fd, buf + n, sizeof buf - 1 - n, 0);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) {
            pvs_raise(PVS_ERR, "websocket ws://%s:%d: %s", host, port, r == 0 ? "connection closed" : strerror(errno));
            close(fd);
            return NULL;
        }
        n += (size_t)r;
        buf[n] = 0;
        end = strstr(buf, "\r\n\r\n");
    }
    int status = 0;
    if (!end || sscanf(buf, "HTTP/%*s %d", &status) != 1 || status != 101) {
        pvs_raise(PVS_ERR, "websocket handshake returned HTTP %d", status);
        close(fd);
        return NULL;
    }
    pvs_wsconn *c = calloc(1, sizeof *c);
    if (!c) { close(fd); return NULL; }
    c->fd = fd;
    size_t hl = (size_t)(end + 4 - buf);
    c->pre_n = n - hl;
    memcpy(c->pre, buf + hl, c->pre_n);
    /* After the handshake, receives block until data arrives; staleness is
     * handled by the caller's monitor (90 s), as on Windows. */
    set_rcv_timeout(fd, 0);
    {   /* writes (pong, close) must not hang forever */
        struct timeval tv = { 10, 0 };
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    }
    return c;
}

/* read exactly n bytes; -1 on error or abort, 0 if the peer closed */
static int read_n(pvs_wsconn *c, void *dst, size_t n)
{
    unsigned char *p = dst;
    while (n) {
        if (c->aborted) { pvs_raise(PVS_ERR, "websocket aborted"); return -1; }
        if (c->pre_off < c->pre_n) {
            size_t k = c->pre_n - c->pre_off < n ? c->pre_n - c->pre_off : n;
            memcpy(p, c->pre + c->pre_off, k);
            c->pre_off += k;
            p += k;
            n -= k;
            continue;
        }
        ssize_t r = recv(c->fd, p, n, 0);
        if (r < 0 && errno == EINTR) continue;
        if (c->aborted) { pvs_raise(PVS_ERR, "websocket aborted"); return -1; }
        if (r == 0) return 0;
        if (r < 0) { pvs_raise(PVS_ERR, "websocket receive: %s", strerror(errno)); return -1; }
        p += r;
        n -= (size_t)r;
    }
    return 1;
}

/* client frames must be masked */
static int send_frame(pvs_wsconn *c, int opcode, const unsigned char *data, size_t n)
{
    if (n > 125) return -1;                     /* only control frames are sent */
    unsigned char f[2 + 4 + 125], mask[4];
    rand_bytes(mask, 4);
    f[0] = (unsigned char)(0x80 | opcode);
    f[1] = (unsigned char)(0x80 | n);
    memcpy(f + 2, mask, 4);
    for (size_t i = 0; i < n; i++) f[6 + i] = data[i] ^ mask[i & 3];
    return send_all(c->fd, f, 6 + n);
}

int pvs_wsconn_recv(pvs_wsconn *c, char **out, size_t *len)
{
    *out = NULL;
    *len = 0;
    char *msg = NULL;
    size_t n = 0;
    int type = 0;                                /* 1 text, 2 binary, from the first fragment */
    for (;;) {
        unsigned char h[2];
        int r = read_n(c, h, 2);
        if (r <= 0) { free(msg); return r; }
        int fin = h[0] & 0x80, op = h[0] & 0x0f, masked = h[1] & 0x80;
        uint64_t pl = h[1] & 0x7f;
        if (pl == 126) {
            unsigned char e[2];
            if ((r = read_n(c, e, 2)) <= 0) { free(msg); return r; }
            pl = ((uint64_t)e[0] << 8) | e[1];
        } else if (pl == 127) {
            unsigned char e[8];
            if ((r = read_n(c, e, 8)) <= 0) { free(msg); return r; }
            pl = 0;
            for (int i = 0; i < 8; i++) pl = (pl << 8) | e[i];
        }
        if (pl > 64u * 1024 * 1024) { free(msg); pvs_raise(PVS_ERR, "websocket frame too large"); return -1; }
        unsigned char mk[4] = { 0 };
        if (masked && (r = read_n(c, mk, 4)) <= 0) { free(msg); return r; }
        unsigned char *payload = malloc((size_t)pl + 1);
        if (!payload) { free(msg); return -1; }
        if (pl && (r = read_n(c, payload, (size_t)pl)) <= 0) { free(payload); free(msg); return r; }
        if (masked) for (uint64_t i = 0; i < pl; i++) payload[i] ^= mk[i & 3];
        payload[pl] = 0;

        if (op == 0x8) {                         /* close */
            send_frame(c, 0x8, payload, pl > 125 ? 2 : (size_t)pl);
            free(payload);
            free(msg);
            return 0;
        }
        if (op == 0x9) {                         /* ping -> pong */
            send_frame(c, 0xA, payload, pl > 125 ? 125 : (size_t)pl);
            free(payload);
            continue;
        }
        if (op == 0xA) { free(payload); continue; }   /* pong */
        if (op == 0x1 || op == 0x2) { type = op; free(msg); msg = NULL; n = 0; }
        else if (op != 0x0 || !type) { free(payload); continue; }  /* unknown, or stray continuation */
        char *nm = realloc(msg, n + (size_t)pl + 1);
        if (!nm) { free(payload); free(msg); return -1; }
        msg = nm;
        memcpy(msg + n, payload, (size_t)pl);
        n += (size_t)pl;
        msg[n] = 0;
        free(payload);
        if (fin) {
            *out = msg;
            *len = n;
            return type == 0x1 ? 1 : 2;
        }
    }
}

void pvs_wsconn_abort(pvs_wsconn *c)
{
    if (!c) return;
    c->aborted = 1;
    /* wakes a recv blocked in another thread; the socket is closed in pvs_wsconn_close */
    shutdown(c->fd, SHUT_RDWR);
}

void pvs_wsconn_close(pvs_wsconn *c)
{
    if (!c) return;
    if (!c->aborted) {
        unsigned char code[2] = { 0x03, 0xE8 };  /* 1000 normal closure */
        send_frame(c, 0x8, code, 2);
    }
    close(c->fd);
    free(c);
}
