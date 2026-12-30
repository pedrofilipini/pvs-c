/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp - SunStrong PVS collector + local web dashboard, built on libpvs.
 *
 *   pvsapp.exe [--console | --tray] [config.ini]
 *
 * What it does
 *   1. Connects to the PVS (libpvs: pvs_setup / pvs_probe).
 *   2. Streams live power from the telemetry websocket -> table live_data.
 *   3. Polls every device (pvs_update) every poll_interval seconds and stores
 *      a row whenever a device publishes a new measurement:
 *        inverters -> inverter_data   (same schema as the old pvs_collector.py)
 *        meters    -> meter_data
 *        ESS / transfer switch -> device_raw (JSON of all their variables)
 *        gateway   -> gateway_data    (every 5 minutes)
 *      and keeps panel_registry: every inverter serial ever seen.
 *   4. Serves a dashboard at http://<http_bind>:<http_port>/ plus a JSON API
 *      (see docs/APP.md for every endpoint).
 *   5. Compacts live_data older than compact_after_days to the first and last
 *      reading of each minute (compact_thread), so the database stays bounded.
 *   6. Started by double-click/shortcut: shows a window with solar power now,
 *      today's production, home, grid and panels, plus a tray icon (tray.c), and
 *      a Settings window that edits pvsapp.ini, finds the PVS on the network and
 *      restarts the app (settings.c, restart_now). With no PVS address yet it
 *      waits for Settings. Started from a terminal: logs there. --tray (used by
 *      Start with Windows, settings.c) starts in the tray without showing the window.
 *   7. Rotates the log file at LOG_MAX_BYTES (pvsapp.log -> pvsapp.log.1).
 *   8. Imports monthly energy history from CSV files: SunStrong's export or your own, from
 *      history_dir at start or uploaded on the dashboard (src/pvsapp_history.inc)
 *      for the dashboard's History tab (/api/energy/monthly).
 *   9. Keeps energy totals per day, month and year (energy_daily, energy_monthly,
 *      energy_yearly) from the meters' lifetime counters (energy_thread).
 *  10. Logs crashes (cause + crash dump, crash_filter) and, at the next start, a
 *      previous run that ended without a clean stop (app_meta running / alive_at).
 *
 * Only one instance runs per database (named mutex). The database is compatible
 * with the one written by pvs_collector.py, so the existing history keeps working.
 * Windows-specific parts and their Linux/macOS replacements: docs/PORTING.md. */
#include "pvs.h"
#include "httpd.h"
#include "sqlite_dyn.h"
#include "tray.h"
#include "settings.h"
#include "firewall.h"

#include <ctype.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>
#include <dbghelp.h>

/* ------------------------------------------------------------------ */
/* configuration                                                      */
/* ------------------------------------------------------------------ */
typedef struct {
    char host[128], user[64], password[64], database[MAX_PATH], http_bind[64], web_root[MAX_PATH], log_file[MAX_PATH];
    char panel_layout[1024]; /* roof map for the dashboard, see pvsapp.ini.example */
    char history_dir[MAX_PATH]; /* folder of SunStrong's yearly monthly-total CSVs; imported at start */
    int  http_port, expected_panels, poll_interval, commit_interval;
    int  compact_after_days; /* live_data older than this is reduced to first/last reading per minute; 0 = never */
    int  remote_access, remote_port, remote_upnp; /* WireGuard for the phone app, src/pvsapp_remote.inc */
    char remote_address[128];
    char start_with_windows[8]; /* "1" / "0", "" = not chosen yet (settings.c) */
    char admin_password[128];  /* changes to the history from the dashboard need it; empty = they are off */
    int  show_everything;      /* 1 = show every part even when the PVS doesn't measure it (src/pvsapp_sources.inc) */
    char panel_groups[1024]; /* panels facing different ways, see pvsapp.ini.example (CFG is filled in by position: add new ones last) */
    char electricity_price[64]; /* off, average, 0.17 or list (src/pvsapp_prices.inc) */
} config_t;

/* expected_panels 0 = take the count from the PVS's device list */
static config_t CFG = { "", "ssm_owner", "", "pvs_data.db", "127.0.0.1", "", "pvsapp.log", "", "", 8080, 0, 10, 10, 30, 0, 51820, 1, "", "", "", 0, "", "" };

static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

/* make a relative path relative to `base` (the folder of pvsapp.exe) */
static void resolve_path(char *p, size_t n, const char *base)
{
    if (!p[0] || p[0] == '\\' || p[0] == '/' || p[1] == ':') return; /* empty or absolute */
    char tmp[MAX_PATH];
    snprintf(tmp, sizeof tmp, "%s\\%s", base, p);
    snprintf(p, n, "%s", tmp);
}

static int load_config(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *l = trim(line);
        if (!*l || *l == '#' || *l == ';' || *l == '[') continue;
        char *eq = strchr(l, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = trim(l), *v = trim(eq + 1);
#define S(name) if (!_stricmp(k, #name)) { snprintf(CFG.name, sizeof CFG.name, "%s", v); continue; }
#define I(name) if (!_stricmp(k, #name)) { CFG.name = atoi(v); continue; }
        S(host) S(user) S(password) S(database) S(http_bind) S(web_root) S(log_file) S(panel_layout) S(panel_groups) S(electricity_price) S(history_dir) S(admin_password) S(remote_address) S(start_with_windows)
        I(http_port) I(expected_panels) I(poll_interval) I(commit_interval) I(compact_after_days)
        I(remote_access) I(remote_port) I(remote_upnp) I(show_everything)
#undef S
#undef I
    }
    fclose(f);
    return 0;
}

/* ------------------------------------------------------------------ */
/* logging                                                            */
/* ------------------------------------------------------------------ */
static CRITICAL_SECTION g_log_lock;
static FILE *g_log;
static int g_gui; /* 1 = started by double-click/shortcut: window + tray icon */
#ifndef LOG_MAX_BYTES
#define LOG_MAX_BYTES (5L * 1024 * 1024)
#endif

static void logf_(const char *lvl, const char *fmt, ...) __attribute__((format(__MINGW_PRINTF_FORMAT, 2, 3)));
static void logf_(const char *lvl, const char *fmt, ...)
{
    char msg[2048], ts[32];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    time_t t = time(NULL);
    struct tm tmv;
    localtime_s(&tmv, &t);
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tmv);
    EnterCriticalSection(&g_log_lock);
    fprintf(stderr, "%s | %-7s | %s\n", ts, lvl, msg);
    if (g_log) {
        fprintf(g_log, "%s | %-7s | %s\n", ts, lvl, msg);
        fflush(g_log);
        /* rotation: past LOG_MAX_BYTES, pvsapp.log becomes pvsapp.log.1 (replacing
         * the previous one) and a new pvsapp.log starts, so the log never takes
         * more than about twice LOG_MAX_BYTES however long the app runs */
        if (ftell(g_log) > LOG_MAX_BYTES) {
            char old[MAX_PATH + 4];
            snprintf(old, sizeof old, "%s.1", CFG.log_file);
            fclose(g_log);
            MoveFileExA(CFG.log_file, old, MOVEFILE_REPLACE_EXISTING);
            g_log = fopen(CFG.log_file, "a");
            if (g_log) { fprintf(g_log, "%s | INFO    | Log continued (the previous part is in %s)\n", ts, old); fflush(g_log); }
        }
    }
    LeaveCriticalSection(&g_log_lock);
}
#define LOG_INFO(...) logf_("INFO", __VA_ARGS__)
#define LOG_WARN(...) logf_("WARNING", __VA_ARGS__)
#define LOG_ERR(...) logf_("ERROR", __VA_ARGS__)

static void lib_log(pvs_log_level lvl, const char *logger, const char *msg, void *u)
{
    (void)u;
    /* the lazy-login retry is normal on every probe of absent devices */
    logf_(lvl >= PVS_LOG_ERROR ? "ERROR" : lvl >= PVS_LOG_WARNING ? "WARNING" : lvl >= PVS_LOG_INFO ? "INFO" : "DEBUG",
          "%s: %s", logger, msg);
}

/* ------------------------------------------------------------------ */
/* time helpers                                                       */
/* ------------------------------------------------------------------ */
/* datetime.now(timezone.utc).isoformat() -> 2026-08-31T20:38:17.418707+00:00 */
static void utc_now_iso(char *buf, size_t n)
{
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    ULARGE_INTEGER u = { .LowPart = ft.dwLowDateTime, .HighPart = ft.dwHighDateTime };
    unsigned long long us = u.QuadPart / 10 - 11644473600ULL * 1000000ULL;
    time_t s = (time_t)(us / 1000000ULL);
    struct tm tmv;
    gmtime_s(&tmv, &s);
    char b[32];
    strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%S", &tmv);
    snprintf(buf, n, "%s.%06llu+00:00", b, us % 1000000ULL);
}

static void iso_from_unix(int64_t t, char *buf, size_t n, int with_tz)
{
    time_t s = (time_t)t;
    struct tm tmv;
    gmtime_s(&tmv, &s);
    strftime(buf, n, with_tz ? "%Y-%m-%dT%H:%M:%S+00:00" : "%Y-%m-%dT%H:%M:%SZ", &tmv);
}

/* local time = UTC + offset (current offset, DST of today) */
static int64_t utc_offset_seconds(void)
{
    time_t now = time(NULL);
    struct tm lt, gt;
    localtime_s(&lt, &now);
    gmtime_s(&gt, &now);
    lt.tm_isdst = 0;
    gt.tm_isdst = 0;
    return (int64_t)difftime(mktime(&lt), mktime(&gt));
}

/* ------------------------------------------------------------------ */
/* global state                                                       */
/* ------------------------------------------------------------------ */
static pvs_t *g_pvs;
static pvs_websocket *g_ws;
static sqlite3 *g_dbw, *g_dbr;
static CRITICAL_SECTION g_dbw_lock, g_dbr_lock, g_state_lock;

typedef struct {
    int     have;
    char    updated_at[40];
    int64_t polled_at;      /* time() of the newest poll */
    int     features;
    pvs_gateway_t gateway;
    pvs_inverter_t inverters[64]; int inv_index[64]; size_t n_inverters;
    pvs_meter_t meters[16]; size_t n_meters;
    pvs_ess_t ess[8]; size_t n_ess;
    pvs_transfer_switch_t ts[8]; size_t n_ts;
    char    last_error[512];
    char    last_error_at[40];
    long    polls, poll_errors, live_rows, inverter_rows, meter_rows;
    char    serial[64], ssid[64], lmac[64];
    /* legacy device list (libpvs extension): every commissioned inverter */
    struct { char serial[PVS_STR], state[32], panel[PVS_STR], sw[PVS_STR]; int has_data; int64_t data_time; double lte; } reg[64];
    size_t  n_reg;
    char    reg_updated_at[48];
    char    reg_error[256];
    /* eMMC life estimate (/sys/pvs/flashwear_type_b), read hourly */
    int     fw_have, fw_level;
    char    fw_raw[16], fw_since[48], fw_checked_at[48];
} app_state;
static app_state S;

/* last measurement time stored per serial (dedupe rows) */
typedef struct { char sn[PVS_STR]; int64_t t; } seen_t;
static seen_t g_seen[128];
static size_t g_n_seen;

static int db_has_measurement(const char *table, const char *sn, int64_t t);

/* `table` (inverter_data / meter_data, or NULL): on the first sighting of a
 * serial since startup, ask the database too, so restarting pvsapp does not
 * store the PVS's current measurement a second time. Caller holds g_dbw_lock. */
static int already_stored(const char *sn, int64_t t, const char *table)
{
    for (size_t i = 0; i < g_n_seen; i++)
        if (!strcmp(g_seen[i].sn, sn)) {
            if (g_seen[i].t == t) return 1;
            g_seen[i].t = t;
            return 0;
        }
    if (g_n_seen < 128) { snprintf(g_seen[g_n_seen].sn, PVS_STR, "%s", sn); g_seen[g_n_seen++].t = t; }
    return table ? db_has_measurement(table, sn, t) : 0;
}

/* ------------------------------------------------------------------ */
/* database                                                           */
/* ------------------------------------------------------------------ */
static int db_exec(sqlite3 *db, const char *sql)
{
    char *err = NULL;
    if (SQ.exec(db, sql, NULL, NULL, &err) != SQLITE_OK) {
        LOG_ERR("SQL error: %s (%.120s)", err ? err : "?", sql);
        SQ.free(err);
        return -1;
    }
    return 0;
}

