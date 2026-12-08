/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvsapp_refind.inc - find the PVS again when its address changes.
 *
 * #included by windows/app/pvsapp.c, linux/pvsapp.c and macos/pvsapp.c after
 * pvsapp_remote.inc (it uses their CFG, g_pvs, g_ws, g_dbw, locks, prep/bind_s and LOG_*).
 *
 * Routers can hand the PVS a new address (after a power cut, say) unless it has a DHCP
 * reservation. pvsapp then could only log "Cannot reach PVS" forever. Instead:
 *   - once connected, the PVS's serial number is kept in app_meta (pvs_serial);
 *   - when the PVS hasn't answered for REFIND_AFTER_S, the local network is searched
 *     (src/pvs_find.c), at most every REFIND_EVERY_S;
 *   - only a PVS with that same serial is taken, never another one (a neighbour's on a shared
 *     network, say). pvsapp switches to its new address and logs it;
 *   - the new address is kept in app_meta (pvs_host_found, with pvs_host_ini = what pvsapp.ini
 *     said then), not written into pvsapp.ini (which the Linux service can't write). At the
 *     next start it is used while pvsapp.ini still says the old address; once the user changes
 *     host in pvsapp.ini, pvsapp.ini wins again. */

#define REFIND_AFTER_S 180      /* the PVS has been silent this long before a search */
#define REFIND_EVERY_S 600      /* and at most one search per 10 minutes */

#ifdef _WIN32
#define PF_LOCK(m) EnterCriticalSection(m)
#define PF_UNLOCK(m) LeaveCriticalSection(m)
#else
#define PF_LOCK(m) pvs_mutex_lock(m)
#define PF_UNLOCK(m) pvs_mutex_unlock(m)
#endif

static struct {
    char serial[64];            /* the PVS this pvsapp collects from, "" until first connected */
    char ini_host[128];         /* host as pvsapp.ini says it */
    int64_t failing_since;      /* when the PVS stopped answering, 0 = it answers */
    int64_t last_search;
} PF;

static void pf_meta_get(const char *key, char *out, size_t n)
{
    out[0] = 0;
    PF_LOCK(&g_dbw_lock);
    sqlite3_stmt *st = prep(g_dbw, "SELECT value FROM app_meta WHERE key = ?1");
    if (st) {
        bind_s(st, 1, key);
        if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL)
            snprintf(out, n, "%s", (const char *)sqlite3_column_text(st, 0));
        sqlite3_finalize(st);
    }
    PF_UNLOCK(&g_dbw_lock);
}

