/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_history.inc - adding history from CSV files: SunStrong's data export, the
 * dashboard's own CSV downloads, or a table you made yourself.
 *
 * #included by windows/app/pvsapp.c, linux/pvsapp.c and macos/pvsapp.c after
 * pvsapp_remote.inc (it uses their globals and helpers, and r_host_ok).
 *
 * Where files come from:
 *   - history_dir in pvsapp.ini: every *.csv there is read at each start (import_history).
 *   - the dashboard's History tab: files dropped there are sent to POST /api/history/import.
 *     Changes from the dashboard need admin_password (pvsapp.ini); without one they are off.
 *   - on Windows also Settings > History > Import files... (history_import_file).
 *
 * What a file can hold (found from its first line, which names the columns):
 *   - Energy totals: one column with the period and at least one of solar (production,
 *     produced, generation, yield, pv), home use (consumption, home, use, load) and grid
 *     (grid, net: positive = bought), in kWh (or Wh / MWh when the header says so). Periods:
 *     "2024-05" (a month), "2024-05-17" / "2024/05/17" with an optional time (a day, hour or
 *     15 minutes: added up per month, and only months with every day present are kept), or
 *     "2024" (a year). Stored in monthly_history and yearly_history. Columns in kW or W
 *     (power, not energy) are not used; rows marked "so far" (the dashboard's period in
 *     progress) and empty or "No Data" values are skipped.
 *   - Readings, one a minute (the dashboard's Through the day CSV): unix_time, solar_kw,
 *     grid_kw, home_kw and the meters' lifetime counters solar_lifetime_kwh,
 *     grid_net_lifetime_kwh, home_lifetime_kwh. Stored in live_data, one row a minute.
 *   - Panel reports (the dashboard's Each panel CSV): unix_time, serial, ac_kw, dc_kw, dc_v,
 *     dc_a, ac_v, ac_a, freq_hz, temp_c, lifetime_kwh. Stored in inverter_data.
 *   Only unix_time and one value are needed in a row (solar_lifetime_kwh in readings, ac_kw
 *   in panel reports): other columns can be missing or empty, and are stored as missing.
 *   The separator may be a comma, a semicolon or a tab; with a semicolon or tab, a decimal
 *   comma is fine.
 *
 * Rules that keep a file from damaging what pvsapp has:
 *   - What pvsapp measured itself is never changed or removed: rows for minutes or panel
 *     reports it already has are left out (`measured`).
 *   - Rows added from a file are labelled with its name (import_source, source), so
 *     removing the file takes out exactly what it added; adding a file with the same name
 *     again replaces what it added before. Live-data compaction leaves them alone.
 *   - Where an earlier file already added the same minutes, reports or periods, the caller
 *     chooses: HIST_CHECK only counts (nothing is written), HIST_KEEP keeps the earlier
 *     file's rows, HIST_REPLACE replaces them.
 *   - Times that haven't passed yet (and periods that haven't ended) are left out, and so
 *     are times before 2000, impossible values and panels this system doesn't have.
 * Day, month and year totals and each panel's daily energy are then worked out again for
 * the times that changed, from the stored readings, as for pvsapp's own. */

#define HIST_MAX_FILE   (16 * 1024 * 1024)
#define HIST_MAX_MONTHS 2400
#define HIST_MAX_YEARS  220
#define HIST_MAX_ROWS   400000
#define HIST_CHUNK      1000            /* rows per hold of the database lock */
#define HIST_OLDEST     946684800       /* 2000-01-01: anything earlier is a mistake */

#ifndef _WIN32
#include <dirent.h>
#include <strings.h>
#endif

enum { HIST_CHECK, HIST_KEEP, HIST_REPLACE };
enum { HK_ENERGY, HK_LIVE, HK_PANELS };

typedef struct { char source[96]; int count; } hist_conflict;

typedef struct {
    int kind, mode;
    int months, years, skipped_incomplete;  /* energy files: periods added (or, checking, to add) */
    int rows;                   /* data rows read */
    int added;                  /* readings or reports added (or, checking, to add) */
    int measured;               /* left out: pvsapp measured these itself */
    int kept;                   /* left out: an earlier file added them (HIST_KEEP) */
    int replaced;               /* replaced what an earlier file added (HIST_REPLACE) */
    int future;                 /* left out: the time hasn't passed, or the period hasn't ended */
    int invalid;                /* left out: before 2000, or an impossible value */
    int unknown;                /* left out: a panel this system doesn't have */
    int nconf;                  /* earlier files with the same times, and how many */
    hist_conflict conf[6];
    char first[12], last[12];   /* the file's first and last period or day */
    char error[240];
} hist_result;

typedef struct {
    char m[8];
    double v[3];                  /* solar, home, grid in kWh */
    int has[3];
    unsigned days;                /* bit per day seen (day rows) */
    int monthly;                  /* a whole-month row was seen */
    int rows;                     /* rows for this month */
} hist_month;

typedef struct {
    char y[8];
    double v[3];
    int has[3];
    int months;                   /* months with data, if the file says (0 = not given) */
} hist_year;

static char g_hist_token[48];     /* changes need it: see /api/history/imports */

static void hist_token_init(void)
{
    unsigned char r[18];
    int ok = 0;
#ifdef _WIN32
    /* RtlGenRandom (advapi32), declared here to avoid pulling in more headers */
    extern unsigned char __stdcall SystemFunction036(void *, unsigned long);
    ok = SystemFunction036(r, sizeof r) != 0;
#else
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) { ok = fread(r, 1, sizeof r, f) == sizeof r; fclose(f); }
#endif
    if (!ok) for (size_t i = 0; i < sizeof r; i++) r[i] = (unsigned char)(rand() ^ (int)time(NULL) >> (i % 8));
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof r; i++) { g_hist_token[2 * i] = hex[r[i] >> 4]; g_hist_token[2 * i + 1] = hex[r[i] & 15]; }
    g_hist_token[2 * sizeof r] = 0;
}

static void h_lower(char *s) { for (; *s; s++) *s = (char)tolower((unsigned char)*s); }

/* split one CSV line into cells (quotes allowed); returns the count */
static int h_cells(char *line, char sep, char **cell, int max)
{
    int n = 0;
    char *p = line;
    while (n < max) {
        while (*p == ' ') p++;
        char *out = p, *start = p;
        if (*p == '"') {                             /* "quoted, with ""escaped"" quotes" */
            p++;
            for (;;) {
                if (!*p) break;
                if (*p == '"' && p[1] == '"') { *out++ = '"'; p += 2; continue; }
                if (*p == '"') { p++; break; }
                *out++ = *p++;
            }
            while (*p && *p != sep) p++;
        } else {
            while (*p && *p != sep) out++, p++;
        }
        char end = *p;
        *out = 0;
        while (out > start && (out[-1] == ' ' || out[-1] == '\r')) *--out = 0;
        cell[n++] = start;
        if (!end) break;
        p++;
    }
    return n;
}

/* a number in kWh; PVS_NONE for empty, "No Data", "null", ... */
static double h_number(const char *s, char sep)
{
    /* the decimal mark: with both . and , the last one (1,234.5 or 1.234,5); a comma alone
     * only in files separated by ; or tabs (12,5), where a comma can't separate cells */
    const char *ld = strrchr(s, '.'), *lc = strrchr(s, ',');
    char dec = ld && lc ? (ld > lc ? '.' : ',') : lc && sep != ',' ? ',' : '.';
    char buf[64];
    size_t k = 0;
    for (const char *p = s; *p && k + 1 < sizeof buf; p++) {
        if (*p == ' ' || *p == '\'' || *p == '"') continue;
        if (*p == '.' || *p == ',') {
            if (*p == dec) buf[k++] = '.';      /* other marks separate thousands */
            continue;
        }
        buf[k++] = *p;
    }
    buf[k] = 0;
    if (!k) return PVS_NONE;
    char *e;
    double v = strtod(buf, &e);
    return e == buf || *e ? PVS_NONE : v;
}

/* Dates with the year last: day first (31/01/2019, 31.01.2019) or month first (1/31/2019).
 * Decided once per file: a first number above 12 means day first, a second one above 12
 * month first; with neither, month first (US style, as SunStrong writes it). */
