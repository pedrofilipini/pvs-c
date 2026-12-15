/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_groups.inc - panels that face different ways.
 *
 * Panel health, the panels' % and the roof colours compare each panel with the middle panel.
 * On a roof with two faces (east and south, say) the faces make different amounts, so one whole
 * face would read low. Here the panels are put in groups that face the same way, and the
 * dashboard and the phone compare each panel with its own group. One group (the usual roof):
 * nothing is sent and nothing changes.
 *
 * Where the groups come from, first that applies:
 *   1. panel_groups in pvsapp.ini, typed by hand: "East: 12 34 56; South: 78 90 11 22", each
 *      group a name, a colon and its panels (the end of the serial number, as in panel_layout);
 *   2. the layout file (panel_layout = ….csv), when it has an azimuth column: panels with the
 *      same azimuth (to 10°) are a group;
 *   3. worked out from the panels' reports: on the clear days of the last 3 weeks, the time by
 *      which each panel has made half of its day's energy, against the other panels' that day.
 *      Panels facing east get there earlier than panels facing south or west. Sorted by that
 *      time, a jump of 20+ minutes between two runs of at least 3 panels each, much larger than
 *      the spread inside them, makes two groups (up to 4). One shaded panel, or two, can't make
 *      a group of their own and hide in it; a roof with one face shows no jump (within ±5
 *      minutes on a 14-panel roof).
 *
 * #included by windows/app/pvsapp.c, linux/pvsapp.c and macos/pvsapp.c after pvsapp_map.inc;
 * panel_groups_refresh(), before api_state and the phone's summary take their locks, works them
 * out at most every 6 hours (on the read connection); panel_groups_json() sends them. */

#define GRP_MAX 4
#define GRP_PANELS 256

typedef struct {
    int n;                                     /* groups; < 2: none */
    char source[8];                            /* "setting", "layout" or "auto" */
    char name[GRP_MAX][40];
    int half[GRP_MAX];                         /* minutes after midnight, standard time; -1 unknown */
    int np;
    char sn[GRP_PANELS][40];
    int of[GRP_PANELS];
} grp_set;

static grp_set g_grp;
static time_t g_grp_at;
#ifdef _WIN32
static SRWLOCK g_grp_lock = SRWLOCK_INIT;
#define GRP_LOCK() AcquireSRWLockExclusive(&g_grp_lock)
#define GRP_UNLOCK() ReleaseSRWLockExclusive(&g_grp_lock)
#else
static pthread_mutex_t g_grp_lock = PTHREAD_MUTEX_INITIALIZER;
#define GRP_LOCK() pthread_mutex_lock(&g_grp_lock)
#define GRP_UNLOCK() pthread_mutex_unlock(&g_grp_lock)
#endif

static void grp_add(grp_set *g, const char *sn, int group)
{
    for (int i = 0; i < g->np; i++) if (!strcmp(g->sn[i], sn)) return;   /* first group wins */
    if (g->np >= GRP_PANELS) return;
    snprintf(g->sn[g->np], sizeof g->sn[0], "%s", sn);
    g->of[g->np++] = group;
}

/* --- 3. from the reports -------------------------------------------------------------- */

typedef struct { char sn[40]; double off[32]; int noff; double abs_sum; int nabs; double key; } grp_pan;

static int grp_cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}
static double grp_median(double *v, int n)
{
    if (n <= 0) return 0;
    qsort(v, (size_t)n, sizeof *v, grp_cmp_d);
    return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
}
static int grp_cmp_int(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}
static int grp_cmp_key(const void *a, const void *b)
{
    const grp_pan *x = a, *y = b;
    return x->key < y->key ? -1 : x->key > y->key;
}

/* split p[lo, hi) (sorted by key) where the panels' times jump; cut[] collects the ends */
static void grp_split(const grp_pan *p, int lo, int hi, int *cut, int *ncut)
{
    if (hi - lo < 6 || *ncut >= GRP_MAX - 1) return;
    int at = -1;
    double big = 0;
    for (int i = lo + 3; i <= hi - 3; i++)                 /* both sides 3+ panels */
        if (p[i].key - p[i - 1].key > big) { big = p[i].key - p[i - 1].key; at = i; }
    if (at < 0 || big < 20) return;
    /* the usual step from one panel to the next (the median; another face's jump, if there are
       three, doesn't count): the jump must stand out from it */
    double st[GRP_PANELS];
    int ns = 0;
    for (int i = lo + 1; i < hi; i++) if (i != at) st[ns++] = p[i].key - p[i - 1].key;
    if (big < 5 * fmax(2, grp_median(st, ns))) return;
    cut[(*ncut)++] = at;
    grp_split(p, lo, at, cut, ncut);
    grp_split(p, at, hi, cut, ncut);
}

