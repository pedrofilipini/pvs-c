/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_sources.inc - what this solar system can measure, and solar from the panels.
 *
 * Part of pvsapp, not of libpvs: #included by windows/app/pvsapp.c, linux/pvsapp.c and
 * macos/pvsapp.c right after pvsapp_panels.inc (see pvsapp_mobile.inc for the macros each
 * defines). The functions declared at the top of each pvsapp.c ("defined in
 * src/pvsapp_sources.inc") are used earlier in those files.
 *
 * Every PVS lists a production and a consumption meter, but a meter only measures when
 * current clamps (CTs) are fitted around the wires, and many systems were installed without
 * one or both. Such a meter reports 0 kW and a lifetime of 0 kWh forever, and so does
 * everything the PVS works out from it: solar power and energy (production meter), home use
 * and the grid (consumption meter). Systems with one central inverter have no per-panel data.
 *
 * So pvsapp decides from the newest poll:
 *   production meter measures?  no (and panels report) -> solar comes from adding up the
 *                                panels: power now, the charts, and the energy totals;
 *   consumption meter measures? no -> home use and the grid aren't shown;
 *                                yes, but no production meter -> home use is the panels plus
 *                                the grid: the PVS works out home use as production + grid,
 *                                so with production at 0 its "home" is only the grid;
 *   panels?                     none -> the per-panel parts aren't shown.
 * Nothing stored changes: the meters are still read and saved as before, and a system that
 * gets CTs later switches back on its own. show_everything = 1 in pvsapp.ini shows every
 * part regardless (solar still comes from the panels when the production meter reads 0). */

/* defined further down in each pvsapp.c */
static void j_kv_s(sb *b, const char *k, const char *v, int comma);
static void j_kv_n(sb *b, const char *k, double v, int comma);
static void q_rows(sb *b, const char *sql, const char **text_params, int n_text, const int64_t *int_params, int n_int);

#define SRC_RECENT_S 1800      /* a panel report older than this doesn't count as "now" */

typedef struct {
    int known;                 /* 0 until the first poll: then everything counts as present */
    int production_meter;      /* the production meter measures */
    int consumption_meter;     /* the consumption meter measures */
    int panels;                /* the PVS lists microinverters */
    int solar_from_panels;     /* !production_meter && panels */
} app_sources;

/* 'p' production, 'c' consumption, 0 unknown: SunPower meters end their serial (and the PVS5
 * ones their model, PVS5-METER-P / -C) with that letter */
static int src_meter_kind(const pvs_meter_t *m)
{
    const char *s[2] = { m->serial_number, m->model };
    for (int i = 0; i < 2; i++) {
        size_t n = strlen(s[i]);
        int c = n ? tolower((unsigned char)s[i][n - 1]) : 0;
        if (c == 'p' || c == 'c') return c;
    }
    return 0;
}

static int src_nonzero(double v, double min) { return !PVS_IS_NONE(v) && fabs(v) >= min; }

/* a meter with clamps has counted some energy, or carries some current right now */
static int src_meter_measures(const pvs_meter_t *m)
{
    return src_nonzero(m->lte_3ph_kwh, 0.05) || src_nonzero(m->net_lte_kwh, 0.05) || src_nonzero(m->pos_lte_kwh, 0.05) ||
           src_nonzero(m->neg_lte_kwh, 0.05) || src_nonzero(m->power_3ph_kw, 0.002) ||
           src_nonzero(m->i1_a, 0.05) || src_nonzero(m->i2_a, 0.05);
}

/* For testing on a system that measures everything: PVSAPP_TEST_SOURCES=no-production,
 * no-consumption,no-panels (any of them) in pvsapp's environment makes it act as if that
 * part were missing. Not a setting: nothing in pvsapp.ini or the Settings window sets it. */
static int src_test_off(const char *what)
{
    const char *t = getenv("PVSAPP_TEST_SOURCES");
    return t && strstr(t, what) != NULL;
}

/* caller holds g_state_lock */
static app_sources sources_locked(void)
{
    app_sources r = { 0, 1, 1, 1, 0 };
    if (!S.have) return r;
    r.known = 1;
    r.production_meter = r.consumption_meter = 0;
    for (size_t i = 0; i < S.n_meters; i++) {
        int k = src_meter_kind(&S.meters[i]);
        int on = src_meter_measures(&S.meters[i]);
        if (k == 'c') r.consumption_meter |= on;
        else r.production_meter |= on;          /* an unnamed meter counts as production */
    }
    r.panels = S.n_inverters > 0 || S.n_reg > 0;
    if (src_test_off("no-production")) r.production_meter = 0;
    if (src_test_off("no-consumption")) r.consumption_meter = 0;
    if (src_test_off("no-panels")) r.panels = 0;
    r.solar_from_panels = !r.production_meter && S.n_inverters > 0 && r.panels;
    return r;
}

static app_sources sources_get(void)
{
    APP_LOCK(&g_state_lock);
    app_sources r = sources_locked();
    APP_UNLOCK(&g_state_lock);
    return r;
}

/* solar power now from the panels: the sum of every panel's newest report from the last
 * SRC_RECENT_S (panels stop reporting at night: then 0). *at = the newest report.
 * Caller holds g_state_lock. */
static double src_panels_kw_locked(int64_t now, int64_t *at, int *reporting)
{
    double kw = 0;
    int64_t newest = 0;
    int n = 0;
    for (size_t i = 0; i < S.n_inverters; i++) {
        const pvs_inverter_t *v = &S.inverters[i];
        if (v->last_report_date > newest) newest = v->last_report_date;
        if (!v->last_report_date || now - v->last_report_date > SRC_RECENT_S) continue;
        if (!PVS_IS_NONE(v->last_report_kw) && v->last_report_kw > 0) kw += v->last_report_kw;
        n++;
    }
    if (at) *at = newest;
    if (reporting) *reporting = n;
    return kw;
}

/* every panel's lifetime counter added up. Caller holds g_state_lock. */
static double src_panels_lifetime_locked(void)
{
    double kwh = 0;
    int any = 0;
    /* the legacy device list also has the panels that stopped reporting */
    for (size_t i = 0; i < S.n_reg; i++)
        if (!PVS_IS_NONE(S.reg[i].lte)) { kwh += S.reg[i].lte; any = 1; }
    if (!any)
        for (size_t i = 0; i < S.n_inverters; i++)
            if (!PVS_IS_NONE(S.inverters[i].lte_kwh)) { kwh += S.inverters[i].lte_kwh; any = 1; }
    return any ? kwh : PVS_NONE;
}

/* the solar figures the dashboard, the phone and the Windows window show, whatever the source:
 * from the live stream when the production meter measures, else from the panels */
typedef struct {
    int from_panels;
    double kw, lifetime_kwh;   /* PVS_NONE = unknown */
    int64_t at;                /* when kw was measured (0 = unknown) */
    int lifetime_from_panels;  /* lifetime_kwh is the panels added up */
} src_solar;

static src_solar sources_solar(const app_sources *src, const pvs_live_data_t *ld, int have_ld)
{
    src_solar r = { 0, PVS_NONE, PVS_NONE, 0, 0 };
    if (!src->solar_from_panels) {
        if (have_ld) {
            r.kw = ld->pv_p;
            r.lifetime_kwh = ld->pv_en;
            r.at = ld->has_time ? (int64_t)ld->time : 0;
        }
        /* a production meter newer than the panels (clamps fitted years later) counts only
         * from then on: the panels' own counters, clearly ahead, are the system's lifetime.
         * Meter and panels the same age agree within a few percent: the meter stays. */
        APP_LOCK(&g_state_lock);
        double pl = src_panels_lifetime_locked();
        APP_UNLOCK(&g_state_lock);
        if (!PVS_IS_NONE(pl) && (PVS_IS_NONE(r.lifetime_kwh) ? have_ld : pl > r.lifetime_kwh * 1.10)) {
            r.lifetime_kwh = pl;
            r.lifetime_from_panels = 1;
        }
        return r;
    }
    r.from_panels = r.lifetime_from_panels = 1;
    APP_LOCK(&g_state_lock);
    r.kw = src_panels_kw_locked((int64_t)time(NULL), &r.at, NULL);
    r.lifetime_kwh = src_panels_lifetime_locked();
    APP_UNLOCK(&g_state_lock);
    return r;
}

static int settings_phone_can_change(void);   /* src/pvsapp_remote.inc, included further down */

/* "sources" and "solar" for /api/state and /api/mobile/summary */
static void sources_json(sb *b, const app_sources *src, const src_solar *sol)
{
    sb_printf(b, "\"sources\":{\"known\":%s,\"production_meter\":%s,\"consumption_meter\":%s,\"panels\":%s,"
                 "\"solar\":\"%s\",\"show_everything\":%s,\"phone_can_change\":%s},",
              src->known ? "true" : "false", src->production_meter ? "true" : "false",
              src->consumption_meter ? "true" : "false", src->panels ? "true" : "false",
              sol->from_panels ? "panels" : "meter", CFG.show_everything ? "true" : "false",
              settings_phone_can_change() ? "true" : "false");
    sb_puts(b, "\"solar\":{");
    j_kv_s(b, "source", sol->from_panels ? "panels" : "meter", 1);
    j_kv_n(b, "kw", sol->kw, 1);
    j_kv_n(b, "lifetime_kwh", sol->lifetime_kwh, 1);
    j_kv_s(b, "lifetime_source", sol->lifetime_from_panels ? "panels" : "meter", 1);
    if (sol->at) sb_printf(b, "\"at\":%lld},", (long long)sol->at); else sb_puts(b, "\"at\":null},");
}

/* energy the panels made in [t0, t1) of whole local days (panel_daily), PVS_NONE when no panel
 * reported then. Caller holds g_dbw_lock (rollup_period). */
static double sources_panel_kwh(int64_t t0, int64_t t1)
{
    char a[16], z[16];
    struct tm lt;
    APP_LOCALTIME((time_t)t0, &lt);
    strftime(a, sizeof a, "%Y-%m-%d", &lt);
    APP_LOCALTIME((time_t)t1, &lt);
    strftime(z, sizeof z, "%Y-%m-%d", &lt);
    double r = PVS_NONE;
    sqlite3_stmt *st = prep(g_dbw, "SELECT sum(kwh) FROM panel_daily WHERE day >= ?1 AND day < ?2 AND kwh > 0");
    if (!st) return r;
    bind_s(st, 1, a);
    bind_s(st, 2, z);
    if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL) r = sqlite3_column_double(st, 0);
    sqlite3_finalize(st);
    return r;
}

