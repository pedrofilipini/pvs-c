/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_panels.inc - each panel's energy per local day, kept in the table panel_daily.
 *
 * Part of pvsapp, not of libpvs: #included by windows/app/pvsapp.c, linux/pvsapp.c and
 * macos/pvsapp.c just before their energy_thread (see pvsapp_mobile.inc for the macros each
 * defines). The dashboard's daily panel energy (/api/energy/daily) and panel health trend
 * (/api/panels/health) read this table: computing the same figures from inverter_data means
 * going through every panel report (~4,000 a day), which took ~3 s on a Raspberry Pi once a
 * few months had been collected.
 *
 * kwh = the panel's lifetime counter at its last report of the day minus at its first;
 * lifetime_kwh = the counter at the last report; temp_max_c = the hottest its microinverter's
 * heatsink got that day (panel temperature over time on the dashboard). Days are local days by
 * received_at. */

/* set once panel_daily_start has filled every day: until then the API doesn't cache answers */
static volatile int g_panel_daily_ready;

/* temp_max_c came in 0.4.9: add it to an older panel_daily (once; *refill = fill it in for
 * the days already stored). Caller holds g_dbw_lock. */
static int g_panel_temp_ok;
static void panel_temp_column(int *refill)
{
    if (g_panel_temp_ok || !g_dbw) return;
    int has = 0;
    sqlite3_stmt *st = prep(g_dbw, "PRAGMA table_info(panel_daily)");
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char *c = sqlite3_column_text(st, 1);
        if (c && !strcmp((const char *)c, "temp_max_c")) has = 1;
    }
    if (st) sqlite3_finalize(st);
    if (!has) {
        db_exec(g_dbw, "ALTER TABLE panel_daily ADD COLUMN temp_max_c REAL");
        if (refill) *refill = 1;
    }
    g_panel_temp_ok = 1;
}

/* one local day [t0, t1). Caller holds g_dbw_lock. */
static void panel_rollup_day(int64_t t0, int64_t t1)
{
    char key[16], a[40], b[40];
    struct tm lt;
    APP_LOCALTIME((time_t)t0, &lt);
    strftime(key, sizeof key, "%Y-%m-%d", &lt);
    iso_from_unix(t0, a, sizeof a, 1);
    iso_from_unix(t1, b, sizeof b, 1);
    sqlite3_stmt *st = prep(g_dbw,
        "INSERT INTO panel_daily(day, serial_number, kwh, lifetime_kwh, temp_max_c)"
        " SELECT ?1, serial_number, max(lifetime_energy_kwh) - min(lifetime_energy_kwh), max(lifetime_energy_kwh),"
        "  max(CASE WHEN heatsink_temp_c > -40 AND heatsink_temp_c < 150 THEN heatsink_temp_c END)"
        " FROM inverter_data INDEXED BY idx_inverter_received"
        " WHERE received_at >= ?2 AND received_at < ?3 AND serial_number IS NOT NULL"
        " GROUP BY serial_number"
        " ON CONFLICT(day, serial_number) DO UPDATE SET kwh = excluded.kwh, lifetime_kwh = excluded.lifetime_kwh,"
        "  temp_max_c = excluded.temp_max_c");
    if (!st) return;
    bind_s(st, 1, key);
    bind_s(st, 2, a);
    bind_s(st, 3, b);
    sqlite3_step(st);
    sqlite3_finalize(st);
}

/* every local day that overlaps [from, to); returns the number of days */
static int panel_rollup_range(int64_t from, int64_t to)
{
    int n = 0;
    if (from < 946684800) from = 946684800;          /* 2000-01-01: ignore bogus timestamps */
    for (int64_t t0 = period_start(from, R_DAY, 0); t0 >= 0 && t0 < to; n++) {
        int64_t t1 = period_start(t0, R_DAY, 1);
        if (t1 <= t0) break;                         /* the clock functions failed: never loop in place */
        APP_LOCK(&g_dbw_lock);                       /* one day at a time, so live saving isn't held up */
        panel_temp_column(NULL);
        if (g_dbw) panel_rollup_day(t0, t1);
        APP_UNLOCK(&g_dbw_lock);
        t0 = t1;
    }
    return n;
}

/* today: called before the dashboard reads the table */
static void panel_rollup_now(void) { int64_t t = time(NULL); panel_rollup_range(t, t + 1); }

/* at start (energy_thread): fill every day not stored yet. The first time that is every day
 * since the first panel report; afterwards from the day before the newest stored day. */
static void panel_daily_start(void)
{
    int64_t from = 0, temps_from = 0;
    int refill = 0;
    APP_LOCK(&g_dbw_lock);
    panel_temp_column(&refill);
    if (g_dbw && refill) {                           /* the days stored before 0.4.9 get their temperatures */
        sqlite3_stmt *st = prep(g_dbw, "SELECT CAST(strftime('%s', min(received_at)) AS INTEGER) FROM inverter_data"
                                       " WHERE heatsink_temp_c IS NOT NULL");
        if (st) {
            if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL) temps_from = sqlite3_column_int64(st, 0);
            sqlite3_finalize(st);
        }
    }
    if (g_dbw) {
        char last[16] = "";
        sqlite3_stmt *st = prep(g_dbw, "SELECT max(day) FROM panel_daily");
        if (st) {
            if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL)
                snprintf(last, sizeof last, "%s", (const char *)sqlite3_column_text(st, 0));
            sqlite3_finalize(st);
        }
        int y, m, d;
        if (last[0] && sscanf(last, "%d-%d-%d", &y, &m, &d) == 3) {
            struct tm lt;
            memset(&lt, 0, sizeof lt);
            lt.tm_year = y - 1900;
            lt.tm_mon = m - 1;
            lt.tm_mday = d - 1;                      /* the day before: it may have been cut short */
            lt.tm_hour = 12;
            lt.tm_isdst = -1;
            from = (int64_t)mktime(&lt);
        } else {
            st = prep(g_dbw, "SELECT CAST(strftime('%s', min(received_at)) AS INTEGER) FROM inverter_data");
            if (st) {
                if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL) from = sqlite3_column_int64(st, 0);
                sqlite3_finalize(st);
            }
        }
    }
    APP_UNLOCK(&g_dbw_lock);
    if (temps_from > 0 && (from <= 0 || temps_from < from)) {
        LOG_INFO("Panel temperatures per day: filling in the days stored before (once)");
        from = temps_from;
    }
    if (from > 0) {
        int n = panel_rollup_range(from, (int64_t)time(NULL) + 1);
        LOG_INFO("Panel energy per day: %d day(s) stored (panel_daily)", n);
    }
    g_panel_daily_ready = 1;
}
