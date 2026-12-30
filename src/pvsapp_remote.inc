/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_remote.inc - remote access for the phone app: WireGuard built into pvsapp.
 *
 * #included by windows/app/pvsapp.c, linux/pvsapp.c and macos/pvsapp.c after
 * pvsapp_mobile.inc (same rules as that file: it uses their globals and helpers).
 *
 * The WireGuard part is Go (pvs-c/remote, wireguard-go with a userspace network stack),
 * linked in as a C library (libpvsremote.a, built with -DPVS_REMOTE). Without it pvsapp
 * builds as before and the endpoints below say remote access is not built in.
 *
 * How it fits together (see docs/REMOTE.md):
 *   - pvsapp listens on UDP remote_port (51820). Nothing else is reachable from outside:
 *     inside the tunnel there is one address, 10.77.0.1:80, a read-only (GET/HEAD) proxy
 *     to the dashboard that refuses /api/remote/.
 *   - With remote_upnp the router is asked to forward that UDP port (UPnP, else PCP /
 *     NAT-PMP; it also tells us the home's public address) and to let it in over IPv6 (UPnP
 *     pinhole). The computer's public IPv6 addresses are endpoints too. Without remote_upnp,
 *     forward it by hand and set remote_address.
 *   - A phone is added from the dashboard (System tab): /api/remote/invite makes a one-time
 *     secret, valid 10 minutes, shown as a QR code. The app makes its own key pair and calls
 *     /api/remote/pair on the home network with its public key and HMAC(secret, key).
 *   - /api/remote/... answer only for requests addressed by IP, a single-label name or a
 *     .local/.lan/.home name (stops a web page using DNS rebinding), and changes need the
 *     token from /api/remote/status (stops other web pages from triggering them).
 *   - With admin_password set (pvsapp.ini; Settings > History on Windows), making a pairing
 *     code and removing a phone also need it (X-Pvsapp-Password, checked by h_password_ok in
 *     pvsapp_history.inc), so a guest on the home Wi-Fi can't pair a phone of their own. Without
 *     one, anyone who can open the dashboard can, as before.
 *
 * pvsapp.ini:  remote_access = 1, remote_port = 51820, remote_upnp = 1, remote_address = */

#ifdef PVS_REMOTE
#include "libpvsremote.h"
#endif

#define R_INVITE_S 600

static struct {
    int running;
    char pub[64];                 /* this server's WireGuard public key */
    char error[256];              /* why it is not running */
    char token[48];               /* for /api/remote/invite and /remove */
    char secret[48];              /* current pairing secret, "" if none */
    int64_t secret_until;
    char priv[64];                /* this server's private key: checks changes from paired phones */
} R;

/* Requests to /api/remote/ must name the host as an address or a home-network name. */
static int r_host_ok(const char *host)
{
    if (!host || !host[0] || host[0] == '[') return 1;
    char h[256];
    snprintf(h, sizeof h, "%s", host);
    char *c = strchr(h, ':');
    if (c) *c = 0;
    for (char *p = h; *p; p++) *p = (char)tolower((unsigned char)*p);
    if (!strchr(h, '.')) return 1;                         /* localhost, pi, ... */
    if (strspn(h, "0123456789.") == strlen(h)) return 1;   /* IPv4 */
    static const char *home[] = { ".local", ".lan", ".home", ".home.arpa", ".internal" };
    size_t n = strlen(h);
    for (size_t i = 0; i < sizeof home / sizeof *home; i++) {
        size_t k = strlen(home[i]);
        if (n > k && !strcmp(h + n - k, home[i])) return 1;
    }
    return 0;
}

#ifdef PVS_REMOTE
static int r_token_ok(const http_req *r)
{
    char t[64];
    return http_query_str(r, "token", t, sizeof t) && R.token[0] && !strcmp(t, R.token);
}
#endif

static void r_error(sb *b, int *status, int code, const char *msg)
{
    *status = code;
    sb_puts(b, "{");
    j_kv_s(b, "error", msg, 0);
    sb_puts(b, "}");
}

/* where phones send their WireGuard packets: remote_address, else the router's public address */
static int r_endpoints(sb *b)
{
    int n = 0, odd = 0;
    sb_puts(b, "[");
    if (CFG.remote_address[0]) { sb_json_str(b, CFG.remote_address); n++; }
#ifdef PVS_REMOTE
    char ip[64];
    odd = pvs_remote_external_ip(ip, sizeof ip);
    if (ip[0] && !odd && strcmp(ip, CFG.remote_address)) { if (n) sb_puts(b, ","); sb_json_str(b, ip); n++; }
    /* this computer's public IPv6 addresses, last: reachable with no port forward (also when
     * the IPv4 address is shared, CGNAT), from phones whose mobile network has IPv6 */
    char v6[1024];
    if (R.running && pvs_remote_ipv6(v6, sizeof v6) > 0) {
        for (char *a = v6, *e; *a; a = e) {
            e = a + strcspn(a, " ");
            if (*e) *e++ = 0;
            if (!*a || !strcmp(a, CFG.remote_address)) continue;
            if (n) sb_puts(b, ",");
            sb_json_str(b, a);
            n++;
        }
    }
#else
    (void)n;                      /* only counted for the separator above */
#endif
    sb_puts(b, "]");
    return odd;
}

