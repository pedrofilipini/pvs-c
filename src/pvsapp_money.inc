/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_money.inc - what the solar is worth, for the dashboard and the phone app.
 *
 * Part of pvsapp, #included by windows/app/pvsapp.c, linux/pvsapp.c and macos/pvsapp.c (see
 * pvsapp_mobile.inc) before their /api/energy/monthly. The prices and the calculation are in
 * pvsapp_prices.inc. Everything is worked out here, from the stored months, so the dashboard
 * and the app always show the same amounts: they only multiply a day's solar by its month's
 * rate. Nothing is stored and nothing is asked over the internet. */

#include "pvsapp_prices.inc"

#define PRICE_FILE "electricity_prices.txt"

/* the price list: PRICE_FILE, or the one saved on the dashboard (settings_load_list in
 * pvsapp_remote.inc). The dashboard can change it while pvsapp runs: under g_state_lock. */
static price_list g_prices;                /* n = 0: none, or it has a mistake */
static char *g_prices_text;                /* the list in use, as text; NULL = none */
static char *g_prices_file;                /* PRICE_FILE as it was read at startup; NULL = none */
static char g_prices_error[256];           /* the mistake, "" = fine or no such file */
static int g_price_mode;                   /* PRICE_..., changed by a phone: under g_state_lock */
static double g_price_one;
static char g_price_error[256];            /* electricity_price in pvsapp.ini isn't valid */
static int g_price_loaded;                 /* money_load ran (not while waiting for the first settings) */

/* use an electricity_price setting; -1 = not valid */
static int money_set(const char *value, char *err, size_t n)
{
    double price;
    int mode = price_setting(value, &price, err, n);
    if (mode < 0) return -1;
    if (mode == PRICE_LIST && !g_prices.n) {
        if (g_prices_error[0]) snprintf(err, n, PRICE_FILE ": %s", g_prices_error);
        else snprintf(err, n, "there is no price list (" PRICE_FILE " next to pvsapp.ini)");
        return -1;
    }
    APP_LOCK(&g_state_lock);
    g_price_mode = mode;
    g_price_one = price;
    APP_UNLOCK(&g_state_lock);
    return 0;
}

/* the setting as text, as in pvsapp.ini */
static void money_setting(char *out, size_t n)
{
    APP_LOCK(&g_state_lock);
    int mode = g_price_mode;
    double one = g_price_one;
    APP_UNLOCK(&g_state_lock);
    if (mode == PRICE_ONE) snprintf(out, n, "%.6g", one);
    else snprintf(out, n, "%s", mode == PRICE_AVERAGE ? "average" : mode == PRICE_LIST ? "list" : "off");
}

/* the price list's path: next to pvsapp.ini */
static void money_file(const char *ini, char *out, size_t n)
{
    size_t k = strlen(ini);
    while (k && ini[k - 1] != '/' && ini[k - 1] != '\\') k--;
    snprintf(out, n, "%.*s" PRICE_FILE, (int)k, ini);
}

/* use this price list (it was read without mistakes) */
static void money_use_list(const price_list *L, const char *text)
{
    char *t = strdup(text), *old;
    APP_LOCK(&g_state_lock);
    g_prices = *L;
    g_prices_error[0] = 0;
    old = g_prices_text;
    g_prices_text = t;
    APP_UNLOCK(&g_state_lock);
    free(old);
}

/* a copy of the price list in use, to work with while it may change; free() it */
static price_list *money_list(void)
{
    price_list *L = malloc(sizeof *L);
    if (!L) return NULL;
    APP_LOCK(&g_state_lock);
    *L = g_prices;
    APP_UNLOCK(&g_state_lock);
    return L;
}

