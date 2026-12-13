/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_livepoll.inc - the live values without the live stream.
 *
 * Part of pvsapp, not of libpvs: #included by windows/app/pvsapp.c, linux/pvsapp.c and
 * macos/pvsapp.c right after pvsapp_sources.inc (see pvsapp_mobile.inc for the macros each
 * defines). Each pvsapp.c defines live_store() (one reading -> the live_data table) and g_ws.
 *
 * pvsapp normally gets the PVS's live values (solar, home use and grid: power now and the
 * energy counters) from its live stream, the websocket on port 9002, which the PVS turns on
 * when asked. Some firmware refuses to turn it on for the owner account (seen on a PVS5 on
 * 2025.11: login works, "set /sys/telemetryws/enable=1" is refused, port 9002 stays closed).
 * The same values are readable with a normal request (/vars?match=/sys/livedata), so when the
 * stream hasn't worked for LIVEPOLL_AFTER_S, pvsapp reads them every LIVEPOLL_EVERY_S seconds
 * instead and stores them exactly like stream readings: the dashboard, charts, totals and the
 * phone app work unchanged, only updating every few seconds instead of every second. The
 * stream keeps retrying in the background; once it works, the polling stops by itself.
 *
 * When neither meter measures (meters without current clamps), the live values are all zero
 * and solar comes from the panels' reports (pvsapp_sources.inc), so there is nothing worth
 * reading every few seconds: the polling waits ("idle") until the device poll sees a meter
 * measure, then starts by itself.
 *
 * Testing: the environment variable PVSAPP_NO_LIVE_STREAM=1 never starts the stream. */

#define LIVEPOLL_AFTER_S 60
#define LIVEPOLL_EVERY_S 5

static struct {
    int active;             /* polling instead of the stream */
    int idle;               /* would poll, but no meter measures: nothing live to read */
    int have;
    pvs_live_data_t ld;     /* newest polled reading */
    long fails;
} LP;

static int live_stream_ok(void) { return g_ws && pvs_ws_is_connected(g_ws); }

/* newest live reading: from the stream, or the polled one while polling. 1 if there is one */
static int live_get(pvs_live_data_t *ld)
{
    APP_LOCK(&g_state_lock);
    int polled = LP.active && LP.have;
    if (polled) *ld = LP.ld;
    APP_UNLOCK(&g_state_lock);
    if (polled && !live_stream_ok()) return 1;
    return g_ws && pvs_ws_live_data(g_ws, ld);
}

#ifdef _WIN32
/* the same, but only while live values are arriving (stream connected, or polling): the window */
static int live_get_now(pvs_live_data_t *ld)
{
    if (live_stream_ok()) return pvs_ws_live_data(g_ws, ld);
    APP_LOCK(&g_state_lock);
    int polled = LP.active && LP.have;
    if (polled) *ld = LP.ld;
    APP_UNLOCK(&g_state_lock);
    return polled;
}
#endif

/* "connected" (stream), "polling" (this fallback), "idle" (no stream and no meter measures,
 * so nothing to poll), or the stream's own state */
static const char *live_state(void)
{
    if (live_stream_ok()) return "connected";
    APP_LOCK(&g_state_lock);
    int a = LP.active, idle = LP.idle;
    APP_UNLOCK(&g_state_lock);
    if (a) return "polling";
    if (idle) return "idle";
    return g_ws ? pvs_conn_state_str(pvs_ws_state(g_ws)) : "disconnected";
}

#ifdef _WIN32
static DWORD WINAPI livepoll_thread(LPVOID u)
#else
static void *livepoll_thread(void *u)
#endif
{
    (void)u;
    time_t last_ok = time(NULL);
    for (;;) {
#ifdef _WIN32
        Sleep(LIVEPOLL_EVERY_S * 1000);
#else
        pvs_sleep_ms(LIVEPOLL_EVERY_S * 1000);
#endif
        time_t now = time(NULL);
        if (live_stream_ok()) {
            last_ok = now;
            APP_LOCK(&g_state_lock);
            int was = LP.active;
            LP.active = LP.have = LP.idle = 0;
            APP_UNLOCK(&g_state_lock);
            if (was) LOG_INFO("The live stream works again: stopped reading the live values every %d s", LIVEPOLL_EVERY_S);
            continue;
        }
        if (now - last_ok < LIVEPOLL_AFTER_S) continue;

        app_sources src = sources_get();
        int idle = src.known && !src.production_meter && !src.consumption_meter;
        APP_LOCK(&g_state_lock);
        int was = LP.active, was_idle = LP.idle;
        LP.idle = idle;
        LP.active = !idle;
        if (idle) LP.have = 0;
        APP_UNLOCK(&g_state_lock);
        if (idle) {
            if (!was_idle)
                LOG_INFO("No live stream, and this PVS's meters measure nothing: not reading the live values "
                         "(solar comes from the panels); this starts by itself once a meter measures");
            continue;
        }
        if (was_idle) LOG_INFO("A meter measures now: reading the live values every %d s", LIVEPOLL_EVERY_S);
        if (!was)
            LOG_INFO("The PVS's live stream (port 9002) hasn't worked for %d s: reading the live values every %d s "
                     "instead (some firmware doesn't let the owner account turn the stream on)", LIVEPOLL_AFTER_S, LIVEPOLL_EVERY_S);

        pvs_vars v;
        pvs_err e = pvs_get_varserver_vars(g_pvs, "/sys/livedata", &v);
        if (e != PVS_OK) {
            /* the device poll reports connection trouble; say it here once per outage */
            if (LP.fails++ == 0) LOG_ERR("Reading the live values failed: %s: %s", pvs_err_name(e), pvs_last_error());
            continue;
        }
        pvs_live_data_t ld;
        pvs_live_data_from_varserver(&v, &ld);
        pvs_vars_free(&v);
        if (!ld.has_time) continue;
        int fresh;
        APP_LOCK(&g_state_lock);
        fresh = !LP.have || ld.time != LP.ld.time;     /* the PVS refreshes them every few seconds */
        LP.ld = ld;
        LP.have = 1;
        APP_UNLOCK(&g_state_lock);
        if (LP.fails) { LOG_INFO("Reading the live values works again"); LP.fails = 0; }
        if (fresh) live_store(&ld);
    }
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

/* start the live stream, and the fallback that watches it */
static void live_start(void)
{
    const char *off = getenv("PVSAPP_NO_LIVE_STREAM");
    if (off && *off && strcmp(off, "0")) LOG_INFO("PVSAPP_NO_LIVE_STREAM is set: not starting the live stream");
    else pvs_ws_connect(g_ws);
#ifdef _WIN32
    HANDLE th = CreateThread(NULL, 0, livepoll_thread, NULL, 0, NULL);
    if (th) CloseHandle(th);
#else
    pvs_thread_start_detached(livepoll_thread, NULL);
#endif
}