static int h_guess_dmy(const char *text)
{
    for (const char *p = text; *p; p++) {
        if (!isdigit((unsigned char)*p) || (p > text && isdigit((unsigned char)p[-1]))) continue;
        char *e;
        long a = strtol(p, &e, 10);
        if (e - p > 2 || (*e != '/' && *e != '.' && *e != '-')) continue;
        char s1 = *e;
        const char *q = e + 1;
        long b = strtol(q, &e, 10);
        if (e == q || e - q > 2 || *e != s1 || !isdigit((unsigned char)e[1])) continue;
        long y = strtol(e + 1, &e, 10);
        if (y < 1990 || y > 2200) continue;
        if (a > 12 && b <= 12) return 1;
        if (b > 12 && a <= 12) return 0;
    }
    return 0;
}

/* "2019-01", "2019/01", "2019-01-31", "2019-01-31T00:00", "01/2019", "1.2019", "31/01/2019",
 * "1/31/2019": 1 = a month, 2 = a day (or shorter: *day set), 0 = not a date; "2019": 3 = a
 * year (ym is then "2019") */
static int h_period(const char *s, char ym[8], int *day, int dmy)
{
    while (*s == ' ') s++;
    int y, m, d = 0;
    if (strspn(s, "0123456789") == 4 && (!s[4] || s[4] == ' ')) {
        y = atoi(s);
        if (y < 1990 || y > 2200) return 0;
        snprintf(ym, 8, "%04d", y);
        return 3;
    }
    if (strlen(s) >= 7 && isdigit((unsigned char)s[0]) && isdigit((unsigned char)s[3])
        && (s[4] == '-' || s[4] == '/' || s[4] == '.') && isdigit((unsigned char)s[5])) {
        const char *p = s + 5;                  /* year first */
        y = atoi(s);
        m = (int)strtol(p, (char **)&p, 10);
        if (*p == s[4]) d = atoi(p + 1);
        else if (*p == '-' || *p == '/') return 0;
    } else {                                    /* year last */
        char *e;
        long a = strtol(s, &e, 10), b = 0;
        if (e == s || e - s > 2 || (*e != '/' && *e != '.' && *e != '-')) return 0;
        char sp = *e;
        const char *q = e + 1;
        long c = strtol(q, &e, 10);
        if (e == q) return 0;
        if (*e == sp) {                         /* three parts */
            q = e + 1;
            b = strtol(q, &e, 10);
            if (e - q != 4) return 0;
            y = (int)b;
            m = (int)(dmy ? c : a);
            d = (int)(dmy ? a : c);
            if (d < 1) return 0;
        } else {
            if (e - q != 4) return 0;
            y = (int)c;
            m = (int)a;
        }
    }
    if (y < 1990 || y > 2200 || m < 1 || m > 12) return 0;
    snprintf(ym, 8, "%04d-%02d", y, m);
    if (d) {
        if (d < 1 || d > 31) return 0;
        *day = d;
        return 2;
    }
    return 1;
}

static int h_days_in_month(const char *ym)
{
    int y = atoi(ym), m = atoi(ym + 5);
    static const int dm[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    return m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0) ? 29 : dm[m - 1];
}

/* which energy a header names: 0 solar, 1 home, 2 grid, -1 none; *scale converts to kWh */
static int h_role(const char *header, double *scale)
{
    char h[128];
    snprintf(h, sizeof h, "%s", header);
    h_lower(h);
    *scale = 1;
    if (strstr(h, "mwh")) *scale = 1000;
    else if (strstr(h, "kwh")) *scale = 1;
    else if (strstr(h, "wh")) *scale = 0.001;
    else if (strstr(h, "(kw)") || strstr(h, "(w)") || strstr(h, "_kw") || strstr(h, "power")) return -1;
    if (strstr(h, "storage") || strstr(h, "battery") || strstr(h, "lifetime")) return -1;
    /* English first; also German, Dutch, French, Spanish and Portuguese words */
    static const char *solar[] = { "solar", "produ", "generat", "yield", "pv", "ertrag", "erzeug", "opbrengst",
                                   "gera", "rendimiento" };
    static const char *home[] = { "consum", "home", "usage", "use", "load", "verbrauch", "verbruik", "consom",
                                  "casa", "maison", "haus" };
    static const char *grid[] = { "grid", "net", "rede", "seau", "red " };
    for (size_t i = 0; i < sizeof solar / sizeof *solar; i++) if (strstr(h, solar[i])) return 0;
    for (size_t i = 0; i < sizeof home / sizeof *home; i++) if (strstr(h, home[i])) return 1;
    for (size_t i = 0; i < sizeof grid / sizeof *grid; i++) if (strstr(h, grid[i])) return 2;
    return -1;
}

static int h_is_period_header(const char *header)
{
    char h[64];
    snprintf(h, sizeof h, "%s", header);
    h_lower(h);
    return strstr(h, "date") || strstr(h, "time") || strstr(h, "month") || strstr(h, "perio")
        || strstr(h, "datum") || strstr(h, "data") || strstr(h, "fecha") || strstr(h, "monat")
        || strstr(h, "mois") || strstr(h, "maand") || !strcmp(h, "mes") || !strcmp(h, "dia")
        || strstr(h, "day") || !strcmp(h, "year");
}

/* write the complete months to monthly_history; caller holds g_dbw_lock */

/* ---------------- bookkeeping shared by the three kinds of file ---------------- */

static void h_conflict(hist_result *res, const char *src)
{
    const int max = (int)(sizeof res->conf / sizeof *res->conf);
    for (int i = 0; i < res->nconf; i++)
        if (!strcmp(res->conf[i].source, src)) { res->conf[i].count++; return; }
    if (res->nconf < max) {
        snprintf(res->conf[res->nconf].source, sizeof res->conf[0].source, "%s", src);
        res->conf[res->nconf++].count = 1;
    } else {
        snprintf(res->conf[max - 1].source, sizeof res->conf[0].source, "(other files)");
        res->conf[max - 1].count++;
    }
}

static int h_conflicts(const hist_result *res)
{
    int n = 0;
    for (int i = 0; i < res->nconf; i++) n += res->conf[i].count;
    return n;
}

static void h_range(hist_result *res, const char *key)
{
    if (!res->first[0] || strcmp(key, res->first) < 0) snprintf(res->first, sizeof res->first, "%s", key);
    if (strcmp(key, res->last) > 0) snprintf(res->last, sizeof res->last, "%s", key);
}

/* local "YYYY-MM-DD" of t */
static void h_daykey(int64_t t, char *out, size_t n)
{
    struct tm lt;
    APP_LOCALTIME((time_t)t, &lt);
    strftime(out, n, "%Y-%m-%d", &lt);
}

/* the column whose header is exactly `name` (headers are lower case), or -1 */
static int h_find(char hdr[][48], int n, const char *name)
{
    for (int i = 0; i < n; i++) if (!strcmp(hdr[i], name)) return i;
    return -1;
}

/* The time of readings and panel reports: unix_time (seconds since 1970, UTC), or else a
 * local date and time a person can type in a spreadsheet, in a column named time_local
 * (as in the dashboard's Each panel CSV), local_time, datetime, date_time, timestamp, time
 * or date. *local is set for the second kind. -1 when there is neither. */
static int h_time_col(char hdr[][48], int n, int *local)
{
    static const char *names[] = { "time_local", "local_time", "datetime", "date_time", "timestamp", "time", "date" };
    *local = 0;
    int c = h_find(hdr, n, "unix_time");
    if (c >= 0) return c;
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if ((c = h_find(hdr, n, names[i])) >= 0) { *local = 1; return c; }
    return -1;
}

/* For local times written 5/3/2019: day first (1) or month first (0), worked out from the
 * whole file (a first number over 12 can only be a day). Month first when nothing tells. */
static int h_dayfirst(const char *text, int col, char sep)
{
    char line[1024], *cell[32];
    int dayfirst = 0;
    for (const char *p = text; p && *p;) {
        size_t l = strcspn(p, "\r\n");
        snprintf(line, sizeof line, "%.*s", (int)(l < sizeof line ? l : sizeof line - 1), p);
        p += l;
        while (*p == '\r' || *p == '\n') p++;
        int nc = h_cells(line, sep, cell, 32), a, b;
        if (nc > col && sscanf(cell[col], "%d/%d/", &a, &b) == 2 && a <= 31) {
            if (a > 12) dayfirst = 1;
            else if (b > 12) return 0;
        }
    }
    return dayfirst;
}

/* A row's time as unix seconds. Local times: 2019-06-15 13:00 (or 13:00:00, or with a T),
 * 2019/06/15 13:00, 15.06.2019 13:00, 6/15/2019 1:00 PM or 15/6/2019 13:00 (see h_dayfirst),
 * in the time zone of the computer pvsapp runs on. 0 when it can't be read. */
