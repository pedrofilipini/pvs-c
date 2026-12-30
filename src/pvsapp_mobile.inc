/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_mobile.inc - GET /api/mobile/summary, the phone app's home screen in one request.
 *
 * Part of pvsapp, not of libpvs: it is #included (not compiled on its own, hence .inc) by
 * windows/app/pvsapp.c, linux/pvsapp.c and macos/pvsapp.c after their own API code, so the
 * three versions share it instead of keeping three copies. It uses their globals (S, CFG,
 * g_ws, g_dbw, g_dbr and their locks) and helpers (prep, bind_s, q_rows, j_kv_s, j_kv_n,
 * rollup_now, period_start, utc_offset_seconds, iso_from_unix). Each includer defines:
 *
 *   APP_LOCK(m), APP_UNLOCK(m)   lock/unlock one of its mutexes (pointer)
 *   APP_LOCALTIME(t, tm)         time_t -> local struct tm
 *
 * The response carries "api": MOBILE_API_VERSION. Raise it only for changes an older app
 * can't cope with (a field removed or changing meaning); adding fields is not one. */

#include "pvsapp_mdns.h"

#define MOBILE_API_VERSION 1

/* thresholds for the alerts */
#define M_STALE_S        120     /* no live reading for this long = can't reach the PVS */
#define M_PANEL_BEHIND_S 3600    /* a panel whose last report is this much older than the newest
                                    report of any panel counts as silent (panels stop together at
                                    night, so night never makes one silent) */
#define M_DAYLIGHT_S     3600    /* "daylight": some panel reported within this long */
#define M_DAYLIGHT_KW    0.02    /* ... or solar is producing at least this much right now */
#define M_NO_SUN_KW      0.05    /* "not producing" */
#define M_SHOULD_SUN_KW  0.5     /* yesterday at this time produced at least this much */

typedef struct { double solar, home, grid; int ok; } m_energy;

/* one stored period from energy_daily / energy_monthly / energy_yearly (on the write
 * connection: rollup_now has just refreshed them and they may not be committed yet) */
static m_energy m_energy_row(const char *table, const char *keycol, const char *key)
{
    m_energy e = { PVS_NONE, PVS_NONE, PVS_NONE, 0 };
    char sql[160];
    snprintf(sql, sizeof sql, "SELECT solar_kwh, home_kwh, grid_kwh FROM %s WHERE %s = ?1", table, keycol);
    APP_LOCK(&g_dbw_lock);
    sqlite3_stmt *st = g_dbw ? prep(g_dbw, sql) : NULL;
    if (st) {
        bind_s(st, 1, key);
        if (sqlite3_step(st) == SQLITE_ROW) {
            double v[3];
            for (int c = 0; c < 3; c++)
                v[c] = sqlite3_column_type(st, c) == SQLITE_NULL ? PVS_NONE : sqlite3_column_double(st, c);
            e.solar = v[0]; e.home = v[1]; e.grid = v[2]; e.ok = 1;
        }
        sqlite3_finalize(st);
    }
    APP_UNLOCK(&g_dbw_lock);
    return e;
}

static void m_energy_json(sb *b, const char *name, const char *keyname, const char *key, m_energy e, int comma)
{
    sb_json_str(b, name);
    sb_puts(b, ":");
    if (!e.ok) sb_puts(b, "null");
    else {
        sb_puts(b, "{");
        j_kv_s(b, keyname, key, 1);
        j_kv_n(b, "solar_kwh", e.solar, 1); j_kv_n(b, "home_kwh", e.home, 1); j_kv_n(b, "grid_kwh", e.grid, 0);
        sb_puts(b, "}");
    }
    if (comma) sb_puts(b, ",");
}

/* average of one column of live_data in [t0, t1), on the read connection */
static double m_live_avg(const char *col, int64_t t0, int64_t t1)
{
    char sql[160];
    snprintf(sql, sizeof sql, "SELECT avg(%s) FROM live_data WHERE pvs_timestamp >= ?1 AND pvs_timestamp < ?2", col);
    double r = PVS_NONE;
    APP_LOCK(&g_dbr_lock);
    sqlite3_stmt *st = prep(g_dbr, sql);
    if (st) {
        sqlite3_bind_int64(st, 1, t0);
        sqlite3_bind_int64(st, 2, t1);
        if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL) r = sqlite3_column_double(st, 0);
        sqlite3_finalize(st);
    }
    APP_UNLOCK(&g_dbr_lock);
    return r;
}

