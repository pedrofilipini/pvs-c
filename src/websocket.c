/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Ported from pypvs 0.2.9 (https://github.com/SunStrong-Management/pypvs),
 * Copyright (c) 2025 SunStrong Management, MIT License. See THIRD_PARTY_NOTICES.md. */
/* pvs_websocket.py : PVSWebSocket
 *
 * Connects to ws://<host>:<port> (unauthenticated), receives JSON messages
 * like {"notification":"power","params":{"pv_p":..., "net_p":..., ...}} and
 * keeps a PVSLiveData up to date. Auto-reconnects with the same schedule as
 * pypvs: 3 fast retries every 2 s, then exponential backoff with jitter
 * (5 s * 2^n, max 300 s). A connection with no messages for 90 s is closed. */
#include "pvs_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "compat.h"

#define LOGGER "pypvs.pvs_websocket"
#define MAX_LISTENERS 32

typedef struct { int id; pvs_live_data_cb cb; void *user; } listener;
typedef struct { int id; pvs_state_cb cb; void *user; } state_listener;

struct pvs_websocket {
    char *host;
    int   port;
    pvs_enable_cb enable_cb;
    void *enable_user;

    pvs_mutex lock;
    listener       listeners[MAX_LISTENERS];       size_t n_listeners;
    state_listener state_listeners[MAX_LISTENERS]; size_t n_state_listeners;
    int next_id;

    pvs_thread thread;
    int has_thread;
    pvs_event thread_done;      /* set when run_websocket returns */
    pvs_event stop_event;       /* signalled by disconnect(): cancels sleeps */
    volatile int stopping;
    pvs_conn_state state;
    int has_live;               /* live_data is not None */
    pvs_live_data_t live;
    int ts_format;              /* 0 unknown, 1 seconds, 2 milliseconds */

    pvs_wsconn *conn;           /* current connection (for abort) */
    pvs_event conn_done;        /* wakes the heartbeat monitor when a connection ends */
    volatile double last_message_time;
};

const char *pvs_conn_state_str(pvs_conn_state s)
{
    return s == PVS_WS_CONNECTED ? "connected" : s == PVS_WS_CONNECTING ? "connecting" : "disconnected";
}

pvs_websocket *pvs_ws_new(const char *host, int port, pvs_enable_cb cb, void *user)
{
    pvs_websocket *ws = calloc(1, sizeof *ws);
    if (!ws) return NULL;
    ws->host = pvs_strdup(host);
    ws->port = port > 0 ? port : 9002;
    ws->enable_cb = cb;
    ws->enable_user = user;
    ws->next_id = 1;
    pvs_mutex_init(&ws->lock);
    pvs_event_init(&ws->stop_event);
    pvs_event_init(&ws->conn_done);
    pvs_event_init(&ws->thread_done);
    return ws;
}

void pvs_ws_free(pvs_websocket *ws)
{
    if (!ws) return;
    pvs_ws_disconnect(ws);
    pvs_event_destroy(&ws->stop_event);
    pvs_event_destroy(&ws->conn_done);
    pvs_event_destroy(&ws->thread_done);
    pvs_mutex_destroy(&ws->lock);
    free(ws->host);
    free(ws);
}

void pvs_ws_set_host(pvs_websocket *ws, const char *host)
{
    if (!ws || !host || !*host) return;
    char *h = pvs_strdup(host);
    if (!h) return;
    pvs_mutex_lock(&ws->lock);
    char *old = ws->host;
    ws->host = h;
    pvs_mutex_unlock(&ws->lock);
    free(old);
}

int pvs_ws_live_data(pvs_websocket *ws, pvs_live_data_t *out)
{
    pvs_mutex_lock(&ws->lock);
    int has = ws->has_live;
    if (has) *out = ws->live;
    pvs_mutex_unlock(&ws->lock);
    return has;
}

pvs_conn_state pvs_ws_state(pvs_websocket *ws) { return ws->state; }
int pvs_ws_is_connected(pvs_websocket *ws) { return ws->state == PVS_WS_CONNECTED; }

static void set_state(pvs_websocket *ws, pvs_conn_state s)
{
    if (ws->state == s) return;
    ws->state = s;
    state_listener copy[MAX_LISTENERS];
    pvs_mutex_lock(&ws->lock);
    size_t n = ws->n_state_listeners;
    memcpy(copy, ws->state_listeners, n * sizeof copy[0]);
    pvs_mutex_unlock(&ws->lock);
    for (size_t i = 0; i < n; i++) copy[i].cb(s, copy[i].user);
}

static int add_l(pvs_websocket *ws, int state, void *cb, void *user)
{
    pvs_mutex_lock(&ws->lock);
    int id = -1;
    if (state && ws->n_state_listeners < MAX_LISTENERS) {
        id = ws->next_id++;
        ws->state_listeners[ws->n_state_listeners++] = (state_listener){ id, (pvs_state_cb)cb, user };
    } else if (!state && ws->n_listeners < MAX_LISTENERS) {
        id = ws->next_id++;
        ws->listeners[ws->n_listeners++] = (listener){ id, (pvs_live_data_cb)cb, user };
    }
    pvs_mutex_unlock(&ws->lock);
    return id;
}

int pvs_ws_add_listener(pvs_websocket *ws, pvs_live_data_cb cb, void *user) { return add_l(ws, 0, (void *)cb, user); }
int pvs_ws_add_state_listener(pvs_websocket *ws, pvs_state_cb cb, void *user) { return add_l(ws, 1, (void *)cb, user); }

void pvs_ws_remove_listener(pvs_websocket *ws, int id)
{
    pvs_mutex_lock(&ws->lock);
    for (size_t i = 0; i < ws->n_listeners; i++)
        if (ws->listeners[i].id == id) {
            memmove(&ws->listeners[i], &ws->listeners[i + 1], (ws->n_listeners - i - 1) * sizeof ws->listeners[0]);
            ws->n_listeners--;
            break;
        }
    pvs_mutex_unlock(&ws->lock);
}

void pvs_ws_remove_state_listener(pvs_websocket *ws, int id)
{
    pvs_mutex_lock(&ws->lock);
    for (size_t i = 0; i < ws->n_state_listeners; i++)
        if (ws->state_listeners[i].id == id) {
            memmove(&ws->state_listeners[i], &ws->state_listeners[i + 1],
                    (ws->n_state_listeners - i - 1) * sizeof ws->state_listeners[0]);
            ws->n_state_listeners--;
            break;
        }
    pvs_mutex_unlock(&ws->lock);
}

/* _convert_timestamp with format caching */
static int convert_timestamp(pvs_websocket *ws, const pvs_json *raw, int64_t *out)
{
    long long t;
    if (!raw || raw->type == PVS_JSON_NULL) return 0;
    if (raw->type == PVS_JSON_NUMBER) t = (long long)raw->number;          /* int(float) */
    else if (raw->type == PVS_JSON_BOOL) t = raw->boolean;
    else if (raw->type == PVS_JSON_STRING) { if (pvs__py_int(raw->string, &t)) return 0; }
    else return 0;
    double ts = (double)t, now = (double)pvs_now_utc();
    if (ws->ts_format == 2) ts /= 1000.0;
    else if (ws->ts_format == 0) {
        if (ts > now + 365.0 * 24 * 3600) { ws->ts_format = 2; ts /= 1000.0; }
        else ws->ts_format = 1;
    }
    return pvs__validate_ts(ts, out);
}

static double convert_numeric(const pvs_json *raw)
{
    if (!raw) return PVS_NONE;
    if (raw->type == PVS_JSON_NUMBER) return raw->number;
    if (raw->type == PVS_JSON_BOOL) return raw->boolean;   /* bool is an int in Python */
    if (raw->type == PVS_JSON_STRING) return pvs_live_data_parse_numeric(raw->string);
    return PVS_NONE;
}

static void process_message(pvs_websocket *ws, const pvs_json *data)
{
    const pvs_json *n = pvs_json_get(data, "notification"), *params = pvs_json_get(data, "params");
    if (!n || n->type != PVS_JSON_STRING || strcmp(n->string, "power") || !params) return;

    const char *changed[16];
    size_t nc = 0;
    pvs_mutex_lock(&ws->lock);
    if (!ws->has_live) { pvs_mutex_unlock(&ws->lock); return; }
    for (size_t i = 0; i < PVS_LIVEDATA_FIELD_COUNT; i++) {
        const pvs_livedata_field *f = &PVS_LIVEDATA_FIELD_DEFINITIONS[i];
        const pvs_json *raw = pvs_json_get(params, f->ws_field);
        int present = 0;
        for (size_t k = 0; params->type == PVS_JSON_OBJECT && k < params->count; k++)
            if (!strcmp(params->keys[k], f->ws_field)) { present = 1; break; }
        if (!present) continue;
        int diff = 0;
        if (f->type == PVS_LD_TIMESTAMP) {
            int64_t t = 0;
            int has = convert_timestamp(ws, raw, &t);
            diff = has != ws->live.has_time || (has && t != ws->live.time);
            ws->live.has_time = has;
            ws->live.time = has ? t : 0;
        } else if (f->type == PVS_LD_NUMERIC) {
            double v = convert_numeric(raw), *cur = pvs__ld_num(&ws->live, f->attr_name);
            diff = PVS_IS_NONE(v) != PVS_IS_NONE(*cur) || (!PVS_IS_NONE(v) && v != *cur);
            *cur = v;
        } else {
            char *s = pvs_json_to_pystr(raw);
            diff = (s != NULL) != ws->live.has_midstate || (s && strcmp(s, ws->live.midstate));
            ws->live.has_midstate = s != NULL;
            pvs_strlcpy(ws->live.midstate, s ? s : "", sizeof ws->live.midstate);
            free(s);
        }
        if (diff && nc < 16) changed[nc++] = f->var_path;
    }
    listener copy[MAX_LISTENERS];
    size_t nl = ws->n_listeners;
    memcpy(copy, ws->listeners, nl * sizeof copy[0]);
    pvs_mutex_unlock(&ws->lock);
    if (nc)
        for (size_t i = 0; i < nl; i++) copy[i].cb(changed, nc, copy[i].user);
}

/* heartbeat monitor: every 30 s, close if no message for 90 s */
static void *monitor_thread(void *arg)
{
    pvs_websocket *ws = arg;
    pvs_wsconn *mine = ws->conn;
    /* a stop (disconnect) aborts the connection, which ends the receive loop and
     * sets conn_done, so waiting on conn_done alone also wakes up for a stop */
    while (!pvs_event_wait(&ws->conn_done, 30000)) {
        double elapsed = pvs_monotonic() - ws->last_message_time;
        if (elapsed > 90) {
            pvs_log(PVS_LOG_WARNING, LOGGER, "WebSocket stale (no messages for %.0fs), closing", elapsed);
            pvs_wsconn_abort(mine);
            break;
        }
    }
    return 0;
}

static int sleep_cancellable(pvs_websocket *ws, double seconds)
{
    return pvs_event_wait(&ws->stop_event, (int)(seconds * 1000));
}

static void *run_websocket(void *arg)
{
    pvs_websocket *ws = arg;
    pvs_log(PVS_LOG_INFO, LOGGER, "Starting WebSocket connection to ws://%s:%d", ws->host, ws->port);
    int reconnect_count = 0;
    const int fast_retry_limit = 3;
    const double fast_retry_delay = 2;
    double backoff_delay = 5.0;
    const double max_backoff = 300;
    srand((unsigned)(pvs_monotonic() * 1000));

    while (!ws->stopping) {
        set_state(ws, PVS_WS_CONNECTING);
        if (ws->enable_cb) {
            pvs_err e = ws->enable_cb(ws->enable_user);
            if (e) pvs_log(PVS_LOG_WARNING, LOGGER, "Failed to enable telemetry websocket: %s", pvs_last_error());
        }
        if (ws->stopping) break;
        char host[256];
        pvs_mutex_lock(&ws->lock);                /* pvs_ws_set_host may change it */
        snprintf(host, sizeof host, "%s", ws->host ? ws->host : "");
        pvs_mutex_unlock(&ws->lock);
        pvs_log(PVS_LOG_INFO, LOGGER, "Attempting WebSocket connection to ws://%s:%d (attempt %d)",
                host, ws->port, reconnect_count + 1);
        pvs_wsconn *c = pvs_wsconn_open(host, ws->port, 10000, 30000);
        if (!c) {
            reconnect_count++;
            pvs_log(PVS_LOG_ERROR, LOGGER, "WebSocket connection failed (attempt %d): %s", reconnect_count, pvs_last_error());
        } else {
            reconnect_count = 0;
            backoff_delay = 5.0;
            pvs_log(PVS_LOG_INFO, LOGGER, "WebSocket connected to ws://%s:%d", host, ws->port);
            pvs_mutex_lock(&ws->lock);
            pvs_live_data_init(&ws->live);
            ws->has_live = 1;
            ws->ts_format = 0;
            ws->conn = c;
            pvs_mutex_unlock(&ws->lock);
            ws->last_message_time = pvs_monotonic();
            pvs_event_reset(&ws->conn_done);
            set_state(ws, PVS_WS_CONNECTED);
            pvs_thread mon;
            int have_mon = pvs_thread_start(&mon, monitor_thread, ws) == 0;

            for (;;) {
                char *msg;
                size_t len;
                int r = pvs_wsconn_recv(c, &msg, &len);
                if (r < 0) {
                    if (!ws->stopping) pvs_log(PVS_LOG_WARNING, LOGGER, "WebSocket error: %s", pvs_last_error());
                    break;
                }
                if (r == 0) { pvs_log(PVS_LOG_INFO, LOGGER, "WebSocket closed by server"); break; }
                ws->last_message_time = pvs_monotonic();
                if (r == 1) {
                    pvs_json *j = pvs_json_parse(msg, len);
                    if (j) process_message(ws, j);
                    else pvs_log(PVS_LOG_DEBUG, LOGGER, "Invalid JSON in WebSocket message");
                    pvs_json_free(j);
                }
                free(msg);
            }
            pvs_mutex_lock(&ws->lock);
            ws->conn = NULL;
            ws->has_live = 0;
            pvs_mutex_unlock(&ws->lock);
            if (have_mon) {
                pvs_event_set(&ws->conn_done);    /* stop the monitor before freeing c */
                pvs_thread_join(&mon);
            }
            pvs_wsconn_close(c);
        }
        pvs_mutex_lock(&ws->lock);
        ws->has_live = 0;
        pvs_mutex_unlock(&ws->lock);
        set_state(ws, PVS_WS_DISCONNECTED);
        if (ws->stopping) break;

        double delay;
        if (reconnect_count <= fast_retry_limit) {
            delay = fast_retry_delay;
            pvs_log(PVS_LOG_INFO, LOGGER, "Fast retry in %.0fs (attempt %d/%d)", delay, reconnect_count, fast_retry_limit);
        } else {
            int ex = reconnect_count - fast_retry_limit - 1;
            if (ex > 5) ex = 5;
            delay = backoff_delay * (double)(1 << ex);
            if (delay > max_backoff) delay = max_backoff;
            delay *= 0.8 + 0.4 * ((double)rand() / RAND_MAX);
            pvs_log(PVS_LOG_INFO, LOGGER, "Reconnecting in %.1fs (exponential backoff)", delay);
            backoff_delay = backoff_delay * 1.5 < max_backoff ? backoff_delay * 1.5 : max_backoff;
        }
        if (sleep_cancellable(ws, delay)) break;
    }
    pvs_event_set(&ws->thread_done);
    return NULL;
}

pvs_err pvs_ws_connect(pvs_websocket *ws)
{
    if (ws->has_thread && !pvs_event_wait(&ws->thread_done, 0)) {
        pvs_log(PVS_LOG_DEBUG, LOGGER, "WebSocket already running");
        return PVS_OK;
    }
    if (ws->has_thread) { pvs_thread_join(&ws->thread); ws->has_thread = 0; }   /* finished */
    __atomic_store_n(&ws->stopping, 0, __ATOMIC_SEQ_CST);
    pvs_event_reset(&ws->stop_event);
    pvs_event_reset(&ws->thread_done);
    if (pvs_thread_start(&ws->thread, run_websocket, ws)) return pvs_raise(PVS_ERR, "cannot start websocket thread");
    ws->has_thread = 1;
    return PVS_OK;
}

pvs_err pvs_ws_disconnect(pvs_websocket *ws)
{
    __atomic_store_n(&ws->stopping, 1, __ATOMIC_SEQ_CST);
    pvs_event_set(&ws->stop_event);
    pvs_mutex_lock(&ws->lock);
    if (ws->conn) pvs_wsconn_abort(ws->conn);
    pvs_mutex_unlock(&ws->lock);
    if (ws->has_thread) {
        /* pypvs waits up to 2 s for the task; we wait a little longer so the
         * thread never outlives the object */
        if (pvs_event_wait(&ws->thread_done, 15000)) pvs_thread_join(&ws->thread);
        else {
            pvs_log(PVS_LOG_WARNING, LOGGER, "WebSocket thread did not stop in time");
            pvs_thread_detach(&ws->thread);
        }
        ws->has_thread = 0;
    }
    pvs_mutex_lock(&ws->lock);
    ws->has_live = 0;
    pvs_mutex_unlock(&ws->lock);
    set_state(ws, PVS_WS_DISCONNECTED);
    return PVS_OK;
}