static int h_row_time(const char *s, int local, int dayfirst, long long *t)
{
    while (*s == ' ' || *s == '"') s++;
    if (!local) {
        char *e;
        *t = strtoll(s, &e, 10);
        while (*e == ' ' || *e == '"') e++;
        return e != s && !*e;
    }
    int a = 0, b = 0, c = 0, h = 0, mi = 0, se = 0, y, mo, d, k;
    char sep1 = 0;
    if ((k = sscanf(s, "%d%c%d%*c%d", &a, &sep1, &b, &c)) != 4 || (sep1 != '-' && sep1 != '/' && sep1 != '.')) return 0;
    const char *tp = s + strcspn(s, " T");
    if (*tp) {
        tp++;
        while (*tp == ' ') tp++;
        if (sscanf(tp, "%d:%d:%d", &h, &mi, &se) < 2) return 0;
        if (strchr(tp, 'P') || strchr(tp, 'p')) { if (h < 12) h += 12; }
        else if ((strchr(tp, 'A') || strchr(tp, 'a')) && h == 12) h = 0;
    }
    if (a > 31) { y = a; mo = b; d = c; }                       /* 2019-06-15, 2019/06/15 */
    else if (sep1 == '.' || (sep1 == '/' && dayfirst) || sep1 == '-') { d = a; mo = b; y = c; }   /* 15.06.2019, 15/6/2019 */
    else { mo = a; d = b; y = c; }                              /* 6/15/2019 */
    if (y < 100) y += 2000;
    if (y < 2000 || y > 2200 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59 || se < 0 || se > 60) return 0;
    struct tm lt = { 0 };
    lt.tm_year = y - 1900; lt.tm_mon = mo - 1; lt.tm_mday = d;
    lt.tm_hour = h; lt.tm_min = mi; lt.tm_sec = se; lt.tm_isdst = -1;
    time_t v = mktime(&lt);
    if (v == (time_t)-1 || lt.tm_mday != d) return 0;            /* 31 June and the like */
    *t = (long long)v;
    return 1;
}

/* a number that must be within [lo, hi]. PVS_NONE when the file has no such column or the
 * cell is empty: that value is stored as missing. Text that isn't a number, or a number out
 * of range, sets *bad. (PVS_NONE is itself NAN, so the two can't share the return value.) */
static double h_value(char **cell, int n, int col, char sep, double lo, double hi, int *bad)
{
    if (col < 0 || col >= n || !cell[col][strspn(cell[col], " \"")]) return PVS_NONE;
    double v = h_number(cell[col], sep);
    if (PVS_IS_NONE(v) || !isfinite(v) || v < lo || v > hi) { *bad = 1; return PVS_NONE; }
    return v;
}

/* why nothing could be added, when every row was left out before touching the database */
static int h_nothing(hist_result *res, const char *what)
{
    if (!res->rows) {
        snprintf(res->error, sizeof res->error, "No rows with a time and %s were found in this file.", what);
        return -1;
    }
    char why[180] = "";
    size_t o = 0;
    if (res->future) o += (size_t)snprintf(why + o, sizeof why - o, "%s%d for times that haven't passed yet", o ? ", " : "", res->future);
    if (res->invalid && o < sizeof why) o += (size_t)snprintf(why + o, sizeof why - o, "%s%d with impossible values or times", o ? ", " : "", res->invalid);
    if (res->unknown && o < sizeof why) o += (size_t)snprintf(why + o, sizeof why - o, "%s%d from panels this system doesn't have", o ? ", " : "", res->unknown);
    snprintf(res->error, sizeof res->error, "None of the %d row%s can be added (%s).", res->rows, res->rows == 1 ? "" : "s", why);
    return -1;
}

static int h_has_column(const char *table, const char *column)
{
    char sql[96];
    snprintf(sql, sizeof sql, "PRAGMA table_info(%s)", table);
    sqlite3_stmt *st = prep(g_dbw, sql);
    int has = 0;
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char *c = sqlite3_column_text(st, 1);
        if (c && !strcmp((const char *)c, column)) has = 1;
    }
    if (st) sqlite3_finalize(st);
    return has;
}

/* at start: the columns and tables imported history needs (cheap after the first time) */
static void hist_db_init(void)
{
    APP_LOCK(&g_dbw_lock);
    if (!h_has_column("live_data", "import_source")) {
        LOG_INFO("Adding import_source to live_data and inverter_data (once; a large database takes a moment)");
        db_exec(g_dbw, "ALTER TABLE live_data ADD COLUMN import_source TEXT");
    }
    if (!h_has_column("inverter_data", "import_source")) db_exec(g_dbw, "ALTER TABLE inverter_data ADD COLUMN import_source TEXT");
    db_exec(g_dbw, "CREATE INDEX IF NOT EXISTS idx_live_import ON live_data(import_source) WHERE import_source IS NOT NULL");
    db_exec(g_dbw, "CREATE INDEX IF NOT EXISTS idx_inverter_import ON inverter_data(import_source) WHERE import_source IS NOT NULL");
    /* yearly totals from CSV files, shown for years without months; months = months with data, if known */
    db_exec(g_dbw, "CREATE TABLE IF NOT EXISTS yearly_history (year TEXT PRIMARY KEY, solar_kwh REAL, consumption_kwh REAL,"
                   " grid_kwh REAL, months INTEGER, source TEXT, imported_at TEXT)");
    db_exec(g_dbw, "COMMIT");
    db_exec(g_dbw, "BEGIN");
    APP_UNLOCK(&g_dbw_lock);
}

/* the stored day/month/year totals that cover [a, b] (energy) or its days (panels), taken
 * out so that they are worked out again from what is left. Caller holds g_dbw_lock. */
static void h_clear_periods(int64_t a, int64_t b, int panels)
{
    char ka[16], kb[16], sql[160];
    struct tm la, lb;
    APP_LOCALTIME((time_t)a, &la);
    APP_LOCALTIME((time_t)b, &lb);
    for (int u = R_DAY; u <= (panels ? R_DAY : R_YEAR); u++) {
        strftime(ka, sizeof ka, ROLL_FMT[u], &la);
        strftime(kb, sizeof kb, ROLL_FMT[u], &lb);
        if (panels) snprintf(sql, sizeof sql, "DELETE FROM panel_daily WHERE day >= ?1 AND day <= ?2");
        else snprintf(sql, sizeof sql, "DELETE FROM %s WHERE %s >= ?1 AND %s <= ?2", ROLL_TABLE[u], ROLL_KEY[u], ROLL_KEY[u]);
        sqlite3_stmt *st = prep(g_dbw, sql);
        if (!st) continue;
        bind_s(st, 1, ka);
        bind_s(st, 2, kb);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
}

/* after a change: save the recalculated totals now, and drop the dashboard's cached answers */
static void h_changed(void)
{
    APP_LOCK(&g_dbw_lock);
    db_exec(g_dbw, "COMMIT");
    db_exec(g_dbw, "BEGIN");
    APP_UNLOCK(&g_dbw_lock);
    g_monthly_at = 0; g_daily_at = 0; g_health_at = 0;
}

/* Take out everything a file added (rows labelled `src`), and work out the totals of those
 * times again. removed[]: readings, panel reports, months, years. */
static void h_remove_source(const char *src, int removed[4])
{
    int64_t la = 0, lb = -1, pa = 0, pb = -1;
    int n[4] = { 0 };
    static const char *range[2] = {
        "SELECT min(pvs_timestamp), max(pvs_timestamp) FROM live_data WHERE import_source = ?1",
        "SELECT min(CAST(strftime('%s', measurement_time) AS INTEGER)), max(CAST(strftime('%s', measurement_time) AS INTEGER))"
        " FROM inverter_data WHERE import_source = ?1" };
    static const char *del[4] = {
        "DELETE FROM live_data WHERE import_source = ?1", "DELETE FROM inverter_data WHERE import_source = ?1",
        "DELETE FROM monthly_history WHERE source = ?1", "DELETE FROM yearly_history WHERE source = ?1" };
    APP_LOCK(&g_dbw_lock);
    for (int k = 0; k < 2; k++) {
        sqlite3_stmt *st = prep(g_dbw, range[k]);
        if (!st) continue;
        bind_s(st, 1, src);
        if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL) {
            if (k == 0) { la = sqlite3_column_int64(st, 0); lb = sqlite3_column_int64(st, 1); }
            else { pa = sqlite3_column_int64(st, 0); pb = sqlite3_column_int64(st, 1); }
        }
        sqlite3_finalize(st);
    }
    for (int k = 0; k < 4; k++) {
        sqlite3_stmt *st = prep(g_dbw, del[k]);
        if (!st) continue;
        bind_s(st, 1, src);
        if (sqlite3_step(st) == SQLITE_DONE) n[k] = sqlite3_changes(g_dbw);
        sqlite3_finalize(st);
    }
    if (n[0] && lb >= la) h_clear_periods(la, lb, 0);
    if (n[1] && pb >= pa) h_clear_periods(pa, pb, 1);
    db_exec(g_dbw, "COMMIT");
    db_exec(g_dbw, "BEGIN");
    APP_UNLOCK(&g_dbw_lock);
    if (n[0] && lb >= la) rollup_range(la, lb + 1);
    if (n[1] && pb >= pa) panel_rollup_range(pa, pb + 1);
    h_changed();
    if (removed) memcpy(removed, n, sizeof n);
    if (n[0] || n[1] || n[2] || n[3])
        LOG_INFO("History: removed %s (%d readings, %d panel reports, %d months, %d years)", src, n[0], n[1], n[2], n[3]);
}