#ifdef PVS_REMOTE
/* send the paired phones to the tunnel */
static void r_reload_peers(void)
{
    sb list;
    sb_init(&list);
    APP_LOCK(&g_dbw_lock);
    sqlite3_stmt *st = g_dbw ? prep(g_dbw, "SELECT public_key, tunnel_ip FROM remote_peers") : NULL;
    if (st) {
        while (sqlite3_step(st) == SQLITE_ROW)
            sb_printf(&list, "%s %s\n", (const char *)sqlite3_column_text(st, 0), (const char *)sqlite3_column_text(st, 1));
        sqlite3_finalize(st);
    }
    APP_UNLOCK(&g_dbw_lock);
    if (pvs_remote_set_peers(list.s ? list.s : (char *)"")) LOG_ERR("Remote access: could not set the paired phones");
    sb_free(&list);
}

/* the server key lives next to the database, readable by pvsapp only */
static int r_load_key(char *priv, size_t n)
{
    char path[MAX_PATH + 32];
    snprintf(path, sizeof path, "%s", CFG.database);
    char *s1 = strrchr(path, '/'), *s2 = strrchr(path, '\\');
    char *slash = s1 > s2 ? s1 : s2;
    if (slash) slash[1] = 0; else path[0] = 0;
    strncat(path, "pvsapp-remote.key", sizeof path - strlen(path) - 1);
    FILE *f = fopen(path, "r");
    priv[0] = 0;
    if (f) {
        if (fgets(priv, (int)n, f)) priv[strcspn(priv, "\r\n")] = 0;
        fclose(f);
        if (priv[0]) return 0;
    }
    char pub[64];
    if (pvs_remote_genkey(priv, pub, (int)n)) return -1;
#ifdef _WIN32
    f = fopen(path, "w");
#else
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    f = fd >= 0 ? fdopen(fd, "w") : NULL;
#endif
    if (!f) { LOG_ERR("Remote access: cannot write the key file %s", path); return -1; }
    fprintf(f, "%s\n", priv);
    fclose(f);
    LOG_INFO("Remote access: new server key in %s", path);
    return 0;
}
#endif

/* ---- settings a paired phone may change: GET /api/mobile/setting ----
 *
 * show_everything (0 or 1, src/pvsapp_sources.inc) and electricity_price (off, average, 0.17
 * or list, src/pvsapp_prices.inc), both in the phone app's Settings.
 * Only a phone added for Away from home may change it: it signs the request with the key it
 * and pvsapp share since pairing (X25519 of its private key and pvsapp's public key, see
 * remote/tunnel PairMac), so nobody else on the network can, and the key never travels. The
 * request carries the time; one older than 5 minutes, or not newer than the last one from
 * that phone, is refused (it can't be sent again by someone who saw it).
 *
 *   /api/mobile/setting?name=show_everything&value=1&pub=<phone key>&t=<unix>&mac=<PairMac of
 *   "setting\nshow_everything\n1\n<t>">
 *
 * pvsapp may not be able to write its pvsapp.ini (Linux: /opt/pvsapp, read-only for the
 * service), so the phone's choice is kept in the database (app_settings) with what pvsapp.ini
 * said at the time. When pvsapp.ini says something else later (edited by hand, or the Windows
 * Settings window), pvsapp.ini wins again: the last change wins. The price list saved on the
 * dashboard (/api/prices) is kept the same way, next to what electricity_prices.txt said. */
#define R_SET_WINDOW_S 300

static int g_ini_show_everything;          /* what pvsapp.ini says */
static char g_ini_price[64];

/* the same electricity_price? (0.10 = 0.1; the column's type makes a number of it) */
static int settings_price_same(const char *a, const char *b)
{
    double x, y;
    char err[256];
    int m = price_setting(a, &x, err, sizeof err);
    return m >= 0 && m == price_setting(b, &y, err, sizeof err) ? x - y < 1e-6 && y - x < 1e-6 : !strcmp(a, b);
}

/* keep a setting changed while running, with what its file says now */
static int settings_store(const char *name, const char *value, const char *ini_value)
{
    char when[32];
    int ok = 0;
    iso_from_unix(time(NULL), when, sizeof when, 1);
    APP_LOCK(&g_dbw_lock);
    sqlite3_stmt *st = prep(g_dbw, "INSERT OR REPLACE INTO app_settings(name, value, ini_value, changed_at) VALUES(?4, ?1, ?2, ?3)");
    if (st) {
        bind_s(st, 1, value);
        bind_s(st, 2, ini_value);
        bind_s(st, 3, when);
        bind_s(st, 4, name);
        ok = sqlite3_step(st) == SQLITE_DONE;
        sqlite3_finalize(st);
        db_exec(g_dbw, "COMMIT");              /* on the disk when the answer says it was saved */
        db_exec(g_dbw, "BEGIN");
    }
    APP_UNLOCK(&g_dbw_lock);
    return ok;
}

