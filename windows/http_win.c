/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* HTTP(S) and WebSocket transport using WinHTTP (ships with Windows). */
#include "pvs_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <winhttp.h>

struct pvs_http { HINTERNET session; };

/* level of the "stale connection, retrying once" message (DEBUG = hidden by default) */
#ifndef PVS_HTTP_RETRY_LOGLEVEL
#define PVS_HTTP_RETRY_LOGLEVEL PVS_LOG_DEBUG
#endif

static wchar_t *to_w(const char *s)
{
    if (!s) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = malloc((size_t)n * sizeof *w);
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static char *from_w(const wchar_t *w, int len)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, len, NULL, 0, NULL, NULL);
    char *s = malloc((size_t)n + 1);
    if (!s) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, w, len, s, n, NULL, NULL);
    s[n] = 0;
    return s;
}

static const char *werr(DWORD e)
{
    static __thread char buf[256];
    switch (e) {
    case ERROR_WINHTTP_TIMEOUT: return "timed out";
    case ERROR_WINHTTP_CANNOT_CONNECT: return "cannot connect";
    case ERROR_WINHTTP_CONNECTION_ERROR: return "connection error";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "name not resolved";
    case ERROR_WINHTTP_SECURE_FAILURE: return "TLS failure";
    case ERROR_WINHTTP_OPERATION_CANCELLED: return "operation cancelled";
    case ERROR_WINHTTP_INVALID_SERVER_RESPONSE: return "invalid server response";
    }
    snprintf(buf, sizeof buf, "WinHTTP error %lu", (unsigned long)e);
    return buf;
}

pvs_http *pvs_http_new(void)
{
    pvs_http *h = calloc(1, sizeof *h);
    if (!h) return NULL;
    h->session = WinHttpOpen(L"libpvs/" PVS_VERSION, WINHTTP_ACCESS_TYPE_NO_PROXY,
                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!h->session) { free(h); return NULL; }
    /* sensible defaults (resolve, connect, send, receive) */
    WinHttpSetTimeouts(h->session, 10000, 10000, 30000, 30000);
    return h;
}