/* ---------------- energy totals: months and years ---------------- */

/* store (or count) the complete months and the years. Caller holds g_dbw_lock. */
static void h_store_energy(hist_month *ms, int nm, hist_year *ys, int ny, const char *source, int mode, hist_result *res)
{
    char now[40];
    iso_from_unix(time(NULL), now, sizeof now, 1);
    for (int pass = 0; pass < 2; pass++) {
        sqlite3_stmt *get = prep(g_dbw, pass ? "SELECT source FROM yearly_history WHERE year = ?1"
                                             : "SELECT source FROM monthly_history WHERE month = ?1");
        sqlite3_stmt *put = prep(g_dbw, pass
            ? "INSERT INTO yearly_history(year, solar_kwh, consumption_kwh, grid_kwh, months, source, imported_at)"
              " VALUES(?1, ?2, ?3, ?4, ?7, ?5, ?6) ON CONFLICT(year) DO UPDATE SET solar_kwh = excluded.solar_kwh,"
              " consumption_kwh = excluded.consumption_kwh, grid_kwh = excluded.grid_kwh, months = excluded.months,"
              " source = excluded.source, imported_at = excluded.imported_at"
            : "INSERT INTO monthly_history(month, solar_kwh, consumption_kwh, grid_kwh, source, imported_at)"
              " VALUES(?1, ?2, ?3, ?4, ?5, ?6) ON CONFLICT(month) DO UPDATE SET solar_kwh = excluded.solar_kwh,"
              " consumption_kwh = excluded.consumption_kwh, grid_kwh = excluded.grid_kwh, source = excluded.source,"
              " imported_at = excluded.imported_at");
        if (!get || !put) {
            if (get) sqlite3_finalize(get);
            if (put) sqlite3_finalize(put);
            snprintf(res->error, sizeof res->error, "The database could not be written.");
            return;
        }
        int n = pass ? ny : nm;
        for (int i = 0; i < n; i++) {
            const char *key = pass ? ys[i].y : ms[i].m;
            const double *v = pass ? ys[i].v : ms[i].v;
            const int *has = pass ? ys[i].has : ms[i].has;
            if (!pass && !ms[i].monthly) {            /* from day rows: only months with every day */
                unsigned full = (1u << h_days_in_month(key)) - 1;      /* at most 31 days: fits */
                if ((ms[i].days & full) != full) { res->skipped_incomplete++; continue; }
            }
            if (!has[0] && !has[1] && !has[2]) continue;
            h_range(res, key);
            sqlite3_reset(get);
            bind_s(get, 1, key);
            if (sqlite3_step(get) == SQLITE_ROW) {
                const unsigned char *s = sqlite3_column_text(get, 0);
                if (s && strcmp((const char *)s, source)) {          /* an earlier file has this period */
                    h_conflict(res, (const char *)s);
                    if (mode == HIST_KEEP) res->kept++;
                    if (mode != HIST_REPLACE) continue;
                    res->replaced++;
                }
            }
            if (mode != HIST_CHECK) {
                sqlite3_reset(put);
                bind_s(put, 1, key);
                for (int k = 0; k < 3; k++) bind_d(put, 2 + k, has[k] ? v[k] : PVS_NONE);
                bind_s(put, 5, source);
                bind_s(put, 6, now);
                if (pass) bind_d(put, 7, ys[i].months ? ys[i].months : PVS_NONE);
                if (sqlite3_step(put) != SQLITE_DONE) { LOG_ERR("history %s: %s", key, sqlite3_errmsg(g_dbw)); continue; }
            }
            if (pass) res->years++; else res->months++;
        }
        sqlite3_finalize(get);
        sqlite3_finalize(put);
    }
}

static int h_import_energy(const char *source, char hdr[][48], int ncol, char *next, char sep, int mode, hist_result *res)
{
    int pcol = -1, col[3] = { -1, -1, -1 }, note = h_find(hdr, ncol, "note"), mcol = h_find(hdr, ncol, "months_with_data");
    double scale[3] = { 1, 1, 1 };
    for (int i = 0; i < ncol; i++) {
        if (i == mcol) continue;
        double sc;
        int role = h_role(hdr[i], &sc);
        if (role >= 0 && col[role] < 0) { col[role] = i; scale[role] = sc; continue; }
        if (role < 0 && pcol < 0 && h_is_period_header(hdr[i])) pcol = i;
    }
    if (pcol < 0 && ncol > 0 && col[0] != 0 && col[1] != 0 && col[2] != 0) pcol = 0;   /* first column */
    int month_header = pcol >= 0 && strstr(hdr[pcol], "month") != NULL;
    if (col[0] < 0 && col[1] < 0) {
        snprintf(res->error, sizeof res->error, "pvsapp can't read this file: its first line must name the columns, "
                 "with a date or month column and a Solar (production) or Consumption column.");
        return -1;
    }
    char today[12], cur_m[8], cur_y[8];
    h_daykey(time(NULL), today, sizeof today);
    snprintf(cur_m, sizeof cur_m, "%.7s", today);
    snprintf(cur_y, sizeof cur_y, "%.4s", today);
    int dmy = h_guess_dmy(next);
    hist_month *ms = calloc(HIST_MAX_MONTHS, sizeof *ms);
    hist_year *ys = calloc(HIST_MAX_YEARS, sizeof *ys);
    if (!ms || !ys) { free(ms); free(ys); snprintf(res->error, sizeof res->error, "Out of memory."); return -1; }
    int nm = 0, ny = 0, used = 0;
    char *cell[32];
    for (char *line = next; line && *line; line = next) {
        next = line + strcspn(line, "\r\n");
        if (*next) *next++ = 0;
        while (*next == '\r' || *next == '\n') next++;
        int n = h_cells(line, sep, cell, 32), day = 0;
        if (n <= pcol) continue;
        char ym[8];
        int kind = h_period(cell[pcol], ym, &day, dmy);
        if (!kind) continue;
        if (note >= 0 && note < n && strstr(cell[note], "so far")) continue;
        double v[3];
        int any = 0, bad = 0;
        for (int k = 0; k < 3; k++) {
            v[k] = col[k] >= 0 && col[k] < n ? h_number(cell[col[k]], sep) : PVS_NONE;
            if (PVS_IS_NONE(v[k])) continue;
            v[k] *= scale[k];
            if (!isfinite(v[k]) || fabs(v[k]) > 1e7) bad = 1;
            any = 1;
        }
        if (!any) continue;
        res->rows++;
        if (bad) { res->invalid++; continue; }
        /* only periods that have ended: earlier years, months and days (days of this month
         * leave it incomplete, so it is left out with the incomplete months) */
        char dk[12];
        snprintf(dk, sizeof dk, "%s-%02d", ym, day);
        if (kind == 2 ? strcmp(dk, today) >= 0 : strcmp(ym, kind == 3 ? cur_y : cur_m) >= 0) { res->future++; continue; }
        used++;
        if (kind == 3) {
            int i = 0;
            while (i < ny && strcmp(ys[i].y, ym)) i++;
            if (i == ny) { if (ny == HIST_MAX_YEARS) continue; snprintf(ys[ny++].y, 8, "%s", ym); }
            for (int k = 0; k < 3; k++) { ys[i].has[k] = !PVS_IS_NONE(v[k]); ys[i].v[k] = ys[i].has[k] ? v[k] : 0; }
            ys[i].months = mcol >= 0 && mcol < n ? atoi(cell[mcol]) : 0;
            if (ys[i].months < 0 || ys[i].months > 12) ys[i].months = 0;
            continue;
        }
        int i = 0;
        while (i < nm && strcmp(ms[i].m, ym)) i++;
        if (i == nm) {
            if (nm == HIST_MAX_MONTHS) continue;
            snprintf(ms[nm++].m, 8, "%s", ym);
        }
        hist_month *h = &ms[i];
        h->rows++;
        if (kind == 1) {                 /* a whole month: replaces anything summed from days */
            h->monthly = 1;
            for (int k = 0; k < 3; k++) { h->has[k] = !PVS_IS_NONE(v[k]); h->v[k] = h->has[k] ? v[k] : 0; }
        } else if (!h->monthly) {
            h->days |= 1u << (day - 1);
            for (int k = 0; k < 3; k++) if (!PVS_IS_NONE(v[k])) { h->v[k] += v[k]; h->has[k] = 1; }
        }
    }
    /* Months written as their first day ("2024-05-01T00:00:00", one row each, as in SunStrong's
     * monthly series) are whole months, not one day of them. */
    int first_day_only = nm > 0;
    for (int i = 0; i < nm; i++)
        if (!ms[i].monthly && (ms[i].rows != 1 || ms[i].days != 1u)) first_day_only = 0;
    if (first_day_only && (nm >= 2 || month_header))
        for (int i = 0; i < nm; i++) ms[i].monthly = 1;
    int rc = 0;
    if (!used) rc = h_nothing(res, "an energy value");
    else {
        if (mode != HIST_CHECK) h_remove_source(source, NULL);    /* the same file again: replaces it */
        APP_LOCK(&g_dbw_lock);
        h_store_energy(ms, nm, ys, ny, source, mode, res);
        if (mode != HIST_CHECK) { db_exec(g_dbw, "COMMIT"); db_exec(g_dbw, "BEGIN"); }
        APP_UNLOCK(&g_dbw_lock);
        g_monthly_at = 0;
        if (res->error[0]) rc = -1;
        else if (!res->months && !res->years && !h_conflicts(res)) {
            snprintf(res->error, sizeof res->error, "The file has %d row%s, but no complete month: day rows are only "
                     "kept for months that have every day.", res->rows, res->rows == 1 ? "" : "s");
            rc = -1;
        }
    }
    free(ms);
    free(ys);
    res->added = res->months + res->years;
    return rc;
}