/* the price list saved on the dashboard, unless electricity_prices.txt was changed since */
static void settings_load_list(void)
{
    char *text = NULL, err[256];
    int have = 0, same = 0;
    APP_LOCK(&g_dbw_lock);
    sqlite3_stmt *st = prep(g_dbw, "SELECT value, ini_value FROM app_settings WHERE name = 'price_list'");
    if (st) {
        if (sqlite3_step(st) == SQLITE_ROW) {
            const char *v = (const char *)sqlite3_column_text(st, 0);
            have = 1;
            text = strdup(v ? v : "");
            v = (const char *)sqlite3_column_text(st, 1);
            same = !strcmp(v ? v : "", g_prices_file ? g_prices_file : "");
        }
        sqlite3_finalize(st);
    }
    if (have && !same) db_exec(g_dbw, "DELETE FROM app_settings WHERE name = 'price_list'");
    APP_UNLOCK(&g_dbw_lock);
    price_list *L = have && same && text ? malloc(sizeof *L) : NULL;
    if (have && !same) LOG_INFO("Electricity prices: " PRICE_FILE " was changed since the dashboard's list was saved, so the file counts");
    else if (L && price_list_parse(text, L, err, sizeof err)) LOG_WARN("Electricity prices saved on the dashboard: %s", err);
    else if (L) {
        money_use_list(L, text);
        LOG_INFO("Electricity prices: the list saved on the dashboard (%d date(s))", L->n);
        if (!money_set(CFG.electricity_price, err, sizeof err)) g_price_error[0] = 0;   /* `list` without a file works now */
    }
    free(L);
    free(text);
}

static void settings_load_price(void)
{
    snprintf(g_ini_price, sizeof g_ini_price, "%s", CFG.electricity_price);
    char value[64] = "", ini_value[64] = "", err[256];
    int have = 0;
    APP_LOCK(&g_dbw_lock);
    sqlite3_stmt *st = prep(g_dbw, "SELECT value, ini_value FROM app_settings WHERE name = 'electricity_price'");
    if (st) {
        if (sqlite3_step(st) == SQLITE_ROW) {
            const char *v = (const char *)sqlite3_column_text(st, 0);
            have = 1;
            snprintf(value, sizeof value, "%s", v ? v : "");
            v = (const char *)sqlite3_column_text(st, 1);
            snprintf(ini_value, sizeof ini_value, "%s", v ? v : "");
        }
        sqlite3_finalize(st);
    }
    int same = settings_price_same(ini_value, g_ini_price);
    if (have && !same) db_exec(g_dbw, "DELETE FROM app_settings WHERE name = 'electricity_price'");
    APP_UNLOCK(&g_dbw_lock);
    if (!have) return;
    if (!same) LOG_INFO("Electricity price: pvsapp.ini was changed since a phone or the dashboard set it, so pvsapp.ini counts");
    else if (money_set(value, err, sizeof err)) LOG_WARN("Electricity price set from a phone or the dashboard (%s): %s", value, err);
    else {
        g_price_error[0] = 0;
        LOG_INFO("Electricity price: %s (set from a phone or the dashboard)", value);
    }
}

/* at startup, after money_load and before the web server, so no answer has the old values */
static void settings_load(void)
{
    g_ini_show_everything = CFG.show_everything;
    int have = 0, value = 0, ini_value = 0;
    APP_LOCK(&g_dbw_lock);
    db_exec(g_dbw, "CREATE TABLE IF NOT EXISTS app_settings (name TEXT PRIMARY KEY, value INTEGER, ini_value INTEGER, changed_at TEXT)");
    sqlite3_stmt *st = prep(g_dbw, "SELECT value, ini_value FROM app_settings WHERE name = 'show_everything'");
    if (st) {
        if (sqlite3_step(st) == SQLITE_ROW) {
            have = 1;
            value = (int)sqlite3_column_int64(st, 0);
            ini_value = (int)sqlite3_column_int64(st, 1);
        }
        sqlite3_finalize(st);
    }
    if (have && ini_value != CFG.show_everything)
        db_exec(g_dbw, "DELETE FROM app_settings WHERE name = 'show_everything'");
    APP_UNLOCK(&g_dbw_lock);
    settings_load_list();
    settings_load_price();
    if (!have) return;
    if (ini_value != CFG.show_everything)
        LOG_INFO("Show everything: pvsapp.ini was changed since the phone set it, so pvsapp.ini says (%s)",
                 CFG.show_everything ? "on" : "off");
    else {
        CFG.show_everything = value ? 1 : 0;
        LOG_INFO("Show everything is %s (set from a phone)", CFG.show_everything ? "on" : "off");
    }
}

/* the phone app may offer the switch (in "sources") */
static int settings_phone_can_change(void)
{
#ifdef PVS_REMOTE
    return R.running;
#else
    return 0;
#endif
}

