/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_history.inc - monthly energy history from CSV files: SunStrong's data export, the
 * dashboard's own CSV download, or a table you made yourself.
 *
 * #included by windows/app/pvsapp.c, linux/pvsapp.c and macos/pvsapp.c after
 * pvsapp_remote.inc (it uses their globals and helpers, and r_host_ok).
 *
 * Where files come from:
 *   - history_dir in pvsapp.ini: every *.csv there is read at each start (import_history).
 *   - the dashboard's History tab: files dropped there are sent to POST /api/history/import.
 *   - on Windows also Settings > History > Import files... (history_import_file).
 * Each file's months are stored in monthly_history with the file name as `source`;
 * importing the same file again replaces its months, and /api/history/remove takes a
 * file's months out again.
 *
 * What a file must look like: a header line, then one row per period. The separator may
 * be a comma, a semicolon or a tab; with a semicolon or tab, a decimal comma is fine.
 *   - one column with the period: "2024-05" (a month), or "2024-05-17" / "2024/05/17" with
 *     an optional time (a day, hour or 15 minutes; these are added up per month, and only
 *     months with every day present are kept, so a file that starts mid-month doesn't
 *     store half a month);
 *   - at least one of: solar (production, produced, generation, yield, pv), home use
 *     (consumption, home, use, load) and grid (grid, net: positive = bought);
 *   - energy in kWh, or Wh / MWh when the header says so ("Solar (Wh)"). Columns in kW or W
 *     (power, not energy) are not used.
 * Rows marked "so far" (the dashboard's month in progress) and empty or "No Data" values
 * are skipped. */

#define HIST_MAX_FILE   (8 * 1024 * 1024)
#define HIST_MAX_MONTHS 2400

#ifndef _WIN32
#include <dirent.h>
#include <strings.h>
#endif

typedef struct {
    int months, skipped_incomplete;
    char first[8], last[8];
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
 * "1/31/2019": 1 = a month, 2 = a day (or shorter: *day set), 0 = not a date */
static int h_period(const char *s, char ym[8], int *day, int dmy)
{
    while (*s == ' ') s++;
    int y, m, d = 0;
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
static int h_store(hist_month *ms, int n, const char *source, hist_result *res)
{
    char now[40];
    iso_from_unix(time(NULL), now, sizeof now, 1);
    sqlite3_stmt *del = prep(g_dbw, "DELETE FROM monthly_history WHERE source = ?1");
    if (del) { bind_s(del, 1, source); sqlite3_step(del); sqlite3_finalize(del); }
    sqlite3_stmt *st = prep(g_dbw,
        "INSERT INTO monthly_history(month, solar_kwh, consumption_kwh, grid_kwh, source, imported_at)"
        " VALUES(?1, ?2, ?3, ?4, ?5, ?6) ON CONFLICT(month) DO UPDATE SET solar_kwh = excluded.solar_kwh,"
        " consumption_kwh = excluded.consumption_kwh, grid_kwh = excluded.grid_kwh, source = excluded.source,"
        " imported_at = excluded.imported_at");
    if (!st) { snprintf(res->error, sizeof res->error, "The database could not be written."); return -1; }
    for (int i = 0; i < n; i++) {
        hist_month *h = &ms[i];
        if (!h->monthly) {               /* from day rows: only months with every day */
            unsigned full = (1u << h_days_in_month(h->m)) - 1;      /* at most 31 days: fits */
            if ((h->days & full) != full) { res->skipped_incomplete++; continue; }
        }
        if (!h->has[0] && !h->has[1] && !h->has[2]) continue;
        sqlite3_reset(st);
        bind_s(st, 1, h->m);
        for (int k = 0; k < 3; k++) bind_d(st, 2 + k, h->has[k] ? h->v[k] : PVS_NONE);
        bind_s(st, 5, source);
        bind_s(st, 6, now);
        if (sqlite3_step(st) != SQLITE_DONE) { LOG_ERR("monthly history %s: %s", h->m, sqlite3_errmsg(g_dbw)); continue; }
        res->months++;
        if (!res->first[0] || strcmp(h->m, res->first) < 0) snprintf(res->first, sizeof res->first, "%s", h->m);
        if (strcmp(h->m, res->last) > 0) snprintf(res->last, sizeof res->last, "%s", h->m);
    }
    sqlite3_finalize(st);
    g_monthly_at = 0;                    /* the dashboard's monthly answer is cached */
    return 0;
}

/* Import one file's text (modified in place). `source` names it in the database. */
static int history_import_text(const char *source, char *text, size_t len, hist_result *res)
{
    memset(res, 0, sizeof *res);
    if (len >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) text += 3;           /* UTF-8 byte-order mark */
    char *line = text, *next;
    while (*line == '\r' || *line == '\n' || *line == ' ') line++;
    next = line + strcspn(line, "\r\n");
    if (*next) *next++ = 0;
    if (!*line) { snprintf(res->error, sizeof res->error, "The file is empty."); return -1; }
    int nc = 0, ns = 0, nt = 0;
    for (char *p = line; *p; p++) nc += *p == ',', ns += *p == ';', nt += *p == '\t';
    char sep = nt > nc && nt > ns ? '\t' : ns > nc ? ';' : ',';
    int dmy = h_guess_dmy(next);                    /* the rows, after the header line */
    char *cell[32];
    int ncol = h_cells(line, sep, cell, 32), pcol = -1, col[3] = { -1, -1, -1 }, note = -1;
    double scale[3] = { 1, 1, 1 };
    for (int i = 0; i < ncol; i++) {
        double sc;
        int role = h_role(cell[i], &sc);
        if (role >= 0 && col[role] < 0) { col[role] = i; scale[role] = sc; continue; }
        if (role < 0 && pcol < 0 && h_is_period_header(cell[i])) { pcol = i; continue; }
        char lc[32];
        snprintf(lc, sizeof lc, "%s", cell[i]);
        h_lower(lc);
        if (!strcmp(lc, "note")) note = i;
    }
    if (pcol < 0 && ncol > 0 && col[0] != 0 && col[1] != 0 && col[2] != 0) pcol = 0;   /* first column */
    int month_header = 0;
    if (pcol >= 0) {
        char lc[64];
        snprintf(lc, sizeof lc, "%s", cell[pcol]);
        h_lower(lc);
        month_header = strstr(lc, "month") != NULL;
    }
    if (col[0] < 0 && col[1] < 0) {
        snprintf(res->error, sizeof res->error, "pvsapp can't read this file: its first line must name the columns, "
                 "with a date or month column and a Solar (production) or Consumption column.");
        return -1;
    }
    hist_month *ms = calloc(HIST_MAX_MONTHS, sizeof *ms);
    if (!ms) { snprintf(res->error, sizeof res->error, "Out of memory."); return -1; }
    int nm = 0, rows = 0;
    for (line = next; line && *line; line = next) {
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
        int any = 0;
        for (int k = 0; k < 3; k++) {
            v[k] = col[k] >= 0 && col[k] < n ? h_number(cell[col[k]], sep) : PVS_NONE;
            if (!PVS_IS_NONE(v[k])) { v[k] *= scale[k]; any = 1; }
        }
        if (!any) continue;
        rows++;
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
    if (!rows) {
        snprintf(res->error, sizeof res->error, "No rows with a date and an energy value were found in this file.");
        rc = -1;
    } else {
        APP_LOCK(&g_dbw_lock);
        rc = h_store(ms, nm, source, res);
        if (!rc) { db_exec(g_dbw, "COMMIT"); db_exec(g_dbw, "BEGIN"); }
        APP_UNLOCK(&g_dbw_lock);
        if (!rc && !res->months)
            snprintf(res->error, sizeof res->error, "The file has %d row%s, but no complete month: day rows are only "
                     "kept for months that have every day.", rows, rows == 1 ? "" : "s");
    }
    free(ms);
    if (!rc) LOG_INFO("Monthly history: %d month(s) from %s%s", res->months, source,
                      res->skipped_incomplete ? " (incomplete months skipped)" : "");
    return rc || !res->months ? -1 : 0;
}

/* the file name part of a path */
static const char *h_base(const char *path)
{
    const char *b = path;
    for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

/* Import one file from disk. */
static int history_import_file(const char *path, hist_result *res)
{
    memset(res, 0, sizeof *res);
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(res->error, sizeof res->error, "The file could not be opened."); return -1; }
    char *buf = malloc(HIST_MAX_FILE + 1);
    size_t n = buf ? fread(buf, 1, HIST_MAX_FILE + 1, f) : 0;
    fclose(f);
    if (!buf) { snprintf(res->error, sizeof res->error, "Out of memory."); return -1; }
    if (n > HIST_MAX_FILE) { free(buf); snprintf(res->error, sizeof res->error, "The file is larger than 8 MB."); return -1; }
    buf[n] = 0;
    int rc = history_import_text(h_base(path), buf, n, res);
    free(buf);
    return rc;
}

/* At start: every *.csv in history_dir. */
static void import_history(void)
{
    if (!CFG.history_dir[0]) return;
    int files = 0, months = 0;
    char path[1024];
#ifdef _WIN32
    char pat[MAX_PATH + 8];
    snprintf(pat, sizeof pat, "%s\\*.csv", CFG.history_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) { LOG_WARN("Monthly history: no CSV files in %s", CFG.history_dir); return; }
    do {
        snprintf(path, sizeof path, "%s\\%s", CFG.history_dir, fd.cFileName);
#else
    DIR *d = opendir(CFG.history_dir);
    if (!d) { LOG_WARN("Monthly history: cannot open the folder %s", CFG.history_dir); return; }
    struct dirent *e;
    while ((e = readdir(d))) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcasecmp(e->d_name + l - 4, ".csv")) continue;
        snprintf(path, sizeof path, "%s/%s", CFG.history_dir, e->d_name);
#endif
        hist_result r;
        if (!history_import_file(path, &r)) { files++; months += r.months; }
        else LOG_WARN("Monthly history: %s skipped: %s", h_base(path), r.error);
#ifdef _WIN32
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    }
    closedir(d);
#endif
    LOG_INFO("Monthly history: %d month(s) from %d file(s) in %s", months, files, CFG.history_dir);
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
        sb_puts(b, "\"columns\":[\"source\",\"months\",\"first\",\"last\",\"imported_at\"],\"sources\":");
        q_rows_on(g_dbw, &g_dbw_lock, b, "SELECT source, COUNT(*), MIN(month), MAX(month), MAX(imported_at) FROM monthly_history"
                                     " GROUP BY source ORDER BY MIN(month)", NULL, 0, NULL, 0);
        sb_puts(b, "}");
        return;
    }
    char t[64];
    if (strcmp(r->method, "POST")) { r_error(b, status, 405, "use POST"); return; }
    if (!http_query_str(r, "token", t, sizeof t) || strcmp(t, g_hist_token)) { r_error(b, status, 403, "missing or wrong token: reload the page"); return; }
    if (!strcmp(what, "import")) {
        char name[200] = "";
        http_query_str(r, "name", name, sizeof name);
        for (char *p = name; *p; p++) if ((unsigned char)*p < 32 || *p == '"' || *p == '\\' || *p == '/') *p = '_';
        if (!name[0]) snprintf(name, sizeof name, "upload.csv");
        if (!r->body || !r->body_len) { r_error(b, status, 400, "The file is empty."); return; }
        char *text = malloc(r->body_len + 1);
        if (!text) { r_error(b, status, 500, "Out of memory."); return; }
        memcpy(text, r->body, r->body_len);
        text[r->body_len] = 0;
        hist_result res;
        int rc = history_import_text(name, text, r->body_len, &res);
        free(text);
        if (rc) { r_error(b, status, 400, res.error); return; }
        sb_printf(b, "{\"months\":%d,\"skipped_incomplete\":%d,", res.months, res.skipped_incomplete);
        j_kv_s(b, "first", res.first, 1);
        j_kv_s(b, "last", res.last, 0);
        sb_puts(b, "}");
        return;
    }
    if (!strcmp(what, "remove")) {
        char src[200] = "";
        if (!http_query_str(r, "source", src, sizeof src) || !src[0]) { r_error(b, status, 400, "which file?"); return; }
        APP_LOCK(&g_dbw_lock);
        sqlite3_stmt *st = prep(g_dbw, "DELETE FROM monthly_history WHERE source = ?1");
        int n = 0;
        if (st) { bind_s(st, 1, src); if (sqlite3_step(st) == SQLITE_DONE) n = sqlite3_changes(g_dbw); sqlite3_finalize(st); }
        db_exec(g_dbw, "COMMIT");
        db_exec(g_dbw, "BEGIN");
        g_monthly_at = 0;
        APP_UNLOCK(&g_dbw_lock);
        LOG_INFO("Monthly history: removed %d month(s) of %s", n, src);
        sb_printf(b, "{\"removed\":%d}", n);
        return;
    }
    r_error(b, status, 404, "unknown endpoint");
}