#define GRP_DAYS 22
typedef struct { char sn[40]; int day; double half, kwh; } grp_pd;

/* each panel's day: kWh and the time (minutes, standard time) by which it made half of it */
static int grp_days(grp_pd *out, int max)
{
    char a[40];
    iso_from_unix((int64_t)time(NULL) - GRP_DAYS * 86400, a, sizeof a, 1);
    int n = 0;
    APP_LOCK(&g_dbr_lock);
    sqlite3_stmt *st = prep(g_dbr,
        "SELECT CAST(strftime('%s', measurement_time) AS INTEGER) AS ts, serial_number, max(power_3ph_kw, 0)"
        " FROM inverter_data INDEXED BY idx_inverter_received"
        " WHERE received_at >= ?1 AND serial_number IS NOT NULL AND power_3ph_kw IS NOT NULL"
        " ORDER BY serial_number, ts");
    if (st) {
        bind_s(st, 1, a);
        char cur[40] = "";
        int cday = -1, m = 0;
        static double ts[2048], kw[2048];               /* one panel's day */
        for (int rc = sqlite3_step(st); ; rc = sqlite3_step(st)) {
            int row = rc == SQLITE_ROW;
            const char *sn = row ? (const char *)sqlite3_column_text(st, 1) : "";
            time_t t = row ? (time_t)sqlite3_column_int64(st, 0) : 0;
            struct tm lt = { 0 };
            if (row) APP_LOCALTIME(t, &lt);
            int day = row ? (lt.tm_year * 400 + lt.tm_yday) : -2;
            if (!row || strcmp(sn ? sn : "", cur) || day != cday) {
                if (m >= 6 && n < max) {                    /* close the day */
                    double tot = 0;
                    for (int i = 0; i < m; i++) tot += kw[i] * (i + 1 < m ? fmin(20, ts[i + 1] - ts[i]) : 5);
                    if (tot > 0) {
                        double c = 0, h = ts[m - 1];
                        for (int i = 0; i < m; i++) {
                            double e = kw[i] * (i + 1 < m ? fmin(20, ts[i + 1] - ts[i]) : 5);
                            if (c + e >= tot / 2) { h = ts[i] + (e > 0 ? (tot / 2 - c) / e : 0) * (i + 1 < m ? fmin(20, ts[i + 1] - ts[i]) : 5); break; }
                            c += e;
                        }
                        grp_pd *o = &out[n++];
                        snprintf(o->sn, sizeof o->sn, "%s", cur);
                        o->day = cday; o->half = h; o->kwh = tot / 60;
                    }
                }
                if (!row) break;
                snprintf(cur, sizeof cur, "%s", sn ? sn : "");
                cday = day; m = 0;
            }
            if (m < 2048) {
                ts[m] = lt.tm_hour * 60 + lt.tm_min + lt.tm_sec / 60.0 - (lt.tm_isdst > 0 ? 60 : 0);
                kw[m++] = sqlite3_column_double(st, 2);
            }
        }
        sqlite3_finalize(st);
    }
    APP_UNLOCK(&g_dbr_lock);
    return n;
}