static void api_mobile_setting(const http_req *r, sb *b, int *status)
{
#ifdef PVS_REMOTE
    char name[32] = "", value[24] = "", err[256], pub[64] = "", mac[96] = "", ts[24] = "";
    http_query_str(r, "name", name, sizeof name);
    http_query_str(r, "value", value, sizeof value);
    http_query_str(r, "pub", pub, sizeof pub);
    http_query_str(r, "mac", mac, sizeof mac);
    http_query_str(r, "t", ts, sizeof ts);
    if (!R.running) {
        r_error(b, status, 409, "Remote access is off in pvsapp, and only phones added for Away from home can change settings.");
        return;
    }
    int price = !strcmp(name, "electricity_price");
    if (!price && (strcmp(name, "show_everything") || (strcmp(value, "0") && strcmp(value, "1")))) {
        r_error(b, status, 400, "unknown setting");
        return;
    }
    int64_t t = strtoll(ts, NULL, 10), now = (int64_t)time(NULL);
    if (t < now - R_SET_WINDOW_S || t > now + R_SET_WINDOW_S) {
        r_error(b, status, 403, "The phone's clock and pvsapp's differ by more than 5 minutes.");
        return;
    }
    char phone[64] = "";
    APP_LOCK(&g_dbw_lock);
    sqlite3_stmt *st = prep(g_dbw, "SELECT name FROM remote_peers WHERE public_key = ?1");
    int known = 0;
    if (st) {
        bind_s(st, 1, pub);
        if (sqlite3_step(st) == SQLITE_ROW) {
            known = 1;
            const char *n = (const char *)sqlite3_column_text(st, 0);
            snprintf(phone, sizeof phone, "%s", n ? n : "Phone");
        }
        sqlite3_finalize(st);
    }
    APP_UNLOCK(&g_dbw_lock);
    char msg[128];
    snprintf(msg, sizeof msg, "setting\n%s\n%s\n%lld", name, value, (long long)t);
    if (!known || !pvs_remote_pair_mac_ok(R.priv, pub, msg, mac)) {
        r_error(b, status, 403, "This phone isn't added for Away from home on this pvsapp (anymore): add it again on the dashboard.");
        return;
    }
    /* each phone's last request time: an old request can't be sent again */
    static struct { char pub[48]; int64_t t; } last[16];
    static int next;
    APP_LOCK(&g_state_lock);
    int i, fresh = 1;
    for (i = 0; i < 16 && strcmp(last[i].pub, pub); i++) {}
    if (i < 16) fresh = t > last[i].t;
    else { i = next; next = (next + 1) % 16; snprintf(last[i].pub, sizeof last[i].pub, "%s", pub); }
    if (fresh) last[i].t = t;
    APP_UNLOCK(&g_state_lock);
    if (!fresh) { r_error(b, status, 403, "This request was already used."); return; }

    if (price && money_set(value, err, sizeof err)) { r_error(b, status, 400, err); return; }
    int v = value[0] == '1';
    settings_store(name, value, price ? g_ini_price : g_ini_show_everything ? "1" : "0");
    if (price) {
        char now[32];
        g_price_error[0] = 0;
        money_setting(now, sizeof now);
        LOG_INFO("Electricity price set to %s from the phone \"%s\"", now, phone);
        APP_LOCK(&g_cache_lock);
        g_monthly_at = 0;                      /* the amounts change at once */
        APP_UNLOCK(&g_cache_lock);
        sb_puts(b, "{\"ok\":true,");
        j_kv_s(b, "electricity_price", now, 0);
        sb_puts(b, "}");
        return;
    }
    if (CFG.show_everything != v) LOG_INFO("Show everything turned %s from the phone \"%s\"", v ? "on" : "off", phone);
    CFG.show_everything = v;
    sb_printf(b, "{\"ok\":true,\"show_everything\":%s}", v ? "true" : "false");
#else
    (void)r;
    r_error(b, status, 409, "Remote access is not built into this pvsapp, and only phones added for Away from home can change settings.");
#endif
}

/* ---- the price list on the dashboard: /api/prices ----
 *
 * GET: the list in use, for the History tab's form. POST: a new list (the text of an
 * electricity_prices.txt) that counts at once, with the token of /api/history/imports and
 * admin_password, like the other changes on the dashboard. From away from home it can only be
 * read: remote/tunnel lets nothing but GET through. */
static char g_hist_token[48];                                      /* pvsapp_history.inc */
static int h_password_ok(const http_req *r, sb *b, int *status);   /* pvsapp_history.inc */

