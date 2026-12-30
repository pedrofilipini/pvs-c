/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_prices.inc - electricity prices: reading them and working out one month.
 *
 * Only calculation: no database, no globals of pvsapp, so tests/test_unit.c includes it too.
 * pvsapp_money.inc (which includes this file) feeds it the stored energy and makes the JSON.
 *
 * electricity_price in pvsapp.ini is one of
 *   off       no money anywhere (the default)
 *   average   the U.S. average price of each year (table below)
 *   0.17      one price per kWh, in dollars
 *   list      the price list in electricity_prices.txt, next to pvsapp.ini
 *
 * The price list has one part per date the prices changed (docs/APP.md, "Electricity price"):
 *
 *   [2026-07-01]              from this date on (left out: from the beginning)
 *   price = 0.17              one price for every kWh, or prices by use per month:
 *   up to 400 = 0.05          the first 400 kWh of a month
 *   up to 1000 = 0.06         the next 600
 *   above 1000 = 0.08         the rest
 *   per_kwh = 0.04            other charges on every kWh (several lines add up)
 *   monthly = 12              fixed charge per month (several lines add up)
 *   solar = same              solar is worth the electricity it replaces, or
 *   solar = 0.13              the utility credits this for every kWh produced
 *
 * A comment after a per_kwh or monthly line is its name on the dashboard's list of charges:
 *   per_kwh = 0.04  # Fuel
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PRICE_TIERS 12
#define PRICE_SETS  60
#define PRICE_EXTRAS 16          /* per_kwh and monthly lines of one date */
#define PRICE_MAX   5.0          /* $/kWh; more is a price typed in cents */

enum { PRICE_OFF, PRICE_AVERAGE, PRICE_ONE, PRICE_LIST };

/* a per_kwh or monthly line */
typedef struct { int monthly; double v; char name[48]; } price_extra;

/* the prices from one date on */
typedef struct {
    char   from[12];             /* "2026-10-01", or "" = from the beginning */
    int    n;                    /* tiers; 1 = one price for every kWh */
    double upto[PRICE_TIERS];    /* kWh per month where the tier ends (the last one never ends) */
    double rate[PRICE_TIERS];
    double per_kwh, monthly;     /* the sums of the lines below */
    int    nextra;
    price_extra extra[PRICE_EXTRAS];
    int    solar_set;            /* a credit per kWh produced instead of "same" */
    double solar;
    int    detailed;             /* more than one plain price: enough for a bill */
} price_set;

typedef struct { int n; price_set set[PRICE_SETS]; } price_list;

/* one month in dollars */
typedef struct {
    double earned;               /* what the solar was worth */
    double rate;                 /* the same per kWh produced: also for that month's days */
    int    has_bill;
    double charges, credit, bill, carry;   /* carry = credit left for later months */
} price_month;

/* one line of a month's charges */
typedef struct {
    int    kind;                 /* 't' = a tier, 'k' = another charge per kWh, 'm' = per month */
    double kwh, rate, amount;    /* 'm': only the amount */
    double from, to;             /* 't': the tier in kWh per month; to 0 = no end */
    const char *name;            /* 'k' and 'm'; "" = the list gives none */
} price_line;

/* U.S. average residential price, cents per kWh (EIA Electric Power Monthly, table 5.3;
 * 2026 is January to October). Later years use the newest one here. */
static const struct { int year; double cents; } PRICE_US[] = {
    { 2016, 12.55 }, { 2017, 12.89 }, { 2018, 12.87 }, { 2019, 13.01 }, { 2020, 13.15 }, { 2021, 13.66 },
    { 2022, 15.04 }, { 2023, 16.00 }, { 2024, 16.48 }, { 2025, 17.23 }, { 2026, 18.22 },
};

static double price_us_average(int year)
{
    int n = (int)(sizeof PRICE_US / sizeof *PRICE_US), i = 0;
    while (i < n - 1 && PRICE_US[i].year < year) i++;
    return PRICE_US[i].cents / 100;
}