void pvs_http_free(pvs_http *h)
{
    if (!h) return;
    if (h->session) WinHttpCloseHandle(h->session);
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

int pvs_http_request(pvs_http *h, const char *method, const char *url, const char *headers,
                     const char *body, size_t body_len, int ignore_tls, pvs_http_response *out)
{
    memset(out, 0, sizeof *out);
    int rc = -1;
    HINTERNET conn = NULL, req = NULL;
    wchar_t *wurl = to_w(url), *wmethod = to_w(method), *wheaders = to_w(headers);
    URL_COMPONENTS uc;
    wchar_t host[256], path[2048];
    memset(&uc, 0, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
    wchar_t extra[2048]; uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 2048;
    if (!wurl || !WinHttpCrackUrl(wurl, 0, 0, &uc)) { pvs_raise(PVS_ERR, "invalid URL %s", url); goto done; }
    wchar_t full[4096];
    _snwprintf(full, 4096, L"%ls%ls", path, extra);
    full[4095] = 0;

    conn = WinHttpConnect(h->session, host, uc.nPort, 0);
    if (!conn) { pvs_raise(PVS_ERR, "connect %s: %s", url, werr(GetLastError())); goto done; }
    DWORD flags = uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    req = WinHttpOpenRequest(conn, wmethod, full, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!req) { pvs_raise(PVS_ERR, "open request: %s", werr(GetLastError())); goto done; }

    /* We manage cookies ourselves (pypvs clears aiohttp's cookie jar). */
    DWORD dis = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &dis, sizeof dis);
    if (ignore_tls && flags) {
        /* ssl=False in aiohttp: accept the PVS's self-signed certificate */
        DWORD sec = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                    SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        WinHttpSetOption(req, WINHTTP_OPTION_SECURITY_FLAGS, &sec, sizeof sec);
    }
    for (int attempt = 0;; attempt++) {
        if (WinHttpSendRequest(req, wheaders ? wheaders : WINHTTP_NO_ADDITIONAL_HEADERS, wheaders ? (DWORD)-1L : 0,
                               (LPVOID)body, (DWORD)body_len, (DWORD)body_len, 0) &&
            WinHttpReceiveResponse(req, NULL))
            break;
        DWORD err = GetLastError();
        /* The PVS's web server closes idle keep-alive connections. When that
         * races with our next request, WinHTTP reuses the dead socket and fails
         * with "invalid server response" / "connection error" before any
         * response arrives. Resend once on a fresh request handle. */
        if (attempt == 0 && (err == ERROR_WINHTTP_INVALID_SERVER_RESPONSE || err == ERROR_WINHTTP_CONNECTION_ERROR)) {
            pvs_log(PVS_HTTP_RETRY_LOGLEVEL, "pvs_http", "%s %s: %s, retrying once", method, url, werr(err));
            WinHttpCloseHandle(req);
            req = WinHttpOpenRequest(conn, wmethod, full, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
            if (!req) { pvs_raise(PVS_ERR, "open request: %s", werr(GetLastError())); goto done; }
            WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &dis, sizeof dis);
            /* no keep-alive on the retry, so it cannot pick a stale socket */
            DWORD ka = WINHTTP_DISABLE_KEEP_ALIVE;
            WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &ka, sizeof ka);
            if (ignore_tls && flags) {
                DWORD sec = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                            SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
                WinHttpSetOption(req, WINHTTP_OPTION_SECURITY_FLAGS, &sec, sizeof sec);
            }
            continue;
        }
        pvs_raise(PVS_ERR, "%s %s: %s", method, url, werr(err));
        goto done;
    }
    DWORD status = 0, sz = sizeof status;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &sz, WINHTTP_NO_HEADER_INDEX);
    out->status = (int)status;

    for (DWORD idx = 0;;) {
        DWORD len = 0;
        DWORD prev = idx;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX, NULL, &len, &idx);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) break;
        wchar_t *wb = malloc(len + sizeof(wchar_t));
        idx = prev;
        if (!wb || !WinHttpQueryHeaders(req, WINHTTP_QUERY_SET_COOKIE, WINHTTP_HEADER_NAME_BY_INDEX, wb, &len, &idx)) { free(wb); break; }
        char **nc = realloc(out->set_cookies, (out->n_set_cookies + 1) * sizeof *nc);
        if (!nc) { free(wb); break; }
        out->set_cookies = nc;
        out->set_cookies[out->n_set_cookies++] = from_w(wb, (int)(len / sizeof(wchar_t)));
        free(wb);
    }

    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    if (!buf) goto done;
    for (;;) {
        DWORD avail = 0, rd = 0;
        if (!WinHttpQueryDataAvailable(req, &avail)) { free(buf); pvs_raise(PVS_ERR, "read: %s", werr(GetLastError())); goto done; }
        if (!avail) break;
        if (n + avail + 1 > cap) {
            while (n + avail + 1 > cap) cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) { free(buf); goto done; }
            buf = nb;
        }
        if (!WinHttpReadData(req, buf + n, avail, &rd)) { free(buf); pvs_raise(PVS_ERR, "read: %s", werr(GetLastError())); goto done; }
        n += rd;
    }
    buf[n] = 0;
    out->body = buf;
    out->body_len = n;
    rc = 0;
done:
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    free(wurl); free(wmethod); free(wheaders);
    if (rc) pvs_http_response_free(out);
    return rc;
}

/* ------------------------------------------------------------------ */
/* WebSocket                                                          */
/* ------------------------------------------------------------------ */
struct pvs_wsconn {
    HINTERNET session, conn, ws;
    CRITICAL_SECTION lock;
    volatile LONG aborted;
};