static void prices_save(const http_req *r, sb *b, int *status)
{
    char t[64], err[256];
    if (!r_host_ok(r->host)) { r_error(b, status, 403, "Open the dashboard by its address or .local name to change the prices."); return; }
    if (!http_query_str(r, "token", t, sizeof t) || strcmp(t, g_hist_token)) { r_error(b, status, 403, "missing or wrong token: reload the page"); return; }
    if (!h_password_ok(r, b, status)) return;
    if (!r->body || !r->body_len || r->body_len > 60000 || memchr(r->body, 0, r->body_len)) { r_error(b, status, 400, "This is not a price list."); return; }
    char *text = malloc(r->body_len + 1);
    price_list *L = malloc(sizeof *L);
    if (!text || !L) r_error(b, status, 500, "Out of memory.");
    else {
        memcpy(text, r->body, r->body_len);
        text[r->body_len] = 0;
        if (price_list_parse(text, L, err, sizeof err)) r_error(b, status, 400, err);
        else if (!settings_store("price_list", text, g_prices_file ? g_prices_file : "") || !settings_store("electricity_price", "list", g_ini_price))
            r_error(b, status, 500, "The prices could not be saved in the database.");
        else {
            money_use_list(L, text);
            money_set("list", err, sizeof err);
            g_price_error[0] = 0;
            LOG_INFO("Electricity prices: a new list was saved on the dashboard (%d date(s))", L->n);
            APP_LOCK(&g_cache_lock);
            g_monthly_at = 0;                  /* the amounts change at once */
            APP_UNLOCK(&g_cache_lock);
            sb_puts(b, "{\"ok\":true}");
        }
    }
    free(text);
    free(L);
}

static void api_prices(const http_req *r, sb *b, int *status)
{
    if (!strcmp(r->method, "POST")) { prices_save(r, b, status); return; }
    price_list *L = money_list();
    if (!L) { r_error(b, status, 500, "Out of memory."); return; }
    char v[32];
    money_setting(v, sizeof v);
    sb_puts(b, "{");
    j_kv_s(b, "setting", v, 1);
    sb_printf(b, "\"password_set\":%s,\"dates\":[", CFG.admin_password[0] ? "true" : "false");
    for (int i = 0; i < L->n; i++) {
        const price_set *p = &L->set[i];
        sb_puts(b, i ? ",{" : "{");
        j_kv_s(b, "from", p->from, 1);
        sb_puts(b, "\"tiers\":[");
        for (int k = 0; k < p->n; k++) {       /* [up to, price]; the last one has no end */
            sb_puts(b, k ? ",[" : "[");
            sb_json_num(b, k == p->n - 1 ? PVS_NONE : p->upto[k]);
            sb_puts(b, ",");
            sb_json_num(b, p->rate[k]);
            sb_puts(b, "]");
        }
        for (int m = 0; m < 2; m++) {
            sb_puts(b, m ? "],\"monthly\":[" : "],\"per_kwh\":[");
            for (int k = 0, n = 0; k < p->nextra; k++) {
                if (p->extra[k].monthly != m) continue;
                sb_puts(b, n++ ? ",[" : "[");
                sb_json_str(b, p->extra[k].name);
                sb_puts(b, ",");
                sb_json_num(b, p->extra[k].v);
                sb_puts(b, "]");
            }
        }
        sb_puts(b, "],");
        j_kv_n(b, "solar", p->solar_set ? p->solar : PVS_NONE, 0);
        sb_puts(b, "}");
    }
    sb_puts(b, "]}");
    free(L);
}

/* call once the database is open */
static void remote_start(void)
{
#ifdef PVS_REMOTE
    pvs_remote_random(24, R.token, sizeof R.token);
    if (!CFG.remote_access) { snprintf(R.error, sizeof R.error, "off"); return; }
    APP_LOCK(&g_dbw_lock);
    db_exec(g_dbw, "CREATE TABLE IF NOT EXISTS remote_peers (public_key TEXT PRIMARY KEY, tunnel_ip TEXT NOT NULL UNIQUE,"
                   " name TEXT, paired_at TEXT)");
    {   /* last_seen (Unix time of the phone's last WireGuard handshake), added 2026-12 */
        int has = 0;
        sqlite3_stmt *st = prep(g_dbw, "PRAGMA table_info(remote_peers)");
        while (st && sqlite3_step(st) == SQLITE_ROW)
            if (!strcmp((const char *)sqlite3_column_text(st, 1), "last_seen")) has = 1;
        if (st) sqlite3_finalize(st);
        if (!has) db_exec(g_dbw, "ALTER TABLE remote_peers ADD COLUMN last_seen INTEGER");
    }
    APP_UNLOCK(&g_dbw_lock);
    char priv[64], target[96], err[256] = "";
    if (r_load_key(priv, sizeof priv) || pvs_remote_pubkey(priv, R.pub, sizeof R.pub)) {
        snprintf(R.error, sizeof R.error, "could not make or read the server key");
        LOG_ERR("Remote access: %s", R.error);
        return;
    }
    const char *bind = CFG.http_bind;
    if (!bind[0] || !strcmp(bind, "0.0.0.0") || !strcmp(bind, "::") || !strcmp(bind, "localhost"))
        snprintf(target, sizeof target, "127.0.0.1:%d", CFG.http_port);
    else if (strchr(bind, ':')) snprintf(target, sizeof target, "[%s]:%d", bind, CFG.http_port);
    else snprintf(target, sizeof target, "%s:%d", bind, CFG.http_port);
    if (pvs_remote_start(priv, CFG.remote_port, target, CFG.remote_upnp, err, sizeof err)) {
        snprintf(R.error, sizeof R.error, "%s", err);
        LOG_ERR("Remote access: cannot start WireGuard on UDP port %d: %s", CFG.remote_port, err);
        return;
    }
    snprintf(R.priv, sizeof R.priv, "%s", priv);
    memset(priv, 0, sizeof priv);
    R.running = 1;
    r_reload_peers();
    LOG_INFO("Remote access: WireGuard on UDP port %d%s", CFG.remote_port,
             CFG.remote_upnp ? ", asking the router to forward it (UPnP, or PCP / NAT-PMP)" : "");
#else
    snprintf(R.error, sizeof R.error, "not built in");
#endif
}