/* "0.17", "$0.17" or "0,17" -> 1 and *v; 0 when it isn't a number of 0 or more */
static int price_number(const char *s, double *v)
{
    char t[32];
    while (isspace((unsigned char)*s) || *s == '$') s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) n--;
    if (!n || n >= sizeof t || strspn(s, "0123456789.,") < n) return 0;
    memcpy(t, s, n);
    t[n] = 0;
    char *c = strchr(t, ',');
    if (c) { if (strchr(t, '.') || strchr(c + 1, ',')) return 0; *c = '.'; }
    char *e;
    *v = strtod(t, &e);
    return e != t && !*e;
}

static int price_rate_ok(double v, char *err, size_t n)
{
    if (v <= PRICE_MAX) return 1;
    snprintf(err, n, "%g is too much for one kWh: prices are in dollars, so 17 cents is 0.17", v);
    return 0;
}

/* the electricity_price setting -> PRICE_... and, for PRICE_ONE, *price; -1 = not valid (err) */
static int price_setting(const char *s, double *price, char *err, size_t n)
{
    char t[32];
    size_t k = 0;
    while (isspace((unsigned char)*s)) s++;
    while (s[k] && k < sizeof t - 1) { t[k] = (char)tolower((unsigned char)s[k]); k++; }
    while (k && isspace((unsigned char)t[k - 1])) k--;
    t[k] = 0;
    *price = 0;
    if (!t[0] || !strcmp(t, "off")) return PRICE_OFF;
    if (!strcmp(t, "average")) return PRICE_AVERAGE;
    if (!strcmp(t, "list")) return PRICE_LIST;
    if (!price_number(t, price)) {
        snprintf(err, n, "\"%s\" is not off, average, list or a price per kWh such as 0.17", t);
        return -1;
    }
    if (!price_rate_ok(*price, err, n)) return -1;
    return *price > 0 ? PRICE_ONE : PRICE_OFF;
}

/* "2026-10-01" or "2026-10" */
static int price_date(const char *s, char out[12])
{
    int y, m, d = 1, n = 0;
    if (sscanf(s, "%4d-%2d%n", &y, &m, &n) != 2) return 0;
    if (s[n] == '-') {
        int k = 0;
        if (sscanf(s + n, "-%2d%n", &d, &k) != 1) return 0;
        n += k;
    }
    static const int days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (s[n] || y < 2000 || y > 2100 || m < 1 || m > 12 || d < 1) return 0;
    if (d > days[m - 1] + (m == 2 && y % 4 == 0 && (y % 100 || y % 400 == 0))) return 0;
    snprintf(out, 12, "%04d-%02d-%02d", y, m, d);
    return 1;
}

/* the comment after a line, as its name: whole UTF-8 characters, no control characters */
static void price_name(const char *s, char out[48])
{
    while (isspace((unsigned char)*s) || *s == '#' || *s == ';') s++;
    size_t n = strlen(s);
    if (n > 47) for (n = 47; n && ((unsigned char)s[n] & 0xC0) == 0x80;) n--;
    while (n && isspace((unsigned char)s[n - 1])) n--;
    for (size_t i = 0; i < n; i++) out[i] = (unsigned char)s[i] < 32 ? ' ' : s[i];
    out[n] = 0;
}

static int price_add(price_set *p, int monthly, double v, const char *name)
{
    if (p->nextra >= PRICE_EXTRAS) return -1;
    price_extra *x = &p->extra[p->nextra++];
    x->monthly = monthly;
    x->v = v;
    snprintf(x->name, sizeof x->name, "%s", name);
    if (monthly) p->monthly += v; else p->per_kwh += v;
    p->detailed = 1;
    return 0;
}

/* a finished part: complete and in order? */
static int price_set_ok(const price_set *p, double above, char *err, size_t n)
{
    const char *w = p->from[0] ? p->from : "the first part";
    if (!p->n) { snprintf(err, n, "%s: a price is missing (price = 0.17, or lines with up to and above)", w); return 0; }
    for (int i = 1; i < p->n - (above >= 0); i++)
        if (p->upto[i] <= p->upto[i - 1]) { snprintf(err, n, "%s: the up to lines must go from small to large", w); return 0; }
    if (above >= 0 && (p->n < 2 || above != p->upto[p->n - 2])) {
        snprintf(err, n, "%s: above %g must follow up to %g", w, above, above);
        return 0;
    }
    return 1;
}

static int price_cmp(const void *a, const void *b) { return strcmp(((const price_set *)a)->from, ((const price_set *)b)->from); }