static void grp_auto(grp_set *g)
{
    static grp_pd pd[GRP_PANELS * GRP_DAYS];
    static grp_pan pan[GRP_PANELS];
    int npd = grp_days(pd, GRP_PANELS * GRP_DAYS), np = 0;
    if (!npd) return;

    /* the clear days: the panels together made 60%+ of the best day's energy */
    int days[GRP_DAYS + 2], nd = 0;
    double dk[GRP_DAYS + 2] = { 0 }, best = 0;
    for (int i = 0; i < npd; i++) {
        int k = 0;
        while (k < nd && days[k] != pd[i].day) k++;
        if (k == nd) { if (nd >= GRP_DAYS + 2) continue; days[nd++] = pd[i].day; }
        dk[k] += pd[i].kwh;
    }
    for (int k = 0; k < nd; k++) if (dk[k] > best) best = dk[k];
    for (int k = 0; k < nd; k++) {
        if (dk[k] < 0.6 * best) continue;
        double hv[GRP_PANELS], ev[GRP_PANELS];
        int nh = 0;
        for (int i = 0; i < npd && nh < GRP_PANELS; i++)
            if (pd[i].day == days[k]) { hv[nh] = pd[i].half; ev[nh++] = pd[i].kwh; }
        if (nh < 6) continue;
        double hcopy[GRP_PANELS], ecopy[GRP_PANELS];
        memcpy(hcopy, hv, sizeof(double) * (size_t)nh); memcpy(ecopy, ev, sizeof(double) * (size_t)nh);
        double hmed = grp_median(hcopy, nh), emed = grp_median(ecopy, nh);
        for (int i = 0; i < npd; i++) {
            if (pd[i].day != days[k] || pd[i].kwh < 0.3 * emed) continue;   /* a failing panel's day says nothing */
            int j = 0;
            while (j < np && strcmp(pan[j].sn, pd[i].sn)) j++;
            if (j == np) {
                if (np >= GRP_PANELS) continue;
                memset(&pan[np], 0, sizeof pan[0]);
                snprintf(pan[np++].sn, sizeof pan[0].sn, "%s", pd[i].sn);
            }
            if (pan[j].noff < 32) pan[j].off[pan[j].noff++] = pd[i].half - hmed;
            pan[j].abs_sum += pd[i].half; pan[j].nabs++;
        }
    }
    int used = 0;
    for (int j = 0; j < np; j++)
        if (pan[j].noff >= 3) { pan[j].key = grp_median(pan[j].off, pan[j].noff); pan[used++] = pan[j]; }
    if (used < 6) return;
    qsort(pan, (size_t)used, sizeof pan[0], grp_cmp_key);
    int cut[GRP_MAX], ncut = 0;
    grp_split(pan, 0, used, cut, &ncut);
    if (!ncut) return;
    qsort(cut, (size_t)ncut, sizeof cut[0], grp_cmp_int);

    g->n = ncut + 1;
    snprintf(g->source, sizeof g->source, "auto");
    static const char *N2[] = { "Earlier panels", "Later panels" };
    static const char *N3[] = { "Earliest panels", "Middle panels", "Latest panels" };
    static const char *N4[] = { "Earliest panels", "Earlier panels", "Later panels", "Latest panels" };
    const char **names = g->n == 2 ? N2 : g->n == 3 ? N3 : N4;
    for (int k = 0, lo = 0; k < g->n; k++) {
        int hi = k < ncut ? cut[k] : used;
        double s = 0; int c = 0;
        for (int j = lo; j < hi; j++) { grp_add(g, pan[j].sn, k); s += pan[j].abs_sum; c += pan[j].nabs; }
        snprintf(g->name[k], sizeof g->name[0], "%s", names[k]);
        g->half[k] = c ? (int)(s / c + 0.5) : -1;
        lo = hi;
    }
}

/* --- 2. from the layout file's azimuth --------------------------------------------- */

static void grp_layout(grp_set *g)
{
    int az[GRP_MAX], n = 0;
    for (int i = 0; i < g_map_n; i++) {
        if (g_map[i].az < 0) return;                       /* every panel needs one */
        int a = ((int)lround(g_map[i].az / 10) * 10) % 360, k = 0;
        while (k < n && az[k] != a) k++;
        if (k == n) { if (n >= GRP_MAX) return; az[n++] = a; }
    }
    if (n < 2) return;
    static const char *DIR[] = { "North", "North-east", "East", "South-east", "South", "South-west", "West", "North-west" };
    g->n = n;
    snprintf(g->source, sizeof g->source, "layout");
    for (int k = 0; k < n; k++) {
        snprintf(g->name[k], sizeof g->name[0], "%s (%d°)", DIR[((az[k] + 22) % 360) / 45], az[k]);
        g->half[k] = -1;
    }
    for (int i = 0; i < g_map_n; i++) {
        int a = ((int)lround(g_map[i].az / 10) * 10) % 360, k = 0;
        while (az[k] != a) k++;
        grp_add(g, g_map[i].sn, k);
    }
}

/* --- 1. typed in pvsapp.ini --------------------------------------------------------- */

static int grp_ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return !*a && !*b;
}

/* the serial numbers known: those that reported lately, and the layout file's */
static int grp_known(char (*out)[40], int max)
{
    int n = 0;
    APP_LOCK(&g_dbr_lock);
    sqlite3_stmt *st = prep(g_dbr, "SELECT DISTINCT serial_number FROM panel_daily WHERE day >= date('now', '-60 days')");
    if (st) {
        while (sqlite3_step(st) == SQLITE_ROW && n < max) {
            const char *s = (const char *)sqlite3_column_text(st, 0);
            if (s && *s) snprintf(out[n++], 40, "%s", s);
        }
        sqlite3_finalize(st);
    }
    APP_UNLOCK(&g_dbr_lock);
    for (int i = 0; i < g_map_n && n < max; i++) {
        int k = 0;
        while (k < n && strcmp(out[k], g_map[i].sn)) k++;
        if (k == n) snprintf(out[n++], 40, "%s", g_map[i].sn);
    }
    return n;
}