/* first panel report, for energy_thread's first pass when there is no live data at all */
static int64_t sources_first_panel_report(void)
{
    int64_t r = 0;
    APP_LOCK(&g_dbw_lock);
    sqlite3_stmt *st = g_dbw ? prep(g_dbw, "SELECT CAST(strftime('%s', min(received_at)) AS INTEGER) FROM inverter_data") : NULL;
    if (st) {
        if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL) r = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    APP_UNLOCK(&g_dbw_lock);
    return r;
}

/* home use when solar comes from the panels: the panels plus the grid (the PVS's own home
 * figure is production + grid, and production reads 0); PVS_NONE without a consumption meter */
static double sources_home(const app_sources *src, double solar, double grid)
{
    if (!src->consumption_meter || PVS_IS_NONE(solar) || PVS_IS_NONE(grid)) return PVS_NONE;
    return solar + grid;
}

enum { SRC_ROWS_SOLAR, SRC_ROWS_HOME_NULL, SRC_ROWS_HOME };

/* Solar power from the panels' own reports as JSON rows [t, kW], in buckets of `bucket` seconds
 * counted from `origin`, for [t0, t1). Each panel's average in a bucket, added up; panels report
 * every few minutes at their own moments, so a bucket in which only some of them reported is
 * scaled up to all of them (otherwise the curve would saw up and down).
 * home: SRC_ROWS_HOME_NULL adds a null home column ([t, kW, null], the phone's columns),
 * SRC_ROWS_HOME adds home use = solar + the grid's average in the bucket (sources_home), with a
 * row for every bucket that has grid readings, solar 0 where no panel reported (night).
 * On the read connection. */