/* read a price list; 0 = fine, -1 = not (err says where) */
static int price_list_parse(const char *text, price_list *L, char *err, size_t n)
{
    memset(L, 0, sizeof *L);
    price_set *p = NULL;
    double above = -1;
    int line = 0, plain = 0;     /* plain: `price =` was used */
    if (!strncmp(text, "\xEF\xBB\xBF", 3)) text += 3;       /* Notepad's UTF-8 mark */
    for (const char *s = text; *s;) {
        char buf[256];
        size_t len = strcspn(s, "\n"), k = len < sizeof buf - 1 ? len : sizeof buf - 1;
        memcpy(buf, s, k);
        buf[k] = 0;
        s += len + (s[len] == '\n');
        line++;
        char name[48];
        size_t hash = strcspn(buf, "#;");
        price_name(buf + hash, name);
        buf[hash] = 0;
        char *l = buf;
        while (isspace((unsigned char)*l)) l++;
        for (k = strlen(l); k && isspace((unsigned char)l[k - 1]);) l[--k] = 0;
        if (!*l) continue;
        if (*l == '[') {
            char date[12];
            if (l[k - 1] == ']') l[k - 1] = 0;
            if (!price_date(l + 1, date)) { snprintf(err, n, "line %d: [%s] is not a date such as [2026-10-01]", line, l + 1); return -1; }
            if (p && !price_set_ok(p, above, err, n)) return -1;
            if (L->n >= PRICE_SETS) { snprintf(err, n, "line %d: more than %d dates", line, PRICE_SETS); return -1; }
            p = &L->set[L->n++];
            snprintf(p->from, sizeof p->from, "%s", date);
            above = -1;
            plain = 0;
            continue;
        }
        if (!p) p = &L->set[L->n++];                        /* prices before any date */
        char *eq = strchr(l, '=');
        if (!eq) { snprintf(err, n, "line %d: \"%s\" has no =", line, l); return -1; }
        *eq = 0;
        char key[40];
        size_t kn = 0;
        for (const char *c = l; *c && kn < sizeof key - 1; c++) {   /* lower case, single spaces */
            char ch = isspace((unsigned char)*c) ? ' ' : (char)tolower((unsigned char)*c);
            if (ch == ' ' && (!kn || key[kn - 1] == ' ')) continue;
            key[kn++] = ch;
        }
        while (kn && key[kn - 1] == ' ') kn--;
        key[kn] = 0;
        if (kn > 4 && !strcmp(key + kn - 4, " kwh")) key[kn - 4] = 0;       /* up to 300 kWh */
        const char *val = eq + 1;
        while (isspace((unsigned char)*val)) val++;
        double v = 0, lim = 0;
        if (!strcmp(key, "solar") && (!strcmp(val, "same") || !strcmp(val, "Same"))) continue;
        if (!price_number(val, &v)) { snprintf(err, n, "line %d: \"%s\" is not a number", line, val); return -1; }
        char why[160];
        int mon = !strcmp(key, "monthly"), per = !strcmp(key, "per_kwh") || !strcmp(key, "per");
        if (!mon && !price_rate_ok(v, why, sizeof why)) { snprintf(err, n, "line %d: %s", line, why); return -1; }
        if (mon || per) {
            if (!price_add(p, mon, v, name)) continue;
            snprintf(err, n, "line %d: more than %d per_kwh and monthly lines", line, PRICE_EXTRAS);
            return -1;
        }
        if (!strcmp(key, "solar")) { p->solar_set = 1; p->solar = v; p->detailed = 1; continue; }
        int up = !strncmp(key, "up to ", 6) && price_number(key + 6, &lim) && lim > 0;
        int ab = !strncmp(key, "above ", 6) && price_number(key + 6, &lim);
        if (strcmp(key, "price") && !up && !ab) {
            snprintf(err, n, "line %d: \"%s\" is not known (price, up to, above, per_kwh, monthly or solar)", line, key);
            return -1;
        }
        if (plain || (p->n && !strcmp(key, "price"))) {
            snprintf(err, n, "line %d: use either one price, or up to and above lines", line);
            return -1;
        }
        if (above >= 0) { snprintf(err, n, "line %d: the above line must be the last price", line); return -1; }
        if (p->n >= PRICE_TIERS) { snprintf(err, n, "line %d: more than %d prices", line, PRICE_TIERS); return -1; }
        if (!up && !ab) plain = 1; else p->detailed = 1;
        if (ab) above = lim;
        p->upto[p->n] = lim;
        p->rate[p->n++] = v;
    }
    if (!p) { snprintf(err, n, "there are no prices in it"); return -1; }
    if (!price_set_ok(p, above, err, n)) return -1;
    qsort(L->set, (size_t)L->n, sizeof *L->set, price_cmp);
    for (int i = 1; i < L->n; i++)
        if (!strcmp(L->set[i].from, L->set[i - 1].from)) { snprintf(err, n, "%s is there twice", L->set[i].from); return -1; }
    return 0;
}