/* energy over [t0, now]: the lifetime counters of the newest live_data row minus those of the
 * oldest one in the window (solar, home and net grid; grid > 0 = bought more than sent out).
 * *from is when the oldest row is from: later than t0 when there is less data than that. */
static m_energy m_window_energy(int64_t t0, int64_t *from)
{
    m_energy e = { 0, 0, 0, 0 };
    double a[3] = { 0 }, z[3] = { 0 };
    int64_t ta = 0, tz = 0;
    APP_LOCK(&g_dbr_lock);
    for (int k = 0; k < 2; k++) {
        sqlite3_stmt *st = prep(g_dbr, k ? "SELECT pv_en, site_load_en, net_en, pvs_timestamp FROM live_data"
                                           " WHERE pvs_timestamp >= ?1 AND pv_en IS NOT NULL ORDER BY pvs_timestamp DESC LIMIT 1"
                                         : "SELECT pv_en, site_load_en, net_en, pvs_timestamp FROM live_data"
                                           " WHERE pvs_timestamp >= ?1 AND pv_en IS NOT NULL ORDER BY pvs_timestamp LIMIT 1");
        if (!st) continue;
        sqlite3_bind_int64(st, 1, t0);
        if (sqlite3_step(st) == SQLITE_ROW) {
            double *v = k ? z : a;
            for (int c = 0; c < 3; c++)
                v[c] = sqlite3_column_type(st, c) == SQLITE_NULL ? PVS_NONE : sqlite3_column_double(st, c);
            if (k) tz = sqlite3_column_int64(st, 3); else ta = sqlite3_column_int64(st, 3);
        }
        sqlite3_finalize(st);
    }
    APP_UNLOCK(&g_dbr_lock);
    if (!ta || tz <= ta) return e;
    e.ok = 1;
    e.solar = z[0] - a[0];
    e.grid = PVS_IS_NONE(z[2]) || PVS_IS_NONE(a[2]) ? PVS_NONE : z[2] - a[2];
    e.home = !PVS_IS_NONE(z[1]) && !PVS_IS_NONE(a[1]) ? z[1] - a[1]
           : PVS_IS_NONE(e.grid) ? PVS_NONE : e.solar + e.grid;
    if (e.solar < 0) e.solar = 0;              /* a counter reset: don't show nonsense */
    *from = ta;
    return e;
}

/* 10-minute averages of solar and home power in [t0, t1), buckets counted from t0 (local
 * midnight), so they line up with the clock in any time zone */
static void m_curve(sb *b, int64_t t0, int64_t t1)
{
    /* no production meter: solar from the panels' reports, home = panels + grid when the
     * consumption meter measures, else unknown (pvsapp_sources.inc) */
    app_sources src = sources_get();
    if (src.solar_from_panels) {
        sources_solar_rows(b, t0, 600, t0, t1, src.consumption_meter ? SRC_ROWS_HOME : SRC_ROWS_HOME_NULL);
        return;
    }
    /* without a consumption meter the PVS's home is just the solar again: unknown */
    int64_t ip[3] = { 600, t0, t1 };
    q_rows(b, src.consumption_meter
              ? "SELECT ?2 + ((pvs_timestamp - ?2) / ?1) * ?1 AS t, round(avg(pv_p), 3), round(avg(site_load_p), 3)"
                " FROM live_data WHERE pvs_timestamp >= ?2 AND pvs_timestamp < ?3 GROUP BY t ORDER BY t"
              : "SELECT ?2 + ((pvs_timestamp - ?2) / ?1) * ?1 AS t, round(avg(pv_p), 3), NULL"
                " FROM live_data WHERE pvs_timestamp >= ?2 AND pvs_timestamp < ?3 GROUP BY t ORDER BY t",
           NULL, 0, ip, 3);
}

static void m_local_key(int64_t t, const char *fmt, char *out, size_t n)
{
    struct tm lt;
    APP_LOCALTIME((time_t)t, &lt);
    strftime(out, n, fmt, &lt);
}

typedef struct {
    char   sn[PVS_STR];
    char   state[32];
    int    registered, reporting;
    double kw, today_kwh;
    int64_t last_report;
} m_panel;

static m_panel *m_find(m_panel *p, size_t n, const char *sn)
{
    for (size_t i = 0; i < n; i++) if (!strcmp(p[i].sn, sn)) return &p[i];
    return NULL;
}