static void sources_solar_rows(sb *b, int64_t origin, int64_t bucket, int64_t t0, int64_t t1, int home)
{
    char a[40], z[40];
    iso_from_unix(t0 - bucket, a, sizeof a, 1);   /* a little early: received_at trails the measurement */
    iso_from_unix(t1 + 600, z, sizeof z, 1);
    const char *tp[2] = { a, z };
    int64_t ip[4] = { origin, bucket, t0, t1 };
    static const char *WITH =
        "WITH r AS (SELECT CAST(strftime('%s', measurement_time) AS INTEGER) AS ts, serial_number AS sn, power_3ph_kw AS p"
        "  FROM inverter_data INDEXED BY idx_inverter_received"
        "  WHERE received_at >= ?1 AND received_at < ?2 AND serial_number IS NOT NULL AND power_3ph_kw IS NOT NULL),"
        " w AS (SELECT * FROM r WHERE ts >= ?5 AND ts < ?6),"
        " n AS (SELECT count(DISTINCT sn) AS n FROM w),"
        " s AS (SELECT ?3 + ((ts - ?3) / ?4) * ?4 AS t, sn, avg(p) AS p FROM w GROUP BY t, sn),"
        " sv AS (SELECT t, round(sum(p) * max(1.0, (SELECT n FROM n) * 1.0 / count(*)), 3) AS kw FROM s GROUP BY t)";
    char sql[1600];
    if (home == SRC_ROWS_HOME)
        snprintf(sql, sizeof sql, "%s,"
            " g AS (SELECT ?3 + ((pvs_timestamp - ?3) / ?4) * ?4 AS t, avg(net_p) AS net FROM live_data"
            "  WHERE pvs_timestamp >= ?5 AND pvs_timestamp < ?6 AND net_p IS NOT NULL GROUP BY t),"
            " k AS (SELECT t FROM sv UNION SELECT t FROM g)"
            " SELECT k.t, coalesce(sv.kw, 0), round(coalesce(sv.kw, 0) + g.net, 3)"
            " FROM k LEFT JOIN sv ON sv.t = k.t LEFT JOIN g ON g.t = k.t ORDER BY k.t", WITH);
    else
        snprintf(sql, sizeof sql, "%s SELECT t, kw%s FROM sv ORDER BY t", WITH, home == SRC_ROWS_HOME_NULL ? ", NULL" : "");
    q_rows(b, sql, tp, 2, ip, 4);
}

/* solar energy over [t0, now] from the panels: each panel's counter now minus at its first
 * report in the window, added up (a replaced panel can't make it negative). *from = first
 * report. PVS_NONE when no panel reported. On the read connection. */
static double sources_panels_energy_since(int64_t t0, int64_t *from)
{
    char a[40];
    iso_from_unix(t0, a, sizeof a, 1);
    double r = PVS_NONE;
    APP_LOCK(&g_dbr_lock);
    sqlite3_stmt *st = prep(g_dbr, "SELECT sum(d), min(f) FROM (SELECT max(lifetime_energy_kwh) - min(lifetime_energy_kwh) AS d,"
                                   " CAST(strftime('%s', min(received_at)) AS INTEGER) AS f"
                                   " FROM inverter_data INDEXED BY idx_inverter_received"
                                   " WHERE received_at >= ?1 AND serial_number IS NOT NULL GROUP BY serial_number)");
    if (st) {
        bind_s(st, 1, a);
        if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL) {
            r = sqlite3_column_double(st, 0);
            if (from) *from = sqlite3_column_int64(st, 1);
        }
        sqlite3_finalize(st);
    }
    APP_UNLOCK(&g_dbr_lock);
    return r;
}