static void pf_meta_set(const char *key, const char *value)
{
    PF_LOCK(&g_dbw_lock);
    sqlite3_stmt *st = value
        ? prep(g_dbw, "INSERT INTO app_meta(key, value) VALUES(?1, ?2) ON CONFLICT(key) DO UPDATE SET value = excluded.value")
        : prep(g_dbw, "DELETE FROM app_meta WHERE key = ?1");
    if (st) {
        bind_s(st, 1, key);
        if (value) bind_s(st, 2, value);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
    PF_UNLOCK(&g_dbw_lock);
}

/* At startup, after db_open and before pvs_new: take the address found last time, unless
 * pvsapp.ini has been changed since. */
static void refind_init(void)
{
    char found[128], ini[128];
    snprintf(PF.ini_host, sizeof PF.ini_host, "%s", CFG.host);
    pf_meta_get("pvs_serial", PF.serial, sizeof PF.serial);
    pf_meta_get("pvs_host_found", found, sizeof found);
    pf_meta_get("pvs_host_ini", ini, sizeof ini);
    if (!found[0]) return;
    if (!strcmp(ini, CFG.host)) {
        if (strcmp(found, CFG.host)) {
            if (!CFG.host[0])
                LOG_INFO("Using the PVS address found on the local network before: %s", found);
            else
                LOG_INFO("Using the PVS's new address %s, found when it stopped answering at %s "
                         "(pvsapp.ini still says %s)", found, ini, CFG.host);
            snprintf(CFG.host, sizeof CFG.host, "%s", found);
        }
    } else {                    /* host in pvsapp.ini was changed by hand: it wins */
        pf_meta_set("pvs_host_found", NULL);
        pf_meta_set("pvs_host_ini", NULL);
    }
}

/* Connected to the PVS: remember which one it is. */
static void refind_connected(const char *serial)
{
    PF.failing_since = 0;
    if (!serial || !*serial || !strcmp(serial, PF.serial)) return;
    snprintf(PF.serial, sizeof PF.serial, "%s", serial);
    pf_meta_set("pvs_serial", serial);
}

/* A request to the PVS worked. */
static void refind_ok(void) { PF.failing_since = 0; }

/* A request to the PVS failed. After REFIND_AFTER_S of failures, searches the network for the
 * same PVS (a few seconds, on the calling thread). Returns 1 when it was found at a new
 * address, now in use. */
static int refind_failed(void)
{
    int64_t now = (int64_t)time(NULL);
    if (!PF.failing_since) PF.failing_since = now;
    if (!PF.serial[0] || now - PF.failing_since < REFIND_AFTER_S) return 0;
    if (PF.last_search && now - PF.last_search < REFIND_EVERY_S) return 0;
    PF.last_search = now;
    char old[128];
    snprintf(old, sizeof old, "%s", CFG.host);
    LOG_INFO("The PVS hasn't answered at %s for %lld min: looking for it on the local network",
             old, (long long)((now - PF.failing_since) / 60));
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    pvs_found f[16];
    int devices = 0, n = pvs_find_on_network(f, 16, &devices), others = 0;
#ifdef _WIN32
    WSACleanup();
#endif
    for (int i = 0; i < n; i++) {
        if (strcmp(f[i].serial, PF.serial)) { others++; continue; }
        if (!strcmp(f[i].host, old)) {
            LOG_INFO("The PVS is still at %s: it answers the search but not pvsapp's requests yet", old);
            return 0;
        }
        PF_LOCK(&g_state_lock);
        snprintf(CFG.host, sizeof CFG.host, "%s", f[i].host);
        PF_UNLOCK(&g_state_lock);
        pvs_set_host(g_pvs, f[i].host);
        if (g_ws) pvs_ws_set_host(g_ws, f[i].host);
        pf_meta_set("pvs_host_found", f[i].host);
        pf_meta_set("pvs_host_ini", PF.ini_host);
        PF.failing_since = 0;
        LOG_WARN("The PVS moved from %s to %s: collecting from the new address now. To keep it "
                 "from moving again, reserve its address in your router (DHCP reservation)%s",
                 old, f[i].host, strcmp(PF.ini_host, f[i].host) ? ", and set host in pvsapp.ini to it" : "");
        return 1;
    }
    LOG_WARN("The PVS wasn't found on the local network (%d devices answered, %d other PVSs). "
             "Still trying %s; searching again in %d min", devices, others, old, REFIND_EVERY_S / 60);
    return 0;
}

#ifndef _WIN32
/* pvsapp.ini has no host (a fresh install from the Linux package, say): search the local
 * network until a PVS answers, on the calling thread, before the first connection. The PVS
 * collected from before (pvs_serial) is taken wherever it is now; otherwise only a lone PVS is
 * taken, never one of several (on a shared network the user sets host). The address is kept
 * like a moved PVS's (pvs_host_found, pvs_host_ini = ""), so the next start goes straight to
 * it; refind_failed follows it if it moves. The dashboard shows the search in its banner. */
static void refind_first(void)
{
    for (;;) {
        LOG_INFO("No PVS address (host) in pvsapp.ini: looking for the PVS on the local network");
        pvs_found f[16];
        int devices = 0, n = pvs_find_on_network(f, 16, &devices), pick = -1;
        for (int i = 0; i < n; i++)
            if (PF.serial[0] && !strcmp(f[i].serial, PF.serial)) pick = i;
        if (pick < 0 && !PF.serial[0] && n == 1) pick = 0;
        if (pick >= 0) {
            PF_LOCK(&g_state_lock);
            snprintf(CFG.host, sizeof CFG.host, "%s", f[pick].host);
            S.last_error[0] = 0;
            PF_UNLOCK(&g_state_lock);
            pvs_set_host(g_pvs, f[pick].host);
            pf_meta_set("pvs_host_found", f[pick].host);
            pf_meta_set("pvs_host_ini", "");
            LOG_WARN("Found the PVS at %s (serial %s). Reserve this address for it in your router "
                     "(DHCP reservation) so it doesn't change; pvsapp also looks for it again if it does",
                     f[pick].host, f[pick].serial);
            return;
        }
        char msg[512];
        int wait_s = 60;
        if (n > 1 && !PF.serial[0]) {
            int k = snprintf(msg, sizeof msg, "Found %d PVSs on the local network (", n);
            for (int i = 0; i < n && k < (int)sizeof msg - 80; i++)
                k += snprintf(msg + k, sizeof msg - k, "%s%s", i ? ", " : "", f[i].host);
            snprintf(msg + k, sizeof msg - k, "). Set host in pvsapp.ini to yours and restart pvsapp.");
            wait_s = 600;
        } else if (PF.serial[0])
            snprintf(msg, sizeof msg, "The PVS collected from before (serial %s) isn't answering on the local network yet "
                     "(%d devices answered). Is it on? Searching again every minute.", PF.serial, devices);
        else
            snprintf(msg, sizeof msg, "No PVS found on the local network yet (%d devices "
                     "answered). Is this computer on the same network as the PVS? Searching again every minute, "
                     "or set host in pvsapp.ini.", devices);
        PF_LOCK(&g_state_lock);
        snprintf(S.last_error, sizeof S.last_error, "%s", msg);
        PF_UNLOCK(&g_state_lock);
        LOG_WARN("%s", msg);
        pvs_sleep_ms(wait_s * 1000);
    }
}
#endif