#ifdef _WIN32
/* Windows Firewall (windows/app/firewall.c). Checked at most every 20 s for the dashboard.
 * The fix runs on its own thread while someone answers Windows' permission prompt, which
 * appears on this computer's screen: so the button works only in a dashboard opened on this
 * computer (r->local), never for another device on the network. */
static struct {
    fw_status st;
    int64_t at;               /* when st was read, 0 = read again */
    int fixing;               /* the fix is waiting for the prompt / running */
    int result;               /* last fix: 0 done, 1 declined, -1 failed, -2 none yet */
    char msg[400];
} RF = { .result = -2 };

static DWORD WINAPI r_fw_fix_thread(LPVOID p)
{
    (void)p;
    char msg[400];
    int r = fw_request_fix(NULL, msg, sizeof msg);
    LOG_INFO("Windows Firewall: %s", msg);
    APP_LOCK(&g_state_lock);
    RF.fixing = 0; RF.result = r; RF.at = 0;
    snprintf(RF.msg, sizeof RF.msg, "%s", msg);
    APP_UNLOCK(&g_state_lock);
    return 0;
}

static void r_fw_json(sb *b)
{
    APP_LOCK(&g_state_lock);
    int stale = !RF.fixing && (int64_t)time(NULL) - RF.at > 20;
    APP_UNLOCK(&g_state_lock);
    if (stale) {
        fw_status s;
        fw_check(&s);
        APP_LOCK(&g_state_lock);
        RF.st = s; RF.at = (int64_t)time(NULL);
        APP_UNLOCK(&g_state_lock);
    }
    char js[1024];
    APP_LOCK(&g_state_lock);
    fw_status_json(&RF.st, js, sizeof js);
    js[strlen(js) - 1] = 0;                                   /* reopen the object */
    sb_printf(b, "%s,\"fixing\":%s,\"fix_result\":%d,", js, RF.fixing ? "true" : "false", RF.result);
    j_kv_s(b, "fix_message", RF.result == -2 ? NULL : RF.msg, 0);
    sb_puts(b, "}");
    APP_UNLOCK(&g_state_lock);
}
#endif

#ifdef PVS_REMOTE
/* Keep each phone's last handshake in remote_peers.last_seen: WireGuard only remembers it
 * until pvsapp stops, and the dashboard flags phones not seen for a long time. Called when
 * the dashboard reads the status and whenever a phone asks for /api/mobile/endpoints. */
static void r_note_seen(void)
{
    if (!R.running) return;
    char *st = malloc(65536);
    if (!st) return;
    if (pvs_remote_status(st, 65536)) { free(st); return; }
    APP_LOCK(&g_dbw_lock);
    sqlite3_stmt *up = prep(g_dbw, "UPDATE remote_peers SET last_seen = ?2 WHERE public_key = ?1"
                                   " AND (last_seen IS NULL OR last_seen < ?2)");
    for (const char *p = st; up && (p = strstr(p, "\"public_key\":\"")); ) {
        p += 14;
        const char *e = strchr(p, '"');
        if (!e || e - p >= 64) break;
        char pub[64];
        snprintf(pub, sizeof pub, "%.*s", (int)(e - p), p);
        const char *h = strstr(e, "\"last_handshake\":"), *next = strstr(e, "\"public_key\":\"");
        if (!h || (next && h > next)) { p = e; continue; }
        long long t = strtoll(h + 17, NULL, 10);
        if (t > 0) {
            sqlite3_reset(up);
            bind_s(up, 1, pub);
            sqlite3_bind_int64(up, 2, t);
            sqlite3_step(up);
        }
        p = e;
    }
    if (up) sqlite3_finalize(up);
    APP_UNLOCK(&g_dbw_lock);
    free(st);
}
#else
static void r_note_seen(void) {}
#endif

/* GET /api/mobile/endpoints: also answered through the tunnel, so a phone away from home
 * learns a new public address while it still works. "remote" and "server_public_key" (public,
 * not a secret) let a phone on the home network see whether its pairing is with this
 * collector: pairing with another one (a second computer, a test copy) replaces it. */