/* ---------------- readings, one a minute ---------------- */

typedef struct { int64_t t; double v[6]; } h_live;   /* solar, grid, home kW; their lifetime kWh */

static int h_cmp_live(const void *a, const void *b)
{
    int64_t x = ((const h_live *)a)->t, y = ((const h_live *)b)->t;
    return x < y ? -1 : x > y;
}

static int h_import_live(const char *source, char hdr[][48], int ncol, char *next, char sep, int mode, hist_result *res)
{
    static const char *name[6] = { "solar_kw", "grid_kw", "home_kw", "solar_lifetime_kwh", "grid_net_lifetime_kwh", "home_lifetime_kwh" };
    static const double lo[6] = { -1000, -1000, -1000, 0, -1e9, -1e9 }, hi[6] = { 1000, 1000, 1000, 1e9, 1e9, 1e9 };
    int loc, ct = h_time_col(hdr, ncol, &loc), c[6];
    int dayfirst = loc ? h_dayfirst(next, ct, sep) : 0;
    for (int k = 0; k < 6; k++) c[k] = h_find(hdr, ncol, name[k]);
    if (c[3] < 0) { snprintf(res->error, sizeof res->error, "Readings need a solar_lifetime_kwh column (the production meter's counter)."); return -1; }
    int64_t now = time(NULL);
    size_t cap = 4096, n = 0;
    h_live *rows = malloc(cap * sizeof *rows);
    if (!rows) { snprintf(res->error, sizeof res->error, "Out of memory."); return -1; }
    char *cell[32];
    for (char *line = next; line && *line; line = next) {
        next = line + strcspn(line, "\r\n");
        if (*next) *next++ = 0;
        while (*next == '\r' || *next == '\n') next++;
        int nc = h_cells(line, sep, cell, 32);
        if (nc <= ct || !cell[ct][0]) continue;
        res->rows++;
        long long t;
        if (!h_row_time(cell[ct], loc, dayfirst, &t) || t < HIST_OLDEST) { res->invalid++; continue; }
        if (t / 60 * 60 + 60 > now) { res->future++; continue; }          /* the minute hasn't ended */
        h_live r = { t, { 0 } };
        int bad = 0;
        for (int k = 0; k < 6; k++) r.v[k] = h_value(cell, nc, c[k], sep, lo[k], hi[k], &bad);
        if (bad || PVS_IS_NONE(r.v[3])) { res->invalid++; continue; }
        if (n == cap) {
            if (cap >= HIST_MAX_ROWS) { free(rows); snprintf(res->error, sizeof res->error, "The file has too many rows."); return -1; }
            h_live *p = realloc(rows, (cap *= 2) * sizeof *rows);
            if (!p) { free(rows); snprintf(res->error, sizeof res->error, "Out of memory."); return -1; }
            rows = p;
        }
        rows[n++] = r;
    }
    if (!n) { free(rows); return h_nothing(res, "readings"); }
    qsort(rows, n, sizeof *rows, h_cmp_live);
    size_t u = 0;                                    /* one row a minute: the first of each */
    for (size_t i = 0; i < n; i++) if (!u || rows[i].t / 60 != rows[u - 1].t / 60) rows[u++] = rows[i];
    n = u;
    char key[12];
    h_daykey(rows[0].t, key, sizeof key); h_range(res, key);
    h_daykey(rows[n - 1].t, key, sizeof key); h_range(res, key);
    if (mode != HIST_CHECK) h_remove_source(source, NULL);        /* the same file again: replaces it */
    int64_t lo_t = INT64_MAX, hi_t = 0;
    for (size_t i = 0; i < n;) {
        APP_LOCK(&g_dbw_lock);
        sqlite3_stmt *meas = prep(g_dbw, "SELECT 1 FROM live_data WHERE pvs_timestamp >= ?1 AND pvs_timestamp < ?1 + 60"
                                         " AND import_source IS NULL LIMIT 1");
        sqlite3_stmt *imp = prep(g_dbw, "SELECT import_source FROM live_data WHERE pvs_timestamp >= ?1 AND pvs_timestamp < ?1 + 60"
                                        " AND import_source IS NOT NULL AND import_source <> ?2 LIMIT 1");
        sqlite3_stmt *del = prep(g_dbw, "DELETE FROM live_data WHERE pvs_timestamp >= ?1 AND pvs_timestamp < ?1 + 60"
                                        " AND import_source IS NOT NULL AND import_source <> ?2");
        sqlite3_stmt *ins = prep(g_dbw, "INSERT INTO live_data(received_at, pvs_time, pvs_timestamp, pv_p, net_p, site_load_p,"
                                        " pv_en, net_en, site_load_en, import_source) VALUES(?1, ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9)");
        if (!meas || !imp || !del || !ins) {
            if (meas) sqlite3_finalize(meas);
            if (imp) sqlite3_finalize(imp);
            if (del) sqlite3_finalize(del);
            if (ins) sqlite3_finalize(ins);
            APP_UNLOCK(&g_dbw_lock);
            snprintf(res->error, sizeof res->error, "The database could not be read.");
            break;
        }
        for (int k = 0; k < HIST_CHUNK && i < n; k++, i++) {
            int64_t m0 = rows[i].t / 60 * 60;
            sqlite3_reset(meas);
            sqlite3_bind_int64(meas, 1, m0);
            if (sqlite3_step(meas) == SQLITE_ROW) { res->measured++; continue; }   /* pvsapp has this minute */
            sqlite3_reset(imp);
            sqlite3_bind_int64(imp, 1, m0);
            bind_s(imp, 2, source);
            if (sqlite3_step(imp) == SQLITE_ROW) {                                 /* an earlier file has it */
                h_conflict(res, (const char *)sqlite3_column_text(imp, 0));
                if (mode == HIST_KEEP) res->kept++;
                if (mode != HIST_REPLACE) continue;
                sqlite3_reset(del);
                sqlite3_bind_int64(del, 1, m0);
                bind_s(del, 2, source);
                sqlite3_step(del);
                res->replaced++;
            }
            res->added++;
            if (mode == HIST_CHECK) continue;
            /* one row a minute, at its end: the counters are read at the minute's last moment */
            char at[40];
            iso_from_unix(m0 + 59, at, sizeof at, 1);
            sqlite3_reset(ins);
            bind_s(ins, 1, at);
            sqlite3_bind_int64(ins, 2, m0 + 59);
            for (int c2 = 0; c2 < 6; c2++) bind_d(ins, 3 + c2, rows[i].v[c2]);
            bind_s(ins, 9, source);
            if (sqlite3_step(ins) != SQLITE_DONE) { res->added--; LOG_ERR("history readings: %s", sqlite3_errmsg(g_dbw)); continue; }
            if (m0 < lo_t) lo_t = m0;
            if (m0 + 59 > hi_t) hi_t = m0 + 59;
        }
        sqlite3_finalize(meas);
        sqlite3_finalize(imp);
        sqlite3_finalize(del);
        sqlite3_finalize(ins);
        if (mode != HIST_CHECK) { db_exec(g_dbw, "COMMIT"); db_exec(g_dbw, "BEGIN"); }
        APP_UNLOCK(&g_dbw_lock);
    }
    free(rows);
    if (mode != HIST_CHECK && hi_t >= lo_t && hi_t) {
        rollup_range(lo_t, hi_t + 1);
        h_changed();
    }
    return res->error[0] ? -1 : 0;
}