static int m_cmp(const void *a, const void *b) { return strcmp(((const m_panel *)a)->sn, ((const m_panel *)b)->sn); }

/* one alert: level is "critical", "warning" or "info"; code is stable for the app,
 * title/detail are shown as they are */
static void m_alert(sb *b, int *n, const char *level, const char *code, const char *title, const char *detail)
{
    sb_puts(b, (*n)++ ? ",{" : "{");
    j_kv_s(b, "level", level, 1); j_kv_s(b, "code", code, 1); j_kv_s(b, "title", title, 1); j_kv_s(b, "detail", detail, 0);
    sb_puts(b, "}");
}

static void api_mobile_summary(sb *b)
{
    panel_groups_refresh();                       /* before any lock (pvsapp_groups.inc) */
    int64_t now = (int64_t)time(NULL);
    int64_t day0 = period_start(now, R_DAY, 0), yday0 = period_start(day0 - 1, R_DAY, 0);
    char kday[16], kyday[16], kmonth[16], kyear[8];
    m_local_key(now, "%Y-%m-%d", kday, sizeof kday);
    m_local_key(yday0, "%Y-%m-%d", kyday, sizeof kyday);
    m_local_key(now, "%Y-%m", kmonth, sizeof kmonth);
    m_local_key(now, "%Y", kyear, sizeof kyear);

    /* ---- snapshot of the live and polled state ---- */
    pvs_live_data_t ld;
    int have_ld = live_get(&ld);
    const char *ws = live_state();     /* "connected", "polling" (no stream: pvsapp_livepoll.inc), ... */
    /* what this PVS measures (pvsapp_sources.inc): without a production meter solar is the
     * panels added up, without a consumption meter home and grid are unknown (null) */
    app_sources src = sources_get();
    src_solar sol = sources_solar(&src, &ld, have_ld);

    static m_panel P[128];
    size_t np = 0;
    int expected, have_poll;
    double watts = 345;
    char polled_at[40], last_error[512];
    APP_LOCK(&g_state_lock);
    have_poll = S.have;
    int64_t polled = S.have ? S.polled_at : 0;
    snprintf(polled_at, sizeof polled_at, "%s", S.have ? S.updated_at : "");
    snprintf(last_error, sizeof last_error, "%s", S.last_error);
    for (size_t i = 0; i < S.n_reg && np < 128; i++) {
        m_panel *p = &P[np++];
        memset(p, 0, sizeof *p);
        snprintf(p->sn, sizeof p->sn, "%s", S.reg[i].serial);
        snprintf(p->state, sizeof p->state, "%s", S.reg[i].state);
        p->registered = 1;
        p->kw = p->today_kwh = PVS_NONE;
    }
    for (size_t i = 0; i < S.n_inverters; i++) {
        const pvs_inverter_t *v = &S.inverters[i];
        m_panel *p = m_find(P, np, v->serial_number);
        if (!p) {
            if (np >= 128) continue;
            p = &P[np++];
            memset(p, 0, sizeof *p);
            snprintf(p->sn, sizeof p->sn, "%s", v->serial_number);
            p->today_kwh = PVS_NONE;
        }
        p->reporting = 1;
        p->kw = v->last_report_kw;
        p->last_report = (int64_t)v->last_report_date;
    }
    /* panel model such as SPR-X22-360-E-AC: the middle number is the panel's watts */
    if (S.n_reg) {
        const char *m = S.reg[0].panel;
        for (size_t i = 0; m[i]; i++)
            if (m[i] == '-' && isdigit((unsigned char)m[i + 1]) && isdigit((unsigned char)m[i + 2]) &&
                isdigit((unsigned char)m[i + 3]) && m[i + 4] == '-') { watts = atof(m + i + 1); break; }
    }
    APP_UNLOCK(&g_state_lock);
    expected = CFG.expected_panels > (int)np ? CFG.expected_panels : (int)np;
    /* still listed, but behind the others: panels report only while the sun is up, so a panel is
     * compared with the newest report of any panel, not with the clock */
    int64_t newest = 0;
    for (size_t i = 0; i < np; i++)
        if (P[i].reporting && P[i].last_report > newest) newest = P[i].last_report;
    for (size_t i = 0; i < np; i++)
        if (P[i].reporting && P[i].last_report && newest - P[i].last_report > M_PANEL_BEHIND_S) P[i].reporting = 0;
    qsort(P, np, sizeof P[0], m_cmp);

    /* each panel's energy today: lifetime counter now minus at its first report today */
    {
        char since[40];
        iso_from_unix(day0, since, sizeof since, 1);
        APP_LOCK(&g_dbr_lock);
        sqlite3_stmt *st = prep(g_dbr, "SELECT serial_number, max(lifetime_energy_kwh) - min(lifetime_energy_kwh)"
                                       " FROM inverter_data INDEXED BY idx_inverter_received"  /* else SQLite scans all history by serial */
                                       " WHERE received_at >= ?1 AND serial_number IS NOT NULL"
                                       " GROUP BY serial_number");
        if (st) {
            bind_s(st, 1, since);
            while (sqlite3_step(st) == SQLITE_ROW) {
                const char *sn = (const char *)sqlite3_column_text(st, 0);
                m_panel *p = sn ? m_find(P, np, sn) : NULL;
                if (p && sqlite3_column_type(st, 1) != SQLITE_NULL) p->today_kwh = sqlite3_column_double(st, 1);
            }
            sqlite3_finalize(st);
        }
        APP_UNLOCK(&g_dbr_lock);
    }

    rollup_now();
    m_energy today = m_energy_row("energy_daily", "day", kday);
    m_energy yday = m_energy_row("energy_daily", "day", kyday);
    m_energy month = m_energy_row("energy_monthly", "month", kmonth);
    m_energy year = m_energy_row("energy_yearly", "year", kyear);
    int64_t from24 = 0;
    m_energy last24 = m_window_energy(now - 86400, &from24);
    if (!src.consumption_meter) {        /* the PVS counts 0 kWh then: unknown, not "used nothing" */
        m_energy *es[4] = { &today, &yday, &month, &year };
        for (int i = 0; i < 4; i++) es[i]->home = es[i]->grid = PVS_NONE;
        last24.home = last24.grid = PVS_NONE;
    }
    if (src.solar_from_panels) {
        double pan = sources_panels_energy_since(now - 86400, &from24);
        last24.ok = !PVS_IS_NONE(pan);
        last24.solar = pan;
        last24.home = sources_home(&src, pan, last24.grid);   /* the PVS's home figure is only the grid then */
        if (!src.consumption_meter) last24.grid = PVS_NONE;
    }

    /* ---- status ---- */
    int64_t live_at = have_ld && ld.has_time ? (int64_t)ld.time : 0;
    int live_fresh = live_at && now - live_at <= M_STALE_S;
    if (src.solar_from_panels) {     /* no live stream needed: the polls carry the panels */
        live_at = polled;
        live_fresh = polled && now - polled <= M_STALE_S + 3L * CFG.poll_interval;
    }
    const char *state = live_fresh ? "ok" : !strcmp(ws, "connecting") && !have_poll ? "connecting" : "offline";

    sb_printf(b, "{\"api\":%d,\"now\":%lld,\"utc_offset_s\":%lld,", MOBILE_API_VERSION, (long long)now,
              (long long)utc_offset_seconds());
    sb_puts(b, "\"status\":{");
    j_kv_s(b, "state", state, 1);
    j_kv_s(b, "pvs", ws, 1);
    if (live_at) sb_printf(b, "\"live_at\":%lld,", (long long)live_at); else sb_puts(b, "\"live_at\":null,");
    j_kv_s(b, "polled_at", polled_at[0] ? polled_at : NULL, 1);
    j_kv_s(b, "last_error", last_error[0] ? last_error : NULL, 0);
    sb_puts(b, "},");

    /* ---- right now (grid: positive = buying, negative = sending out) ---- */
    sources_json(b, &src, &sol);
    sb_puts(b, "\"live\":");
    if (have_ld || src.solar_from_panels) {
        int metered = have_ld && src.consumption_meter;
        sb_puts(b, "{");
        j_kv_n(b, "solar_kw", sol.kw, 1);
        j_kv_n(b, "home_kw", !metered ? PVS_NONE : src.solar_from_panels ? sources_home(&src, sol.kw, ld.net_p) : ld.site_load_p, 1);
        j_kv_n(b, "grid_kw", metered ? ld.net_p : PVS_NONE, 1);
        j_kv_n(b, "battery_kw", have_ld ? ld.ess_p : PVS_NONE, 1); j_kv_n(b, "battery_soc", have_ld ? ld.soc : PVS_NONE, 0);
        sb_puts(b, "},");
    } else sb_puts(b, "null,");
    j_kv_n(b, "capacity_kw", expected * watts / 1000.0, 1);
    j_kv_n(b, "lifetime_solar_kwh", sol.lifetime_kwh, 1);

    /* ---- energy ---- */
    money_summary(b, today.ok ? today.solar : PVS_NONE, yday.ok ? yday.solar : PVS_NONE, kyday);
    m_energy_json(b, "today", "date", kday, today, 1);
    m_energy_json(b, "yesterday", "date", kyday, yday, 1);
    m_energy_json(b, "this_month", "month", kmonth, month, 1);
    m_energy_json(b, "this_year", "year", kyear, year, 1);
    sb_puts(b, "\"last_24h\":");
    if (!last24.ok) sb_puts(b, "null,");
    else {
        sb_printf(b, "{\"from\":%lld,", (long long)from24);
        j_kv_n(b, "solar_kwh", last24.solar, 1); j_kv_n(b, "home_kwh", last24.home, 1); j_kv_n(b, "grid_kwh", last24.grid, 0);
        sb_puts(b, "},");
    }
    /* the same rule as the silent panels: the sun is up while panels report (or solar produces) */
    int daylight = (newest && now - newest <= M_DAYLIGHT_S) ||
                   (live_fresh && !PVS_IS_NONE(sol.kw) && sol.kw >= M_DAYLIGHT_KW);
    sb_printf(b, "\"daylight\":%s,", daylight ? "true" : "false");

    /* ---- today's and yesterday's curves ---- */
    sb_printf(b, "\"curve\":{\"bucket_s\":600,\"today_start\":%lld,\"yesterday_start\":%lld,"
                 "\"columns\":[\"t\",\"solar_kw\",\"home_kw\"],\"today\":", (long long)day0, (long long)yday0);
    m_curve(b, day0, now + 1);
    sb_puts(b, ",\"yesterday\":");
    m_curve(b, yday0, day0);
    sb_puts(b, "},");

    /* ---- panels ---- */
    int reporting = 0;
    for (size_t i = 0; i < np; i++) reporting += P[i].reporting;
    sb_printf(b, "\"panels\":{\"expected\":%d,\"registered\":%zu,\"reporting\":%d,", expected, np, reporting);
    j_kv_s(b, "layout", layout_grid(), 1);
    panel_map_json(b, "map");
    panel_groups_json(b, "groups");
    sb_puts(b, "\"list\":[");
    for (size_t i = 0; i < np; i++) {
        sb_puts(b, i ? ",{" : "{");
        j_kv_s(b, "serial", P[i].sn, 1);
        j_kv_s(b, "state", P[i].state[0] ? P[i].state : NULL, 1);
        sb_printf(b, "\"reporting\":%s,", P[i].reporting ? "true" : "false");
        j_kv_n(b, "kw", P[i].reporting ? P[i].kw : PVS_NONE, 1);
        j_kv_n(b, "today_kwh", P[i].today_kwh, 1);
        if (P[i].last_report) sb_printf(b, "\"last_report\":%lld}", (long long)P[i].last_report);
        else sb_puts(b, "\"last_report\":null}");
    }
    sb_puts(b, "]},");

    /* ---- alerts, most serious first ---- */
    int na = 0;
    char t[160], d[600];
    sb_puts(b, "\"alerts\":[");
    if (!live_fresh) {
        if (live_at) {
            int64_t m = (now - live_at) / 60;
            if (m < 120) snprintf(t, sizeof t, "No data from your solar system for %lld minutes", (long long)m);
            else if (m < 48 * 60) snprintf(t, sizeof t, "No data from your solar system for %lld hours", (long long)(m / 60));
            else snprintf(t, sizeof t, "No data from your solar system for %lld days", (long long)(m / 1440));
        } else snprintf(t, sizeof t, "Can't reach your solar system");
        snprintf(d, sizeof d, "The collector can't read the PVS at %s. Check that the PVS has power and is on the home "
                              "network.%s%s", CFG.host, last_error[0] ? " Last error: " : "", last_error);
        m_alert(b, &na, "critical", "pvs_offline", t, d);
    }
    if (src.panels && reporting < expected) {          /* (no panels on this PVS: nothing to miss) */
        int silent = expected - reporting;
        snprintf(t, sizeof t, "%d of %d panels %s not reporting", silent, expected, silent == 1 ? "is" : "are");
        size_t o = (size_t)snprintf(d, sizeof d, "No recent data from: ");
        int k = 0;
        for (size_t i = 0; i < np && o < sizeof d - 40; i++)
            if (!P[i].reporting) {
                size_t L = strlen(P[i].sn);
                o += (size_t)snprintf(d + o, sizeof d - o, "%s%s", k++ ? ", " : "", L > 6 ? P[i].sn + L - 6 : P[i].sn);
            }
        if (k < silent && o < sizeof d - 60)
            snprintf(d + o, sizeof d - o, "%s%d expected panel%s not registered in the PVS", k ? "; " : "",
                     silent - k, silent - k == 1 ? "" : "s");
        else if (o < sizeof d - 2) snprintf(d + o, sizeof d - o, ".");
        m_alert(b, &na, "warning", "panels_silent", t, d);
    }
    if (live_fresh && have_ld && !src.solar_from_panels && !PVS_IS_NONE(ld.pv_p) && ld.pv_p < M_NO_SUN_KW) {
        /* only when yesterday was clearly producing at this time of day (not at night) */
        double y = m_live_avg("pv_p", now - 86400 - 900, now - 86400 + 900);
        if (!PVS_IS_NONE(y) && y >= M_SHOULD_SUN_KW) {
            snprintf(t, sizeof t, "Solar isn't producing");
            snprintf(d, sizeof d, "Yesterday at this time the panels were producing %.1f kW. Heavy cloud or snow can do "
                                  "this; if it's sunny, check the solar breaker.", y);
            m_alert(b, &na, "warning", "no_production", t, d);
        }
    }
    sb_puts(b, "]}");
}