static void api_mobile_endpoints(const http_req *r, sb *b)
{
    r_note_seen();
#ifdef PVS_REMOTE
    {   /* the app (0.5 and later) names its key, so a phone used only at home counts as seen too */
        char pub[64];
        if (R.running && http_query_str(r, "pub", pub, sizeof pub) && strlen(pub) == 44) {
            for (char *p = pub; *p; p++) if (*p == ' ') *p = '+';       /* a '+' sent unescaped */
            APP_LOCK(&g_dbw_lock);
            sqlite3_stmt *st = prep(g_dbw, "UPDATE remote_peers SET last_seen = ?2 WHERE public_key = ?1");
            if (st) { bind_s(st, 1, pub); sqlite3_bind_int64(st, 2, (int64_t)time(NULL)); sqlite3_step(st); sqlite3_finalize(st); }
            APP_UNLOCK(&g_dbw_lock);
        }
    }
#else
    (void)r;
#endif
    sb_printf(b, "{\"api\":%d,\"remote\":%s,", MOBILE_API_VERSION, R.running ? "true" : "false");
    j_kv_s(b, "server_public_key", R.running ? R.pub : NULL, 1);
    sb_printf(b, "\"port\":%d,\"endpoints\":", CFG.remote_port);
    r_endpoints(b);
    sb_puts(b, "}");
}

/* GET /api/remote/... (see the top of this file) */
static int h_password_ok(const http_req *r, sb *b, int *status);   /* pvsapp_history.inc */