/* ---------------- panel reports ---------------- */

typedef struct { int64_t t; char sn[40]; double v[9]; } h_panel;
/* ac_kw, dc_kw, dc_v, dc_a, ac_v, ac_a, freq_hz, temp_c, lifetime_kwh */

static int h_cmp_panel(const void *a, const void *b)
{
    const h_panel *x = a, *y = b;
    return x->t < y->t ? -1 : x->t > y->t ? 1 : strcmp(x->sn, y->sn);
}

static int h_import_panels(const char *source, char hdr[][48], int ncol, char *next, char sep, int mode, hist_result *res)
{
    static const char *name[9] = { "ac_kw", "dc_kw", "dc_v", "dc_a", "ac_v", "ac_a", "freq_hz", "temp_c", "lifetime_kwh" };
    /* a microinverter: well under 10 kW, its voltages, currents, grid frequency, temperatures */
    static const double lo[9] = { -10, -10, 0, -100, 0, -100, 0, -80, 0 }, hi[9] = { 10, 10, 1500, 100, 1000, 100, 100, 200, 1e7 };
    int loc, ct = h_time_col(hdr, ncol, &loc), cs = h_find(hdr, ncol, "serial"), c[9];
    int dayfirst = loc ? h_dayfirst(next, ct, sep) : 0;
    for (int k = 0; k < 9; k++) c[k] = h_find(hdr, ncol, name[k]);
    /* the panels this system has: in the PVS's device list or measured before */
    char (*known)[40] = NULL;
    int nk = 0;
    APP_LOCK(&g_dbw_lock);
    sqlite3_stmt *st = prep(g_dbw, "SELECT serial_number FROM panel_registry UNION SELECT serial_number FROM pvs_device_list");
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char *s = sqlite3_column_text(st, 0);
        if (!s || nk >= 4000) continue;
        char (*p)[40] = realloc(known, (size_t)(nk + 1) * sizeof *known);
        if (!p) break;
        known = p;
        snprintf(known[nk++], 40, "%s", (const char *)s);
    }
    if (st) sqlite3_finalize(st);
    APP_UNLOCK(&g_dbw_lock);
    int64_t now = time(NULL);
    size_t cap = 4096, n = 0;
    h_panel *rows = malloc(cap * sizeof *rows);
    if (!rows) { free(known); snprintf(res->error, sizeof res->error, "Out of memory."); return -1; }
    char *cell[32];
    for (char *line = next; line && *line; line = next) {
        next = line + strcspn(line, "\r\n");
        if (*next) *next++ = 0;
        while (*next == '\r' || *next == '\n') next++;
        int nc = h_cells(line, sep, cell, 32);
        if (nc <= ct || nc <= cs || !cell[ct][0]) continue;
        res->rows++;
        long long t = 0;
        int tok = h_row_time(cell[ct], loc, dayfirst, &t);
        const char *sn = cell[cs];
        size_t sl = strlen(sn);
        if (!tok || t < HIST_OLDEST || sl < 4 || sl >= 40 || strspn(sn, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") != sl) {
            res->invalid++;
            continue;
        }
        if (t > now) { res->future++; continue; }
        int ok = 0;
        for (int k = 0; k < nk && !ok; k++) ok = !strcmp(known[k], sn);
        if (!ok) { res->unknown++; continue; }
        h_panel r = { t, "", { 0 } };
        snprintf(r.sn, sizeof r.sn, "%s", sn);
        int bad = 0;
        for (int k = 0; k < 9; k++) r.v[k] = h_value(cell, nc, c[k], sep, lo[k], hi[k], &bad);
        if (bad || PVS_IS_NONE(r.v[0])) { res->invalid++; continue; }
        if (n == cap) {
            if (cap >= HIST_MAX_ROWS) { free(rows); free(known); snprintf(res->error, sizeof res->error, "The file has too many rows."); return -1; }
            h_panel *p = realloc(rows, (cap *= 2) * sizeof *rows);
            if (!p) { free(rows); free(known); snprintf(res->error, sizeof res->error, "Out of memory."); return -1; }
            rows = p;
        }
        rows[n++] = r;
    }
    free(known);
    if (!n) { free(rows); return h_nothing(res, "panel values"); }
    qsort(rows, n, sizeof *rows, h_cmp_panel);
    size_t u = 0;
    for (size_t i = 0; i < n; i++) if (!u || rows[i].t != rows[u - 1].t || strcmp(rows[i].sn, rows[u - 1].sn)) rows[u++] = rows[i];
    n = u;
    char key[12];
    h_daykey(rows[0].t, key, sizeof key); h_range(res, key);
    h_daykey(rows[n - 1].t, key, sizeof key); h_range(res, key);
    if (mode != HIST_CHECK) h_remove_source(source, NULL);        /* the same file again: replaces it */
    int64_t lo_t = INT64_MAX, hi_t = 0;
    for (size_t i = 0; i < n;) {
        APP_LOCK(&g_dbw_lock);
        sqlite3_stmt *have = prep(g_dbw, "SELECT import_source FROM inverter_data WHERE serial_number = ?1 AND measurement_time = ?2");
        sqlite3_stmt *del = prep(g_dbw, "DELETE FROM inverter_data WHERE serial_number = ?1 AND measurement_time = ?2"
                                        " AND import_source IS NOT NULL AND import_source <> ?3");
        sqlite3_stmt *ins = prep(g_dbw, "INSERT INTO inverter_data(received_at, inverter_index, serial_number, measurement_time,"
                                        " power_3ph_kw, power_mppt1_kw, voltage_mppt1_v, current_mppt1_a, voltage_ln_3ph_avg_v,"
                                        " current_3ph_a, freq_hz, heatsink_temp_c, lifetime_energy_kwh, import_source)"
                                        " VALUES(?1, 0, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10, ?11, ?12, ?13)");
        if (!have || !del || !ins) {
            if (have) sqlite3_finalize(have);
            if (del) sqlite3_finalize(del);
            if (ins) sqlite3_finalize(ins);
            APP_UNLOCK(&g_dbw_lock);
            snprintf(res->error, sizeof res->error, "The database could not be read.");
            break;
        }
        for (int k = 0; k < HIST_CHUNK && i < n; k++, i++) {
            char mt[40], at[40];
            iso_from_unix(rows[i].t, mt, sizeof mt, 0);      /* as pvsapp stores the PVS's report times */
            iso_from_unix(rows[i].t, at, sizeof at, 1);
            sqlite3_reset(have);
            bind_s(have, 1, rows[i].sn);
            bind_s(have, 2, mt);
            int measured = 0;
            char other[96] = "";
            while (sqlite3_step(have) == SQLITE_ROW) {
                const unsigned char *s = sqlite3_column_text(have, 0);
                if (!s) measured = 1;
                else if (strcmp((const char *)s, source)) snprintf(other, sizeof other, "%s", (const char *)s);
            }
            if (measured) { res->measured++; continue; }                 /* pvsapp has this report */
            if (other[0]) {                                              /* an earlier file has it */
                h_conflict(res, other);
                if (mode == HIST_KEEP) res->kept++;
                if (mode != HIST_REPLACE) continue;
                sqlite3_reset(del);
                bind_s(del, 1, rows[i].sn);
                bind_s(del, 2, mt);
                bind_s(del, 3, source);
                sqlite3_step(del);
                res->replaced++;
            }
            res->added++;
            if (mode == HIST_CHECK) continue;
            sqlite3_reset(ins);
            bind_s(ins, 1, at);
            bind_s(ins, 2, rows[i].sn);
            bind_s(ins, 3, mt);
            for (int c2 = 0; c2 < 9; c2++) bind_d(ins, 4 + c2, rows[i].v[c2]);
            bind_s(ins, 13, source);
            if (sqlite3_step(ins) != SQLITE_DONE) { res->added--; LOG_ERR("history panel reports: %s", sqlite3_errmsg(g_dbw)); continue; }
            if (rows[i].t < lo_t) lo_t = rows[i].t;
            if (rows[i].t > hi_t) hi_t = rows[i].t;
        }
        sqlite3_finalize(have);
        sqlite3_finalize(del);
        sqlite3_finalize(ins);
        if (mode != HIST_CHECK) { db_exec(g_dbw, "COMMIT"); db_exec(g_dbw, "BEGIN"); }
        APP_UNLOCK(&g_dbw_lock);
    }
    free(rows);
    if (mode != HIST_CHECK && hi_t >= lo_t && hi_t) {
        panel_rollup_range(lo_t, hi_t + 1);
        h_changed();
    }
    return res->error[0] ? -1 : 0;
}

