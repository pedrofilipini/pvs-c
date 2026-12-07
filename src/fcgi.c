/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Ported from pypvs 0.2.9 (https://github.com/SunStrong-Management/pypvs),
 * Copyright (c) 2025 SunStrong Management, MIT License. See THIRD_PARTY_NOTICES.md. */
/* pvs_fcgi.py : PVSFCGIClient
 *
 * Wire protocol (identical to pypvs 0.2.9):
 *   login   : GET  https://<host>/auth?login
 *             Authorization: basic base64("<user>:<password>")
 *             -> 200 + Set-Cookie: session=<token>
 *   request : POST https://<host><endpoint>   (endpoint is "/vars")
 *             Cookie: session=<token>
 *             Content-Type: text/plain; charset=utf-8
 *             body: "".join(f"{k}={v}" for k, v in params.items())
 *   On 400/401/500 the client logs in again and retries once.
 */
#include "pvs_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compat.h"

#define LOGGER "pypvs.pvs_fcgi"

struct pvs_fcgi_client {
    pvs_http *http;
    char *auth_user, *auth_password;
    char *pvs_serial;           /* pvs_details["serial"] */
    int   has_details;
    char *pvs_url;
    const char *login_endpoint;
    char *cookies;              /* NULL == None */
    pvs_mutex lock;        /* the websocket thread shares this client */
};

pvs_fcgi_client *pvs_fcgi_client_new(const char *user, const char *password)
{
    pvs_fcgi_client *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->http = pvs_http_new();
    if (!c->http) { free(c); return NULL; }
    c->auth_user = pvs_strdup(user);
    c->auth_password = pvs_strdup(password);
    c->login_endpoint = "/auth?login";
    pvs_mutex_init(&c->lock);
    return c;
}

void pvs_fcgi_client_free(pvs_fcgi_client *c)
{
    if (!c) return;
    pvs_http_free(c->http);
    free(c->auth_user); free(c->auth_password); free(c->pvs_serial);
    free(c->pvs_url); free(c->cookies);
    pvs_mutex_destroy(&c->lock);
    free(c);
}

static void set_str(pvs_fcgi_client *c, char **dst, const char *v)
{
    pvs_mutex_lock(&c->lock);
    free(*dst);
    *dst = pvs_strdup(v);
    pvs_mutex_unlock(&c->lock);
}

void pvs_fcgi_client_set_pvs_url(pvs_fcgi_client *c, const char *url)
{
    set_str(c, &c->pvs_url, url);
    pvs_log(PVS_LOG_DEBUG, LOGGER, "PVS URL set to %s", url ? url : "None");
}
const char *pvs_fcgi_client_get_pvs_url(const pvs_fcgi_client *c) { return c->pvs_url; }
void pvs_fcgi_client_set_auth_user(pvs_fcgi_client *c, const char *u) { set_str(c, &c->auth_user, u); }
void pvs_fcgi_client_set_auth_password(pvs_fcgi_client *c, const char *p) { set_str(c, &c->auth_password, p); }
const char *pvs_fcgi_client_cookies(const pvs_fcgi_client *c) { return c->cookies ? c->cookies : ""; }

pvs_err pvs_fcgi_client_set_pvs_details(pvs_fcgi_client *c, const char *serial)
{
    if (!serial) return pvs_raise(PVS_ERR_VALUE, "PVS details must contain serial");
    set_str(c, &c->pvs_serial, serial);
    c->has_details = 1;
    pvs_log(PVS_LOG_INFO, LOGGER, "PVS details set: {'serial': '%s'}", serial);
    return PVS_OK;
}

/* Turn Set-Cookie headers into "k=v; k2=v2" (response.cookies). */
static char *cookies_from(const pvs_http_response *r)
{
    size_t cap = 1, n = 0;
    for (size_t i = 0; i < r->n_set_cookies; i++) cap += strlen(r->set_cookies[i]) + 2;
    char *o = malloc(cap);
    if (!o) return NULL;
    o[0] = 0;
    for (size_t i = 0; i < r->n_set_cookies; i++) {
        const char *s = r->set_cookies[i];
        size_t l = strcspn(s, ";");
        while (l && (s[l - 1] == ' ')) l--;
        if (!l) continue;
        if (n) { memcpy(o + n, "; ", 2); n += 2; }
        memcpy(o + n, s, l);
        n += l;
        o[n] = 0;
    }
    return o;
}

static pvs_err login_locked(pvs_fcgi_client *c, const char *headers)
{
    if (!c->pvs_url) return pvs_raise(PVS_ERR_FCGI_LOGIN, "PVS URL must be set before logging in.");
    size_t ul = strlen(c->pvs_url) + strlen(c->login_endpoint) + 1;
    char *url = malloc(ul);
    if (!url) return PVS_ERR_NOMEM;
    strcpy(url, c->pvs_url);
    strcat(url, c->login_endpoint);
    pvs_log(PVS_LOG_DEBUG, LOGGER, "Logging in to %s", url);

    pvs_http_response r;
    int rc = pvs_http_request(c->http, "GET", url, headers, NULL, 0, 1, &r);
    free(url);
    if (rc) return PVS_ERR; /* transport error (aiohttp ClientError) */
    if (r.status != 200) {
        pvs_err e = pvs_raise(PVS_ERR_FCGI_LOGIN, "Login failed with status code: %d and response: %s",
                              r.status, r.body ? r.body : "");
        pvs_http_response_free(&r);
        return e;
    }
    free(c->cookies);
    c->cookies = cookies_from(&r);
    /* never log the cookie value: it is a live session credential for the PVS */
    pvs_log(PVS_LOG_INFO, LOGGER, "Login successful!%s", c->cookies && *c->cookies ? " (session cookie set)" : " (no cookie returned)");
    pvs_http_response_free(&r);
    return PVS_OK;
}

pvs_err pvs_fcgi_client_login(pvs_fcgi_client *c, const char *headers)
{
    pvs_mutex_lock(&c->lock);
    pvs_err e = login_locked(c, headers);
    pvs_mutex_unlock(&c->lock);
    return e;
}

static pvs_err login_basic_locked(pvs_fcgi_client *c)
{
    if (!c->auth_user) return pvs_raise(PVS_ERR_FCGI_LOGIN, "Auth user must be set before logging in.");
    if (!c->has_details || !c->pvs_serial || !*c->pvs_serial)
        return pvs_raise(PVS_ERR_FCGI_LOGIN, "PVS details must be set before logging in.");
    /* f"{user}:{password}" -- Python prints None as "None" */
    const char *pw = c->auth_password ? c->auth_password : "None";
    size_t l = strlen(c->auth_user) + 1 + strlen(pw);
    char *up = malloc(l + 1);
    if (!up) return PVS_ERR_NOMEM;
    strcpy(up, c->auth_user);
    strcat(up, ":");
    strcat(up, pw);
    char *tok = pvs_base64((unsigned char *)up, l);
    free(up);
    if (!tok) return PVS_ERR_NOMEM;
    char hdr[512];
    snprintf(hdr, sizeof hdr, "Authorization: basic %s\r\n", tok);
    free(tok);
    return login_locked(c, hdr);
}

pvs_err pvs_fcgi_client_login_basic(pvs_fcgi_client *c)
{
    pvs_mutex_lock(&c->lock);
    pvs_err e = login_basic_locked(c);
    pvs_mutex_unlock(&c->lock);
    return e;
}

static pvs_err post_internal(pvs_fcgi_client *c, const char *url, const char *payload, pvs_json **out)
{
    char hdr[1024];
    /* the cookie jar is cleared each time; only the stored session is sent */
    if (c->cookies && *c->cookies)
        snprintf(hdr, sizeof hdr, "Cookie: %s\r\nContent-Type: text/plain; charset=utf-8\r\n", c->cookies);
    else
        snprintf(hdr, sizeof hdr, "Content-Type: text/plain; charset=utf-8\r\n");

    pvs_http_response r;
    if (pvs_http_request(c->http, "POST", url, hdr, payload, strlen(payload), 1, &r)) return PVS_ERR;
    pvs_err e;
    if (r.status == 200) {
        pvs_log(PVS_LOG_DEBUG, LOGGER, "POST request successful!");
        *out = pvs_json_parse(r.body, r.body_len);
        e = *out ? PVS_OK : pvs_raise(PVS_ERR, "Invalid JSON in response: %.200s", r.body ? r.body : "");
    } else if (r.status == 400 || r.status == 401 || r.status == 500) {
        e = pvs_raise(PVS_ERR_FCGI_LOGIN, "Unauthorized access (missing cookie). Retry login!");
    } else {
        e = pvs_raise(PVS_ERR_FCGI_POST, "POST request failed with status code: %d", r.status);
    }
    pvs_http_response_free(&r);
    return e;
}

pvs_err pvs_fcgi_client_execute_post_request(pvs_fcgi_client *c, const char *endpoint,
                                             const pvs_vars *params, pvs_json **out)
{
    *out = NULL;
    pvs_err e;
    pvs_mutex_lock(&c->lock);
    if (!c->pvs_url) { e = pvs_raise(PVS_ERR_FCGI_POST, "PVS URL must be set before making POST requests."); goto done; }
    if (!params) { e = pvs_raise(PVS_ERR_ATTRIBUTE, "'NoneType' object has no attribute 'items'"); goto done; }

    size_t ul = strlen(c->pvs_url) + strlen(endpoint) + 1, pl = 1;
    for (size_t i = 0; i < params->count; i++)
        pl += strlen(params->items[i].name) + 1 + (params->items[i].value ? strlen(params->items[i].value) : 4);
    char *url = malloc(ul), *payload = malloc(pl);
    if (!url || !payload) { free(url); free(payload); e = PVS_ERR_NOMEM; goto done; }
    strcpy(url, c->pvs_url);
    strcat(url, endpoint);
    payload[0] = 0;
    for (size_t i = 0; i < params->count; i++) {
        strcat(payload, params->items[i].name);
        strcat(payload, "=");
        strcat(payload, params->items[i].value ? params->items[i].value : "None");
    }
    pvs_log(PVS_LOG_DEBUG, LOGGER, "POST request to %s with payload: %s", url, payload);

    /* First try our luck if the session is still valid */
    e = post_internal(c, url, payload, out);
    if (e == PVS_ERR_FCGI_LOGIN) {
        pvs_log(PVS_LOG_INFO, LOGGER, "No PVS session yet, or it expired: logging in");
        e = login_basic_locked(c);
        if (e == PVS_OK) e = post_internal(c, url, payload, out);
    }
    free(url);
    free(payload);
done:
    pvs_mutex_unlock(&c->lock);
    return e;
}

/* ------------------------------------------------------------------ */
/* libpvs extension (not in pypvs): authenticated GET, used for the   */
/* legacy dl_cgi endpoints such as /cgi-bin/dl_cgi/devices/list.      */
/* Unauthenticated dl_cgi requests answer 403, so 403 also triggers   */
/* the one login-and-retry.                                           */
/* ------------------------------------------------------------------ */
static pvs_err get_internal(pvs_fcgi_client *c, const char *url, pvs_json **out)
{
    char hdr[1024] = "";
    if (c->cookies && *c->cookies) snprintf(hdr, sizeof hdr, "Cookie: %s\r\n", c->cookies);
    pvs_http_response r;
    if (pvs_http_request(c->http, "GET", url, hdr[0] ? hdr : NULL, NULL, 0, 1, &r)) return PVS_ERR;
    pvs_err e;
    if (r.status == 200) {
        *out = pvs_json_parse(r.body, r.body_len);
        e = *out ? PVS_OK : pvs_raise(PVS_ERR, "Invalid JSON in response: %.200s", r.body ? r.body : "");
    } else if (r.status == 400 || r.status == 401 || r.status == 403 || r.status == 500) {
        e = pvs_raise(PVS_ERR_FCGI_LOGIN, "Unauthorized access (HTTP %d). Retry login!", r.status);
    } else {
        e = pvs_raise(PVS_ERR_FCGI_POST, "GET request failed with status code: %d", r.status);
    }
    pvs_http_response_free(&r);
    return e;
}

pvs_err pvs_fcgi_client_execute_get_request(pvs_fcgi_client *c, const char *endpoint, pvs_json **out)
{
    *out = NULL;
    pvs_err e;
    pvs_mutex_lock(&c->lock);
    if (!c->pvs_url) { e = pvs_raise(PVS_ERR_FCGI_POST, "PVS URL must be set before making requests."); goto done; }
    size_t ul = strlen(c->pvs_url) + strlen(endpoint) + 1;
    char *url = malloc(ul);
    if (!url) { e = PVS_ERR_NOMEM; goto done; }
    strcpy(url, c->pvs_url);
    strcat(url, endpoint);
    pvs_log(PVS_LOG_DEBUG, LOGGER, "GET request to %s", url);
    e = get_internal(c, url, out);
    if (e == PVS_ERR_FCGI_LOGIN) {
        pvs_log(PVS_LOG_INFO, LOGGER, "No PVS session yet, or it expired: logging in");
        e = login_basic_locked(c);
        if (e == PVS_OK) e = get_internal(c, url, out);
    }
    free(url);
done:
    pvs_mutex_unlock(&c->lock);
    return e;
}