/* at startup, after load_config */
static void money_load(const char *ini)
{
    char path[1100];
    g_price_loaded = 1;
    money_file(ini, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (f) {
        static char buf[65536];
        size_t len = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[len] = 0;
        g_prices_file = strdup(buf);
        g_prices_text = strdup(buf);
        if (price_list_parse(buf, &g_prices, g_prices_error, sizeof g_prices_error)) {
            g_prices.n = 0;
            LOG_WARN("Electricity prices: %s: %s", path, g_prices_error);
        }
    }
    if (money_set(CFG.electricity_price, g_price_error, sizeof g_price_error)) {
        LOG_WARN("Electricity price: %s; no money is shown", g_price_error);
        return;
    }
    char v[32];
    money_setting(v, sizeof v);
    if (g_price_mode == PRICE_LIST) LOG_INFO("Electricity price: the list in %s (%d date(s))", path, g_prices.n);
    else if (g_price_mode != PRICE_OFF) LOG_INFO("Electricity price: %s", v);
}

/* the prices a month is worked out with */
static const price_set *money_prices(const price_list *L, const char *month, int mode, double one, price_set *tmp, int *known)
{
    if (mode == PRICE_LIST) return price_for(L, month, known);
    memset(tmp, 0, sizeof *tmp);
    tmp->n = 1;
    tmp->rate[0] = mode == PRICE_ONE ? one : price_us_average(atoi(month));
    *known = 1;
    return tmp;
}

typedef struct {
    char   m[8];
    double solar, home;                    /* home < 0 = not measured */
    int    whole;                          /* measured from its first day to its last (or today) */
    price_month p;
    const price_set *set;                  /* with a bill: the prices it was worked out with */
} money_month;

typedef struct { char y[8]; double earned; } money_year;

typedef struct {
    int mode;
    price_list *list;                      /* a copy; the months point into it */
    double one, now_rate, total;           /* now_rate: this month, per kWh produced */
    money_month *m; int n;
    money_year *y; int ny;
} money_data;

static int money_mcmp(const void *a, const void *b) { return strcmp(((const money_month *)a)->m, ((const money_month *)b)->m); }
static int money_ycmp(const void *a, const void *b) { return strcmp(((const money_year *)a)->y, ((const money_year *)b)->y); }

static money_month *money_find(money_data *d, const char *m)
{
    for (int i = 0; i < d->n; i++) if (!strcmp(d->m[i].m, m)) return &d->m[i];
    return NULL;
}

/* "0 kWh" of home use while solar was made is a meter without clamps */
static double money_home(sqlite3_stmt *st, int c, double solar)
{
    if (sqlite3_column_type(st, c) == SQLITE_NULL) return -1;
    double h = sqlite3_column_double(st, c);
    return h < 0 || (h < 0.01 && solar > 0.1) ? -1 : h;
}

/* did pvsapp measure the whole month? (the installation month, say, starts in the middle)
 * first_ts is the last reading before the month when there is one, else the first in it. */
static int money_whole(const char *m, int64_t first, int64_t last, const char *this_month)
{
    struct tm t;
    char from[8], to[8];
    APP_LOCALTIME((time_t)first, &t);
    strftime(from, sizeof from, "%Y-%m", &t);
    if (strcmp(from, m) > 0 || (!strcmp(from, m) && t.tm_mday > 1)) return 0;
    if (!strcmp(m, this_month)) return 1;
    APP_LOCALTIME((time_t)(last + 86400), &t);         /* a day later is another month */
    strftime(to, sizeof to, "%Y-%m", &t);
    return strcmp(to, m) > 0;
}

/* every month in dollars, oldest first. The same months the History tab shows: imported ones,
 * or pvsapp's own where it measured more. */
static void money_get(money_data *d)
{
    memset(d, 0, sizeof *d);
    APP_LOCK(&g_state_lock);
    d->mode = g_price_mode;
    d->one = g_price_one;
    APP_UNLOCK(&g_state_lock);
    if (d->mode == PRICE_OFF) return;
    if (d->mode == PRICE_LIST && !(d->list = money_list())) { d->mode = PRICE_OFF; return; }

    char now[8], y[8] = "";
    struct tm lt;
    APP_LOCALTIME(time(NULL), &lt);
    strftime(now, sizeof now, "%Y-%m", &lt);

    int cap = 0, ycap = 0;
    APP_LOCK(&g_dbw_lock);
    for (int own = 0; own < 2; own++) {
        sqlite3_stmt *st = prep(g_dbw, own ? "SELECT month, solar_kwh, home_kwh, first_ts, last_ts FROM energy_monthly WHERE solar_kwh IS NOT NULL"
                                           : "SELECT month, solar_kwh, consumption_kwh, 0, 0 FROM monthly_history WHERE solar_kwh IS NOT NULL");
        if (!st) continue;
        while (sqlite3_step(st) == SQLITE_ROW) {
            char m[8];
            snprintf(m, sizeof m, "%s", (const char *)sqlite3_column_text(st, 0));
            double solar = sqlite3_column_double(st, 1);
            money_month *x = money_find(d, m);
            if (x && solar <= x->solar + 0.05) continue;
            if (!x) {
                if (d->n == cap) {
                    money_month *nm = realloc(d->m, (size_t)(cap + 120) * sizeof *nm);
                    if (!nm) break;
                    d->m = nm;
                    cap += 120;
                }
                x = &d->m[d->n++];
                memset(x, 0, sizeof *x);
                snprintf(x->m, sizeof x->m, "%s", m);
            }
            x->solar = solar;
            x->home = money_home(st, 2, solar);
            x->whole = own ? money_whole(m, sqlite3_column_int64(st, 3), sqlite3_column_int64(st, 4), now) : 1;
        }
        sqlite3_finalize(st);
    }
    if (d->n) qsort(d->m, (size_t)d->n, sizeof *d->m, money_mcmp);

    double carry = 0;
    price_set tmp;
    int known;
    for (int i = 0; i < d->n; i++) {
        money_month *x = &d->m[i];
        const price_set *p = money_prices(d->list, x->m, d->mode, d->one, &tmp, &known);
        x->p = price_calc(p, x->solar, x->home, known && x->whole ? &carry : NULL);
        x->set = x->p.has_bill ? p : NULL;               /* only a price list has bills */
    }
    /* years: their months, or a yearly total from a file for a year without months */
    sqlite3_stmt *st = prep(g_dbw, "SELECT year, solar_kwh FROM yearly_history WHERE solar_kwh IS NOT NULL");
    int i = 0;
    while (i < d->n || st) {
        double earned = 0;
        if (i < d->n) {
            snprintf(y, sizeof y, "%.4s", d->m[i].m);
            for (; i < d->n && !strncmp(d->m[i].m, y, 4); i++) earned += d->m[i].p.earned;
        } else {
            if (sqlite3_step(st) != SQLITE_ROW) break;
            snprintf(y, sizeof y, "%s", (const char *)sqlite3_column_text(st, 0));
            int have = 0;
            for (int k = 0; k < d->ny; k++) have |= !strcmp(d->y[k].y, y);
            if (have) continue;
            for (int k = 1; k <= 12; k++) {           /* home use per month isn't known */
                char m[16];
                snprintf(m, sizeof m, "%.4s-%02d", y, k);
                const price_set *p = money_prices(d->list, m, d->mode, d->one, &tmp, &known);
                earned += price_calc(p, sqlite3_column_double(st, 1) / 12, -1, NULL).earned;
            }
        }
        if (d->ny == ycap) {
            money_year *ny = realloc(d->y, (size_t)(ycap + 40) * sizeof *ny);
            if (!ny) break;
            d->y = ny;
            ycap += 40;
        }
        snprintf(d->y[d->ny].y, sizeof d->y[0].y, "%.4s", y);
        d->y[d->ny++].earned = earned;
        d->total += earned;
    }
    if (st) sqlite3_finalize(st);
    APP_UNLOCK(&g_dbw_lock);
    if (d->ny) qsort(d->y, (size_t)d->ny, sizeof *d->y, money_ycmp);

    money_month *c = money_find(d, now);
    d->now_rate = c ? c->p.rate : price_calc(money_prices(d->list, now, d->mode, d->one, &tmp, &known), 0, -1, NULL).rate;
}

static void money_free(money_data *d) { free(d->m); free(d->y); free(d->list); }

static double money_cents(double v) { return (double)(int64_t)(v * 100 + (v < 0 ? -0.5 : 0.5)) / 100; }

/* the fields both answers start with: the setting, and what is wrong with it */
static void money_head(sb *b, const money_data *d)
{
    char v[32];
    money_setting(v, sizeof v);
    sb_puts(b, "\"mode\":");
    sb_json_str(b, d->mode == PRICE_AVERAGE ? "average" : d->mode == PRICE_ONE ? "price" : d->mode == PRICE_LIST ? "list" : "off");
    sb_puts(b, ",");
    j_kv_s(b, "setting", v, 1);
    sb_printf(b, "\"has_list\":%s,", g_prices.n ? "true" : "false");
    j_kv_s(b, "error", d->mode == PRICE_OFF ? g_price_error : "", 0);
}

/* a bill's lines: [kind, name, kWh, price per kWh, amount, tier from, tier to], the charges
 * and then the month's solar ("s"); null without a bill */
static void money_lines(sb *b, const money_month *x)
{
    if (!x->set) { sb_puts(b, "null"); return; }
    price_line l[PRICE_TIERS + PRICE_EXTRAS + 1];
    int n = price_lines(x->set, x->home, l);
    l[n++] = (price_line){ 's', x->solar, x->p.rate, x->p.earned, 0, 0, "" };
    for (int i = 0; i < n; i++) {
        const double v[5] = { l[i].kwh, l[i].rate, money_cents(l[i].amount), l[i].from, l[i].to };
        sb_printf(b, "%s[\"%c\",", i ? "," : "[", l[i].kind);
        sb_json_str(b, l[i].name);
        for (int k = 0; k < 5; k++) { sb_puts(b, ","); sb_json_num(b, v[k]); }
        sb_puts(b, "]");
    }
    sb_puts(b, "]");
}

/* "money":{...} of /api/energy/monthly */
static void money_json(sb *b)
{
    money_data d;
    money_get(&d);
    sb_puts(b, "\"money\":{");
    money_head(b, &d);
    if (d.mode != PRICE_OFF) {
        sb_puts(b, ",");
        j_kv_n(b, "rate", d.now_rate, 1);
        j_kv_n(b, "total", money_cents(d.total), 1);
        sb_puts(b, "\"months_columns\":[\"month\",\"rate\",\"earned\",\"charges\",\"credit\",\"bill\",\"carry\",\"lines\"],\"months\":[");
        for (int i = 0; i < d.n; i++) {
            const price_month *p = &d.m[i].p;
            const double v[4] = { p->charges, p->credit, p->bill, p->carry };
            sb_puts(b, i ? ",[" : "[");
            sb_json_str(b, d.m[i].m);
            sb_puts(b, ","); sb_json_num(b, p->rate);
            sb_puts(b, ","); sb_json_num(b, money_cents(p->earned));
            for (int k = 0; k < 4; k++) { sb_puts(b, ","); sb_json_num(b, p->has_bill ? money_cents(v[k]) : PVS_NONE); }
            sb_puts(b, ",");
            money_lines(b, &d.m[i]);
            sb_puts(b, "]");
        }
        sb_puts(b, "],\"years\":[");
        for (int i = 0; i < d.ny; i++) {
            sb_puts(b, i ? ",[" : "[");
            sb_json_str(b, d.y[i].y);
            sb_puts(b, ","); sb_json_num(b, money_cents(d.y[i].earned));
            sb_puts(b, "]");
        }
        sb_puts(b, "]");
    }
    sb_puts(b, "}");
    money_free(&d);
}

/* "money":{...}, of /api/mobile/summary; solar in kWh, PVS_NONE = no data */
static void money_summary(sb *b, double today, double yesterday, const char *yesterday_key)
{
    money_data d;
    money_get(&d);
    sb_puts(b, "\"money\":{");
    money_head(b, &d);
    if (d.mode != PRICE_OFF) {
        char now[8], ym[8];
        struct tm lt;
        APP_LOCALTIME(time(NULL), &lt);
        strftime(now, sizeof now, "%Y-%m", &lt);
        snprintf(ym, sizeof ym, "%.7s", yesterday_key);
        const money_month *c = money_find(&d, now), *y = money_find(&d, ym);
        double year = PVS_NONE;
        for (int i = 0; i < d.ny; i++) if (!strncmp(d.y[i].y, now, 4)) year = d.y[i].earned;
        sb_puts(b, ",");
        j_kv_n(b, "rate", d.now_rate, 1);
        j_kv_n(b, "today", PVS_IS_NONE(today) ? PVS_NONE : money_cents(today * d.now_rate), 1);
        j_kv_n(b, "yesterday", PVS_IS_NONE(yesterday) ? PVS_NONE : money_cents(yesterday * (y ? y->p.rate : d.now_rate)), 1);
        j_kv_n(b, "this_month", c ? money_cents(c->p.earned) : PVS_NONE, 1);
        j_kv_n(b, "this_year", PVS_IS_NONE(year) ? PVS_NONE : money_cents(year), 1);
        j_kv_n(b, "total", money_cents(d.total), 1);
        sb_puts(b, "\"bill\":");
        if (c && c->p.has_bill) {
            sb_puts(b, "{");
            j_kv_n(b, "charges", money_cents(c->p.charges), 1); j_kv_n(b, "credit", money_cents(c->p.credit), 1);
            j_kv_n(b, "bill", money_cents(c->p.bill), 1); j_kv_n(b, "carry", money_cents(c->p.carry), 0);
            sb_puts(b, "}");
        } else sb_puts(b, "null");
    }
    sb_puts(b, "},");
    money_free(&d);
}