/* ---------------- one file ---------------- */

/* Import (or, with HIST_CHECK, only look at) one file's text, modified in place. `source`
 * names it in the database. */
static int history_import_text(const char *source, char *text, size_t len, int mode, hist_result *res)
{
    memset(res, 0, sizeof *res);
    res->mode = mode;
    if (len >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) text += 3;           /* UTF-8 byte-order mark */
    char *line = text, *next;
    while (*line == '\r' || *line == '\n' || *line == ' ') line++;
    next = line + strcspn(line, "\r\n");
    if (*next) *next++ = 0;
    if (!*line) { snprintf(res->error, sizeof res->error, "The file is empty."); return -1; }
    int nc = 0, ns = 0, nt = 0;
    for (char *p = line; *p; p++) nc += *p == ',', ns += *p == ';', nt += *p == '\t';
    char sep = nt > nc && nt > ns ? '\t' : ns > nc ? ';' : ',';
    char *cell[32], hdr[32][48];
    int ncol = h_cells(line, sep, cell, 32);
    for (int i = 0; i < ncol; i++) { snprintf(hdr[i], sizeof hdr[i], "%s", cell[i]); h_lower(hdr[i]); }
    int rc, tloc, tcol = h_time_col(hdr, ncol, &tloc);
    if (tcol >= 0 && (h_find(hdr, ncol, "solar_kw") >= 0 || h_find(hdr, ncol, "solar_lifetime_kwh") >= 0)) {
        res->kind = HK_LIVE;
        rc = h_import_live(source, hdr, ncol, next, sep, mode, res);
    } else if (tcol >= 0 && h_find(hdr, ncol, "serial") >= 0 && h_find(hdr, ncol, "ac_kw") >= 0) {
        res->kind = HK_PANELS;
        rc = h_import_panels(source, hdr, ncol, next, sep, mode, res);
    } else {
        res->kind = HK_ENERGY;
        rc = h_import_energy(source, hdr, ncol, next, sep, mode, res);
    }
    if (!rc && mode != HIST_CHECK) {
        static const char *what[3] = { "period(s)", "minute(s) of readings", "panel report(s)" };
        LOG_INFO("History: %d %s from %s (%d already measured, %d kept from other files, %d replaced, %d not passed yet, %d impossible)",
                 res->added, what[res->kind], source, res->measured, res->kept, res->replaced, res->future, res->invalid + res->unknown);
    }
    return rc;
}

/* One line about what happened, for the log and Windows' Settings window. */
static void hist_summary(const hist_result *r, char *msg, size_t n)
{
    size_t o = 0;
    if (r->kind == HK_ENERGY) {
        if (r->months) o += (size_t)snprintf(msg + o, n - o, "added %d month%s", r->months, r->months == 1 ? "" : "s");
        if (r->years && o < n) o += (size_t)snprintf(msg + o, n - o, "%sadded %d year%s", o ? ", " : "", r->years, r->years == 1 ? "" : "s");
        if (!r->months && !r->years && o < n) o += (size_t)snprintf(msg + o, n - o, "added nothing new");
    } else {
        o += (size_t)snprintf(msg + o, n - o, "added %d %s", r->added, r->kind == HK_LIVE ? "minutes of readings" : "panel reports");
    }
    if (r->first[0] && o < n) o += (size_t)snprintf(msg + o, n - o, strcmp(r->first, r->last) ? ", %s to %s" : ", %s", r->first, r->last);
    const char *unit = r->kind == HK_ENERGY ? "period" : r->kind == HK_LIVE ? "minute" : "report";
    struct { int v; const char *t; } x[] = {
        { r->skipped_incomplete, "incomplete month(s) left out" }, { r->measured, "already measured by pvsapp, kept" },
        { r->kept, "already added from another file, kept" }, { r->replaced, "replaced what another file added" },
        { r->future, "row(s) for times that haven't passed yet left out" }, { r->invalid, "row(s) with impossible values left out" },
        { r->unknown, "row(s) for panels this system doesn't have left out" } };
    for (size_t i = 0; i < sizeof x / sizeof *x; i++)
        if (x[i].v && o < n) o += (size_t)snprintf(msg + o, n - o, "; %d %s%s %s", x[i].v, i == 0 || i >= 4 ? "" : unit,
                                                   i == 0 || i >= 4 || x[i].v == 1 ? "" : "s", x[i].t);
}

/* the file name part of a path */
static const char *h_base(const char *path)
{
    const char *b = path;
    for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

/* Import one file from disk. */
static int history_import_file(const char *path, int mode, hist_result *res)
{
    memset(res, 0, sizeof *res);
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(res->error, sizeof res->error, "The file could not be opened."); return -1; }
    char *buf = malloc(HIST_MAX_FILE + 1);
    size_t n = buf ? fread(buf, 1, HIST_MAX_FILE + 1, f) : 0;
    fclose(f);
    if (!buf) { snprintf(res->error, sizeof res->error, "Out of memory."); return -1; }
    if (n > HIST_MAX_FILE) { free(buf); snprintf(res->error, sizeof res->error, "The file is larger than 16 MB."); return -1; }
    buf[n] = 0;
    int rc = history_import_text(h_base(path), buf, n, mode, res);
    free(buf);
    return rc;
}

/* At start: the database's import columns, then every *.csv in history_dir (keeping what
 * other files added where they overlap). */
static void import_history(void)
{
    hist_db_init();
    if (!CFG.history_dir[0]) return;
    int files = 0;
    char path[1024];
#ifdef _WIN32
    char pat[MAX_PATH + 8];
    snprintf(pat, sizeof pat, "%s\\*.csv", CFG.history_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) { LOG_WARN("History: no CSV files in %s", CFG.history_dir); return; }
    do {
        snprintf(path, sizeof path, "%s\\%s", CFG.history_dir, fd.cFileName);
#else
    DIR *d = opendir(CFG.history_dir);
    if (!d) { LOG_WARN("History: cannot open the folder %s", CFG.history_dir); return; }
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcasecmp(e->d_name + l - 4, ".csv")) continue;
        snprintf(path, sizeof path, "%s/%s", CFG.history_dir, e->d_name);
#endif
        hist_result r;
        if (!history_import_file(path, HIST_KEEP, &r)) {
            char msg[400];
            hist_summary(&r, msg, sizeof msg);
            LOG_INFO("History: %s: %s", h_base(path), msg);
            files++;
        }
        else LOG_WARN("History: %s skipped: %s", h_base(path), r.error);
#ifdef _WIN32
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    }
    closedir(d);
#endif
    LOG_INFO("History: %d file(s) from %s", files, CFG.history_dir);
}

/* ---------------- the dashboard: /api/history/... ---------------- */

/* Changes need admin_password, sent in the X-Pvsapp-Password header (percent-encoded, so
 * any character works). Also used by pvsapp_remote.inc for Add a phone and Remove. After 5 wrong ones in 15 minutes, none is accepted for 15 minutes;
 * each wrong one also waits a second. */