static void grp_setting(grp_set *g)
{
    if (!CFG.panel_groups[0]) return;
    static char known[GRP_PANELS][40];
    int nk = grp_known(known, GRP_PANELS);
    char buf[sizeof CFG.panel_groups];
    snprintf(buf, sizeof buf, "%s", CFG.panel_groups);
    grp_set t;
    memset(&t, 0, sizeof t);
    for (char *part = buf, *next; part && *part; part = next) {
        next = strchr(part, ';');
        if (next) *next++ = 0;
        char *colon = strchr(part, ':');
        if (!colon) continue;
        *colon = 0;
        while (*part == ' ') part++;
        for (size_t l = strlen(part); l && part[l - 1] == ' '; ) part[--l] = 0;
        if (!*part || t.n >= GRP_MAX) continue;
        int k = t.n, any = 0;
        for (char *tok = strtok(colon + 1, " ,\t"); tok; tok = strtok(NULL, " ,\t")) {
            size_t tl = strlen(tok);
            int hit = -1, hits = 0;
            for (int i = 0; i < nk; i++) {
                size_t sl = strlen(known[i]);
                if (sl >= tl && grp_ieq(known[i] + sl - tl, tok)) { hit = i; hits++; }
            }
            if (hits == 1) { grp_add(&t, known[hit], k); any = 1; }
            else LOG_WARN("Panel groups: \"%s\" in group %s %s", tok, part,
                          hits ? "matches more than one panel: give more of its serial number" : "matches no panel");
        }
        if (!any) continue;
        snprintf(t.name[k], sizeof t.name[0], "%s", part);
        t.half[k] = -1;
        t.n++;
    }
    if (t.n >= 2) { snprintf(t.source, sizeof t.source, "setting"); *g = t; }
    else LOG_WARN("Panel groups: panel_groups needs at least two groups (\"East: 12 34 56; South: 78 90\")");
}

/* --------------------------------------------------------------------------------- */

static void panel_groups_refresh(void)
{
    time_t now = time(NULL);
    GRP_LOCK();
    int fresh = g_grp_at && now - g_grp_at < 6 * 3600 && now >= g_grp_at;
    GRP_UNLOCK();
    if (fresh) return;
    static grp_set t;                                     /* big: not on the stack */
    static int busy;
    GRP_LOCK();
    if (busy) { GRP_UNLOCK(); return; }                   /* another request is at it */
    busy = 1;
    GRP_UNLOCK();
    memset(&t, 0, sizeof t);
    grp_setting(&t);
    if (t.n < 2) { memset(&t, 0, sizeof t); grp_layout(&t); }
    if (t.n < 2) { memset(&t, 0, sizeof t); grp_auto(&t); }
    if (t.n < 2) t.n = 0;
    GRP_LOCK();
    int changed = t.n != g_grp.n || t.np != g_grp.np || memcmp(t.of, g_grp.of, sizeof(int) * (size_t)t.np);
    g_grp = t;
    g_grp_at = now;
    busy = 0;
    GRP_UNLOCK();
    if (changed && t.n) {
        char line[200] = "";
        for (int k = 0; k < t.n; k++) {
            int c = 0;
            for (int i = 0; i < t.np; i++) c += t.of[i] == k;
            snprintf(line + strlen(line), sizeof line - strlen(line), "%s%s %d", k ? ", " : "", t.name[k], c);
        }
        LOG_INFO("Panel groups (%s): %s; each panel is compared with its own group", t.source, line);
    }
}

/* "key":{"source":"auto","groups":[{"name":"…","half":630,"panels":["sn",…]},…]}, (nothing
 * with one group). Call panel_groups_refresh() first, holding no other lock. */
static void panel_groups_json(sb *b, const char *key)
{
    GRP_LOCK();
    if (g_grp.n >= 2) {
        sb_printf(b, "\"%s\":{\"source\":\"%s\",\"groups\":[", key, g_grp.source);
        for (int k = 0; k < g_grp.n; k++) {
            sb_puts(b, k ? ",{" : "{");
            j_kv_s(b, "name", g_grp.name[k], 1);
            if (g_grp.half[k] >= 0) sb_printf(b, "\"half\":%d,", g_grp.half[k]);
            sb_puts(b, "\"panels\":[");
            for (int i = 0, c = 0; i < g_grp.np; i++)
                if (g_grp.of[i] == k) sb_printf(b, "%s\"%s\"", c++ ? "," : "", g_grp.sn[i]);
            sb_puts(b, "]}");
        }
        sb_puts(b, "]},");
    }
    GRP_UNLOCK();
}