static const char *SCHEMA =
    /* --- tables written by the original pvs_collector.py (unchanged) --- */
    "CREATE TABLE IF NOT EXISTS live_data (id INTEGER PRIMARY KEY AUTOINCREMENT, received_at TEXT NOT NULL,"
    " pvs_time TEXT, pvs_timestamp INTEGER, pv_p REAL, pv_en REAL, net_p REAL, net_en REAL,"
    " site_load_p REAL, site_load_en REAL);"
    "CREATE TABLE IF NOT EXISTS inverter_data (id INTEGER PRIMARY KEY AUTOINCREMENT, received_at TEXT NOT NULL,"
    " inverter_index INTEGER NOT NULL, serial_number TEXT, freq_hz REAL, current_3ph_a REAL, current_mppt1_a REAL,"
    " lifetime_energy_kwh REAL, measurement_time TEXT, power_3ph_kw REAL, power_mppt1_kw REAL, model TEXT,"
    " heatsink_temp_c REAL, voltage_mppt1_v REAL, voltage_ln_3ph_avg_v REAL);"
    "CREATE INDEX IF NOT EXISTS idx_live_timestamp ON live_data(pvs_timestamp);"
    "CREATE INDEX IF NOT EXISTS idx_live_received ON live_data(received_at);"
    "CREATE INDEX IF NOT EXISTS idx_inverter_received ON inverter_data(received_at);"
    "CREATE INDEX IF NOT EXISTS idx_inverter_index ON inverter_data(inverter_index);"
    /* --- new tables --- */
    "CREATE INDEX IF NOT EXISTS idx_inverter_serial_time ON inverter_data(serial_number, measurement_time);"
    "CREATE TABLE IF NOT EXISTS meter_data (id INTEGER PRIMARY KEY AUTOINCREMENT, received_at TEXT NOT NULL,"
    " meter_index INTEGER, serial_number TEXT, model TEXT, measurement_time TEXT, power_kw REAL, p1_kw REAL,"
    " p2_kw REAL, q_kvar REAL, s_kva REAL, power_factor REAL, freq_hz REAL, v12_v REAL, v1n_v REAL, v2n_v REAL,"
    " i1_a REAL, i2_a REAL, net_lte_kwh REAL, pos_lte_kwh REAL, neg_lte_kwh REAL, ct_scale_factor REAL);"
    "CREATE INDEX IF NOT EXISTS idx_meter_received ON meter_data(received_at);"
    "CREATE INDEX IF NOT EXISTS idx_meter_serial_time ON meter_data(serial_number, measurement_time);"
    "CREATE TABLE IF NOT EXISTS gateway_data (id INTEGER PRIMARY KEY AUTOINCREMENT, received_at TEXT NOT NULL,"
    " uptime_s REAL, ram_usage_pct INTEGER, flash_usage_pct INTEGER, cpu_usage_pct INTEGER, software_version TEXT);"
    "CREATE TABLE IF NOT EXISTS device_raw (id INTEGER PRIMARY KEY AUTOINCREMENT, received_at TEXT NOT NULL,"
    " device_class TEXT, device_index INTEGER, serial_number TEXT, vars_json TEXT);"
    /* device list (dl_cgi): latest view per device + log of state changes */
    "CREATE TABLE IF NOT EXISTS pvs_device_list (serial_number TEXT PRIMARY KEY, device_type TEXT, model TEXT,"
    " panel_model TEXT, state TEXT, has_data INTEGER, last_data_time TEXT, lifetime_kwh REAL,"
    " first_listed TEXT, last_listed TEXT, fields_json TEXT);"
    "CREATE TABLE IF NOT EXISTS device_state_log (id INTEGER PRIMARY KEY AUTOINCREMENT, received_at TEXT NOT NULL,"
    " serial_number TEXT, device_type TEXT, state TEXT, has_data INTEGER, last_data_time TEXT);"
    /* the PVS data logger's own counters (from its entry in the device list),
     * stored each time the PVS refreshes them: comm errors rising in daylight
     * = the PVS is polling inverters that don't answer */
    "CREATE TABLE IF NOT EXISTS datalogger_stats (id INTEGER PRIMARY KEY AUTOINCREMENT, received_at TEXT NOT NULL,"
    " pvs_datatime TEXT UNIQUE, dl_uptime INTEGER, dl_comm_err INTEGER, dl_err_count INTEGER, dl_skipped_scans INTEGER,"
    " dl_scan_time INTEGER, dl_untransmitted INTEGER, working_inverters INTEGER, silent_inverters INTEGER);"
    "CREATE TABLE IF NOT EXISTS panel_registry (serial_number TEXT PRIMARY KEY, model TEXT,"
    " first_seen TEXT, last_seen TEXT, last_index INTEGER, last_lifetime_kwh REAL);"
    /* every PVS index position each panel has appeared at; lets the diagnostics
     * page count them without scanning all of inverter_data */
    "CREATE TABLE IF NOT EXISTS panel_indexes (serial_number TEXT NOT NULL, inverter_index INTEGER NOT NULL,"
    " PRIMARY KEY(serial_number, inverter_index)) WITHOUT ROWID;"
    /* small key/value store for the app's own bookkeeping (e.g. how far live_data is compacted) */
    "CREATE TABLE IF NOT EXISTS app_meta (key TEXT PRIMARY KEY, value TEXT);"
    /* the PVS's flash (eMMC) wear estimate: one row each time the level changes */
    "CREATE TABLE IF NOT EXISTS flash_wear (id INTEGER PRIMARY KEY AUTOINCREMENT, received_at TEXT NOT NULL,"
    " raw_value TEXT, level INTEGER);"
    /* monthly totals imported from CSV files (history_dir, Settings or the dashboard, pvsapp_history.inc); 'month' is
     * local YYYY-MM, grid_kwh is net (negative = sent to the grid), NULL = no data */
    "CREATE TABLE IF NOT EXISTS monthly_history (month TEXT PRIMARY KEY, solar_kwh REAL, consumption_kwh REAL,"
    " grid_kwh REAL, source TEXT, imported_at TEXT);"
    /* this app's own energy per local day, month and year (energy_thread): from the
     * meters' lifetime counters, last reading minus first reading in the period;
     * grid = home - solar (negative = sent to the grid); first_ts/last_ts = the
     * readings used (UTC seconds), which show how much of the period was covered */
    "CREATE TABLE IF NOT EXISTS energy_daily (day TEXT PRIMARY KEY, solar_kwh REAL, home_kwh REAL, grid_kwh REAL,"
    " first_ts INTEGER, last_ts INTEGER, updated_at TEXT);"
    "CREATE TABLE IF NOT EXISTS energy_monthly (month TEXT PRIMARY KEY, solar_kwh REAL, home_kwh REAL, grid_kwh REAL,"
    " first_ts INTEGER, last_ts INTEGER, updated_at TEXT);"
    "CREATE TABLE IF NOT EXISTS energy_yearly (year TEXT PRIMARY KEY, solar_kwh REAL, home_kwh REAL, grid_kwh REAL,"
    " first_ts INTEGER, last_ts INTEGER, updated_at TEXT);"
    /* each panel's energy per local day (pvsapp_panels.inc): what the dashboard's daily panel
     * figures and health trend read, instead of going through every panel report */
    "CREATE TABLE IF NOT EXISTS panel_daily (day TEXT NOT NULL, serial_number TEXT NOT NULL, kwh REAL,"
    " lifetime_kwh REAL, PRIMARY KEY(day, serial_number)) WITHOUT ROWID;";

/* SQLite takes file names in UTF-8, but this app's paths come from Windows' "A" functions,
 * in the ANSI code page: a folder such as "Área de Trabalho" (Desktop in Portuguese) or
 * "Données" would not open. Converted here, just for SQLite. */
static void db_path_utf8(const char *ansi, char *out, size_t n)
{
    wchar_t w[MAX_PATH * 2];
    if (!MultiByteToWideChar(CP_ACP, 0, ansi, -1, w, MAX_PATH * 2)
        || !WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, NULL, NULL))
        snprintf(out, n, "%s", ansi);
}

static int db_open(void)
{
    char where[MAX_PATH + 64], db_utf8[MAX_PATH * 3];
    db_path_utf8(CFG.database, db_utf8, sizeof db_utf8);
    if (sqlite_dyn_load(where, sizeof where)) { LOG_ERR("cannot load winsqlite3.dll or sqlite3.dll"); return -1; }
    LOG_INFO("SQLite: %s", where);
    if (SQ.open_v2(db_utf8, &g_dbw, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL)) {
        LOG_ERR("cannot open %s: %s", CFG.database, g_dbw ? SQ.errmsg(g_dbw) : "?");
        return -1;
    }
    SQ.busy_timeout(g_dbw, 5000);
    db_exec(g_dbw, "PRAGMA journal_mode=WAL");
    LOG_INFO("Preparing schema (first run on a large database can take a minute while an index is built)...");
    if (db_exec(g_dbw, SCHEMA)) return -1;
    /* seed the panel registry from history (cheap after the first run) */
    db_exec(g_dbw,
            "INSERT OR IGNORE INTO panel_registry(serial_number, model, first_seen, last_seen, last_index, last_lifetime_kwh)"
            " SELECT serial_number, max(model), min(received_at), max(received_at), NULL, max(lifetime_energy_kwh)"
            " FROM inverter_data WHERE serial_number IS NOT NULL GROUP BY serial_number");
    /* catch up panel_indexes with history, including rows written by the old
     * Python collector (about a second on a large database, once per start) */
    db_exec(g_dbw,
            "INSERT OR IGNORE INTO panel_indexes(serial_number, inverter_index)"
            " SELECT DISTINCT serial_number, inverter_index FROM inverter_data WHERE serial_number IS NOT NULL");
    if (SQ.open_v2(db_utf8, &g_dbr, SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, NULL)) return -1;
    SQ.busy_timeout(g_dbr, 5000);
    db_exec(g_dbw, "BEGIN");
    return 0;
}

static void bind_d(sqlite3_stmt *st, int i, double v);
static void bind_s(sqlite3_stmt *st, int i, const char *s);
static sqlite3_stmt *prep(sqlite3 *db, const char *sql);

static void bind_d(sqlite3_stmt *st, int i, double v)
{
    if (PVS_IS_NONE(v)) SQ.bind_null(st, i);
    else SQ.bind_double(st, i, v);
}
static void bind_s(sqlite3_stmt *st, int i, const char *s)
{
    if (s) SQ.bind_text(st, i, s, -1, SQLITE_TRANSIENT);
    else SQ.bind_null(st, i);
}

static void step_done(sqlite3_stmt *st)
{
    if (SQ.step(st) != SQLITE_DONE) LOG_ERR("insert failed: %s", SQ.errmsg(g_dbw));
    SQ.finalize(st);
}

static sqlite3_stmt *prep(sqlite3 *db, const char *sql)
{
    sqlite3_stmt *st = NULL;
    if (SQ.prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) { LOG_ERR("prepare: %s", SQ.errmsg(db)); return NULL; }
    return st;
}

/* is a row for this serial + measurement time already in `table`? */
static int db_has_measurement(const char *table, const char *sn, int64_t t)
{
    char sql[160], mt[32];
    snprintf(sql, sizeof sql, "SELECT 1 FROM %s WHERE serial_number = ?1 AND measurement_time = ?2 LIMIT 1", table);
    iso_from_unix(t, mt, sizeof mt, 0);
    sqlite3_stmt *st = prep(g_dbw, sql);
    if (!st) return 0;
    bind_s(st, 1, sn); bind_s(st, 2, mt);
    int found = SQ.step(st) == SQLITE_ROW;
    SQ.finalize(st);
    return found;
}

/* ------------------------------------------------------------------ */
/* websocket -> live_data                                             */
/* ------------------------------------------------------------------ */
static void live_store(const pvs_live_data_t *reading);

static void on_live(const char *const *changed, size_t n, void *u)
{
    (void)changed; (void)n; (void)u;
    pvs_live_data_t ld;
    if (pvs_ws_live_data(g_ws, &ld)) live_store(&ld);
}

/* one live reading -> live_data: from the live stream, or polled when the PVS won't stream
 * (src/pvsapp_livepoll.inc) */
static void live_store(const pvs_live_data_t *reading)
{
    const pvs_live_data_t ld = *reading;
    char received[48], pvs_time[40];
    utc_now_iso(received, sizeof received);
    if (ld.has_time) iso_from_unix(ld.time, pvs_time, sizeof pvs_time, 1);
    EnterCriticalSection(&g_dbw_lock);
    sqlite3_stmt *st = prep(g_dbw, "INSERT INTO live_data(received_at,pvs_time,pvs_timestamp,pv_p,pv_en,net_p,net_en,"
                                   "site_load_p,site_load_en) VALUES(?,?,?,?,?,?,?,?,?)");
    if (st) {
        bind_s(st, 1, received);
        bind_s(st, 2, ld.has_time ? pvs_time : NULL);
        if (ld.has_time) SQ.bind_int64(st, 3, ld.time); else SQ.bind_null(st, 3);
        bind_d(st, 4, ld.pv_p); bind_d(st, 5, ld.pv_en);
        bind_d(st, 6, ld.net_p); bind_d(st, 7, ld.net_en);
        bind_d(st, 8, ld.site_load_p); bind_d(st, 9, ld.site_load_en);
        step_done(st);
        S.live_rows++;
    }
    LeaveCriticalSection(&g_dbw_lock);
}

static void on_ws_state(pvs_conn_state s, void *u) { (void)u; LOG_INFO("Live websocket %s", pvs_conn_state_str(s)); }

/* ------------------------------------------------------------------ */
/* poller                                                             */
/* ------------------------------------------------------------------ */
static void vars_to_json(sb *b, const pvs_vars *v)
{
    sb_puts(b, "{");
    for (size_t i = 0; i < v->count; i++) {
        if (i) sb_puts(b, ",");
        sb_json_str(b, v->items[i].name);
        sb_puts(b, ":");
        sb_json_str(b, v->items[i].value);
    }
    sb_puts(b, "}");
}