static int g_pw_fails;
static int64_t g_pw_fail_at, g_pw_locked_until;

/* where the password is set, for messages: Settings on Windows, pvsapp.ini elsewhere */
#ifdef _WIN32
#define H_PLATFORM "windows"
#define H_WHERE_PW "a password in pvsapp's Settings (History tab, Changes on the dashboard) and click Save and restart"
#elif defined(__APPLE__)
#define H_PLATFORM "macos"
#define H_WHERE_PW "admin_password in pvsapp.ini and restart pvsapp"
#else
#define H_PLATFORM "linux"
#define H_WHERE_PW "admin_password in pvsapp.ini and restart pvsapp"
#endif

static int h_password_ok(const http_req *r, sb *b, int *status)
{
    if (!CFG.admin_password[0]) {
        *status = 403;
        sb_puts(b, "{\"error\":\"Adding and removing history on the dashboard is off. To turn it on, set " H_WHERE_PW ".\",\"password_set\":false}");
        return 0;
    }
    char pw[300] = "";
    size_t k = 0;
    for (const char *p = r->password ? r->password : ""; *p && k + 1 < sizeof pw; p++) {   /* percent-decode */
        if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
            char h2[3] = { p[1], p[2], 0 };
            pw[k++] = (char)strtol(h2, NULL, 16);
            p += 2;
        } else pw[k++] = *p;
    }
    pw[k] = 0;
    int64_t now = time(NULL);
    APP_LOCK(&g_dbw_lock);
    int locked = now < g_pw_locked_until;
    APP_UNLOCK(&g_dbw_lock);
    if (locked) {
        *status = 429;
        sb_printf(b, "{\"error\":\"Too many wrong passwords: try again in %d minutes.\",\"password_set\":true}",
                  (int)((g_pw_locked_until - now) / 60 + 1));
        return 0;
    }
    const char *want = CFG.admin_password;
    size_t lw = strlen(want), lp = strlen(pw);
    unsigned diff = (unsigned)(lw ^ lp);
    for (size_t i = 0; i < lw; i++) diff |= (unsigned char)want[i] ^ (unsigned char)(i < lp ? pw[i] : 0);   /* same time for any guess */
    if (!diff && lw) {
        APP_LOCK(&g_dbw_lock);
        g_pw_fails = 0;
        APP_UNLOCK(&g_dbw_lock);
        return 1;
    }
    APP_LOCK(&g_dbw_lock);
    if (now - g_pw_fail_at > 900) g_pw_fails = 0;
    g_pw_fail_at = now;
    if (++g_pw_fails >= 5) { g_pw_locked_until = now + 900; g_pw_fails = 0; }
    APP_UNLOCK(&g_dbw_lock);
    LOG_WARN("A change from the dashboard (%s) was refused: %s password", r->path ? r->path : "?", pw[0] ? "wrong" : "no");
#ifdef _WIN32
    Sleep(1000);
#else
    pvs_sleep_ms(1000);
#endif
    *status = 403;
    sb_printf(b, "{\"error\":\"%s\",\"password_set\":true,\"need_password\":true}", pw[0] ? "Wrong password." : "This needs the password.");
    return 0;
}

static void h_json(const hist_result *res, sb *b)
{
    static const char *kind[3] = { "energy", "readings", "panel_reports" };
    sb_printf(b, "{\"kind\":\"%s\",\"check\":%s,\"added\":%d,\"months\":%d,\"years\":%d,\"skipped_incomplete\":%d,\"rows\":%d,"
                 "\"measured\":%d,\"kept\":%d,\"replaced\":%d,\"future\":%d,\"invalid\":%d,\"unknown\":%d,",
              kind[res->kind], res->mode == HIST_CHECK ? "true" : "false", res->added, res->months, res->years,
              res->skipped_incomplete, res->rows, res->measured, res->kept, res->replaced, res->future, res->invalid, res->unknown);
    j_kv_s(b, "first", res->first[0] ? res->first : NULL, 1);
    j_kv_s(b, "last", res->last[0] ? res->last : NULL, 1);
    sb_puts(b, "\"conflicts\":[");
    for (int i = 0; i < res->nconf; i++) {
        sb_puts(b, i ? ",{" : "{");
        j_kv_s(b, "source", res->conf[i].source, 1);
        sb_printf(b, "\"count\":%d}", res->conf[i].count);
    }
    sb_puts(b, "]}");
}

/* /api/history/... : imports (GET: the list and the token), import and remove (POST) */
static void api_history_admin(const http_req *r, sb *b, int *status)
{
    if (!r_host_ok(r->host)) {
        r_error(b, status, 403, "Open the dashboard by its address or .local name to change the history.");
        return;
    }
    const char *what = r->path + strlen("/api/history/");
    if (!strcmp(what, "imports")) {
        sb_puts(b, "{");
        j_kv_s(b, "token", g_hist_token, 1);
        j_kv_s(b, "folder", CFG.history_dir[0] ? CFG.history_dir : NULL, 1);
        sb_printf(b, "\"password_set\":%s,\"platform\":\"" H_PLATFORM "\",", CFG.admin_password[0] ? "true" : "false");
        sb_puts(b, "\"columns\":[\"source\",\"kind\",\"count\",\"first\",\"last\",\"imported_at\"],\"sources\":");
        q_rows_on(g_dbw, &g_dbw_lock, b,
            "SELECT * FROM ("
            "SELECT source, 'months', COUNT(*), MIN(month) a, MAX(month), MAX(imported_at) FROM monthly_history GROUP BY source"
            " UNION ALL SELECT source, 'years', COUNT(*), MIN(year) a, MAX(year), MAX(imported_at) FROM yearly_history GROUP BY source"
            " UNION ALL SELECT import_source, 'readings', COUNT(*), date(MIN(pvs_timestamp), 'unixepoch', 'localtime') a,"
            "  date(MAX(pvs_timestamp), 'unixepoch', 'localtime'), NULL FROM live_data INDEXED BY idx_live_import"
            "  WHERE import_source IS NOT NULL GROUP BY import_source"
            " UNION ALL SELECT import_source, 'panel_reports', COUNT(*), date(MIN(measurement_time), 'localtime') a,"
            "  date(MAX(measurement_time), 'localtime'), NULL FROM inverter_data INDEXED BY idx_inverter_import"
            "  WHERE import_source IS NOT NULL GROUP BY import_source"
            ") ORDER BY a", NULL, 0, NULL, 0);
        sb_puts(b, "}");
        return;
    }
    char t[64];
    if (strcmp(r->method, "POST")) { r_error(b, status, 405, "use POST"); return; }
    if (!http_query_str(r, "token", t, sizeof t) || strcmp(t, g_hist_token)) { r_error(b, status, 403, "missing or wrong token: reload the page"); return; }
    if (!h_password_ok(r, b, status)) return;
    if (!strcmp(what, "import")) {
        char name[200] = "", m[16] = "keep";
        http_query_str(r, "name", name, sizeof name);
        http_query_str(r, "mode", m, sizeof m);
        int mode = !strcmp(m, "check") ? HIST_CHECK : !strcmp(m, "replace") ? HIST_REPLACE : HIST_KEEP;
        for (char *p = name; *p; p++) if ((unsigned char)*p < 32 || *p == '"' || *p == '\\' || *p == '/') *p = '_';
        if (!name[0]) snprintf(name, sizeof name, "upload.csv");
        if (!r->body || !r->body_len) { r_error(b, status, 400, "The file is empty."); return; }
        char *text = malloc(r->body_len + 1);
        if (!text) { r_error(b, status, 500, "Out of memory."); return; }
        memcpy(text, r->body, r->body_len);
        text[r->body_len] = 0;
        hist_result res;
        int rc = history_import_text(name, text, r->body_len, mode, &res);
        free(text);
        if (rc) { r_error(b, status, 400, res.error); return; }
        h_json(&res, b);
        return;
    }
    if (!strcmp(what, "remove")) {
        char src[200] = "";
        if (!http_query_str(r, "source", src, sizeof src) || !src[0]) { r_error(b, status, 400, "which file?"); return; }
        int n[4];
        h_remove_source(src, n);
        sb_printf(b, "{\"removed\":%d,\"readings\":%d,\"panel_reports\":%d,\"months\":%d,\"years\":%d}",
                  n[0] + n[1] + n[2] + n[3], n[0], n[1], n[2], n[3]);
        return;
    }
    r_error(b, status, 404, "unknown endpoint");
}