/* The prices for a month ("2026-10"): the ones valid on its first day, so a change in the
 * middle of a month counts from the next one. Months before the first date use the first
 * prices, but *known is 0: what the solar was worth is close enough, a bill would not be. */
static const price_set *price_for(const price_list *L, const char *month, int *known)
{
    char first[16];
    snprintf(first, sizeof first, "%.7s-01", month);
    const price_set *p = &L->set[0];
    for (int i = 1; i < L->n && strcmp(L->set[i].from, first) <= 0; i++) p = &L->set[i];
    *known = strcmp(p->from, first) <= 0;
    return p;
}

/* what `kwh` in one month cost, without the monthly charge */
static double price_energy(const price_set *p, double kwh)
{
    double sum = p->per_kwh * kwh, from = 0;
    for (int i = 0; i < p->n && kwh > from; i++) {
        double to = i == p->n - 1 || kwh < p->upto[i] ? kwh : p->upto[i];
        sum += (to - from) * p->rate[i];
        from = to;
    }
    return sum;
}

/* the charges of a month line by line (tiers that were not reached are left out); they add up
 * to price_calc's charges */
static int price_lines(const price_set *p, double home, price_line out[PRICE_TIERS + PRICE_EXTRAS])
{
    int n = 0;
    double from = 0;
    for (int i = 0; i < p->n && (home > from || !i); i++) {
        int last = i == p->n - 1;
        double to = last || home < p->upto[i] ? home : p->upto[i];
        out[n++] = (price_line){ 't', to - from, p->rate[i], (to - from) * p->rate[i], from, last ? 0 : p->upto[i], "" };
        from = to;
    }
    for (int m = 0; m < 2; m++)
        for (int i = 0; i < p->nextra; i++) {
            const price_extra *x = &p->extra[i];
            if (x->monthly != m) continue;
            out[n++] = (price_line){ m ? 'm' : 'k', m ? 0 : home, m ? 0 : x->v, m ? x->v : home * x->v, 0, 0, x->name };
        }
    return n;
}

/* One month: solar and home in kWh (home < 0 = not measured). *carry is the credit left from
 * earlier months, updated here; NULL = no bill.
 *
 * With a credit per kWh produced (solar = 0.13), all the home's use is charged and the
 * credit can pay the whole bill. With solar = same, solar lowers the use that is charged,
 * from the dearest kWh down; what is left over is worth the lowest price, and it can pay for
 * electricity but not for the monthly charge. Credit never turns into cash: the rest is kept
 * for later months. */
static price_month price_calc(const price_set *p, double solar, double home, double *carry)
{
    price_month r = { 0, 0, 0, 0, 0, 0, 0 };
    double low = p->rate[0] + p->per_kwh;
    if (p->solar_set) r.earned = solar * p->solar;
    else if (home < 0) r.earned = solar * low;
    else {
        double bought = home > solar ? home - solar : 0, over = solar > home ? solar - home : 0;
        r.earned = price_energy(p, home) - price_energy(p, bought) + over * low;
    }
    r.rate = solar > 0.01 ? r.earned / solar : p->solar_set ? p->solar : low;
    if (carry && p->detailed && home >= 0) {
        double energy = price_energy(p, home), most = p->solar_set ? energy + p->monthly : energy;
        double have = r.earned + *carry;
        r.has_bill = 1;
        r.charges = energy + p->monthly;
        r.credit = have < most ? have : most;
        r.bill = r.charges - r.credit;
        r.carry = *carry = have - r.credit;
    }
    return r;
}