/* GET /api/mobile/day?date=YYYY-MM-DD: one local day in detail, for the app's day screen.
 *   energy        the day's totals (energy_daily), null for a day without data
 *   curve         10-minute solar and home power, like the summary's
 *   panels.list   [serial, kWh that day] for every panel known (panel_daily; null = no data)
 *   panels.curves [serial, t, kW]: each panel's 10-minute average power from its own reports */
static void api_mobile_day(const http_req *r, sb *b, int *status)
{
    panel_groups_refresh();
    char date[16] = "";
    int y, m, d;
    http_query_str(r, "date", date, sizeof date);
    if (sscanf(date, "%d-%d-%d", &y, &m, &d) != 3 || y < 2000 || y > 2100 || m < 1 || m > 12 || d < 1 || d > 31) {
        *status = 400;
        sb_puts(b, "{\"error\":\"date must be YYYY-MM-DD\"}");
        return;
    }
    struct tm lt;
    memset(&lt, 0, sizeof lt);
    lt.tm_year = y - 1900; lt.tm_mon = m - 1; lt.tm_mday = d; lt.tm_hour = 12; lt.tm_isdst = -1;
    int64_t now = (int64_t)time(NULL);
    int64_t t0 = period_start((int64_t)mktime(&lt), R_DAY, 0), t1 = period_start(t0, R_DAY, 1);
    char key[16];
    m_local_key(t0, "%Y-%m-%d", key, sizeof key);
    if (now >= t0 && now < t1) { rollup_now(); panel_rollup_now(); }

    /* every panel the PVS lists, then the day's energy per panel */
    static m_panel P[128];
    size_t np = 0;
    APP_LOCK(&g_state_lock);
    for (size_t i = 0; i < S.n_reg && np < 128; i++) {
        memset(&P[np], 0, sizeof P[np]);
        snprintf(P[np].sn, sizeof P[np].sn, "%s", S.reg[i].serial);
        P[np++].today_kwh = PVS_NONE;
    }
    APP_UNLOCK(&g_state_lock);
    APP_LOCK(&g_dbw_lock);
    sqlite3_stmt *st = g_dbw ? prep(g_dbw, "SELECT serial_number, kwh FROM panel_daily WHERE day = ?1") : NULL;
    if (st) {
        bind_s(st, 1, key);
        while (sqlite3_step(st) == SQLITE_ROW) {
            const char *sn = (const char *)sqlite3_column_text(st, 0);
            if (!sn) continue;
            m_panel *p = m_find(P, np, sn);
            if (!p && np < 128) {
                p = &P[np++];
                memset(p, 0, sizeof *p);
                snprintf(p->sn, sizeof p->sn, "%s", sn);
                p->today_kwh = PVS_NONE;
            }
            if (p && sqlite3_column_type(st, 1) != SQLITE_NULL) p->today_kwh = sqlite3_column_double(st, 1);
        }
        sqlite3_finalize(st);
    }
    APP_UNLOCK(&g_dbw_lock);
    qsort(P, np, sizeof P[0], m_cmp);
    int expected = CFG.expected_panels > (int)np ? CFG.expected_panels : (int)np;

    sb_printf(b, "{\"api\":%d,\"now\":%lld,\"utc_offset_s\":%lld,", MOBILE_API_VERSION, (long long)now,
              (long long)utc_offset_seconds());
    j_kv_s(b, "date", key, 1);
    sb_printf(b, "\"start\":%lld,\"end\":%lld,", (long long)t0, (long long)t1);
    m_energy_json(b, "energy", "date", key, m_energy_row("energy_daily", "day", key), 1);
    sb_puts(b, "\"curve\":{\"bucket_s\":600,\"columns\":[\"t\",\"solar_kw\",\"home_kw\"],\"rows\":");
    m_curve(b, t0, t1 < now + 1 ? t1 : now + 1);
    sb_printf(b, "},\"panels\":{\"expected\":%d,", expected);
    j_kv_s(b, "layout", layout_grid(), 1);
    panel_map_json(b, "map");
    panel_groups_json(b, "groups");
    sb_puts(b, "\"columns\":[\"serial\",\"kwh\"],\"list\":[");
    for (size_t i = 0; i < np; i++) {
        sb_puts(b, i ? ",[" : "[");
        sb_json_str(b, P[i].sn);
        sb_puts(b, ",");
        if (PVS_IS_NONE(P[i].today_kwh)) sb_puts(b, "null"); else sb_json_num(b, P[i].today_kwh);
        sb_puts(b, "]");
    }
    /* reports are found by when they arrived (indexed), then placed by when they were measured */
    char a[40], z[40];
    iso_from_unix(t0, a, sizeof a, 1);
    iso_from_unix(t1 + 900, z, sizeof z, 1);
    const char *tp[2] = { a, z };
    int64_t ip[3] = { t0, 600, t1 };
    sb_puts(b, "],\"curve_columns\":[\"serial\",\"t\",\"kw\"],\"curves\":");
    q_rows(b, "SELECT serial_number, ?3 + ((t - ?3) / ?4) * ?4 AS bt, round(avg(kw), 4) FROM ("
              " SELECT serial_number, CAST(strftime('%s', measurement_time) AS INTEGER) AS t, avg(power_3ph_kw) AS kw"
              " FROM inverter_data INDEXED BY idx_inverter_received"
              " WHERE received_at >= ?1 AND received_at < ?2 AND serial_number IS NOT NULL AND measurement_time IS NOT NULL"
              " GROUP BY serial_number, measurement_time)"
              " WHERE t >= ?3 AND t < ?5 GROUP BY serial_number, bt ORDER BY serial_number, bt",
           tp, 2, ip, 3);
    sb_puts(b, "}}");
}

/* GET /api/mobile/pair: what the dashboard needs to show the "connect your phone" QR code */
static void api_mobile_pair(sb *b)
{
    char addrs[8][16];
    int n = mdns_local_addresses(addrs, 8);
    int local_only = !CFG.http_bind[0] || !strcmp(CFG.http_bind, "localhost") || !strncmp(CFG.http_bind, "127.", 4);
    sb_printf(b, "{\"api\":%d,\"port\":%d,\"local_only\":%s,", MOBILE_API_VERSION, CFG.http_port, local_only ? "true" : "false");
    j_kv_s(b, "name", mdns_instance_name()[0] ? mdns_instance_name() : NULL, 1);
    {   /* the app can be downloaded from the dashboard when solar.apk is in the web folder */
        char fp[MAX_PATH + 16];
        snprintf(fp, sizeof fp, "%s/solar.apk", CFG.web_root);
        FILE *f = fopen(fp, "rb");
        sb_printf(b, "\"apk\":%s,", f ? "true" : "false");
        if (f) fclose(f);
    }
    sb_puts(b, "\"addresses\":[");
    for (int i = 0; i < n; i++) { if (i) sb_puts(b, ","); sb_json_str(b, addrs[i]); }
    sb_puts(b, "]}");
}