pvs_wsconn *pvs_wsconn_open(const char *host, int port, int connect_timeout_ms, int total_timeout_ms)
{
    pvs_wsconn *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    InitializeCriticalSection(&c->lock);
    HINTERNET req = NULL;
    wchar_t *whost = to_w(host);
    c->session = WinHttpOpen(L"libpvs/" PVS_VERSION, WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
                             WINHTTP_NO_PROXY_BYPASS, 0);
    if (!c->session) goto fail;
    /* ClientTimeout(total=30, connect=10) applies to the handshake */
    WinHttpSetTimeouts(c->session, connect_timeout_ms, connect_timeout_ms, total_timeout_ms, total_timeout_ms);
    c->conn = WinHttpConnect(c->session, whost, (INTERNET_PORT)port, 0);
    if (!c->conn) goto fail;
    req = WinHttpOpenRequest(c->conn, L"GET", L"/", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!req) goto fail;
    if (!WinHttpSetOption(req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0)) goto fail;
    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, NULL))
        goto fail;
    DWORD status = 0, sz = sizeof status;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &sz, WINHTTP_NO_HEADER_INDEX);
    if (status != 101) { SetLastError(0); pvs_raise(PVS_ERR, "websocket handshake returned HTTP %lu", (unsigned long)status); goto fail_noerr; }
    c->ws = WinHttpWebSocketCompleteUpgrade(req, 0);
    if (!c->ws) goto fail;
    WinHttpCloseHandle(req);
    /* After the handshake, receives block until data arrives; staleness is
     * handled by the caller's monitor (90 s), mirroring pypvs. */
    DWORD infinite = 0;
    WinHttpSetOption(c->ws, WINHTTP_OPTION_RECEIVE_TIMEOUT, &infinite, sizeof infinite);
    free(whost);
    return c;
fail:
    pvs_raise(PVS_ERR, "websocket ws://%s:%d: %s", host, port, werr(GetLastError()));
fail_noerr:
    if (req) WinHttpCloseHandle(req);
    if (c->conn) WinHttpCloseHandle(c->conn);
    if (c->session) WinHttpCloseHandle(c->session);
    DeleteCriticalSection(&c->lock);
    free(c);
    free(whost);
    return NULL;
}

int pvs_wsconn_recv(pvs_wsconn *c, char **out, size_t *len)
{
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    *out = NULL;
    *len = 0;
    if (!buf) return -1;
    for (;;) {
        if (n + 1024 + 1 > cap) {
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) { free(buf); return -1; }
            buf = nb;
        }
        DWORD got = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
        EnterCriticalSection(&c->lock);
        HINTERNET ws = c->ws;
        LeaveCriticalSection(&c->lock);
        if (!ws || c->aborted) { free(buf); pvs_raise(PVS_ERR, "websocket aborted"); return -1; }
        DWORD err = WinHttpWebSocketReceive(ws, buf + n, (DWORD)(cap - n - 1), &got, &type);
        if (err != NO_ERROR) {
            free(buf);
            pvs_raise(PVS_ERR, "websocket receive: %s", werr(err));
            return -1;
        }
        n += got;
        if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) { free(buf); return 0; }
        if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
            buf[n] = 0;
            *out = buf;
            *len = n;
            return type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE ? 1 : 2;
        }
        /* fragment: keep reading */
    }
}

void pvs_wsconn_abort(pvs_wsconn *c)
{
    if (!c) return;
    InterlockedExchange(&c->aborted, 1);
    EnterCriticalSection(&c->lock);
    if (c->ws) {
        /* closing the handle cancels a pending synchronous receive */
        WinHttpCloseHandle(c->ws);
        c->ws = NULL;
    }
    LeaveCriticalSection(&c->lock);
}

void pvs_wsconn_close(pvs_wsconn *c)
{
    if (!c) return;
    EnterCriticalSection(&c->lock);
    if (c->ws) {
        WinHttpWebSocketClose(c->ws, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, NULL, 0);
        WinHttpCloseHandle(c->ws);
        c->ws = NULL;
    }
    LeaveCriticalSection(&c->lock);
    if (c->conn) WinHttpCloseHandle(c->conn);
    if (c->session) WinHttpCloseHandle(c->session);
    DeleteCriticalSection(&c->lock);
    free(c);
}