static void api_remote(const http_req *r, sb *b, int *status)
{
    if (!r_host_ok(r->host)) {
        r_error(b, status, 403, "Open the dashboard by its address or .local name to manage remote access.");
        return;
    }
    const char *what = r->path + strlen("/api/remote/");
    if (!strcmp(what, "status")) {
        sb_printf(b, "{\"built\":%s,\"enabled\":%s,\"running\":%s,\"port\":%d,\"upnp_setting\":%s,",
#ifdef PVS_REMOTE
                  "true",
#else
                  "false",
#endif
                  CFG.remote_access ? "true" : "false", R.running ? "true" : "false", CFG.remote_port,
                  CFG.remote_upnp ? "true" : "false");
        j_kv_s(b, "address_setting", CFG.remote_address[0] ? CFG.remote_address : NULL, 1);
        j_kv_s(b, "error", R.running ? NULL : R.error, 1);
        j_kv_s(b, "public_key", R.running ? R.pub : NULL, 1);
        j_kv_s(b, "token", R.token, 1);
        sb_printf(b, "\"password_set\":%s,", CFG.admin_password[0] ? "true" : "false");
        sb_puts(b, "\"endpoints\":");
        int odd = r_endpoints(b);
        sb_printf(b, ",\"not_public\":%s,\"tunnel\":", odd ? "true" : "false");
#ifdef PVS_REMOTE
        char *st = R.running ? malloc(65536) : NULL;
        if (st && !pvs_remote_status(st, 65536)) sb_puts(b, st); else sb_puts(b, "null");
        free(st);
#else
        sb_puts(b, "null");
#endif
#ifdef _WIN32
        sb_printf(b, ",\"local\":%s,\"firewall\":", r->local ? "true" : "false");
        r_fw_json(b);
#endif
        r_note_seen();
        sb_puts(b, ",\"phone_columns\":[\"public_key\",\"tunnel_ip\",\"name\",\"paired_at\",\"last_seen\"],\"phones\":");
        if (R.running)
            q_rows_on(g_dbw, &g_dbw_lock, b, "SELECT public_key, tunnel_ip, name, paired_at, last_seen FROM remote_peers ORDER BY paired_at",
                      NULL, 0, NULL, 0);
        else sb_puts(b, "[]");
        sb_puts(b, "}");
        return;
    }
#ifdef _WIN32
    if (!strcmp(what, "firewall")) {      /* the "Allow through Windows Firewall" button */
        char t[64];
        if (!http_query_str(r, "token", t, sizeof t) || strcmp(t, R.token)) { r_error(b, status, 403, "missing or wrong token"); return; }
        if (!r->local) {
            r_error(b, status, 403, "Windows asks for permission on the computer running pvsapp: "
                                    "open the dashboard there (http://localhost) and click the button.");
            return;
        }
        APP_LOCK(&g_state_lock);
        int start = !RF.fixing;
        if (start) RF.fixing = 1;
        APP_UNLOCK(&g_state_lock);
        if (start) {
            HANDLE th = CreateThread(NULL, 0, r_fw_fix_thread, NULL, 0, NULL);
            if (th) CloseHandle(th);
            else { APP_LOCK(&g_state_lock); RF.fixing = 0; APP_UNLOCK(&g_state_lock); r_error(b, status, 500, "could not start"); return; }
        }
        sb_puts(b, "{\"started\":true}");
        return;
    }
#endif
#ifdef PVS_REMOTE
    if (!R.running) { r_error(b, status, 409, "Remote access is not on (remote_access = 1 in pvsapp.ini)."); return; }
    if (!strcmp(what, "invite")) {
        if (!r_token_ok(r)) { r_error(b, status, 403, "missing or wrong token"); return; }
        if (CFG.admin_password[0] && !h_password_ok(r, b, status)) return;
        APP_LOCK(&g_state_lock);
        pvs_remote_random(24, R.secret, sizeof R.secret);
        R.secret_until = (int64_t)time(NULL) + R_INVITE_S;
        sb_puts(b, "{");
        j_kv_s(b, "secret", R.secret, 1);
        sb_printf(b, "\"valid_s\":%d}", R_INVITE_S);
        APP_UNLOCK(&g_state_lock);
        return;
    }
    if (!strcmp(what, "pair")) {
        char pub[64] = "", name[64] = "", mac[96] = "";
        http_query_str(r, "pub", pub, sizeof pub);
        http_query_str(r, "name", name, sizeof name);
        http_query_str(r, "mac", mac, sizeof mac);
        for (char *p = name; *p; p++) if ((unsigned char)*p < 32 || *p == '"' || *p == '\\') *p = ' ';
        if (strlen(pub) != 44 || pub[43] != '=' || strspn(pub, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") != 44) {
            r_error(b, status, 400, "bad public key");
            return;
        }
        APP_LOCK(&g_state_lock);
        int ok = R.secret[0] && (int64_t)time(NULL) < R.secret_until && pvs_remote_mac_ok(R.secret, pub, mac);
        if (ok) R.secret[0] = 0;   /* one phone per code */
        APP_UNLOCK(&g_state_lock);
        if (!ok) {
            r_error(b, status, 403, "This pairing code is wrong or has expired. Make a new one on the dashboard.");
            return;
        }
        char ip[16] = "", when[32];
        iso_from_unix(time(NULL), when, sizeof when, 1);
        APP_LOCK(&g_dbw_lock);
        sqlite3_stmt *st = prep(g_dbw, "SELECT tunnel_ip FROM remote_peers WHERE public_key = ?1");
        if (st) {
            bind_s(st, 1, pub);
            if (sqlite3_step(st) == SQLITE_ROW) snprintf(ip, sizeof ip, "%s", (const char *)sqlite3_column_text(st, 0));
            sqlite3_finalize(st);
        }
        for (int n = 2; !ip[0] && n < 255; n++) {
            char cand[16];
            snprintf(cand, sizeof cand, "10.77.0.%d", n);
            int used = 0;
            st = prep(g_dbw, "SELECT 1 FROM remote_peers WHERE tunnel_ip = ?1");
            if (st) { bind_s(st, 1, cand); used = sqlite3_step(st) == SQLITE_ROW; sqlite3_finalize(st); }
            if (!used) snprintf(ip, sizeof ip, "%s", cand);
        }
        int saved = 0;
        if (ip[0] && (st = prep(g_dbw, "INSERT INTO remote_peers(public_key, tunnel_ip, name, paired_at) VALUES(?1, ?2, ?3, ?4)"
                                       " ON CONFLICT(public_key) DO UPDATE SET name = excluded.name, paired_at = excluded.paired_at"))) {
            bind_s(st, 1, pub); bind_s(st, 2, ip); bind_s(st, 3, name[0] ? name : "Phone"); bind_s(st, 4, when);
            saved = sqlite3_step(st) == SQLITE_DONE;
            sqlite3_finalize(st);
        }
        APP_UNLOCK(&g_dbw_lock);
        if (!saved) { r_error(b, status, 500, ip[0] ? "could not save the phone" : "no free tunnel address (253 phones)"); return; }
        r_reload_peers();
        LOG_INFO("Remote access: paired \"%s\" as %s", name[0] ? name : "Phone", ip);
        sb_printf(b, "{\"api\":%d,", MOBILE_API_VERSION);
        j_kv_s(b, "server_public_key", R.pub, 1);
        j_kv_s(b, "tunnel_ip", ip, 1);
        j_kv_s(b, "name", mdns_instance_name()[0] ? mdns_instance_name() : NULL, 1);
        sb_printf(b, "\"port\":%d,\"endpoints\":", CFG.remote_port);
        r_endpoints(b);
        sb_puts(b, "}");
        return;
    }
    if (!strcmp(what, "remove")) {
        char pub[64] = "";
        if (!r_token_ok(r)) { r_error(b, status, 403, "missing or wrong token"); return; }
        if (CFG.admin_password[0] && !h_password_ok(r, b, status)) return;
        http_query_str(r, "pub", pub, sizeof pub);
        APP_LOCK(&g_dbw_lock);
        int n = 0;
        sqlite3_stmt *st = prep(g_dbw, "SELECT count(*) FROM remote_peers WHERE public_key = ?1");
        if (st) { bind_s(st, 1, pub); if (sqlite3_step(st) == SQLITE_ROW) n = (int)sqlite3_column_int64(st, 0); sqlite3_finalize(st); }
        if (n && (st = prep(g_dbw, "DELETE FROM remote_peers WHERE public_key = ?1"))) { bind_s(st, 1, pub); sqlite3_step(st); sqlite3_finalize(st); }
        APP_UNLOCK(&g_dbw_lock);
        r_reload_peers();
        if (n) LOG_INFO("Remote access: removed a phone");
        sb_printf(b, "{\"removed\":%d}", n);
        return;
    }
#else
    if (!strcmp(what, "invite") || !strcmp(what, "pair") || !strcmp(what, "remove")) {
        r_error(b, status, 409, "This pvsapp was built without remote access.");
        return;
    }
#endif
    r_error(b, status, 404, "unknown endpoint");
}