static void store_poll(const pvs_data_t *d)
{
    char received[48], mt[32];
    utc_now_iso(received, sizeof received);
    const pvs_raw_entry *raw_inv = pvs_data_raw_get(d, PVS_VARS_MATCH_INVERTERS);
    static int64_t last_gw;

    EnterCriticalSection(&g_dbw_lock);
    for (size_t i = 0; i < d->n_inverters; i++) {
        const pvs_inverter_t *v = &d->inverters[i];
        int idx = (int)i;
        if (raw_inv)
            for (size_t k = 0; k < raw_inv->count; k++)
                if (!strcmp(pvs_str_var(&raw_inv->items[k], "sn", ""), v->serial_number)) idx = raw_inv->indexes[k];
        sqlite3_stmt *st = prep(g_dbw, "INSERT INTO panel_registry(serial_number,model,first_seen,last_seen,last_index,last_lifetime_kwh)"
                                       " VALUES(?1,?2,?3,?3,?4,?5) ON CONFLICT(serial_number) DO UPDATE SET"
                                       " last_seen=?3, last_index=?4, last_lifetime_kwh=?5, model=?2");
        if (st) {
            bind_s(st, 1, v->serial_number); bind_s(st, 2, v->model); bind_s(st, 3, received);
            SQ.bind_int64(st, 4, idx); bind_d(st, 5, v->lte_kwh);
            step_done(st);
        }
        if (already_stored(v->serial_number, v->last_report_date, "inverter_data")) continue;
        iso_from_unix(v->last_report_date, mt, sizeof mt, 0);
        st = prep(g_dbw, "INSERT INTO inverter_data(received_at,inverter_index,serial_number,freq_hz,current_3ph_a,"
                         "current_mppt1_a,lifetime_energy_kwh,measurement_time,power_3ph_kw,power_mppt1_kw,model,"
                         "heatsink_temp_c,voltage_mppt1_v,voltage_ln_3ph_avg_v) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
        if (!st) continue;
        bind_s(st, 1, received); SQ.bind_int64(st, 2, idx); bind_s(st, 3, v->serial_number);
        bind_d(st, 4, v->last_report_frequency_hz); bind_d(st, 5, v->last_report_current_a);
        bind_d(st, 6, v->last_mppt_current_a); bind_d(st, 7, v->lte_kwh); bind_s(st, 8, mt);
        bind_d(st, 9, v->last_report_kw); bind_d(st, 10, v->last_mppt_power_kw); bind_s(st, 11, v->model);
        bind_d(st, 12, v->last_report_temperature_c); bind_d(st, 13, v->last_mppt_voltage_v);
        bind_d(st, 14, v->last_report_voltage_v);
        step_done(st);
        S.inverter_rows++;
        /* keep panel_indexes in step with inverter_data */
        st = prep(g_dbw, "INSERT OR IGNORE INTO panel_indexes(serial_number, inverter_index) VALUES(?1, ?2)");
        if (st) { bind_s(st, 1, v->serial_number); SQ.bind_int64(st, 2, idx); step_done(st); }
    }
    for (size_t i = 0; i < d->n_meters; i++) {
        const pvs_meter_t *m = &d->meters[i];
        if (already_stored(m->serial_number, m->last_report_date, "meter_data")) continue;
        iso_from_unix(m->last_report_date, mt, sizeof mt, 0);
        sqlite3_stmt *st = prep(g_dbw, "INSERT INTO meter_data(received_at,meter_index,serial_number,model,measurement_time,"
                                       "power_kw,p1_kw,p2_kw,q_kvar,s_kva,power_factor,freq_hz,v12_v,v1n_v,v2n_v,i1_a,i2_a,"
                                       "net_lte_kwh,pos_lte_kwh,neg_lte_kwh,ct_scale_factor)"
                                       " VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
        if (!st) continue;
        bind_s(st, 1, received); SQ.bind_int64(st, 2, (int64_t)i); bind_s(st, 3, m->serial_number);
        bind_s(st, 4, m->model); bind_s(st, 5, mt);
        double vals[] = { m->power_3ph_kw, m->p1_kw, m->p2_kw, m->q3phsum_kvar, m->s3phsum_kva, m->tot_pf_ratio,
                          m->freq_hz, m->v12_v, m->v1n_v, m->v2n_v, m->i1_a, m->i2_a, m->net_lte_kwh,
                          m->pos_lte_kwh, m->neg_lte_kwh, m->ct_scale_factor };
        for (int k = 0; k < 16; k++) bind_d(st, 6 + k, vals[k]);
        step_done(st);
        S.meter_rows++;
    }
    /* ESS and transfer switch: keep every variable as JSON */
    const char *classes[2] = { PVS_VARS_MATCH_ESS, PVS_VARS_MATCH_TRANSFER_SWITCH };
    for (int c = 0; c < 2; c++) {
        const pvs_raw_entry *r = pvs_data_raw_get(d, classes[c]);
        for (size_t k = 0; r && k < r->count; k++) {
            int64_t t;
            const char *sn = pvs_str_var(&r->items[k], "sn", "");
            if (pvs_parse_iso_utc(pvs_str_var(&r->items[k], "msmtEps", ""), &t)) t = 0;
            if (already_stored(sn, t, NULL)) continue;
            sb js; sb_init(&js); vars_to_json(&js, &r->items[k]);
            sqlite3_stmt *st = prep(g_dbw, "INSERT INTO device_raw(received_at,device_class,device_index,serial_number,vars_json) VALUES(?,?,?,?,?)");
            if (st) {
                bind_s(st, 1, received); bind_s(st, 2, classes[c]); SQ.bind_int64(st, 3, r->indexes[k]);
                bind_s(st, 4, sn); bind_s(st, 5, js.s);
                step_done(st);
            }
            sb_free(&js);
        }
    }
    if (d->has_gateway && time(NULL) - last_gw >= 300) {
        last_gw = time(NULL);
        sqlite3_stmt *st = prep(g_dbw, "INSERT INTO gateway_data(received_at,uptime_s,ram_usage_pct,flash_usage_pct,cpu_usage_pct,software_version) VALUES(?,?,?,?,?,?)");
        if (st) {
            bind_s(st, 1, received); bind_d(st, 2, d->gateway.uptime_s);
            SQ.bind_int64(st, 3, d->gateway.ram_usage_percent); SQ.bind_int64(st, 4, d->gateway.flash_usage_percent);
            SQ.bind_int64(st, 5, d->gateway.cpu_usage_percent); bind_s(st, 6, d->gateway.software_version);
            step_done(st);
        }
    }
    LeaveCriticalSection(&g_dbw_lock);

    /* snapshot for the API */
    EnterCriticalSection(&g_state_lock);
    S.have = 1;
    S.polled_at = (int64_t)time(NULL);
    snprintf(S.updated_at, sizeof S.updated_at, "%s", received);
    S.features = pvs_supported_features(g_pvs);
    if (d->has_gateway) S.gateway = d->gateway;
    S.n_inverters = d->n_inverters < 64 ? d->n_inverters : 64;
    for (size_t i = 0; i < S.n_inverters; i++) {
        S.inverters[i] = d->inverters[i];
        S.inv_index[i] = -1;
        for (size_t k = 0; raw_inv && k < raw_inv->count; k++)
            if (!strcmp(pvs_str_var(&raw_inv->items[k], "sn", ""), d->inverters[i].serial_number)) S.inv_index[i] = raw_inv->indexes[k];
    }
    S.n_meters = d->n_meters < 16 ? d->n_meters : 16;
    memcpy(S.meters, d->meters, S.n_meters * sizeof S.meters[0]);
    S.n_ess = d->n_ess < 8 ? d->n_ess : 8;
    memcpy(S.ess, d->ess, S.n_ess * sizeof S.ess[0]);
    S.n_ts = d->n_transfer_switches < 8 ? d->n_transfer_switches : 8;
    memcpy(S.ts, d->transfer_switches, S.n_ts * sizeof S.ts[0]);
    S.polls++;
    LeaveCriticalSection(&g_state_lock);
}

/* the PVS's address may change: src/pvsapp_refind.inc, included further down */
static void refind_ok(void);
static int refind_failed(void);

static DWORD WINAPI poll_thread(LPVOID u)
{
    (void)u;
    for (;;) {
        const pvs_data_t *d = NULL;
        pvs_err e = pvs_update(g_pvs, &d);
        if (e == PVS_OK) {
            store_poll(d);
            refind_ok();
            if (S.polls == 1 || S.polls % 30 == 0)
                LOG_INFO("Poll #%ld: %zu inverters, %zu meters, %zu ESS, %zu transfer switches", S.polls,
                         d->n_inverters, d->n_meters, d->n_ess, d->n_transfer_switches);
        } else {
            EnterCriticalSection(&g_state_lock);
            S.poll_errors++;
            snprintf(S.last_error, sizeof S.last_error, "%s: %s", pvs_err_name(e), pvs_last_error());
            utc_now_iso(S.last_error_at, sizeof S.last_error_at);
            LeaveCriticalSection(&g_state_lock);
            LOG_ERR("Poll failed: %s", S.last_error);
            refind_failed();         /* the PVS may have a new address */
        }
        Sleep((DWORD)CFG.poll_interval * 1000);
    }
    return 0;
}

/* The PVS's eMMC reports its used life in 10 % steps (/sys/pvs/flashwear_type_b):
 * 0x01 = 0-10 %, ..., 0x0A = 90-100 %, 0x0B = past its rated life, 0 = not
 * reported. It moves maybe once a year, so it is read hourly and a row is stored
 * only when the level changes. */
static void check_flash_wear(void)
{
    char *raw = NULL, now[48], since[48] = "";
    utc_now_iso(now, sizeof now);
    pvs_err e = pvs_get_varserver_var(g_pvs, "/sys/pvs/flashwear_type_b", &raw);
    char *end = raw;
    long level = e ? -1 : strtol(raw, &end, 0);
    if (e || end == raw) {
        static int warned;
        if (!warned) {
            if (e) LOG_WARN("Flash wear not available: %s: %s", pvs_err_name(e), pvs_last_error());
            else LOG_WARN("Flash wear not available: unexpected value '%s'", raw);
            warned = 1;
        }
        free(raw);
        return;
    }
    EnterCriticalSection(&g_dbw_lock);
    long last = -2;
    sqlite3_stmt *q = prep(g_dbw, "SELECT level, received_at FROM flash_wear ORDER BY id DESC LIMIT 1");
    if (q) {
        if (SQ.step(q) == SQLITE_ROW) {
            last = (long)SQ.column_int64(q, 0);
            const char *t = (const char *)SQ.column_text(q, 1);
            snprintf(since, sizeof since, "%s", t ? t : "");
        }
        SQ.finalize(q);
    }
    if (last != level) {
        sqlite3_stmt *st = prep(g_dbw, "INSERT INTO flash_wear(received_at,raw_value,level) VALUES(?,?,?)");
        if (st) { bind_s(st, 1, now); bind_s(st, 2, raw); SQ.bind_int64(st, 3, level); step_done(st); }
        snprintf(since, sizeof since, "%s", now);
        LOG_INFO("PVS flash wear: %s (level %ld)", raw, level);
    }
    LeaveCriticalSection(&g_dbw_lock);
    EnterCriticalSection(&g_state_lock);
    S.fw_have = 1; S.fw_level = (int)level;
    snprintf(S.fw_raw, sizeof S.fw_raw, "%s", raw);
    snprintf(S.fw_since, sizeof S.fw_since, "%s", since);
    snprintf(S.fw_checked_at, sizeof S.fw_checked_at, "%s", now);
    LeaveCriticalSection(&g_state_lock);
    free(raw);
}

/* every 60 s: legacy device list -> state + pvs_device_list + device_state_log;
 * every hour: flash wear */
static DWORD WINAPI devices_thread(LPVOID u)
{
    (void)u;
    time_t last_fw = 0;
    for (;;) {
        if (!last_fw || time(NULL) - last_fw >= 3600) { last_fw = time(NULL); check_flash_wear(); }
        pvs_device_list l;
        pvs_err e = pvs_get_device_list(g_pvs, &l);
        char received[48];
        utc_now_iso(received, sizeof received);
        if (e) {
            EnterCriticalSection(&g_state_lock);
            snprintf(S.reg_error, sizeof S.reg_error, "%s: %s", pvs_err_name(e), pvs_last_error());
            LeaveCriticalSection(&g_state_lock);
            LOG_WARN("Device list failed: %s", S.reg_error);
            Sleep(60000);
            continue;
        }
        size_t n_inv = 0, n_silent = 0;
        EnterCriticalSection(&g_dbw_lock);
        for (size_t i = 0; i < l.count; i++) {
            const pvs_device_t *d = &l.items[i];
            char dt[32] = "";
            if (d->has_data) iso_from_unix(d->data_time, dt, sizeof dt, 0);
            sb js; sb_init(&js); vars_to_json(&js, &d->fields);
            /* log a row whenever state or has_data changes */
            int changed = 1;
            sqlite3_stmt *q = prep(g_dbw, "SELECT state, has_data FROM pvs_device_list WHERE serial_number = ?1");
            if (q) {
                bind_s(q, 1, d->serial);
                if (SQ.step(q) == SQLITE_ROW) {
                    const char *old = (const char *)SQ.column_text(q, 0);
                    changed = strcmp(old ? old : "", d->state) || SQ.column_int64(q, 1) != d->has_data;
                }
                SQ.finalize(q);
            }
            if (changed) {
                sqlite3_stmt *st = prep(g_dbw, "INSERT INTO device_state_log(received_at,serial_number,device_type,state,has_data,last_data_time) VALUES(?,?,?,?,?,?)");
                if (st) {
                    bind_s(st, 1, received); bind_s(st, 2, d->serial); bind_s(st, 3, d->device_type); bind_s(st, 4, d->state);
                    SQ.bind_int64(st, 5, d->has_data); bind_s(st, 6, d->has_data ? dt : NULL);
                    step_done(st);
                }
            }
            sqlite3_stmt *st = prep(g_dbw, "INSERT INTO pvs_device_list(serial_number,device_type,model,panel_model,state,has_data,"
                                           "last_data_time,lifetime_kwh,first_listed,last_listed,fields_json) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?9,?10)"
                                           " ON CONFLICT(serial_number) DO UPDATE SET device_type=?2, model=?3, panel_model=?4, state=?5,"
                                           " has_data=?6, last_data_time=coalesce(?7, last_data_time), lifetime_kwh=coalesce(?8, lifetime_kwh),"
                                           " last_listed=?9, fields_json=?10");
            if (st) {
                bind_s(st, 1, d->serial); bind_s(st, 2, d->device_type); bind_s(st, 3, d->model); bind_s(st, 4, d->panel);
                bind_s(st, 5, d->state); SQ.bind_int64(st, 6, d->has_data); bind_s(st, 7, d->has_data ? dt : NULL);
                bind_d(st, 8, d->lifetime_kwh); bind_s(st, 9, received); bind_s(st, 10, js.s);
                step_done(st);
            }
            sb_free(&js);
        }
        /* data logger counters (INSERT OR IGNORE: one row per PVS refresh) */
        {
            int working = 0, silent = 0;
            const pvs_device_t *pv = NULL;
            for (size_t i = 0; i < l.count; i++) {
                if (!strcmp(l.items[i].device_type, "PVS")) pv = &l.items[i];
                if (!strcmp(l.items[i].device_type, "Inverter")) {
                    if (!strcmp(l.items[i].state, "working")) working++;
                    if (!l.items[i].has_data) silent++;
                }
            }
            if (pv) {
                char pdt[32] = "";
                if (pv->has_data) iso_from_unix(pv->data_time, pdt, sizeof pdt, 0);
                sqlite3_stmt *st = prep(g_dbw, "INSERT OR IGNORE INTO datalogger_stats(received_at,pvs_datatime,dl_uptime,dl_comm_err,"
                                               "dl_err_count,dl_skipped_scans,dl_scan_time,dl_untransmitted,working_inverters,silent_inverters)"
                                               " VALUES(?,?,?,?,?,?,?,?,?,?)");
                if (st) {
                    bind_s(st, 1, received); bind_s(st, 2, pdt[0] ? pdt : received);
                    const char *keys[] = { "dl_uptime", "dl_comm_err", "dl_err_count", "dl_skipped_scans", "dl_scan_time", "dl_untransmitted" };
                    for (int k = 0; k < 6; k++) SQ.bind_int64(st, 3 + k, pvs_int_var(&pv->fields, keys[k], -1));
                    SQ.bind_int64(st, 9, working); SQ.bind_int64(st, 10, silent);
                    step_done(st);
                }
            }
        }
        LeaveCriticalSection(&g_dbw_lock);

        EnterCriticalSection(&g_state_lock);
        S.n_reg = 0;
        for (size_t i = 0; i < l.count && S.n_reg < 64; i++) {
            const pvs_device_t *d = &l.items[i];
            if (strcmp(d->device_type, "Inverter")) continue;
            n_inv++;
            if (!d->has_data) n_silent++;
            snprintf(S.reg[S.n_reg].serial, PVS_STR, "%s", d->serial);
            snprintf(S.reg[S.n_reg].state, 32, "%s", d->state);
            snprintf(S.reg[S.n_reg].panel, PVS_STR, "%s", d->panel);
            snprintf(S.reg[S.n_reg].sw, PVS_STR, "%s", d->sw_version);
            S.reg[S.n_reg].has_data = d->has_data;
            S.reg[S.n_reg].data_time = d->data_time;
            S.reg[S.n_reg].lte = d->lifetime_kwh;
            S.n_reg++;
        }
        snprintf(S.reg_updated_at, sizeof S.reg_updated_at, "%s", received);
        S.reg_error[0] = 0;
        LeaveCriticalSection(&g_state_lock);
        static int first = 1;
        if (first) {
            LOG_INFO("Device list: %zu inverters registered in the PVS, %zu have no data since the PVS started", n_inv, n_silent);
            first = 0;
        }
        pvs_device_list_free(&l);
        Sleep(60000);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* crashes and unexpected stops                                       */
/* ------------------------------------------------------------------ */
/* app_meta values on the write connection (caller holds g_dbw_lock, or no other thread runs yet) */
static void meta_set(const char *key, const char *val)
{
    sqlite3_stmt *st = prep(g_dbw, "INSERT INTO app_meta(key, value) VALUES(?1, ?2)"
                                   " ON CONFLICT(key) DO UPDATE SET value = excluded.value");
    if (!st) return;
    bind_s(st, 1, key);
    bind_s(st, 2, val);
    step_done(st);
}
static void meta_get(const char *key, char *out, size_t n)
{
    out[0] = 0;
    sqlite3_stmt *st = prep(g_dbw, "SELECT value FROM app_meta WHERE key = ?1");
    if (!st) return;
    bind_s(st, 1, key);
    if (SQ.step(st) == SQLITE_ROW && SQ.column_type(st, 0) != SQLITE_NULL)
        snprintf(out, n, "%s", (const char *)SQ.column_text(st, 0));
    SQ.finalize(st);
}
static void mark_alive(void)                      /* every commit: last sign of life */
{
    char t[24];
    snprintf(t, sizeof t, "%lld", (long long)time(NULL));
    meta_set("alive_at", t);
}

/* Append straight to the log file, without locks or the C runtime's buffers: used
 * while crashing, when another thread may hold the log lock. */
static void raw_log(const char *line)
{
    HANDLE h = CreateFileA(CFG.log_file, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD n;
    WriteFile(h, line, (DWORD)strlen(line), &n, NULL);
    CloseHandle(h);
}

/* Last chance when a thread crashes: write the cause (exception code, module and
 * offset of the faulting code) to the log, and a small crash dump next to the log
 * file (pvsapp-crash-<date>-<time>.dmp) for debugging. Then the process ends. */
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
    static volatile LONG once;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_EXECUTE_HANDLER;
    SYSTEMTIME st;
    GetLocalTime(&st);
    void *addr = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionAddress : NULL;
    DWORD code = ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 0;
    char mod[MAX_PATH] = "?";
    HMODULE hm = NULL;
    if (addr && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCSTR)addr, &hm))
        GetModuleFileNameA(hm, mod, sizeof mod);
    const char *base = strrchr(mod, '\\') ? strrchr(mod, '\\') + 1 : mod;

    char dump[MAX_PATH + 64];
    snprintf(dump, sizeof dump, "%s", CFG.log_file);
    char *sl = strrchr(dump, '\\');
    snprintf(sl ? sl + 1 : dump, sizeof dump - (sl ? (size_t)(sl + 1 - dump) : 0),
             "pvsapp-crash-%04d%02d%02d-%02d%02d%02d.dmp", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    int dumped = 0;
    HMODULE dbg = LoadLibraryA("dbghelp.dll");
    typedef BOOL(WINAPI * mdwd_fn)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                   PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
    mdwd_fn mdwd = dbg ? (mdwd_fn)(void *)GetProcAddress(dbg, "MiniDumpWriteDump") : NULL;
    if (mdwd) {
        HANDLE f = CreateFileA(dump, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION mei = { GetCurrentThreadId(), ep, FALSE };
            dumped = mdwd(GetCurrentProcess(), GetCurrentProcessId(), f,
                          (MINIDUMP_TYPE)(MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory),
                          ep ? &mei : NULL, NULL, NULL);
            CloseHandle(f);
            if (!dumped) DeleteFileA(dump);
        }
    }
    char line[MAX_PATH * 2 + 256];
    snprintf(line, sizeof line,
             "%04d-%02d-%02d %02d:%02d:%02d | ERROR   | CRASH: exception 0x%08lX at %s+0x%llX (thread %lu). pvsapp stopped.%s%s\n",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, (unsigned long)code, base,
             (unsigned long long)((char *)addr - (char *)hm), (unsigned long)GetCurrentThreadId(),
             dumped ? " Crash dump: " : "", dumped ? dump : "");
    raw_log(line);
    return EXCEPTION_EXECUTE_HANDLER;            /* end the process */
}

/* abort() (for example from a failed assertion in the C runtime) */
static void on_abort(int sig)
{
    (void)sig;
    SYSTEMTIME st;
    GetLocalTime(&st);
    char line[160];
    snprintf(line, sizeof line, "%04d-%02d-%02d %02d:%02d:%02d | ERROR   | CRASH: abort() was called. pvsapp stopped.\n",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    raw_log(line);
}

/* --test-crash: crash on purpose after 5 s, to check the crash logging */
static DWORD WINAPI test_crash_thread(LPVOID u)
{
    (void)u;
    Sleep(5000);
    LOG_WARN("--test-crash: crashing on purpose now");
    volatile int *p = NULL;
    *p = 1;
    return 0;
}

static DWORD WINAPI commit_thread(LPVOID u)
{
    (void)u;
    for (;;) {
        Sleep((DWORD)CFG.commit_interval * 1000);
        EnterCriticalSection(&g_dbw_lock);
        mark_alive();
        db_exec(g_dbw, "COMMIT");
        /* every 5 minutes, move the write-ahead log into pvs_data.db (never waits for a reader),
           so the .db file alone is at most minutes behind, not hours (see db_merge_wal) */
        static time_t merged;
        if (time(NULL) - merged >= 300) { db_exec(g_dbw, "PRAGMA wal_checkpoint(PASSIVE)"); merged = time(NULL); }
        db_exec(g_dbw, "BEGIN");
        LeaveCriticalSection(&g_dbw_lock);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* live_data compaction                                               */
/* ------------------------------------------------------------------ */
/* The WebSocket stores about one live_data row per second (~86,000 a day).
 * Rows older than compact_after_days are reduced, one UTC day at a time, to
 * two rows per minute of PVS time (pvs_timestamp / 60):
 *   - the minute's first and last reading, so the lifetime energy counters
 *     (pv_en, net_en, site_load_en) keep their exact values at both ends of
 *     every minute: energy over any day or hour is unchanged, and
 *   - the minute's average power (pv_p, net_p, site_load_p) on both rows.
 * Readings without pv_en or pvs_timestamp (partial messages) are dropped.
 * Rows added from a CSV file (import_source set, pvsapp_history.inc) are left as they are:
 * they are one a minute already, and keep their file's name so they can be removed again.
 * Progress is stored in app_meta.live_compacted_until (start of the first UTC
 * day not yet compacted), so each day is processed exactly once. */

static const char *LIVE_COLS = "received_at,pvs_time,pvs_timestamp,pv_p,pv_en,net_p,net_en,site_load_p,site_load_en";
static const char *COMPACT_SELECT =
    "SELECT received_at, pvs_time, %s(pvs_timestamp), avg(pv_p), pv_en, avg(net_p), net_en, avg(site_load_p), site_load_en"
    " FROM live_data WHERE received_at >= ?1 AND received_at < ?2 AND id <= ?3"
    " AND pv_en IS NOT NULL AND pvs_timestamp IS NOT NULL AND import_source IS NULL GROUP BY pvs_timestamp / 60 %s";

/* run one statement on the writer connection with (text, text, int64) parameters */
static int wexec(const char *sql, const char *a, const char *b, int64_t c, int64_t *out)
{
    sqlite3_stmt *st = prep(g_dbw, sql);
    if (!st) return -1;
    if (a) bind_s(st, 1, a);
    if (b) bind_s(st, 2, b);
    if (c >= 0) SQ.bind_int64(st, 3, c);
    int rc = SQ.step(st);
    if (out) *out = rc == SQLITE_ROW && SQ.column_type(st, 0) != SQLITE_NULL ? SQ.column_int64(st, 0) : -1;
    SQ.finalize(st);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) { LOG_ERR("compaction: %s", SQ.errmsg(g_dbw)); return -1; }
    return 0;
}

static int wtext(const char *sql, const char *a, char *out, size_t n)
{
    out[0] = 0;
    sqlite3_stmt *st = prep(g_dbw, sql);
    if (!st) return -1;
    if (a) bind_s(st, 1, a);
    if (SQ.step(st) == SQLITE_ROW && SQ.column_type(st, 0) != SQLITE_NULL)
        snprintf(out, n, "%s", (const char *)SQ.column_text(st, 0));
    SQ.finalize(st);
    return 0;
}

/* compact one UTC day [d0, d1); returns 0 on success */
static int compact_day(const char *d0, const char *d1, int64_t *rows_before, int64_t *rows_after)
{
    int64_t maxid, n0 = 0, n1 = 0;
    char sql[1024];
    *rows_before = *rows_after = 0;
    if (wexec("SELECT max(id) FROM live_data WHERE received_at >= ?1 AND received_at < ?2 AND import_source IS NULL", d0, d1, -1, &maxid)) return -1;
    if (maxid >= 0) {
        wexec("SELECT count(*) FROM live_data WHERE received_at >= ?1 AND received_at < ?2 AND import_source IS NULL", d0, d1, -1, &n0);
        char sel[512];
        snprintf(sel, sizeof sel, COMPACT_SELECT, "min", "");
        snprintf(sql, sizeof sql, "INSERT INTO live_data(%s) %s", LIVE_COLS, sel);
        if (wexec(sql, d0, d1, maxid, NULL)) return -1;
        snprintf(sel, sizeof sel, COMPACT_SELECT, "max", "HAVING count(*) > 1");
        snprintf(sql, sizeof sql, "INSERT INTO live_data(%s) %s", LIVE_COLS, sel);
        if (wexec(sql, d0, d1, maxid, NULL)) return -1;
        if (wexec("DELETE FROM live_data WHERE received_at >= ?1 AND received_at < ?2 AND id <= ?3 AND import_source IS NULL", d0, d1, maxid, NULL)) return -1;
        wexec("SELECT count(*) FROM live_data WHERE received_at >= ?1 AND received_at < ?2 AND import_source IS NULL", d0, d1, -1, &n1);
    }
    if (wexec("INSERT INTO app_meta(key, value) VALUES('live_compacted_until', ?1)"
              " ON CONFLICT(key) DO UPDATE SET value = excluded.value", d1, NULL, -1, NULL)) return -1;
    *rows_before = n0;
    *rows_after = n1;
    return 0;
}

static void compact_live_data(void)
{
    if (CFG.compact_after_days <= 0) return;
    char start[40], cutoff[40], days[16];
    snprintf(days, sizeof days, "-%d days", CFG.compact_after_days);
    EnterCriticalSection(&g_dbw_lock);
    wtext("SELECT value FROM app_meta WHERE key = 'live_compacted_until'", NULL, start, sizeof start);
    if (!start[0]) wtext("SELECT substr(min(received_at), 1, 10) || 'T00:00:00' FROM live_data", NULL, start, sizeof start);
    wtext("SELECT strftime('%Y-%m-%dT00:00:00', 'now', ?1)", days, cutoff, sizeof cutoff);
    LeaveCriticalSection(&g_dbw_lock);
    if (!start[0] || !cutoff[0] || strcmp(start, cutoff) >= 0) return;   /* nothing old enough */

    int ndays = 0;
    int64_t before = 0, after = 0;
    char d0[40], d1[40];
    snprintf(d0, sizeof d0, "%s", start);
    while (strcmp(d0, cutoff) < 0) {
        int64_t b, a;
        /* one day per lock hold (well under a second), so live inserts barely wait */
        EnterCriticalSection(&g_dbw_lock);
        wtext("SELECT strftime('%Y-%m-%dT%H:%M:%S', ?1, '+1 day')", d0, d1, sizeof d1);
        int rc = d1[0] ? compact_day(d0, d1, &b, &a) : -1;
        LeaveCriticalSection(&g_dbw_lock);
        if (rc) { LOG_ERR("Live data compaction stopped at %s; it will retry later", d0); break; }
        if (b) { ndays++; before += b; after += a; }
        snprintf(d0, sizeof d0, "%s", d1);
        Sleep(200);
    }
    if (ndays)
        LOG_INFO("Compacted live data older than %d days: %d day(s), %lld rows -> %lld (first/last reading per minute kept)",
                 CFG.compact_after_days, ndays, (long long)before, (long long)after);
}

static DWORD WINAPI compact_thread(LPVOID u)
{
    (void)u;
    Sleep(2 * 60 * 1000);          /* let startup and the first polls finish */
    for (;;) {
        compact_live_data();
        Sleep(6 * 3600 * 1000);    /* a new day becomes old enough once a day */
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* stored energy totals per day, month and year                       */
/* ------------------------------------------------------------------ */
enum { R_DAY, R_MONTH, R_YEAR };
/* defined in src/pvsapp_panels.inc and src/pvsapp_sources.inc, included further down */
static int panel_rollup_range(int64_t from, int64_t to);
static double sources_panel_kwh(int64_t t0, int64_t t1);
static int64_t sources_first_panel_report(void);
static const char *ROLL_TABLE[3] = { "energy_daily", "energy_monthly", "energy_yearly" };
static const char *ROLL_KEY[3] = { "day", "month", "year" };
static const char *ROLL_FMT[3] = { "%Y-%m-%d", "%Y-%m", "%Y" };

/* local start of the day/month/year containing t, or of the one after it (next = 1);
 * mktime handles daylight-saving changes */
static int64_t period_start(int64_t t, int unit, int next)
{
    time_t tt = (time_t)t;
    struct tm lt;
    if (localtime_s(&lt, &tt)) return -1;
    lt.tm_hour = lt.tm_min = lt.tm_sec = 0;
    lt.tm_isdst = -1;
    if (unit >= R_MONTH) lt.tm_mday = 1;
    if (unit == R_YEAR) lt.tm_mon = 0;
    if (next) {
        if (unit == R_DAY) lt.tm_mday++;
        else if (unit == R_MONTH) lt.tm_mon++;
        else lt.tm_year++;
    }
    return (int64_t)mktime(&lt);
}

/* Energy in [t0, t1) from the lifetime counters: the last reading in the period minus
 * the reading before it (or the first inside it if there was none in the previous 36 hours).
 * A few index lookups, so it stays instant however much data there is, and energy produced
 * while the app wasn't running at a boundary is counted in the period that follows.
 * Caller holds g_dbw_lock. */
static void rollup_period(int unit, int64_t t0, int64_t t1, const char *now_iso)
{
    /* Q[0]: the last reading before the period, if from the previous 36 hours (so the energy
     * between that reading and the period's first one is counted); Q[1]: the first reading
     * inside it (used when there was none, e.g. after a long stop); Q[2]: the last inside */
    static const char *Q[3] = {
        "SELECT pvs_timestamp, pv_en, site_load_en FROM live_data WHERE pvs_timestamp < ?1 AND pvs_timestamp >= ?1 - 129600"
        " AND pv_en IS NOT NULL ORDER BY pvs_timestamp DESC LIMIT 1",
        "SELECT pvs_timestamp, pv_en, site_load_en FROM live_data WHERE pvs_timestamp >= ?1 AND pvs_timestamp < ?2"
        " AND pv_en IS NOT NULL ORDER BY pvs_timestamp LIMIT 1",
        "SELECT pvs_timestamp, pv_en, site_load_en FROM live_data WHERE pvs_timestamp >= ?1 AND pvs_timestamp < ?2"
        " AND pv_en IS NOT NULL ORDER BY pvs_timestamp DESC LIMIT 1" };
    int64_t ts[2];
    double pv[2], ld[2];
    int qs[2][2] = { { 0, 1 }, { 2, 2 } };            /* tried in order for the baseline and the end */
    int have_live = 1;
    for (int k = 0; k < 2 && have_live; k++) {
      int ok = 0;
      for (int a = 0; a < 2 && !ok; a++) {
        int qi = qs[k][a];
        if (k == 1 && a == 1) break;
        sqlite3_stmt *st = prep(g_dbw, Q[qi]);
        if (!st) return;
        SQ.bind_int64(st, 1, t0);
        if (qi != 0) SQ.bind_int64(st, 2, t1);
        ok = SQ.step(st) == SQLITE_ROW;
        if (ok) {
            ts[k] = SQ.column_int64(st, 0);
            pv[k] = SQ.column_double(st, 1);
            ld[k] = SQ.column_type(st, 2) == SQLITE_NULL ? PVS_NONE : SQ.column_double(st, 2);
        }
        SQ.finalize(st);
      }
      if (!ok) have_live = 0;                    /* no readings in this period */
    }
    double solar = have_live ? pv[1] - pv[0] : PVS_NONE;
    double home = !have_live || PVS_IS_NONE(ld[0]) || PVS_IS_NONE(ld[1]) ? PVS_NONE : ld[1] - ld[0];
    /* no production meter (src/pvsapp_sources.inc): what the panels' own counters made instead */
    double pan = sources_panel_kwh(t0, t1);
    if (!PVS_IS_NONE(pan) && pan >= 0.01 && (PVS_IS_NONE(solar) || solar < 0.01)) {
        /* the PVS's home figure is production + grid, so with production at 0 it is only the
         * grid: home use is the panels plus that (sources_home) */
        if (!PVS_IS_NONE(home) && fabs(home) < 0.01) home = PVS_NONE;   /* no consumption meter either */
        else if (!PVS_IS_NONE(home)) home = pan + (home - (PVS_IS_NONE(solar) ? 0 : solar));
        solar = pan;
        {                                        /* the period the panels cover: all of it so far */
            int64_t now = (int64_t)time(NULL);
            ts[0] = t0;
            ts[1] = now < t1 ? now : t1 - 1;
        }
    }
    if (PVS_IS_NONE(solar)) return;              /* nothing measured in this period */
    double grid = PVS_IS_NONE(home) ? PVS_NONE : home - solar;
    char key[16], sql[512];
    time_t tt = (time_t)t0;
    struct tm lt;
    if (localtime_s(&lt, &tt)) return;
    strftime(key, sizeof key, ROLL_FMT[unit], &lt);
    snprintf(sql, sizeof sql,
             "INSERT INTO %s(%s, solar_kwh, home_kwh, grid_kwh, first_ts, last_ts, updated_at) VALUES(?1,?2,?3,?4,?5,?6,?7)"
             " ON CONFLICT(%s) DO UPDATE SET solar_kwh = excluded.solar_kwh, home_kwh = excluded.home_kwh,"
             " grid_kwh = excluded.grid_kwh, first_ts = excluded.first_ts, last_ts = excluded.last_ts,"
             " updated_at = excluded.updated_at", ROLL_TABLE[unit], ROLL_KEY[unit], ROLL_KEY[unit]);
    sqlite3_stmt *st = prep(g_dbw, sql);
    if (!st) return;
    bind_s(st, 1, key);
    bind_d(st, 2, solar);
    bind_d(st, 3, home);
    bind_d(st, 4, grid);
    SQ.bind_int64(st, 5, ts[0]);
    SQ.bind_int64(st, 6, ts[1]);
    bind_s(st, 7, now_iso);
    step_done(st);
}

/* recompute every day, month and year that overlaps [from, to); returns periods stored */
static int rollup_range(int64_t from, int64_t to)
{
    char now[40];
    iso_from_unix(time(NULL), now, sizeof now, 1);
    int n = 0;
    if (from < 946684800) from = 946684800;          /* 2000-01-01: ignore bogus timestamps */
    for (int u = R_DAY; u <= R_YEAR; u++)
        for (int64_t t0 = period_start(from, u, 0); t0 >= 0 && t0 < to; n++) {
            int64_t t1 = period_start(t0, u, 1);
            if (t1 <= t0) break;                     /* the clock functions failed: never loop in place */
            EnterCriticalSection(&g_dbw_lock);       /* one period at a time, so live saving isn't held up */
            if (g_dbw) rollup_period(u, t0, t1, now);
            LeaveCriticalSection(&g_dbw_lock);
            t0 = t1;
        }
    return n;
}

/* today, this month and this year: called before the dashboard reads the tables */
/* (each panel's day first: without a production meter solar comes from it) */
static void rollup_now(void) { int64_t t = time(NULL); panel_rollup_range(t, t + 1); rollup_range(t, t + 1); }

/* code shared by the Windows, Linux and macOS versions (src/pvsapp_panels.inc, src/pvsapp_mobile.inc) */
#define APP_LOCK(m) EnterCriticalSection(m)
#define APP_UNLOCK(m) LeaveCriticalSection(m)
#define APP_LOCALTIME(t, tm) do { time_t t_ = (t); localtime_s((tm), &t_); } while (0)
/* SQLite is loaded at run time here (sqlite_dyn.h): give the shared files the usual names */
#define sqlite3_step(...) SQ.step(__VA_ARGS__)
#define sqlite3_finalize(...) SQ.finalize(__VA_ARGS__)
#define sqlite3_bind_int64(...) SQ.bind_int64(__VA_ARGS__)
#define sqlite3_column_type(...) SQ.column_type(__VA_ARGS__)
#define sqlite3_column_double(...) SQ.column_double(__VA_ARGS__)
#define sqlite3_column_int64(...) SQ.column_int64(__VA_ARGS__)
#define sqlite3_column_text(...) SQ.column_text(__VA_ARGS__)
#define sqlite3_reset(...) SQ.reset(__VA_ARGS__)
#define sqlite3_errmsg(...) SQ.errmsg(__VA_ARGS__)
#define sqlite3_changes(...) SQ.changes(__VA_ARGS__)
#include "pvsapp_panels.inc"
#include "pvsapp_sources.inc"
#include "pvsapp_livepoll.inc"
#include "pvsapp_map.inc"
#include "pvsapp_groups.inc"

static DWORD WINAPI energy_thread(LPVOID u)
{
    (void)u;
    /* at start: every period since the first reading (fills the tables for an existing
     * database, and corrects any period changed by compaction) */
    int64_t first = 0;
    EnterCriticalSection(&g_dbw_lock);
    sqlite3_stmt *st = g_dbw ? prep(g_dbw, "SELECT min(pvs_timestamp) FROM live_data WHERE pv_en IS NOT NULL") : NULL;
    if (st) {
        if (SQ.step(st) == SQLITE_ROW && SQ.column_type(st, 0) != SQLITE_NULL) first = SQ.column_int64(st, 0);
        SQ.finalize(st);
    }
    LeaveCriticalSection(&g_dbw_lock);
    /* panels first: a system without a production meter takes its solar totals from them
     * (src/pvsapp_sources.inc), and may have no live data at all */
    panel_daily_start();
    if (!first) first = sources_first_panel_report();
    if (first) {
        int n = rollup_range(first, time(NULL) + 1);
        LOG_INFO("Energy totals: %d day/month/year period(s) stored (energy_daily, energy_monthly, energy_yearly)", n);
    }
    for (;;) {
        Sleep(5 * 60 * 1000);
        /* yesterday and today, with their months and years (finishes a period after midnight) */
        int64_t t = time(NULL);
        panel_rollup_range(t - 86400, t + 1);
        rollup_range(t - 86400, t + 1);
    }
    return 0;
}

/* Move everything from the write-ahead log (pvs_data.db-wal) into pvs_data.db, so the .db file
 * alone holds all readings (a backup that copies only it misses nothing). SQLite does this by
 * itself only when the last connection closes; on Windows the dashboard's reading connection,
 * open until the process ends, stopped that, and after a clean Exit the newest readings were
 * only in the -wal file. TRUNCATE waits for running reads (we hold g_dbr_lock, so none) and
 * empties the -wal file. Caller holds g_dbw_lock, outside a transaction. */
static void db_merge_wal(void)
{
    EnterCriticalSection(&g_dbr_lock);
    db_exec(g_dbw, "PRAGMA wal_checkpoint(TRUNCATE)");
    LeaveCriticalSection(&g_dbr_lock);
}

/* clean stop: commit what is pending, close the database, exit */
static void shutdown_now(void)
{
    LOG_INFO("Stopping: final commit");
    EnterCriticalSection(&g_dbw_lock);
    if (g_dbw) {
        meta_set("running", "0");                  /* a clean stop */
        db_exec(g_dbw, "COMMIT");
        db_merge_wal();
        SQ.close(g_dbw);
        g_dbw = NULL;
    }
    LOG_INFO("Collector stopped");
    ExitProcess(0);
}

static BOOL WINAPI on_ctrl(DWORD type)
{
    (void)type;
    shutdown_now();
    return TRUE;
}

static double q_double(const char *sql, const char *tp);

/* Restart with the same arguments (after Settings were saved). The new copy
 * waits for this process to exit before it takes the single-instance lock and
 * the dashboard port. */
static HANDLE g_instance_mutex;
static char g_cfg_path[MAX_PATH];
static int g_force_console;
static void restart_now(void)
{
    LOG_INFO("Settings saved: restarting");
    EnterCriticalSection(&g_dbw_lock);
    if (g_dbw) {
        meta_set("running", "0");
        db_exec(g_dbw, "COMMIT");
        db_merge_wal();
        SQ.close(g_dbw);
        g_dbw = NULL;
    }
    char exe[MAX_PATH], cmd[3 * MAX_PATH];
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    snprintf(cmd, sizeof cmd, "\"%s\" --restarted %lu%s \"%s\"", exe, GetCurrentProcessId(),
             g_force_console ? " --console" : "", g_cfg_path);
    STARTUPINFOA si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    PROCESS_INFORMATION pi;
    if (CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else LOG_ERR("Restart failed (error %lu); start pvsapp again", GetLastError());
    ExitProcess(0);
}

/* last connection error, shown in the window while the PVS can't be reached */
static char g_conn_err[256];

/* local midnight as a Unix time */
static int64_t local_midnight(void)
{
    time_t now = time(NULL);
    struct tm lt;
    localtime_s(&lt, &now);
    lt.tm_hour = lt.tm_min = lt.tm_sec = 0;
    lt.tm_isdst = -1;
    return (int64_t)mktime(&lt);
}

/* what the window shows (tray.h), every 2 s */
static void app_snapshot(tray_snapshot *s)
{
    s->configured = CFG.host[0] != 0;
    snprintf(s->host, sizeof s->host, "%s", CFG.host);
    if (!s->configured) return;
    pvs_live_data_t ld;
    int have_ld = live_get_now(&ld);
    app_sources src = sources_get();
    s->show_home = src.consumption_meter || CFG.show_everything;
    s->show_panels = src.panels || CFG.show_everything;
    s->from_panels = src.solar_from_panels;
    src_solar sol = sources_solar(&src, &ld, have_ld);
    s->lifetime_kwh = sol.lifetime_kwh;
    if (src.solar_from_panels) {
        /* no production meter: the panels added up, as fresh as the last poll */
        EnterCriticalSection(&g_state_lock);
        int64_t polled = S.have ? S.polled_at : 0;
        LeaveCriticalSection(&g_state_lock);
        s->live = polled && time(NULL) - polled < 3L * CFG.poll_interval + 60;
        s->solar_kw = sol.kw;
        if (have_ld && src.consumption_meter && !PVS_IS_NONE(ld.net_p)) {
            s->home_kw = sources_home(&src, sol.kw, ld.net_p);   /* the PVS's own home figure is only the grid */
            s->grid_kw = ld.net_p;
        }
        static int64_t at;                           /* today's energy: once a minute is plenty */
        static double today = PVS_NONE;
        if (time(NULL) - at >= 60) {
            at = time(NULL);
            today = sources_panels_energy_since(local_midnight(), NULL);
        }
        s->solar_today_kwh = today;
    } else if ((s->live = have_ld && !PVS_IS_NONE(ld.pv_p))) {
        s->solar_kw = ld.pv_p;
        if (!PVS_IS_NONE(ld.site_load_p)) s->home_kw = ld.site_load_p;
        if (!PVS_IS_NONE(ld.net_p)) s->grid_kw = ld.net_p;
        /* produced today = lifetime production counter now - its first value today */
        static int64_t day;
        static double start = PVS_NONE;
        int64_t m = local_midnight();
        if (m != day || PVS_IS_NONE(start)) {
            char t0[24];
            snprintf(t0, sizeof t0, "%lld", (long long)m);
            /* last reading before midnight (if from the previous 36 h), else the first one today */
            start = q_double("SELECT pv_en FROM live_data WHERE pvs_timestamp < CAST(?1 AS INTEGER)"
                             " AND pvs_timestamp >= CAST(?1 AS INTEGER) - 129600 AND pv_en IS NOT NULL"
                             " ORDER BY pvs_timestamp DESC LIMIT 1", t0);
            if (PVS_IS_NONE(start))
                start = q_double("SELECT min(pv_en) FROM live_data WHERE pvs_timestamp >= CAST(?1 AS INTEGER) AND pv_en IS NOT NULL", t0);
            day = m;
        }
        if (!PVS_IS_NONE(start) && !PVS_IS_NONE(ld.pv_en) && ld.pv_en >= start) s->solar_today_kwh = ld.pv_en - start;
    }
    EnterCriticalSection(&g_state_lock);
    s->panels_reporting = (int)S.n_inverters;
    int total = (int)S.n_reg;
    LeaveCriticalSection(&g_state_lock);
    if (CFG.expected_panels > total) total = CFG.expected_panels;
    if (s->panels_reporting > total) total = s->panels_reporting;
    s->panels_total = total;
    snprintf(s->problem, sizeof s->problem, "%s", g_conn_err);
}

/* fatal startup error: log it, and in window mode also show it (there is no console) */
static int fail(int code, const char *msg)
{
    LOG_ERR("%s", msg);
    if (g_gui) {
        char text[1024];
        snprintf(text, sizeof text, "%s\n\nDetails are in the log file:\n%s", msg, CFG.log_file);
        MessageBoxA(NULL, text, "pvsapp", MB_OK | MB_ICONERROR);
    } else {
        fprintf(stderr, "%s\n", msg);
    }
    return code;
}

/* ------------------------------------------------------------------ */
/* JSON API                                                           */
/* ------------------------------------------------------------------ */
static void j_kv_s(sb *b, const char *k, const char *v, int comma) { sb_json_str(b, k); sb_puts(b, ":"); sb_json_str(b, v); if (comma) sb_puts(b, ","); }
static void j_kv_n(sb *b, const char *k, double v, int comma) { sb_json_str(b, k); sb_puts(b, ":"); sb_json_num(b, v); if (comma) sb_puts(b, ","); }

/* Run a query and emit rows as arrays: [[c1,c2,...],...]. q_rows reads through the
 * read-only connection; q_rows_on can use the write connection, which also sees rows
 * not yet committed (the energy totals rollup_now just refreshed). */
static void q_rows_on(sqlite3 *db, CRITICAL_SECTION *lock, sb *b, const char *sql, const char **text_params, int n_text,
                      const int64_t *int_params, int n_int);
static void q_rows(sb *b, const char *sql, const char **text_params, int n_text, const int64_t *int_params, int n_int)
{
    q_rows_on(g_dbr, &g_dbr_lock, b, sql, text_params, n_text, int_params, n_int);
}
static void q_rows_on(sqlite3 *db, CRITICAL_SECTION *lock, sb *b, const char *sql, const char **text_params, int n_text,
                      const int64_t *int_params, int n_int)
{
    EnterCriticalSection(lock);
    sqlite3_stmt *st = prep(db, sql);
    sb_puts(b, "[");
    if (st) {
        int p = 1;
        for (int i = 0; i < n_text; i++) bind_s(st, p++, text_params[i]);
        for (int i = 0; i < n_int; i++) SQ.bind_int64(st, p++, int_params[i]);
        int first = 1, nc = SQ.column_count(st);
        while (SQ.step(st) == SQLITE_ROW) {
            sb_puts(b, first ? "[" : ",[");
            first = 0;
            for (int c = 0; c < nc; c++) {
                if (c) sb_puts(b, ",");
                int t = SQ.column_type(st, c);
                if (t == SQLITE_NULL) sb_puts(b, "null");
                else if (t == SQLITE_INTEGER) sb_printf(b, "%lld", (long long)SQ.column_int64(st, c));
                else if (t == SQLITE_FLOAT) sb_json_num(b, SQ.column_double(st, c));
                else sb_json_str(b, (const char *)SQ.column_text(st, c));
            }
            sb_puts(b, "]");
        }
        SQ.finalize(st);
    }
    sb_puts(b, "]");
    LeaveCriticalSection(lock);
}

static double q_double(const char *sql, const char *tp)
{
    double r = PVS_NONE;
    EnterCriticalSection(&g_dbr_lock);
    sqlite3_stmt *st = prep(g_dbr, sql);
    if (st) {
        if (tp) bind_s(st, 1, tp);
        if (SQ.step(st) == SQLITE_ROW && SQ.column_type(st, 0) != SQLITE_NULL) r = SQ.column_double(st, 0);
        SQ.finalize(st);
    }
    LeaveCriticalSection(&g_dbr_lock);
    return r;
}

static void q_text(const char *sql, char *out, size_t n)
{
    out[0] = 0;
    EnterCriticalSection(&g_dbr_lock);
    sqlite3_stmt *st = prep(g_dbr, sql);
    if (st) {
        if (SQ.step(st) == SQLITE_ROW && SQ.column_type(st, 0) != SQLITE_NULL)
            snprintf(out, n, "%s", (const char *)SQ.column_text(st, 0));
        SQ.finalize(st);
    }
    LeaveCriticalSection(&g_dbr_lock);
}

static void q_text_param(const char *sql, const char *p1, char *out, size_t n)
{
    out[0] = 0;
    EnterCriticalSection(&g_dbr_lock);
    sqlite3_stmt *st = prep(g_dbr, sql);
    if (st) {
        bind_s(st, 1, p1);
        if (SQ.step(st) == SQLITE_ROW && SQ.column_type(st, 0) != SQLITE_NULL)
            snprintf(out, n, "%s", (const char *)SQ.column_text(st, 0));
        SQ.finalize(st);
    }
    LeaveCriticalSection(&g_dbr_lock);
}

static void api_state(sb *b)
{
    panel_groups_refresh();                       /* before any lock (pvsapp_groups.inc) */
    pvs_live_data_t ld;
    int have_ld = live_get(&ld);
    app_sources src = sources_get();
    src_solar sol = sources_solar(&src, &ld, have_ld);
    EnterCriticalSection(&g_state_lock);
    sb_puts(b, "{");
    sb_printf(b, "\"now\":%lld,", (long long)time(NULL));
    sources_json(b, &src, &sol);
    sb_puts(b, "\"config\":{"); j_kv_s(b, "host", CFG.host, 1); j_kv_s(b, "panel_layout", layout_grid(), 1); panel_map_json(b, "panel_map"); panel_groups_json(b, "panel_groups");
    sb_printf(b, "\"expected_panels\":%d,\"poll_interval\":%d},", CFG.expected_panels, CFG.poll_interval);
    sb_puts(b, "\"pvs\":{"); j_kv_s(b, "serial", S.serial, 1); j_kv_s(b, "ssid", S.ssid, 1); j_kv_s(b, "lmac", S.lmac, 1);
    sb_printf(b, "\"features\":%d},", S.features);
    sb_puts(b, "\"collector\":{");
    j_kv_s(b, "websocket", live_state(), 1);
    j_kv_s(b, "updated_at", S.have ? S.updated_at : NULL, 1);
    j_kv_s(b, "last_error", S.last_error[0] ? S.last_error : NULL, 1);
    j_kv_s(b, "last_error_at", S.last_error_at[0] ? S.last_error_at : NULL, 1);
    sb_printf(b, "\"polls\":%ld,\"poll_errors\":%ld,\"live_rows\":%ld,\"inverter_rows\":%ld,\"meter_rows\":%ld,\"library\":\"libpvs %s\"},",
              S.polls, S.poll_errors, S.live_rows, S.inverter_rows, S.meter_rows, PVS_VERSION);

    sb_puts(b, "\"live\":");
    if (have_ld) {
        sb_puts(b, "{");
        if (ld.has_time) sb_printf(b, "\"time\":%lld,", (long long)ld.time); else sb_puts(b, "\"time\":null,");
        j_kv_n(b, "pv_p", ld.pv_p, 1); j_kv_n(b, "pv_en", ld.pv_en, 1); j_kv_n(b, "net_p", ld.net_p, 1);
        j_kv_n(b, "net_en", ld.net_en, 1); j_kv_n(b, "site_load_p", ld.site_load_p, 1);
        j_kv_n(b, "site_load_en", ld.site_load_en, 1); j_kv_n(b, "ess_en", ld.ess_en, 1); j_kv_n(b, "ess_p", ld.ess_p, 1);
        j_kv_n(b, "soc", ld.soc, 1); j_kv_n(b, "backup_time_remaining", ld.backup_time_remaining, 1);
        j_kv_s(b, "midstate", ld.has_midstate ? ld.midstate : NULL, 0);
        sb_puts(b, "},");
    } else sb_puts(b, "null,");

    sb_puts(b, "\"gateway\":");
    if (S.have) {
        const pvs_gateway_t *g = &S.gateway;
        sb_puts(b, "{"); j_kv_s(b, "model", g->model, 1); j_kv_s(b, "pvs_type", g->pvs_type, 1);
        j_kv_s(b, "hardware_version", g->hardware_version, 1); j_kv_s(b, "software_version", g->software_version, 1);
        j_kv_n(b, "uptime_s", g->uptime_s, 1); j_kv_s(b, "mac", g->mac, 1);
        sb_printf(b, "\"ram_usage_percent\":%lld,\"flash_usage_percent\":%lld,\"cpu_usage_percent\":%lld,",
                  g->ram_usage_percent, g->flash_usage_percent, g->cpu_usage_percent);
        if (S.fw_have) {
            sb_printf(b, "\"flash_wear\":{\"level\":%d,", S.fw_level); j_kv_s(b, "raw", S.fw_raw, 1);
            j_kv_s(b, "since", S.fw_since, 1); j_kv_s(b, "checked_at", S.fw_checked_at, 0); sb_puts(b, "}},");
        } else sb_puts(b, "\"flash_wear\":null},");
    } else sb_puts(b, "null,");

    sb_puts(b, "\"inverters\":[");
    for (size_t i = 0; i < S.n_inverters; i++) {
        const pvs_inverter_t *v = &S.inverters[i];
        if (i) sb_puts(b, ",");
        sb_puts(b, "{"); j_kv_s(b, "serial_number", v->serial_number, 1); j_kv_s(b, "model", v->model, 1);
        sb_printf(b, "\"index\":%d,\"last_report_date\":%lld,", S.inv_index[i], (long long)v->last_report_date);
        j_kv_n(b, "last_report_kw", v->last_report_kw, 1); j_kv_n(b, "last_report_voltage_v", v->last_report_voltage_v, 1);
        j_kv_n(b, "last_report_current_a", v->last_report_current_a, 1);
        j_kv_n(b, "last_report_frequency_hz", v->last_report_frequency_hz, 1);
        j_kv_n(b, "last_report_temperature_c", v->last_report_temperature_c, 1); j_kv_n(b, "lte_kwh", v->lte_kwh, 1);
        j_kv_n(b, "last_mppt_voltage_v", v->last_mppt_voltage_v, 1); j_kv_n(b, "last_mppt_current_a", v->last_mppt_current_a, 1);
        j_kv_n(b, "last_mppt_power_kw", v->last_mppt_power_kw, 0);
        sb_puts(b, "}");
    }
    sb_puts(b, "],\"registered_inverters\":[");
    for (size_t i = 0; i < S.n_reg; i++) {
        if (i) sb_puts(b, ",");
        sb_puts(b, "{"); j_kv_s(b, "serial_number", S.reg[i].serial, 1); j_kv_s(b, "state", S.reg[i].state, 1);
        j_kv_s(b, "panel", S.reg[i].panel, 1); j_kv_s(b, "sw_version", S.reg[i].sw, 1);
        sb_printf(b, "\"has_data\":%s,\"data_time\":%lld,", S.reg[i].has_data ? "true" : "false", (long long)S.reg[i].data_time);
        j_kv_n(b, "lifetime_kwh", S.reg[i].lte, 0);
        sb_puts(b, "}");
    }
    sb_puts(b, "],");
    j_kv_s(b, "registered_updated_at", S.reg_updated_at[0] ? S.reg_updated_at : NULL, 1);
    j_kv_s(b, "registered_error", S.reg_error[0] ? S.reg_error : NULL, 1);
    sb_puts(b, "\"meters\":[");
    for (size_t i = 0; i < S.n_meters; i++) {
        const pvs_meter_t *m = &S.meters[i];
        if (i) sb_puts(b, ",");
        sb_puts(b, "{"); j_kv_s(b, "serial_number", m->serial_number, 1); j_kv_s(b, "model", m->model, 1);
        sb_printf(b, "\"last_report_date\":%lld,", (long long)m->last_report_date);
        j_kv_n(b, "power_3ph_kw", m->power_3ph_kw, 1); j_kv_n(b, "voltage_3ph_v", m->voltage_3ph_v, 1);
        j_kv_n(b, "current_3ph_a", m->current_3ph_a, 1); j_kv_n(b, "freq_hz", m->freq_hz, 1);
        j_kv_n(b, "lte_3ph_kwh", m->lte_3ph_kwh, 1); j_kv_n(b, "ct_scale_factor", m->ct_scale_factor, 1);
        j_kv_n(b, "i1_a", m->i1_a, 1); j_kv_n(b, "i2_a", m->i2_a, 1); j_kv_n(b, "neg_lte_kwh", m->neg_lte_kwh, 1);
        j_kv_n(b, "net_lte_kwh", m->net_lte_kwh, 1); j_kv_n(b, "pos_lte_kwh", m->pos_lte_kwh, 1);
        j_kv_n(b, "p1_kw", m->p1_kw, 1); j_kv_n(b, "p2_kw", m->p2_kw, 1); j_kv_n(b, "q3phsum_kvar", m->q3phsum_kvar, 1);
        j_kv_n(b, "s3phsum_kva", m->s3phsum_kva, 1); j_kv_n(b, "tot_pf_ratio", m->tot_pf_ratio, 1);
        j_kv_n(b, "v12_v", m->v12_v, 1); j_kv_n(b, "v1n_v", m->v1n_v, 1); j_kv_n(b, "v2n_v", m->v2n_v, 0);
        sb_puts(b, "}");
    }
    sb_puts(b, "],\"ess\":[");
    for (size_t i = 0; i < S.n_ess; i++) {
        const pvs_ess_t *e = &S.ess[i];
        if (i) sb_puts(b, ",");
        sb_puts(b, "{"); j_kv_s(b, "serial_number", e->serial_number, 1); j_kv_s(b, "model", e->model, 1);
        j_kv_s(b, "op_mode", e->op_mode, 1); j_kv_n(b, "soc_val", e->soc_val, 1); j_kv_n(b, "soh_val", e->soh_val, 1);
        j_kv_n(b, "power_3ph_kw", e->power_3ph_kw, 1); j_kv_n(b, "v_batt_v", e->v_batt_v, 1);
        j_kv_n(b, "t_invtr_degc", e->t_invtr_degc, 0);
        sb_puts(b, "}");
    }
    sb_puts(b, "],\"transfer_switches\":[");
    for (size_t i = 0; i < S.n_ts; i++) {
        const pvs_transfer_switch_t *t = &S.ts[i];
        if (i) sb_puts(b, ",");
        sb_puts(b, "{"); j_kv_s(b, "serial_number", t->serial_number, 1); j_kv_s(b, "model", t->model, 1);
        j_kv_s(b, "mid_state", t->mid_state, 1); j_kv_s(b, "pvd1_state", t->pvd1_state, 1);
        j_kv_n(b, "temperature_c", t->temperature_c, 0);
        sb_puts(b, "}");
    }
    sb_puts(b, "]}");
    LeaveCriticalSection(&g_state_lock);
}

/* window helpers: ?hours=24&end=<unix> (end defaults to now) */
static void window(const http_req *r, int64_t *start, int64_t *end)
{
    int hours = http_query_int(r, "hours", 24);
    if (hours < 1) hours = 1;
    if (hours > 24 * 400) hours = 24 * 400;
    char eb[32];
    *end = http_query_str(r, "end", eb, sizeof eb) ? _atoi64(eb) : (int64_t)time(NULL);
    *start = *end - (int64_t)hours * 3600;
}

static void api_history_live(const http_req *r, sb *b)
{
    int64_t s, e;
    window(r, &s, &e);
    /* per_minute=1: one row a minute (for the dashboard's CSV download), the same for every
     * day whether or not it has been compacted yet: the minute's average power and the
     * lifetime energy counters at its last reading (SQLite takes the bare columns from the
     * row that max() picks). Readings without counters are left out, as compaction does.
     * At most 31 days per request, about 45,000 rows. */
    if (http_query_int(r, "per_minute", 0)) {
        if (e - s > 31 * 86400) s = e - 31 * 86400;
        int64_t rp[2] = { s, e };
        sb_printf(b, "{\"start\":%lld,\"end\":%lld,\"columns\":[\"t\",\"pv_kw\",\"net_kw\",\"load_kw\",\"pv_kwh\",\"net_kwh\",\"load_kwh\"],\"rows\":",
                  (long long)s, (long long)e);
        q_rows(b, "SELECT t, pv, net, load, pv_en, net_en, site_load_en FROM ("
                  "SELECT (pvs_timestamp / 60) * 60 AS t, avg(pv_p) AS pv, avg(net_p) AS net, avg(site_load_p) AS load,"
                  " pv_en, net_en, site_load_en, max(pvs_timestamp) FROM live_data"
                  " WHERE pvs_timestamp >= ?1 AND pvs_timestamp < ?2 AND pv_en IS NOT NULL"
                  " GROUP BY pvs_timestamp / 60) ORDER BY t", NULL, 0, rp, 2);
        sb_puts(b, "}");
        return;
    }
    int64_t bucket = (e - s) / 720;
    if (bucket < 10) bucket = 10;
    int64_t ip[3] = { bucket, s, e };
    sb_printf(b, "{\"start\":%lld,\"end\":%lld,\"bucket\":%lld,", (long long)s, (long long)e, (long long)bucket);
    sb_puts(b, "\"latest\":"); sb_json_num(b, q_double("SELECT max(pvs_timestamp) FROM live_data", NULL)); sb_puts(b, ",");   /* null when empty */
    sb_puts(b, "\"earliest\":"); sb_json_num(b, q_double("SELECT min(pvs_timestamp) FROM live_data", NULL)); sb_puts(b, ",");   /* null when empty */
    {
        char sbuf[32];
        snprintf(sbuf, sizeof sbuf, "%lld", (long long)s);
        /* newest reading before this window: lets the UI offer "jump back" */
        double pl = q_double("SELECT max(pvs_timestamp) FROM live_data WHERE pvs_timestamp < CAST(?1 AS INTEGER)", sbuf);
        sb_printf(b, "\"prev_latest\":%s,", PVS_IS_NONE(pl) ? "null" : (snprintf(sbuf, sizeof sbuf, "%.0f", pl), sbuf));
    }
    sb_puts(b, "\"columns\":[\"t\",\"pv_kw\",\"net_kw\",\"load_kw\"],\"rows\":");
    q_rows(b, "SELECT (pvs_timestamp/?1)*?1 AS t, avg(pv_p), avg(net_p), avg(site_load_p) FROM live_data"
              " WHERE pvs_timestamp >= ?2 AND pvs_timestamp < ?3 GROUP BY t ORDER BY t", NULL, 0, ip, 3);
    /* no production meter: solar from the panels' own reports (src/pvsapp_sources.inc), in
     * buckets of at least 15 minutes, as each panel reports every few minutes */
    if (sources_get().solar_from_panels) {
        int64_t pb = bucket < 900 ? 900 : bucket;
        sb_printf(b, ",\"solar_from\":\"panels\",\"solar_bucket\":%lld,\"solar_rows\":", (long long)pb);
        app_sources src = sources_get();
        sources_solar_rows(b, 0, pb, s, e, src.consumption_meter ? SRC_ROWS_HOME : SRC_ROWS_SOLAR);
    }
    sb_puts(b, "}");
}

static void api_history_panels(const http_req *r, sb *b)
{
    int64_t s, e;
    window(r, &s, &e);
    char ss[40], es[40];
    iso_from_unix(s, ss, sizeof ss, 1);
    iso_from_unix(e, es, sizeof es, 1);
    const char *tp[2] = { ss, es };
    char sn[64];
    {
        char pl[64];
        q_text_param("SELECT max(received_at) FROM inverter_data WHERE received_at < ?1", ss, pl, sizeof pl);
        sb_puts(b, "{\"prev_latest\":");
        sb_json_str(b, pl[0] ? pl : NULL);
        sb_puts(b, ",");
    }
    int full = http_query_int(r, "full", 0);
    sb_printf(b, "\"start\":%lld,\"end\":%lld,\"columns\":[\"serial\",\"t\",\"ac_kw\",\"dc_v\",\"dc_a\",\"temp_c\",\"lte_kwh\"%s],\"rows\":",
              (long long)s, (long long)e, full ? ",\"dc_kw\",\"ac_v\",\"ac_a\",\"freq_hz\"" : "");
    if (full) {
        /* full=1: every panel's every report with all its values (the dashboard's CSV download),
         * placed by when it was measured: reports arriving up to 15 minutes after the window
         * are read too, so the last ones measured inside it are not missed */
        char es2[40];
        iso_from_unix(e + 900, es2, sizeof es2, 1);
        const char *tpf[2] = { ss, es2 };
        int64_t ipf[2] = { s, e };
        q_rows(b, "SELECT serial_number, CAST(strftime('%s', measurement_time) AS INTEGER) t, avg(power_3ph_kw),"
                  " avg(voltage_mppt1_v), avg(current_mppt1_a), avg(heatsink_temp_c), max(lifetime_energy_kwh),"
                  " avg(power_mppt1_kw), avg(voltage_ln_3ph_avg_v), avg(current_3ph_a), avg(freq_hz)"
                  " FROM inverter_data WHERE received_at >= ?1 AND received_at < ?2 AND measurement_time IS NOT NULL"
                  " GROUP BY serial_number, measurement_time HAVING t >= ?3 AND t < ?4 ORDER BY t, serial_number",
                  tpf, 2, ipf, 2);
    } else if (http_query_str(r, "serial", sn, sizeof sn)) {
        const char *tp3[3] = { ss, es, sn };
        q_rows(b, "SELECT serial_number, CAST(strftime('%s', measurement_time) AS INTEGER) t, avg(power_3ph_kw),"
                  " avg(voltage_mppt1_v), avg(current_mppt1_a), avg(heatsink_temp_c), max(lifetime_energy_kwh)"
                  " FROM inverter_data WHERE received_at >= ?1 AND received_at < ?2 AND serial_number = ?3"
                  " GROUP BY serial_number, measurement_time ORDER BY t", tp3, 3, NULL, 0);
    } else {
        q_rows(b, "SELECT serial_number, CAST(strftime('%s', measurement_time) AS INTEGER) t, avg(power_3ph_kw),"
                  " NULL, NULL, round(avg(heatsink_temp_c), 1), NULL"           /* temperature: Temperature by panel */
                  " FROM inverter_data WHERE received_at >= ?1 AND received_at < ?2"
                  " GROUP BY serial_number, measurement_time ORDER BY t", tp, 2, NULL, 0);
    }
    sb_puts(b, "}");
}

/* daily energy: production meter vs sum of inverters (cached 5 minutes) */
static CRITICAL_SECTION g_cache_lock;
static sb g_daily_cache;
static int64_t g_daily_at;
static int g_daily_days;

static void api_energy_daily(const http_req *r, sb *b)
{
    int days = http_query_int(r, "days", 120);
    if (days < 1) days = 1;
    EnterCriticalSection(&g_cache_lock);
    if (g_daily_cache.n && time(NULL) - g_daily_at < 300 && g_daily_days == days) {
        sb_puts(b, g_daily_cache.s);
        LeaveCriticalSection(&g_cache_lock);
        return;
    }
    sb out;
    sb_init(&out);
    char since[40];
    iso_from_unix(time(NULL) - (int64_t)days * 86400, since, sizeof since, 1);
    int64_t ts = time(NULL) - (int64_t)days * 86400;
    sb_puts(&out, "{\"meter_columns\":[\"day\",\"pv_kwh\",\"load_kwh\",\"first\",\"last\"],\"meter\":");
    /* stored daily totals (energy_daily), with today refreshed first */
    rollup_now();
    char day0[16];
    {
        time_t t0 = (time_t)ts;
        struct tm lt;
        localtime_s(&lt, &t0);
        strftime(day0, sizeof day0, "%Y-%m-%d", &lt);
    }
    const char *tp1[1] = { day0 };
    q_rows_on(g_dbw, &g_dbw_lock, &out, "SELECT day, solar_kwh, home_kwh, first_ts, last_ts FROM energy_daily"
                                        " WHERE day >= ?1 ORDER BY day", tp1, 1, NULL, 0);
    /* each panel's energy per day (panel_daily), today refreshed first */
    panel_rollup_now();
    sb_puts(&out, ",\"panel_columns\":[\"day\",\"serial\",\"kwh\"],\"panels\":");
    q_rows_on(g_dbw, &g_dbw_lock, &out, "SELECT day, serial_number, kwh FROM panel_daily WHERE day >= ?1 ORDER BY day",
              tp1, 1, NULL, 0);
    sb_puts(&out, "}");
    sb_free(&g_daily_cache);
    g_daily_cache = out;
    g_daily_at = time(NULL);
    g_daily_days = days;
    if (!g_panel_daily_ready) g_daily_at = 0;    /* still filling panel_daily: don't keep a partial answer */
    sb_puts(b, out.s);
    LeaveCriticalSection(&g_cache_lock);
}

/* monthly energy: SunStrong's imported history plus this app's own stored monthly and
 * yearly totals (cached 1 minute) */
/* what the solar is worth, in dollars */
#include "pvsapp_money.inc"

static sb g_monthly_cache;
static int64_t g_monthly_at;

static void api_energy_monthly(sb *b)
{
    EnterCriticalSection(&g_cache_lock);
    if (g_monthly_cache.n && time(NULL) - g_monthly_at < 60) {
        sb_puts(b, g_monthly_cache.s);
        LeaveCriticalSection(&g_cache_lock);
        return;
    }
    sb out;
    sb_init(&out);
    sb_puts(&out, "{\"history_columns\":[\"month\",\"solar_kwh\",\"home_kwh\",\"grid_kwh\",\"source\"],\"history\":");
    q_rows(&out, "SELECT month, solar_kwh, consumption_kwh, grid_kwh, source FROM monthly_history ORDER BY month",
           NULL, 0, NULL, 0);
    /* yearly totals imported from CSV files (pvsapp_history.inc): shown for years without months */
    sb_puts(&out, ",\"history_years_columns\":[\"year\",\"solar_kwh\",\"home_kwh\",\"grid_kwh\",\"months\",\"source\"],\"history_years\":");
    q_rows(&out, "SELECT year, solar_kwh, consumption_kwh, grid_kwh, months, source FROM yearly_history ORDER BY year",
           NULL, 0, NULL, 0);
    /* this app's own totals (energy_monthly / energy_yearly), current period refreshed first */
    rollup_now();
    sb_puts(&out, ",\"own_columns\":[\"month\",\"solar_kwh\",\"home_kwh\",\"first\",\"last\"],\"own\":");
    q_rows_on(g_dbw, &g_dbw_lock, &out, "SELECT month, solar_kwh, home_kwh, first_ts, last_ts FROM energy_monthly ORDER BY month",
              NULL, 0, NULL, 0);
    sb_puts(&out, ",\"own_days_columns\":[\"day\",\"solar_kwh\",\"home_kwh\",\"first\",\"last\"],\"own_days\":");
    q_rows_on(g_dbw, &g_dbw_lock, &out, "SELECT day, solar_kwh, home_kwh, first_ts, last_ts FROM energy_daily ORDER BY day",
              NULL, 0, NULL, 0);
    sb_puts(&out, ",\"own_years_columns\":[\"year\",\"solar_kwh\",\"home_kwh\",\"first\",\"last\"],\"own_years\":");
    q_rows_on(g_dbw, &g_dbw_lock, &out, "SELECT year, solar_kwh, home_kwh, first_ts, last_ts FROM energy_yearly ORDER BY year",
              NULL, 0, NULL, 0);
    sb_puts(&out, ",");
    money_json(&out);
    sb_puts(&out, "}");
    sb_free(&g_monthly_cache);
    g_monthly_cache = out;
    g_monthly_at = time(NULL);
    sb_puts(b, out.s);
    LeaveCriticalSection(&g_cache_lock);
}

/* per-panel energy per local day for the last year, for the panel health trend:
 * [day, serial, kWh that day, lifetime kWh at the day's last report] (cached 10 minutes) */
static sb g_health_cache;
static int64_t g_health_at;

/* ?days=N: the last N days (default 366, the one kept in the cache), 0 = everything */
static void api_panels_health(sb *b, int days)
{
    if (days < 0) days = 366;
    EnterCriticalSection(&g_cache_lock);
    if (days == 366 && g_health_cache.n && time(NULL) - g_health_at < 600) {
        sb_puts(b, g_health_cache.s);
        LeaveCriticalSection(&g_cache_lock);
        return;
    }
    sb out;
    sb_init(&out);
    char since[16];
    {
        struct tm lt;
        APP_LOCALTIME((time_t)(time(NULL) - (days > 0 ? days : 36500) * 86400LL), &lt);
        strftime(since, sizeof since, "%Y-%m-%d", &lt);
    }
    const char *tp[1] = { since };
    panel_rollup_now();
    APP_LOCK(&g_dbw_lock);
    panel_temp_column(NULL);                      /* before the first rollup at start, too */
    APP_UNLOCK(&g_dbw_lock);
    sb_puts(&out, "{\"columns\":[\"day\",\"serial\",\"kwh\",\"lifetime_kwh\",\"temp_max_c\"],\"rows\":");
    q_rows_on(g_dbw, &g_dbw_lock, &out, "SELECT day, serial_number, kwh, lifetime_kwh, temp_max_c FROM panel_daily WHERE day >= ?1 ORDER BY day",
              tp, 1, NULL, 0);
    sb_puts(&out, "}");
    sb_puts(b, out.s);
    if (days == 366) {
        sb_free(&g_health_cache);
        g_health_cache = out;
        g_health_at = time(NULL);
        if (!g_panel_daily_ready) g_health_at = 0;   /* still filling panel_daily: don't keep a partial answer */
    } else sb_free(&out);
    LeaveCriticalSection(&g_cache_lock);
}

/* Missing-panel diagnostics */
static void api_diagnostics(sb *b)
{
    char t0[64], t1[64];
    q_text("SELECT min(received_at) FROM inverter_data", t0, sizeof t0);
    q_text("SELECT max(received_at) FROM inverter_data", t1, sizeof t1);
    sb_puts(b, "{");
    sb_printf(b, "\"expected_panels\":%d,", CFG.expected_panels);
    EnterCriticalSection(&g_state_lock);
    sb_printf(b, "\"reporting_now\":%zu,", S.n_inverters);
    double inv_now = 0, meter_now = PVS_NONE;
    for (size_t i = 0; i < S.n_inverters; i++) inv_now += S.inverters[i].lte_kwh;
    for (size_t i = 0; i < S.n_meters; i++)
        /* production meter model/serial ends in 'p' (consumption ends in 'c') */
        if (strlen(S.meters[i].model) && S.meters[i].model[strlen(S.meters[i].model) - 1] == 'p') meter_now = S.meters[i].net_lte_kwh;
    int have_now = S.have;
    LeaveCriticalSection(&g_state_lock);

    sb_printf(b, "\"distinct_serials_ever\":%.0f,", q_double("SELECT count(*) FROM panel_registry", NULL));
    sb_puts(b, "\"registry_columns\":[\"serial\",\"model\",\"first_seen\",\"last_seen\",\"last_index\",\"lifetime_kwh\",\"distinct_indexes\"],\"registry\":");
    q_rows(b, "SELECT r.serial_number, r.model, r.first_seen, r.last_seen, r.last_index, r.last_lifetime_kwh,"
              " (SELECT count(*) FROM panel_indexes p WHERE p.serial_number = r.serial_number)"
              " FROM panel_registry r ORDER BY r.serial_number", NULL, 0, NULL, 0);
    sb_puts(b, ",");

    /* energy reconciliation from the start of history */
    double inv_start = q_double("SELECT sum(m) FROM (SELECT min(lifetime_energy_kwh) m FROM inverter_data"
                                " WHERE received_at >= ?1 AND received_at < strftime('%Y-%m-%dT%H:%M:%S', ?1, '+1 day') GROUP BY serial_number)", t0);
    double meter_start = q_double("SELECT min(pv_en) FROM live_data WHERE received_at >= ?1 AND pv_en IS NOT NULL", t0);
    if (!have_now) {
        inv_now = q_double("SELECT sum(m) FROM (SELECT max(lifetime_energy_kwh) m FROM inverter_data GROUP BY serial_number)", NULL);
        meter_now = q_double("SELECT max(pv_en) FROM live_data", NULL);
    }
    j_kv_s(b, "history_start", t0[0] ? t0 : NULL, 1);
    j_kv_s(b, "history_end", t1[0] ? t1 : NULL, 1);
    j_kv_n(b, "inverters_kwh_start", inv_start, 1);
    j_kv_n(b, "inverters_kwh_now", inv_now, 1);
    j_kv_n(b, "meter_kwh_start", meter_start, 1);
    j_kv_n(b, "meter_kwh_now", meter_now, 1);
    sb_printf(b, "\"live_values\":%s", have_now ? "true" : "false");
    sb_puts(b, "}");
}

/* full varserver dump (live), cached 30 s */
static sb g_vars_cache;
static int64_t g_vars_at;

static void api_vars(sb *b, int *status)
{
    EnterCriticalSection(&g_cache_lock);
    if (!g_vars_cache.n || time(NULL) - g_vars_at > 30) {
        pvs_vars v;
        pvs_err e = pvs_get_varserver_vars(g_pvs, "/sys", &v);
        if (e) {
            LeaveCriticalSection(&g_cache_lock);
            *status = 502;
            sb_printf(b, "{\"error\":");
            sb_json_str(b, pvs_last_error());
            sb_puts(b, "}");
            return;
        }
        /* the few variables outside /sys (network status): match is a
         * substring search, so take only names that start with the prefix */
        static const char *extra[] = { "/net/", "/network/", "/metrics/", "/ess/" };
        for (size_t x = 0; x < sizeof extra / sizeof extra[0]; x++) {
            pvs_vars ev;
            if (pvs_get_varserver_vars(g_pvs, extra[x], &ev) == PVS_OK) {
                for (size_t k = 0; k < ev.count; k++)
                    if (!strncmp(ev.items[k].name, extra[x], strlen(extra[x])))
                        pvs_vars_set(&v, ev.items[k].name, ev.items[k].value);
                pvs_vars_free(&ev);
            }
        }
        sb out;
        sb_init(&out);
        sb_printf(&out, "{\"fetched_at\":%lld,\"count\":%zu,\"vars\":[", (long long)time(NULL), v.count);
        for (size_t i = 0; i < v.count; i++) {
            const char *val = v.items[i].value;
            /* don't show the Wi-Fi hotspot password on a web page */
            if (strstr(v.items[i].name, "wpa_key")) val = "(hidden)";
            if (i) sb_puts(&out, ",");
            sb_puts(&out, "[");
            sb_json_str(&out, v.items[i].name);
            sb_puts(&out, ",");
            sb_json_str(&out, val);
            sb_puts(&out, "]");
        }
        sb_puts(&out, "]}");
        pvs_vars_free(&v);
        sb_free(&g_vars_cache);
        g_vars_cache = out;
        g_vars_at = time(NULL);
    }
    sb_puts(b, g_vars_cache.s);
    LeaveCriticalSection(&g_cache_lock);
}

/* /api/mobile/summary for the phone app */
#include "pvsapp_mobile.inc"
/* remote access over WireGuard, /api/remote/... */
#include "pvsapp_remote.inc"
#include "pvsapp_refind.inc"
/* monthly history from CSV files: history_dir, Settings and /api/history/... */
#include "pvsapp_history.inc"

/* the network announcement (src/pvsapp_mdns.c) reports through the log */
static void mdns_log(int error, const char *msg) { if (error) LOG_WARN("%s", msg); else LOG_INFO("%s", msg); }

static void handler(const http_req *r, http_resp *resp, void *u)
{
    (void)u;
    if (strncmp(r->path, "/api/", 5)) return; /* static file */
    if (strcmp(r->method, "GET") && strncmp(r->path, "/api/history/", 13) && strcmp(r->path, "/api/prices")) {    /* only these take POST */
        resp->status = 405;
        sb_puts(&resp->body, "{\"error\":\"use GET\"}");
        return;
    }
    resp->status = 200;
    resp->content_type = "application/json";
    if (!strcmp(r->path, "/api/state")) api_state(&resp->body);
    else if (!strcmp(r->path, "/api/history/live")) api_history_live(r, &resp->body);
    else if (!strcmp(r->path, "/api/history/panels")) api_history_panels(r, &resp->body);
    else if (!strncmp(r->path, "/api/history/", 13)) api_history_admin(r, &resp->body, &resp->status);
    else if (!strcmp(r->path, "/api/energy/daily")) api_energy_daily(r, &resp->body);
    else if (!strcmp(r->path, "/api/energy/monthly")) api_energy_monthly(&resp->body);
    else if (!strcmp(r->path, "/api/prices")) api_prices(r, &resp->body, &resp->status);
    else if (!strcmp(r->path, "/api/panels/health")) api_panels_health(&resp->body, http_query_int(r, "days", 366));
    else if (!strcmp(r->path, "/api/diagnostics")) api_diagnostics(&resp->body);
    else if (!strcmp(r->path, "/api/mobile/summary")) api_mobile_summary(&resp->body);
    else if (!strcmp(r->path, "/api/mobile/day")) api_mobile_day(r, &resp->body, &resp->status);
    else if (!strcmp(r->path, "/api/mobile/pair")) api_mobile_pair(&resp->body);
    else if (!strcmp(r->path, "/api/mobile/endpoints")) api_mobile_endpoints(r, &resp->body);
    else if (!strcmp(r->path, "/api/mobile/setting")) api_mobile_setting(r, &resp->body, &resp->status);
    else if (!strncmp(r->path, "/api/remote/", 12)) api_remote(r, &resp->body, &resp->status);
    else if (!strcmp(r->path, "/api/vars")) api_vars(&resp->body, &resp->status);
    else if (!strcmp(r->path, "/api/devices")) {
        /* every device from the legacy device list, all fields, plus the state-change log */
        sb_puts(&resp->body, "{\"columns\":[\"serial\",\"device_type\",\"model\",\"panel\",\"state\",\"has_data\","
                             "\"last_data_time\",\"lifetime_kwh\",\"first_listed\",\"last_listed\",\"fields_json\"],\"rows\":");
        q_rows(&resp->body, "SELECT serial_number, device_type, model, panel_model, state, has_data, last_data_time,"
                            " lifetime_kwh, first_listed, last_listed, fields_json FROM pvs_device_list ORDER BY device_type, serial_number",
               NULL, 0, NULL, 0);
        sb_puts(&resp->body, ",\"datalogger_columns\":[\"received_at\",\"pvs_datatime\",\"dl_uptime\",\"dl_comm_err\","
                             "\"dl_err_count\",\"dl_skipped_scans\",\"dl_scan_time\",\"working_inverters\",\"silent_inverters\"],\"datalogger\":");
        q_rows(&resp->body, "SELECT received_at, pvs_datatime, dl_uptime, dl_comm_err, dl_err_count, dl_skipped_scans, dl_scan_time,"
                            " working_inverters, silent_inverters FROM datalogger_stats ORDER BY id DESC LIMIT 500", NULL, 0, NULL, 0);
        sb_puts(&resp->body, ",\"state_log\":");
        q_rows(&resp->body, "SELECT received_at, serial_number, device_type, state, has_data, last_data_time FROM device_state_log"
                            " ORDER BY id DESC LIMIT 500", NULL, 0, NULL, 0);
        sb_puts(&resp->body, "}");
    }
    else { resp->status = 404; sb_puts(&resp->body, "{\"error\":\"unknown endpoint\"}"); }
}

/* ------------------------------------------------------------------ */
/* main                                                               */
/* ------------------------------------------------------------------ */
static DWORD WINAPI connect_thread(LPVOID u)
{
    (void)u;
    /* setup + probe with retry: the PVS may be offline when we start */
    for (int attempt = 1;; attempt++) {
        pvs_err e = pvs_discover(g_pvs);
        if (!e) {
            const char *sn = pvs_serial_number(g_pvs);
            char pw[16];
            if (!CFG.password[0] && sn && strlen(sn) >= 5) {
                snprintf(pw, sizeof pw, "%s", sn + strlen(sn) - 5);
                LOG_INFO("No password configured; using the last 5 characters of the serial number");
            } else snprintf(pw, sizeof pw, "%s", CFG.password);
            e = pvs_setup(g_pvs, pw);
        }
        if (!e) e = pvs_probe(g_pvs);
        if (!e) { g_conn_err[0] = 0; break; }
        snprintf(g_conn_err, sizeof g_conn_err, "%s", pvs_last_error());
        LOG_ERR("Cannot reach PVS at %s (attempt %d): %s: %s. Retrying in 60 s", CFG.host, attempt, pvs_err_name(e), pvs_last_error());
        if (refind_failed()) continue;  /* found at a new address: try it now */
        Sleep(60000);
    }
    const pvs_firmware *fw = pvs_get_firmware(g_pvs);
    EnterCriticalSection(&g_state_lock);
    snprintf(S.serial, sizeof S.serial, "%s", fw->serial_number ? fw->serial_number : "");
    snprintf(S.ssid, sizeof S.ssid, "%s", fw->ssid ? fw->ssid : "");
    snprintf(S.lmac, sizeof S.lmac, "%s", fw->lmac ? fw->lmac : "");
    S.features = pvs_supported_features(g_pvs);
    LeaveCriticalSection(&g_state_lock);
    LOG_INFO("PVS serial %s, features %d", S.serial, S.features);
    refind_connected(S.serial);

    g_ws = pvs_get_websocket(g_pvs, 9002);
    pvs_ws_add_listener(g_ws, on_live, NULL);
    pvs_ws_add_state_listener(g_ws, on_ws_state, NULL);
    live_start();
    CreateThread(NULL, 0, poll_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, devices_thread, NULL, 0, NULL);
    return 0;
}

#ifdef PVS_REMOTE
int settings_remote_built = 1;      /* settings.h: the Away from home tab */
#else
int settings_remote_built = 0;
#endif

/* settings.h: Show everything as it is now (a paired phone may have changed it) */
int settings_show_everything_now(void) { return CFG.show_everything; }

/* settings.h: the electricity price as it is now, and a check of a price list's text */
void settings_price_now(char *out, size_t n)
{
    if (g_price_error[0] || !g_price_loaded)         /* leave a mistake visible */
        snprintf(out, n, "%s", CFG.electricity_price);
    else money_setting(out, n);
}

int settings_price_check(const char *setting, char *err, size_t n)
{
    double v;
    return price_setting(setting, &v, err, n) < 0 ? -1 : 0;
}

int settings_price_list_check(const char *text, char *err, size_t n)
{
    static price_list L;
    return price_list_parse(text, &L, err, n);
}

char *settings_price_list_now(void)
{
    APP_LOCK(&g_state_lock);
    char *t = g_price_loaded && g_prices_text ? strdup(g_prices_text) : NULL;
    APP_UNLOCK(&g_state_lock);
    return t;
}

void settings_price_list_saved(void)
{
    if (!g_dbw) return;
    APP_LOCK(&g_dbw_lock);
    db_exec(g_dbw, "DELETE FROM app_settings WHERE name = 'price_list'");
    APP_UNLOCK(&g_dbw_lock);
}

/* settings.h: the History tab's "Import files..." */
int settings_import_file(const char *path, char *msg, size_t n)
{
    if (!g_dbw) {
        snprintf(msg, n, "Save the settings first: pvsapp needs to be running to add history.");
        return -1;
    }
    hist_result r;
    if (history_import_file(path, HIST_KEEP, &r)) {     /* where other files overlap, theirs are kept */
        snprintf(msg, n, "%s", r.error);
        return -1;
    }
    hist_summary(&r, msg, n);
    return 0;
}

/* asks "Start pvsapp when you sign in?" once, for a pvsapp.ini that has no answer yet */
static DWORD WINAPI ask_startup_thread(LPVOID unused)
{
    (void)unused;
    HWND w = FindWindowA(TRAY_WINDOW_CLASS, NULL);
    int yes = settings_ask_startup(w && IsWindowVisible(w) ? w : NULL);
    LOG_INFO("Start with Windows: %s (change it in Settings)", yes ? "on" : "off");
    return 0;
}

int main(int argc, char **argv)
{
    /* started as administrator by the "Allow through Windows Firewall" button (firewall.c):
     * do only that, touching neither pvsapp.ini nor the database */
    if (argc == 2 && !_stricmp(argv[1], "--allow-firewall")) return fw_fix_elevated();
    InitializeCriticalSection(&g_log_lock);
    InitializeCriticalSection(&g_dbw_lock);
    InitializeCriticalSection(&g_dbr_lock);
    InitializeCriticalSection(&g_state_lock);
    InitializeCriticalSection(&g_cache_lock);
    sb_init(&g_daily_cache);
    sb_init(&g_vars_cache);
    sb_init(&g_monthly_cache);
    sb_init(&g_health_cache);

    char exe_dir[MAX_PATH], cfg[MAX_PATH];
    GetModuleFileNameA(NULL, exe_dir, MAX_PATH);
    char *sl = strrchr(exe_dir, '\\');
    if (sl) *sl = 0;
    /* arguments: [--console] [path\to\pvsapp.ini]
     * (--restarted <pid> is added by restart_now: wait for the old copy to exit) */
    int force_console = 0, test_crash = 0, start_tray = 0;
    snprintf(cfg, sizeof cfg, "%s\\pvsapp.ini", exe_dir);
    for (int i = 1; i < argc; i++) {
        if (!_stricmp(argv[i], "--console")) force_console = 1;
        else if (!_stricmp(argv[i], "--tray")) start_tray = 1;   /* Start with Windows */
        else if (!_stricmp(argv[i], "--test-crash")) test_crash = 1;
        else if (!_stricmp(argv[i], "--restarted") && i + 1 < argc) {
            HANDLE old = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)strtoul(argv[++i], NULL, 10));
            if (old) { WaitForSingleObject(old, 15000); CloseHandle(old); }
        }
        else snprintf(cfg, sizeof cfg, "%s", argv[i]);
    }
    g_force_console = force_console;
    {   /* absolute, so a restart finds the same file */
        char full[MAX_PATH];
        if (GetFullPathNameA(cfg, sizeof full, full, NULL)) snprintf(cfg, sizeof cfg, "%s", full);
        snprintf(g_cfg_path, sizeof g_cfg_path, "%s", cfg);
    }
    /* Started from a terminal: keep logging there (Ctrl+C stops). Started by
     * double-click or a shortcut (the console exists only for this process):
     * drop the console and use a log window with a tray icon instead. */
    DWORD procs[2];
    g_gui = !force_console && GetConsoleProcessList(procs, 2) <= 1;
    if (g_gui) {
        FreeConsole();
        /* the old console handles are now invalid, and Windows may reuse their
         * values for files opened later (such as the log), which would make
         * every line appear there twice: send stdout/stderr nowhere instead */
        freopen("NUL", "w", stdout);
        freopen("NUL", "w", stderr);
    }

    /* No pvsapp.ini yet: in window mode that is simply the first run (Settings
     * creates the file); in a terminal it is an error. */
    int have_cfg = load_config(cfg) == 0;
    if (!have_cfg && !g_gui) {
        char m[MAX_PATH + 96];
        snprintf(m, sizeof m, "Cannot read the configuration file %s (copy pvsapp.ini.example to pvsapp.ini).", cfg);
        return fail(2, m);
    }
    if (!CFG.web_root[0]) snprintf(CFG.web_root, sizeof CFG.web_root, "%s\\web", exe_dir);
    /* relative paths in the config are relative to the folder of pvsapp.exe,
     * so the app behaves the same whichever folder it is started from */
    resolve_path(CFG.database, sizeof CFG.database, exe_dir);
    resolve_path(CFG.log_file, sizeof CFG.log_file, exe_dir);
    resolve_path(CFG.web_root, sizeof CFG.web_root, exe_dir);
    resolve_path(CFG.history_dir, sizeof CFG.history_dir, exe_dir);
    if (CFG.expected_panels < 0) CFG.expected_panels = 0;
    if (CFG.poll_interval < 2) CFG.poll_interval = 2;
    if (CFG.commit_interval < 1) CFG.commit_interval = 1;
    g_log = fopen(CFG.log_file, "a");
    SetUnhandledExceptionFilter(crash_filter);     /* log crashes (crash_filter) */
    signal(SIGABRT, on_abort);

    /* One instance per database: a second copy would store every live reading
     * twice. The lock is a named mutex derived from the database's full path;
     * Windows releases it when the process exits, however it exits. */
    {
        char full[MAX_PATH];
        if (!GetFullPathNameA(CFG.database, sizeof full, full, NULL)) snprintf(full, sizeof full, "%s", CFG.database);
        unsigned long long h = 1469598103934665603ULL;                   /* FNV-1a, case-insensitive */
        for (const char *c = full; *c; c++) { h ^= (unsigned char)tolower((unsigned char)*c); h *= 1099511628211ULL; }
        char name[64];
        snprintf(name, sizeof name, "Local\\pvsapp-%016llx", h);
        HANDLE m = g_instance_mutex = CreateMutexA(NULL, FALSE, name);  /* kept open for the life of the process */
        if (m && GetLastError() == ERROR_ALREADY_EXISTS) {
            /* bring the running copy's window to the front, if it has one */
            HWND w = FindWindowA(TRAY_WINDOW_CLASS, NULL);
            if (w && !start_tray) {     /* not at sign-in: a second copy started by hand */
                DWORD pid = 0;
                GetWindowThreadProcessId(w, &pid);
                AllowSetForegroundWindow(pid);
                PostMessageA(w, TRAY_MSG_SHOW, 0, 0);
            }
            LOG_ERR("pvsapp is already running with database %s; this copy is exiting. "
                    "Dashboard: http://localhost:%d/", full, CFG.http_port);
            return 3;
        }
    }

    char url[160];
    snprintf(url, sizeof url, "http://%s:%d/",
             !strcmp(CFG.http_bind, "0.0.0.0") || !strcmp(CFG.http_bind, "127.0.0.1") ? "localhost" : CFG.http_bind, CFG.http_port);
    if (g_gui) {
        /* a shortcut set to "Run: Minimized" starts straight in the tray */
        STARTUPINFOA si;
        GetStartupInfoA(&si);
        int hidden = (si.dwFlags & STARTF_USESHOWWINDOW) &&
                     (si.wShowWindow == SW_SHOWMINNOACTIVE || si.wShowWindow == SW_SHOWMINIMIZED ||
                      si.wShowWindow == SW_MINIMIZE || si.wShowWindow == SW_HIDE);
        static char example[MAX_PATH + 16];
        snprintf(example, sizeof example, "%s\\pvsapp.ini.example", exe_dir);
        tray_opts to = { "Solar collector", url, CFG.log_file, cfg,
                         GetFileAttributesA(example) != INVALID_FILE_ATTRIBUTES ? example : NULL,
                         hidden || start_tray,
                         CFG.host[0] ? NULL : "Welcome! Enter your PVS's address, or click Find automatically. "
                                              "Then click Save and restart.",
                         shutdown_now, restart_now, app_snapshot };
        if (tray_start(&to)) g_gui = 0;   /* no window: keep running, log file only */
        /* Start with Windows: keep the registry in step with pvsapp.ini (follows a moved
         * folder), or ask once if it was never chosen. A first run asks when Settings is
         * saved instead (settings.c). */
        if (g_gui && have_cfg) {
            if (CFG.start_with_windows[0]) settings_apply_startup(cfg, CFG.start_with_windows);
            else if (CFG.host[0]) {
                HANDLE t = CreateThread(NULL, 0, ask_startup_thread, NULL, 0, NULL);
                if (t) CloseHandle(t);
            }
        }
    }

    LOG_INFO("========================================");
    LOG_INFO("PVS APP (libpvs %s)", PVS_VERSION);
    LOG_INFO("Config:   %s", cfg);
    LOG_INFO("PVS:      %s", CFG.host);
    LOG_INFO("Database: %s", CFG.database);
    pvs_set_log_handler(lib_log, NULL);

    if (!CFG.host[0] && g_gui) {
        /* first run: the window shows Settings; saving restarts the app */
        LOG_INFO("No PVS address set yet: waiting for Settings");
        for (;;) Sleep(INFINITE);
    }
    if (!CFG.host[0]) {
        char m[MAX_PATH + 96];
        snprintf(m, sizeof m, "The PVS address (host) is not set in %s.", cfg);
        return fail(2, m);
    }
    if (db_open()) return fail(1, "Cannot open the database (see the log for the reason).");
    hist_token_init();
    panel_map_load();
    money_load(cfg);
    settings_load();
    import_history();
    {   /* did the previous run stop cleanly? (running = 1 is cleared by every clean stop) */
        char was[8], alive[32];
        meta_get("running", was, sizeof was);
        meta_get("alive_at", alive, sizeof alive);
        if (!strcmp(was, "1")) {
            char when[48] = "unknown";
            if (alive[0]) {
                time_t t = (time_t)strtoll(alive, NULL, 10);
                struct tm lt;
                localtime_s(&lt, &t);
                strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &lt);
            }
            LOG_WARN("The previous run did not stop cleanly; its last sign of life was at %s. If there is no CRASH line"
                     " before this start, it was ended from outside: Task Manager, Windows, or the program that started it.", when);
        }
        meta_set("running", "1");
        mark_alive();
        db_exec(g_dbw, "COMMIT");
        db_exec(g_dbw, "BEGIN");
    }
    SetConsoleCtrlHandler(on_ctrl, TRUE);

    refind_init();                    /* the PVS's address found last time, if it moved */
    g_pvs = pvs_new(CFG.host, CFG.user, CFG.password[0] ? CFG.password : NULL);
    CreateThread(NULL, 0, commit_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, compact_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, energy_thread, NULL, 0, NULL);
    if (test_crash) CreateThread(NULL, 0, test_crash_thread, NULL, 0, NULL);
    CreateThread(NULL, 0, connect_thread, NULL, 0, NULL);

    LOG_INFO("Dashboard: %s  (%s)", url, g_gui ? "closing this window keeps pvsapp running in the tray; use Stop and exit to stop it" : "Ctrl+C to stop");
    mdns_start(CFG.http_bind, CFG.http_port, mdns_log);   /* lets the phone app find pvsapp */
    remote_start();                                       /* WireGuard for phones away from home */
    if (httpd_run(CFG.http_bind, CFG.http_port, CFG.web_root, handler, NULL)) {
        char m[200];
        snprintf(m, sizeof m, "Cannot listen on %s:%d. Is another program using that port? Change http_port in pvsapp.ini.", CFG.http_bind, CFG.http_port);
        if (!g_gui) return fail(1, m);
        /* window mode: keep collecting and let the user pick another port */
        LOG_ERR("%s", m);
        snprintf(m, sizeof m, "The dashboard can't use port %d: another program is using it. "
                 "Choose another port on the Dashboard tab, then Save and restart.", CFG.http_port);
        tray_open_settings(m);
        for (;;) Sleep(INFINITE);
    }
    return 0;
}
