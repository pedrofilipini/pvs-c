/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* pvs-diag.exe - connection test for a PVS, for troubleshooting pvsapp on someone else's system.
 *
 * Double-click it (or run "pvs-diag <PVS address> [password]"). It asks for the PVS address,
 * then tries every way pvsapp (and older PVS firmware) can be reached, one after another,
 * and writes everything it sees to pvs-diag-<date>-<time>.txt next to the exe. Only reads:
 * nothing is changed on the PVS. Takes about 2 minutes.
 *
 * What it tries:
 *   1. this computer: Windows version, network addresses
 *   2. TCP ports 80, 443, 9002 on the PVS (3 tries each, with times)
 *   3. plain requests over http and https: varserver (/vars), login (/auth),
 *      legacy dl_cgi (old firmware: ?Command=DeviceList, /devices/list, /supervisor/info)
 *   4. the same https requests with Windows' curl.exe (a second, independent TLS stack)
 *   5. the libpvs flow exactly as pvsapp does it (discover, login, update), debug log on
 *   6. the live stream (websocket, port 9002) for 20 s
 *   7. /vars 6 times, 10 s apart (does it fail only sometimes?)
 *   8. pvsapp on this computer (version, its PVS address, may phones connect, Windows Firewall)
 *      and the phone app's search (who answers the _pvsapp._tcp mDNS question)
 * At the end, a plain-language Diagnosis sums up what the steps found and what to do
 * (docs/TROUBLESHOOTING.md explains the whole log). The log never contains the password or the session cookie. It does contain device serial
 * numbers (as pvsapp's own pages do). */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <tlhelp32.h>

#include "../app/firewall.h"

#include "pvs.h"
#include "pvs_internal.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DIAG_VERSION "1.2"
#define BODY_MAX (256 * 1024)          /* most of a response body that goes into the log */

static FILE *g_log;
static char g_host[256];

/* what the steps found, for the Diagnosis at the end */
#define MAX_ADAPTERS 16
#define MAX_METERS 8
static struct {
    int resolved;                          /* the address could be looked up */
    unsigned long pvs_ip;                  /* its IPv4 address, network order (0 = unknown) */
    int n_adapters;
    unsigned long ad_ip[MAX_ADAPTERS];     /* this computer's IPv4 addresses and prefixes */
    int ad_prefix[MAX_ADAPTERS];
    char ad_text[MAX_ADAPTERS][24];
    int port_open[3];                      /* answers out of 3 tries: 80, 443, 9002 */
    int vars_https, vars_http;             /* HTTP status of the public /vars request, -1 = no answer */
    int dlcgi_http, dlcgi_https;           /* old firmware device list */
    int curl_vars;                         /* curl.exe exit code for /vars (0 = worked) */
    int discover_ok, setup_ok, probe_ok, update_ok;
    pvs_err setup_err;
    char setup_msg[300];
    size_t n_inverters;
    int n_meters;
    char meter_name[MAX_METERS][80];
    int meter_kind[MAX_METERS];            /* 'p' production, 'c' consumption, 0 unknown */
    int meter_measures[MAX_METERS];
    int devlist_ok;
    size_t devlist_inverters, devlist_silent;
    int ws_msgs;
    int ws_refused;                        /* the PVS refused to turn the stream on */
    int lp_reads, lp_advanced;             /* live values read with /vars (pvsapp 0.4.7's fallback) */
    /* 8. pvsapp on this computer */
    int app_found, app_running;
    char app_path[MAX_PATH];               /* with %USERPROFILE% for the user's folder */
    char app_ver[32];
    int app_vnum;                          /* major*10000 + minor*100 + patch, 0 = unknown */
    char app_host[256], app_bind[64];
    int app_port, app_host_answers;
    fw_status fw;
    int mdns_self, mdns_others;
    char mdns_self_name[128];
    char mdns_from[24];                    /* this computer's address on the PVS's network */
    int repeat_ok;
} F = { .vars_https = -1, .vars_http = -1, .dlcgi_http = -1, .dlcgi_https = -1, .curl_vars = -1 };

/* ------------------------------------------------------------------ */
/* logging: console + file, every line time-stamped                   */
/* ------------------------------------------------------------------ */
static double t0;

static void out(const char *fmt, ...)
{
    char buf[8192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    SYSTEMTIME st;
    GetLocalTime(&st);
    char stamp[32];
    snprintf(stamp, sizeof stamp, "%02d:%02d:%02d.%03d", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    fprintf(stdout, "%s %s\n", stamp, buf);
    if (g_log) { fprintf(g_log, "%s %s\n", stamp, buf); fflush(g_log); }
}

/* long text (a response body) goes to the file whole (up to BODY_MAX), to the console cut short */
static void out_body(const char *label, const char *body, size_t len)
{
    if (!body || !len) { out("    %s: (empty)", label); return; }
    size_t n = len > BODY_MAX ? BODY_MAX : len;
    printf("    %s (%zu bytes): %.300s%s\n", label, len, body, len > 300 ? " ..." : "");
    if (g_log) {
        fprintf(g_log, "    ----- %s (%zu bytes%s) -----\n", label, len, len > n ? ", cut" : "");
        fwrite(body, 1, n, g_log);
        fprintf(g_log, "\n    ----- end -----\n");
        fflush(g_log);
    }
}

static void section(const char *title)
{
    out("");
    out("==================== %s ====================", title);
}

static void lib_log(pvs_log_level level, const char *logger, const char *msg, void *user)
{
    const char *l = level >= PVS_LOG_ERROR ? "ERROR" : level >= PVS_LOG_WARNING ? "WARN" :
                    level >= PVS_LOG_INFO ? "INFO" : "DEBUG";
    out("    [libpvs %s %s] %s", l, logger, msg);
    if (strstr(msg, "Failed to enable telemetry")) F.ws_refused = 1;
}

static double now_ms(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

/* ------------------------------------------------------------------ */
/* 1. this computer                                                   */
/* ------------------------------------------------------------------ */
static void about_computer(void)
{
    section("1. This computer");
    typedef LONG (WINAPI *rtl_fn)(OSVERSIONINFOW *);
    OSVERSIONINFOW v;
    memset(&v, 0, sizeof v);
    v.dwOSVersionInfoSize = sizeof v;
    rtl_fn f = (rtl_fn)(void *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlGetVersion");
    if (f && f(&v) == 0) out("Windows %lu.%lu build %lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);

    ULONG len = 32768;
    IP_ADAPTER_ADDRESSES *aa = malloc(len);
    if (aa && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                   NULL, aa, &len) == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES *a = aa; a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
                char ip[64];
                struct sockaddr_in *sa = (struct sockaddr_in *)u->Address.lpSockaddr;
                inet_ntop(AF_INET, &sa->sin_addr, ip, sizeof ip);
                char name[256];
                WideCharToMultiByte(CP_UTF8, 0, a->FriendlyName, -1, name, sizeof name, NULL, NULL);
                out("adapter \"%s\": %s/%u", name, ip, u->OnLinkPrefixLength);
                if (F.n_adapters < MAX_ADAPTERS) {
                    F.ad_ip[F.n_adapters] = sa->sin_addr.s_addr;
                    F.ad_prefix[F.n_adapters] = u->OnLinkPrefixLength;
                    snprintf(F.ad_text[F.n_adapters], sizeof F.ad_text[0], "%s/%u", ip, u->OnLinkPrefixLength);
                    F.n_adapters++;
                }
            }
        }
    }
    free(aa);
}

/* ------------------------------------------------------------------ */
/* 2. raw TCP connects                                                */
/* ------------------------------------------------------------------ */
static void tcp_probe(int port, int *open)
{
    for (int i = 1; i <= 3; i++) {
        struct addrinfo hints = {0}, *res = NULL;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        char ps[8];
        snprintf(ps, sizeof ps, "%d", port);
        int gai = getaddrinfo(g_host, ps, &hints, &res);
        if (gai) { out("port %d try %d: cannot resolve %s (error %d)", port, i, g_host, gai); return; }
        F.resolved = 1;
        F.pvs_ip = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        double t = now_ms();
        connect(s, res->ai_addr, (int)res->ai_addrlen);
        fd_set w, e;
        FD_ZERO(&w); FD_SET(s, &w);
        FD_ZERO(&e); FD_SET(s, &e);
        struct timeval tv = { 5, 0 };
        int r = select(0, NULL, &w, &e, &tv);
        double ms = now_ms() - t;
        if (r == 0) out("port %d try %d: NO ANSWER within 5 s (filtered or host down)", port, i);
        else if (FD_ISSET(s, &e)) {
            int err = 0, el = sizeof err;
            getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &el);
            out("port %d try %d: REFUSED/FAILED after %.0f ms (winsock error %d%s)", port, i, ms, err,
                err == WSAECONNREFUSED ? " = connection refused: nothing listens on this port" : "");
        } else { out("port %d try %d: open, connected in %.0f ms", port, i, ms); (*open)++; }
        closesocket(s);
        freeaddrinfo(res);
        Sleep(300);
    }
}

/* ------------------------------------------------------------------ */
/* 3. plain HTTP(S) requests through libpvs' transport (WinHTTP)      */
/* ------------------------------------------------------------------ */
static int http_probe(const char *method, const char *scheme, const char *path,
                       const char *headers, const char *body, const char *why)
{
    static pvs_http *h;
    if (!h) h = pvs_http_new();
    char url[600];
    snprintf(url, sizeof url, "%s://%s%s", scheme, g_host, path);
    out("%s %s%s%s   (%s)", method, url, body ? "  body: " : "", body ? body : "", why);
    pvs_http_response r;
    double t = now_ms();
    int rc = pvs_http_request(h, method, url, headers, body, body ? strlen(body) : 0, 1, &r);
    double ms = now_ms() - t;
    if (rc) { out("    -> FAILED after %.0f ms: %s", ms, pvs_last_error()); return -1; }
    out("    -> HTTP %d after %.0f ms, %zu bytes, %zu Set-Cookie header(s)", r.status, ms, r.body_len, r.n_set_cookies);
    out_body("body", r.body, r.body_len);
    int status = r.status;
    pvs_http_response_free(&r);
    return status;
}

/* ------------------------------------------------------------------ */
/* 4. curl.exe (ships with Windows 10 1803+)                          */
/* ------------------------------------------------------------------ */
static int curl_probe(const char *args, const char *path)
{
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "curl.exe -sS -v -k --max-time 15 %s \"https://%s%s\" 2>&1", args, g_host, path);
    out("%s", cmd);
    FILE *p = _popen(cmd, "r");
    if (!p) { out("    -> could not run curl.exe"); return -1; }
    char *buf = malloc(BODY_MAX + 1);
    size_t n = 0, k;
    while (buf && n < BODY_MAX && (k = fread(buf + n, 1, BODY_MAX - n, p)) > 0) n += k;
    int rc = _pclose(p);
    if (!buf) return rc;
    buf[n] = 0;
    out("    -> curl exit code %d%s", rc, rc == 0 ? "" : " (7 = could not connect, 28 = timeout, 35 = TLS handshake failed)");
    out_body("curl output", buf, n);
    free(buf);
    return rc;
}

/* ------------------------------------------------------------------ */
/* 5. libpvs flow                                                     */
/* ------------------------------------------------------------------ */
static void dump_vars(pvs_t *p, const char *match)
{
    pvs_vars v;
    double t = now_ms();
    pvs_err e = pvs_get_varserver_vars(p, match, &v);
    if (e) { out("vars %s: FAILED (%s) %s", match, pvs_err_name(e), pvs_last_error()); return; }
    out("vars %s: %zu values in %.0f ms", match, v.count, now_ms() - t);
    for (size_t i = 0; i < v.count; i++)
        out("    %s = %s", v.items[i].name, v.items[i].value ? v.items[i].value : "None");
    pvs_vars_free(&v);
}

/* the same rule as pvsapp (src/pvsapp_sources.inc): which meter it is, and whether it measures */
static int meter_kind(const pvs_meter_t *m)
{
    const char *s[2] = { m->serial_number, m->model };
    for (int i = 0; i < 2; i++) {
        size_t n = strlen(s[i]);
        int c = n ? tolower((unsigned char)s[i][n - 1]) : 0;
        if (c == 'p' || c == 'c') return c;
    }
    return 0;
}

static int nonzero(double v, double min) { return !PVS_IS_NONE(v) && fabs(v) >= min; }

static int meter_measures(const pvs_meter_t *m)
{
    return nonzero(m->lte_3ph_kwh, 0.05) || nonzero(m->net_lte_kwh, 0.05) || nonzero(m->pos_lte_kwh, 0.05) ||
           nonzero(m->neg_lte_kwh, 0.05) || nonzero(m->power_3ph_kw, 0.002) ||
           nonzero(m->i1_a, 0.05) || nonzero(m->i2_a, 0.05);
}

static pvs_t *libpvs_flow(const char *password)
{
    section("5. libpvs, the way pvsapp connects");
    pvs_t *p = pvs_new(g_host, NULL, NULL);
    out("discover (reads /sys/info/serialnum, ssid, lmac without login) ...");
    pvs_err e = pvs_discover(p);
    if (e) { out("discover FAILED: %s %s", pvs_err_name(e), pvs_last_error()); }
    else {
        const pvs_firmware *fw = pvs_get_firmware(p);
        F.discover_ok = 1;
        out("discover OK: serial %s, ssid %s, lmac %s", fw->serial_number, fw->ssid ? fw->ssid : "?", fw->lmac ? fw->lmac : "?");
    }
    char derived[8] = "";
    if (!password || !*password) {
        const char *sn = pvs_serial_number(p);
        if (sn && strlen(sn) >= 5) { strcpy(derived, sn + strlen(sn) - 5); password = derived; out("password: last 5 characters of the serial"); }
        else out("password: unknown (no serial)");
    } else out("password: the one typed in");

    if (!e) {
        out("setup (login + read uptime) ...");
        e = pvs_setup(p, password);
        if (e) {
            out("setup FAILED: %s %s", pvs_err_name(e), pvs_last_error());
            F.setup_err = e;
            snprintf(F.setup_msg, sizeof F.setup_msg, "%s", pvs_last_error());
        } else { out("setup OK (logged in)"); F.setup_ok = 1; }
    }
    if (!e) {
        out("probe (which device kinds this PVS has) ...");
        e = pvs_probe(p);
        if (e) out("probe FAILED: %s %s", pvs_err_name(e), pvs_last_error());
        else { out("probe OK, supported features bitmask 0x%x", pvs_supported_features(p)); F.probe_ok = 1; }
    }
    if (!e) {
        out("update (gateway, meters, inverters, batteries ...) ...");
        const pvs_data_t *d = NULL;
        e = pvs_update(p, &d);
        if (e) out("update FAILED: %s %s", pvs_err_name(e), pvs_last_error());
        else if (d) {
            out("update OK: gateway %s, %zu inverters, %zu meters, %zu batteries, %zu transfer switches",
                d->has_gateway ? "yes" : "NO", d->n_inverters, d->n_meters, d->n_ess, d->n_transfer_switches);
            F.update_ok = 1;
            F.n_inverters = d->n_inverters;
            for (size_t i = 0; i < d->n_meters && F.n_meters < MAX_METERS; i++) {
                const pvs_meter_t *m = &d->meters[i];
                int k = F.n_meters++;
                F.meter_kind[k] = meter_kind(m);
                F.meter_measures[k] = meter_measures(m);
                snprintf(F.meter_name[k], sizeof F.meter_name[0], "%s %s", m->model, m->serial_number);
                out("meter %s: %s, %s (now %.3f kW, lifetime %.1f kWh, current %.2f / %.2f A)", F.meter_name[k],
                    F.meter_kind[k] == 'p' ? "production (solar)" : F.meter_kind[k] == 'c' ? "consumption (home use)" : "kind unknown",
                    F.meter_measures[k] ? "MEASURES" : "READS ZERO (no current clamps?)",
                    m->power_3ph_kw, PVS_IS_NONE(m->net_lte_kwh) ? m->lte_3ph_kwh : m->net_lte_kwh, m->i1_a, m->i2_a);
            }
        }
    }
    /* raw values behind the Overview page: livedata and meters */
    out("");
    out("raw varserver values (what Overview is drawn from):");
    dump_vars(p, "/sys/info");
    dump_vars(p, "/sys/livedata");
    dump_vars(p, "/sys/devices/meter");
    dump_vars(p, "/sys/devices/inverter/0");
    dump_vars(p, "/sys/devices/inverter/1");

    out("");
    out("legacy device list through libpvs (where pvsapp's panel list comes from):");
    pvs_device_list dl;
    e = pvs_get_device_list(p, &dl);
    if (e) out("device list FAILED: %s %s", pvs_err_name(e), pvs_last_error());
    else {
        out("device list OK: %zu devices", dl.count);
        F.devlist_ok = 1;
        for (size_t i = 0; i < dl.count; i++) {
            const pvs_device_t *dv = &dl.items[i];
            if (!strcmp(dv->device_type, "Inverter")) {
                F.devlist_inverters++;
                if (!dv->has_data) F.devlist_silent++;
            }
            out("  device %zu: %s %s model %s state %s%s", i, dv->device_type, dv->serial, dv->model, dv->state,
                dv->has_data ? "" : " (never sent data)");
            for (size_t k = 0; k < dv->fields.count; k++)
                out("      %s = %s", dv->fields.items[k].name, dv->fields.items[k].value ? dv->fields.items[k].value : "None");
        }
        pvs_device_list_free(&dl);
    }
    return p;
}

/* ------------------------------------------------------------------ */
/* 6. live stream                                                     */
/* ------------------------------------------------------------------ */
static int g_ws_msgs;
static void ws_state(pvs_conn_state s, void *u) { out("    live stream state: %s", pvs_conn_state_str(s)); }
static void ws_data(const char *const *changed, size_t n, void *u)
{
    if (g_ws_msgs++ < 5) out("    live stream message: %zu values changed (first: %s)", n, n ? changed[0] : "-");
}

static void live_stream(pvs_t *p)
{
    section("6. Live stream (websocket, port 9002), 20 s");
    pvs_websocket *ws = pvs_get_websocket(p, 9002);
    pvs_ws_add_state_listener(ws, ws_state, NULL);
    pvs_ws_add_listener(ws, ws_data, NULL);
    /* PVS_DIAG_NO_STREAM=1 acts as if the PVS refused the stream: for testing what follows */
    const char *ns = getenv("PVS_DIAG_NO_STREAM");
    if (ns && *ns && strcmp(ns, "0")) { out("PVS_DIAG_NO_STREAM is set: not starting the stream (a test)"); F.ws_refused = 1; }
    else {
        pvs_err e = pvs_ws_connect(ws);
        if (e) out("connect returned %s %s", pvs_err_name(e), pvs_last_error());
    }
    for (int i = 0; i < 20; i++) Sleep(1000);
    out("after 20 s: state %s, %d messages", pvs_conn_state_str(pvs_ws_state(ws)), g_ws_msgs);
    F.ws_msgs = g_ws_msgs;
    pvs_live_data_t ld;
    pvs_live_data_init(&ld);
    if (pvs_ws_live_data(ws, &ld)) {
        static const char *names[] = { "/sys/livedata/pv_p", "/sys/livedata/site_load_p", "/sys/livedata/net_p", "/sys/livedata/time" };
        for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
            pvs_ld_value v;
            if (pvs_live_data_get(&ld, names[i], &v)) {
                if (v.type == PVS_LD_NUMERIC) out("    %s = %g", names[i], v.num);
                else if (v.type == PVS_LD_TIMESTAMP) out("    %s = %lld (timestamp)", names[i], (long long)v.ts);
                else out("    %s = %s", names[i], v.str ? v.str : "None");
            }
        }
    } else out("no live data received");
    pvs_ws_free(ws);

    if (g_ws_msgs) return;
    /* no stream: can the live values be read directly? pvsapp 0.4.7 and newer do that instead */
    out("");
    out("no stream: reading the live values directly (/vars, match /sys/livedata) 3 times, 5 s apart");
    long long first_t = -1;
    for (int i = 1; i <= 3; i++) {
        if (i > 1) Sleep(5000);
        pvs_vars v;
        pvs_err e = pvs_get_varserver_vars(p, "/sys/livedata", &v);
        if (e) { out("read %d: FAILED %s %s", i, pvs_err_name(e), pvs_last_error()); continue; }
        pvs_live_data_t l;
        pvs_live_data_from_varserver(&v, &l);
        pvs_vars_free(&v);
        F.lp_reads++;
        long long t = l.has_time ? (long long)l.time : -1;
        out("read %d: time %lld, solar %.3f kW, home %.3f kW, grid %.3f kW", i, t, l.pv_p, l.site_load_p, l.net_p);
        if (first_t < 0) first_t = t;
        else if (t > first_t) F.lp_advanced = 1;
    }
}

/* ------------------------------------------------------------------ */
/* 7. repeated /vars                                                  */
/* ------------------------------------------------------------------ */
static void repeat_vars(pvs_t *p)
{
    section("7. /vars 6 times, 10 s apart");
    int ok = 0;
    for (int i = 1; i <= 6; i++) {
        char *v = NULL;
        double t = now_ms();
        pvs_err e = pvs_get_varserver_var(p, "/sys/info/uptime", &v);
        if (e) out("try %d: FAILED after %.0f ms: %s %s", i, now_ms() - t, pvs_err_name(e), pvs_last_error());
        else { out("try %d: OK in %.0f ms, uptime %s s", i, now_ms() - t, v ? v : "?"); ok++; }
        free(v);
        if (i < 6) Sleep(10000);
    }
    out("%d of 6 worked", ok);
    F.repeat_ok = ok;
}

/* ------------------------------------------------------------------ */
/* Diagnosis: what the steps above found, in plain words              */
/* ------------------------------------------------------------------ */
static int g_problems;

static void finding(const char *kind, const char *fmt, ...)
{
    char buf[1500];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (!strcmp(kind, "PROBLEM")) g_problems++;
    out("%-8s %s", kind, buf);
}

/* what step 8 found, for the Diagnosis */
static void pvsapp_findings(void)
{
    int home_meter = 0;
    for (int i = 0; i < F.n_meters; i++) if (F.meter_kind[i] == 'c' && F.meter_measures[i]) home_meter = 1;
    if (!F.app_found) {
        finding("NOTE", "pvsapp isn't running on this computer, so its settings weren't checked. To check them too, "
                "run this test on the computer that runs pvsapp.");
    } else {
        int bound_local = !_stricmp(F.app_bind, "127.0.0.1") || !_stricmp(F.app_bind, "localhost");
        if (!F.app_running) finding("NOTE", "pvsapp is set up on this computer but isn't running right now.");
        if (F.app_vnum && F.app_vnum < 407 && F.ws_refused)
            finding(home_meter ? "PROBLEM" : "NOTE", "This pvsapp is %s. It needs the live stream, which this PVS "
                    "refuses, %s Update to pvsapp 0.4.7 or newer: it reads the live values every 5 s instead.",
                    F.app_ver, home_meter ? "so home use, the grid and the energy totals stay empty." : "so the live view stays empty.");
        else if (F.app_ver[0]) finding("OK", "pvsapp %s is set up on this computer.", F.app_ver);
        if (!F.app_host[0]) finding("NOTE", "pvsapp has no PVS address set: it searches the network for the PVS. "
                                    "Setting %s in pvsapp's Settings is more reliable.", g_host);
        else if (_stricmp(F.app_host, g_host) && !F.app_host_answers)
            finding("PROBLEM", "pvsapp reads the PVS at %s, which doesn't answer, but this test reached it at %s. "
                    "Put %s in pvsapp's Settings (PVS address).", F.app_host, g_host, g_host);
        else if (_stricmp(F.app_host, g_host))
            finding("NOTE", "pvsapp reads a PVS at %s, but this test used %s: make sure both are the same PVS.", F.app_host, g_host);
        if (bound_local)
            finding("NOTE", "Phones can't open pvsapp: it only lets this computer in. In pvsapp's Settings, tick "
                    "\"Let phones and other computers on my network open the dashboard\" (only needed for the phone app "
                    "or other computers).");
        else if (F.fw.checked && F.fw.firewall_on && (F.fw.blocked || !F.fw.allow_tcp))
            finding("PROBLEM", "Windows Firewall stops phones from reaching pvsapp on this network (\"%s\", which Windows "
                    "treats as %s). In pvsapp's Settings, click \"Allow through Windows Firewall\".",
                    F.fw.network, F.fw.profile == 4 ? "Public" : "Private");
        else if (F.fw.checked && F.fw.firewall_on && !F.fw.allow_udp)
            finding("NOTE", "Windows Firewall lets phones open pvsapp, but not its UDP side: the phone app's search and "
                    "Away from home. In pvsapp's Settings, click \"Allow through Windows Firewall\".");
        else if (F.fw.checked)
            finding("OK", "Phones may connect to pvsapp: it listens on the network and Windows Firewall lets them in.");
        if (!bound_local) {
            if (F.mdns_self)
                finding("OK", "pvsapp answers the phone app's search as \"%s\". If the app's search still finds "
                        "nothing, the router keeps these broadcasts from reaching the phone (common with mesh Wi-Fi, "
                        "guest networks or \"client isolation\"): pair the phone with the QR code instead "
                        "(dashboard: System > Away from home > Add a phone), which carries the address, "
                        "or type %s:%d into the app.",
                        F.mdns_self_name, F.mdns_from[0] ? F.mdns_from : "this computer", F.app_port);
            else if (F.app_running)
                finding("NOTE", "pvsapp didn't answer the phone app's search here, so the app won't find it by itself: "
                        "pair the phone with the QR code (dashboard: System > Away from home > Add a phone), "
                        "which carries the address, or type the address into the app.");
        }
    }
    if (F.mdns_others)
        finding("NOTE", F.mdns_others == 1 ? "Another computer on this network also answers the phone app's search (step 8 shows it)."
                                           : "%d other computers on this network also answer the phone app's search (step 8 lists them).", F.mdns_others);
}

static void diagnosis(void)
{
    section("Diagnosis");
    out("OK = works, NOTE = worth knowing, PROBLEM = stops pvsapp (or part of it) from working.");
    out("docs/TROUBLESHOOTING.md in the pvs-c repository explains every step of this log.");
    out("");

    /* 1. can this computer reach the address at all? */
    if (!F.resolved) {
        finding("PROBLEM", "The address \"%s\" could not be looked up. Check its spelling; an IP address "
                "(such as 192.168.1.50) is safest.", g_host);
        goto summary;
    }
    int same_net = -1;
    if (F.pvs_ip && F.n_adapters) {
        same_net = 0;
        for (int i = 0; i < F.n_adapters; i++) {
            int pf = F.ad_prefix[i];
            if (pf <= 0 || pf > 32) continue;
            unsigned long mask = htonl(pf == 32 ? 0xFFFFFFFFul : ~(0xFFFFFFFFul >> pf));
            if ((F.ad_ip[i] & mask) == (F.pvs_ip & mask)) same_net = 1;
        }
    }
    int any_port = F.port_open[0] + F.port_open[1] + F.port_open[2];
    if (!any_port) {
        char nets[400] = "";
        for (int i = 0; i < F.n_adapters; i++) {
            strncat(nets, i ? ", " : "", sizeof nets - strlen(nets) - 1);
            strncat(nets, F.ad_text[i], sizeof nets - strlen(nets) - 1);
        }
        finding("PROBLEM", "Nothing answered at %s: no port opened. Either the address is wrong, the PVS is "
                "off, or it is on another network than this computer.", g_host);
        if (same_net == 0)
            finding("PROBLEM", "%s is outside this computer's networks (%s). The PVS is probably connected to "
                    "another router, or on its own network. pvsapp has to run on a computer on the PVS's network.",
                    g_host, nets[0] ? nets : "none found");
        finding("NOTE", "Find the PVS's address in the router's list of connected devices (it is often named "
                "\"PVS\" or after its serial number, which starts with ZT), then run this test again with it.");
        goto summary;
    }
    if (same_net == 0)
        finding("NOTE", "%s answers but is outside this computer's own networks: it is reached through a router. "
                "That works, but the PVS's address must not change: reserve it in the router.", g_host);

    /* 2. which firmware / which way in */
    int varserver = F.vars_https == 200 || F.vars_http == 200;
    int old_fw = F.dlcgi_http == 200 || F.dlcgi_https == 200;
    if (varserver) finding("OK", "The PVS answers on its newer interface (varserver, /vars), the one pvsapp uses.");
    else if (F.curl_vars == 0)
        finding("PROBLEM", "curl.exe reached /vars over https but Windows' own HTTPS code (which pvsapp uses) did "
                "not. Send this file to the pvs-c project: it is a TLS problem pvsapp has to work around.");
    else if (old_fw)
        finding("PROBLEM", "The PVS only answers on the old interface (dl_cgi): its firmware is older than the "
                "varserver firmware pvsapp needs. PVS firmware is updated over the internet by SunStrong; ask "
                "SunStrong support or the installer whether this PVS can get the current firmware.");
    else if (!F.port_open[1])
        finding("PROBLEM", "Port 443 (https) is closed, so pvsapp can't read the PVS. Some ports answered, so the "
                "address is in use: make sure it is the PVS's and not another device's.");
    else
        finding("PROBLEM", "The PVS accepted connections but didn't answer pvsapp's requests. Look at steps 3 and 4 "
                "for what it sent back.");

    /* 3. login */
    if (F.discover_ok && !F.setup_ok) {
        if (F.setup_err == PVS_ERR_AUTHENTICATION || F.setup_err == PVS_ERR_FCGI_LOGIN)
            finding("PROBLEM", "The PVS refused the login (%s). The password is normally the last 5 characters of "
                    "the PVS serial number; if it was changed, give pvsapp the new one (password in pvsapp.ini, or "
                    "Settings on Windows).", F.setup_msg);
        else
            finding("PROBLEM", "Logging in failed: %s. See step 5.", F.setup_msg[0] ? F.setup_msg : "no reason given");
    } else if (F.setup_ok) finding("OK", "Logged in with the password pvsapp would use.");
    else if (varserver) finding("PROBLEM", "The PVS answered, but reading its serial number (discover) failed. See step 5.");

    /* 4. what the system has */
    if (F.update_ok) {
        if (F.n_inverters && F.devlist_inverters > F.n_inverters)
            finding("OK", "%zu of the %zu microinverters (panels) the PVS knows send data.", F.n_inverters, F.devlist_inverters);
        else if (F.n_inverters)
            finding("OK", "The PVS reports %zu microinverters (panels).", F.n_inverters);
        else
            finding("NOTE", "The PVS reports no microinverters: a system with one central inverter, or panels not "
                    "commissioned. pvsapp then leaves out the panel pages.");
        if (F.devlist_ok && F.devlist_silent)
            finding("NOTE", "%zu of %zu microinverters have never sent data since the PVS started. At night that is "
                    "normal; in daylight those panels are worth checking (dashboard: Panels).",
                    F.devlist_silent, F.devlist_inverters);
        int have_p = 0, have_c = 0;
        for (int i = 0; i < F.n_meters; i++) {
            if (F.meter_kind[i] == 'p') have_p = 1 + F.meter_measures[i];
            if (F.meter_kind[i] == 'c') have_c = 1 + F.meter_measures[i];
        }
        if (!F.n_meters) finding("NOTE", "The PVS lists no meters: solar comes from the panels, home use and the grid are unknown.");
        if (have_p == 2) finding("OK", "The production (solar) meter measures.");
        if (have_p == 1)
            finding("NOTE", "The production (solar) meter reads 0: it has no current clamps (or they are not "
                    "connected). pvsapp adds up what the panels report for solar instead, which is just as accurate "
                    "but updates every few minutes.");
        if (have_c == 2) finding("OK", "The consumption (home use) meter measures.");
        if (have_c == 1)
            finding("NOTE", "The consumption (home use) meter reads 0: it has no current clamps (or they are not "
                    "connected). pvsapp can't know home use or the grid and leaves them out. An installer or "
                    "electrician can fit the clamps; pvsapp notices them by itself.");
    } else if (F.setup_ok) finding("PROBLEM", "Reading the devices (update) failed. See step 5.");

    /* 5. live stream and steadiness */
    if (F.setup_ok) {
        if (F.ws_msgs) finding("OK", "The live stream (port 9002) works: the dashboard updates every second.");
        else if (F.ws_refused)
            finding("NOTE", "The PVS refused to turn on its live stream (port 9002) for the owner account, which some "
                    "firmware does. pvsapp 0.4.7 and newer read the live values every 5 s instead: everything works, "
                    "the live view just updates every 5 s instead of every second.");
        else
            finding("NOTE", "The live stream (port 9002) sent nothing in 20 s%s. pvsapp 0.4.7 and newer then read "
                    "the live values every 5 s instead (older versions show no live view).",
                    F.port_open[2] ? "" : " (the port is closed)");
        if (!F.ws_msgs && F.lp_reads)
            finding(F.lp_advanced ? "OK" : "NOTE", F.lp_advanced
                    ? "Reading the live values directly works and they update (%d of 3 reads): pvsapp 0.4.7's way "
                      "around a missing stream works on this PVS."
                    : "The live values could be read directly (%d of 3 reads), but their time didn't move in 10 s.",
                    F.lp_reads);
        else if (!F.ws_msgs && F.setup_ok)
            finding("PROBLEM", "The live values can't be read directly either (step 6), so pvsapp has no live view.");
        if (F.repeat_ok == 6) finding("OK", "6 of 6 repeated requests worked: the connection is steady.");
        else
            finding(F.repeat_ok ? "NOTE" : "PROBLEM", "Only %d of 6 repeated requests worked: the connection to the PVS "
                    "drops out (weak Wi-Fi, a powerline adapter, or a busy PVS). pvsapp retries, but gaps can appear.",
                    F.repeat_ok);
    }

summary:
    pvsapp_findings();
    out("");
    if (!g_problems) out("No problems found: pvsapp should work with the address %s.", g_host);
    else out("%d problem(s) found: see the PROBLEM lines above.", g_problems);
}

/* ------------------------------------------------------------------ */
/* 8. pvsapp on this computer, and the phone app's search             */
/* ------------------------------------------------------------------ */
/* C:\Users\<name>\... -> %USERPROFILE%\... (the log is sent to someone else) */
static void hide_user(const char *in, char *out, size_t n)
{
    char prof[MAX_PATH];
    DWORD k = GetEnvironmentVariableA("USERPROFILE", prof, sizeof prof);
    if (k && k < sizeof prof && !_strnicmp(in, prof, k)) snprintf(out, n, "%%USERPROFILE%%%s", in + k);
    else snprintf(out, n, "%s", in);
}

/* the running pvsapp.exe's full path, or 0 */
static int running_pvsapp(WCHAR *path, DWORD n)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe = { .dwSize = sizeof pe };
    int found = 0;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"pvsapp.exe")) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!h) continue;
        DWORD len = n;
        if (QueryFullProcessImageNameW(h, 0, path, &len)) found = 1;
        CloseHandle(h);
    }
    CloseHandle(snap);
    return found;
}

/* pvsapp set to start with Windows: "C:\...\pvsapp.exe" --tray "C:\...\pvsapp.ini" */
static int autostart_pvsapp(char *exe, size_t ne, char *ini, size_t ni)
{
    char cmd[3 * MAX_PATH + 32];
    DWORD sz = sizeof cmd;
    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Run", "pvsapp",
                     RRF_RT_REG_SZ, NULL, cmd, &sz) != ERROR_SUCCESS) return 0;
    const char *a = strchr(cmd, '"'), *b = a ? strchr(a + 1, '"') : NULL;
    if (!a || !b) return 0;
    snprintf(exe, ne, "%.*s", (int)(b - a - 1), a + 1);
    const char *c = strrchr(cmd, '"'), *d = NULL;
    if (c && c > b) for (const char *q = c - 1; q > b; q--) if (*q == '"') { d = q; break; }
    if (d) snprintf(ini, ni, "%.*s", (int)(c - d - 1), d + 1);
    return 1;
}

static void file_version(const WCHAR *exe)
{
    DWORD h = 0, sz = GetFileVersionInfoSizeW(exe, &h);
    if (!sz) return;
    void *buf = malloc(sz);
    VS_FIXEDFILEINFO *fi = NULL;
    UINT len = 0;
    if (buf && GetFileVersionInfoW(exe, 0, sz, buf) && VerQueryValueW(buf, L"\\", (void **)&fi, &len) && fi) {
        int ma = HIWORD(fi->dwFileVersionMS), mi = LOWORD(fi->dwFileVersionMS), pa = HIWORD(fi->dwFileVersionLS);
        snprintf(F.app_ver, sizeof F.app_ver, "%d.%d.%d", ma, mi, pa);
        F.app_vnum = ma * 10000 + mi * 100 + pa;
    }
    free(buf);
}

/* the few settings that matter here (never the password) */
static void read_ini(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) { out("could not read %s", path); return; }
    snprintf(F.app_bind, sizeof F.app_bind, "127.0.0.1");      /* pvsapp's defaults on Windows */
    F.app_port = 80;
    char line[1100];
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == ';' || *s == '#' || *s == '[') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        char *ke = eq;
        while (ke > s && (ke[-1] == ' ' || ke[-1] == '\t')) ke--;
        *ke = 0;
        char *v = eq + 1;
        while (*v == ' ' || *v == '\t') v++;
        v[strcspn(v, "\r\n;")] = 0;
        for (char *e = v + strlen(v); e > v && (e[-1] == ' ' || e[-1] == '\t'); ) *--e = 0;
        if (!_stricmp(s, "host")) snprintf(F.app_host, sizeof F.app_host, "%s", v);
        else if (!_stricmp(s, "http_bind")) snprintf(F.app_bind, sizeof F.app_bind, "%s", v);
        else if (!_stricmp(s, "http_port")) F.app_port = atoi(v);
    }
    fclose(f);
}

/* a DNS name at off in pkt (with compression) -> dotted text; returns the offset after it */
static int dns_name(const unsigned char *b, int n, int off, char *out, size_t on)
{
    int end = -1, jumps = 0;
    size_t k = 0;
    out[0] = 0;
    while (off < n) {
        int len = b[off];
        if (len == 0) { if (end < 0) end = off + 1; break; }
        if ((len & 0xC0) == 0xC0) {
            if (off + 1 >= n || ++jumps > 20) return -1;
            if (end < 0) end = off + 2;
            off = (len & 0x3F) << 8 | b[off + 1];
            continue;
        }
        if (off + 1 + len > n) return -1;
        if (k && k + 1 < on) out[k++] = '.';
        for (int i = 0; i < len && k + 1 < on; i++) out[k++] = (char)b[off + 1 + i];
        out[k] = 0;
        off += 1 + len;
    }
    return end;
}

static int is_my_address(unsigned long ip)
{
    for (int i = 0; i < F.n_adapters; i++) if (F.ad_ip[i] == ip) return 1;
    return 0;
}

/* the phone app's question: who offers _pvsapp._tcp.local? (asked from the PVS's network) */
static void mdns_search(void)
{
    /* the adapter on the PVS's network; else the likeliest home network: 192.168, 10, 172.16-31,
     * never 169.254 (no address from a router: VPN and unplugged adapters) */
    unsigned long local = 0;
    int best = 99;
    for (int i = 0; i < F.n_adapters; i++) {
        unsigned long a = ntohl(F.ad_ip[i]);
        int r = (a >> 16) == 0xC0A8 ? 0 : (a >> 24) == 10 ? 1 : (a & 0xFFF00000ul) == 0xAC100000ul ? 2
              : (a >> 16) == 0xA9FE ? 9 : 3;
        if (r < best) { best = r; local = F.ad_ip[i]; }
    }
    for (int i = 0; i < F.n_adapters && F.pvs_ip; i++) {
        unsigned long m = F.ad_prefix[i] <= 0 ? 0 : htonl(0xFFFFFFFFul << (32 - F.ad_prefix[i]));
        if ((F.ad_ip[i] & m) == (F.pvs_ip & m)) { local = F.ad_ip[i]; break; }
    }
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) { out("could not open a socket"); return; }
    struct sockaddr_in me = { .sin_family = AF_INET, .sin_addr.s_addr = INADDR_ANY };
    bind(s, (struct sockaddr *)&me, sizeof me);
    struct in_addr ifa = { .s_addr = local };
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_IF, (const char *)&ifa, sizeof ifa);
    DWORD loop = 1, ttl = 255;
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_LOOP, (const char *)&loop, sizeof loop);
    setsockopt(s, IPPROTO_IP, IP_MULTICAST_TTL, (const char *)&ttl, sizeof ttl);

    unsigned char q[64] = { 0x12, 0x34, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0 };
    int k = 12;
    static const char *labels[] = { "_pvsapp", "_tcp", "local" };
    for (int i = 0; i < 3; i++) { q[k++] = (unsigned char)strlen(labels[i]); memcpy(q + k, labels[i], strlen(labels[i])); k += (int)strlen(labels[i]); }
    q[k++] = 0; q[k++] = 0; q[k++] = 12; q[k++] = 0; q[k++] = 1;      /* PTR, IN */
    struct sockaddr_in grp = { .sin_family = AF_INET, .sin_port = htons(5353) };
    grp.sin_addr.s_addr = inet_addr("224.0.0.251");
    char la[24];
    inet_ntop(AF_INET, &ifa, la, sizeof la);
    snprintf(F.mdns_from, sizeof F.mdns_from, "%s", la);
    out("asking who offers _pvsapp._tcp.local (the phone app's search), from %s, for 3 s", la);

    char seen[16][160];
    int nseen = 0;
    double start = now_ms();
    int sent = 0;
    while (now_ms() - start < 3000) {
        if (sent < 2 && now_ms() - start >= sent * 1000.0) {
            if (sendto(s, (const char *)q, k, 0, (struct sockaddr *)&grp, sizeof grp) < 0)
                out("sending failed: winsock error %d", WSAGetLastError());
            sent++;
        }
        fd_set rd;
        FD_ZERO(&rd);
        FD_SET(s, &rd);
        struct timeval tv = { 0, 200000 };
        if (select(0, &rd, NULL, NULL, &tv) <= 0) continue;
        unsigned char b[2048];
        struct sockaddr_in from;
        int fl = sizeof from;
        int n = recvfrom(s, (char *)b, sizeof b, 0, (struct sockaddr *)&from, &fl);
        if (n < 12) continue;
        int qd = b[4] << 8 | b[5], rr = (b[6] << 8 | b[7]) + (b[8] << 8 | b[9]) + (b[10] << 8 | b[11]);
        int off = 12;
        char name[256], inst[256] = "";
        int port = 0;
        for (int i = 0; i < qd && off > 0; i++) { off = dns_name(b, n, off, name, sizeof name); if (off > 0) off += 4; }
        for (int i = 0; i < rr && off > 0 && off + 10 <= n; i++) {
            off = dns_name(b, n, off, name, sizeof name);
            if (off < 0 || off + 10 > n) break;
            int type = b[off] << 8 | b[off + 1], rdlen = b[off + 8] << 8 | b[off + 9];
            int rd0 = off + 10;
            if (rd0 + rdlen > n) break;
            if (type == 12 && !_stricmp(name, "_pvsapp._tcp.local")) dns_name(b, n, rd0, inst, sizeof inst);
            if (type == 33 && rdlen >= 6) port = b[rd0 + 4] << 8 | b[rd0 + 5];
            off = rd0 + rdlen;
        }
        if (!inst[0]) continue;
        char *dot = strstr(inst, "._pvsapp");
        if (dot) *dot = 0;
        char fa[24], line[160];
        inet_ntop(AF_INET, &from.sin_addr, fa, sizeof fa);
        int mine = is_my_address(from.sin_addr.s_addr);
        snprintf(line, sizeof line, "\"%s\" at %s:%d%s", inst, fa, port, mine ? " (this computer)" : "");
        int dup = 0;
        for (int i = 0; i < nseen; i++) if (!strcmp(seen[i], line)) dup = 1;
        if (dup || nseen >= 16) continue;
        snprintf(seen[nseen++], sizeof seen[0], "%s", line);
        out("answer: %s", line);
        if (mine) { F.mdns_self = 1; snprintf(F.mdns_self_name, sizeof F.mdns_self_name, "%s", inst); }
        else F.mdns_others++;
    }
    if (!nseen) out("no answer");
    closesocket(s);
}

static void pvsapp_here(void)
{
    section("8. pvsapp on this computer, and the phone app's search");
    WCHAR wexe[MAX_PATH];
    char exe[MAX_PATH] = "", ini[MAX_PATH] = "", shown[MAX_PATH];
    if (running_pvsapp(wexe, MAX_PATH)) {
        F.app_found = F.app_running = 1;
        WideCharToMultiByte(CP_UTF8, 0, wexe, -1, exe, sizeof exe, NULL, NULL);
    } else if (autostart_pvsapp(exe, sizeof exe, ini, sizeof ini)) {
        F.app_found = 1;
        MultiByteToWideChar(CP_ACP, 0, exe, -1, wexe, MAX_PATH);
    }
    if (!F.app_found) out("pvsapp is not running on this computer and is not set to start with Windows");
    else {
        if (!ini[0]) {
            snprintf(ini, sizeof ini, "%s", exe);
            char *sl = strrchr(ini, '\\');
            snprintf(sl ? sl + 1 : ini, sizeof ini - (sl ? (size_t)(sl + 1 - ini) : 0), "pvsapp.ini");
        }
        file_version(wexe);
        hide_user(exe, shown, sizeof shown);
        F.app_path[0] = 0;
        snprintf(F.app_path, sizeof F.app_path, "%s", shown);
        out("pvsapp %s, %s: %s", F.app_ver[0] ? F.app_ver : "(version unknown)", F.app_running ? "running" : "not running, starts with Windows", shown);
        hide_user(ini, shown, sizeof shown);
        out("settings: %s", shown);
        read_ini(ini);
        out("  host = %s   (the PVS address pvsapp uses%s)", F.app_host[0] ? F.app_host : "(empty)", F.app_host[0] ? "" : ": it searches the network");
        out("  http_bind = %s, http_port = %d   (127.0.0.1 = only this computer may open the dashboard)", F.app_bind, F.app_port);
        if (F.app_host[0] && _stricmp(F.app_host, g_host)) {
            int open = 0, keep_resolved = F.resolved;
            unsigned long keep_ip = F.pvs_ip;        /* tcp_probe records the address it looked up */
            char keep[256];
            snprintf(keep, sizeof keep, "%s", g_host);
            snprintf(g_host, sizeof g_host, "%s", F.app_host);
            out("pvsapp's address differs from the one tested; trying it on port 443:");
            tcp_probe(443, &open);
            snprintf(g_host, sizeof g_host, "%s", keep);
            F.resolved = keep_resolved;
            F.pvs_ip = keep_ip;
            F.app_host_answers = open;
        }
        if (fw_check_exe(wexe, &F.fw) == 0)
            out("Windows Firewall: network \"%s\" is %s, firewall %s; rules for this pvsapp.exe allow TCP %s, UDP %s%s",
                F.fw.network, F.fw.profile == 4 ? "Public" : F.fw.profile == 2 ? "Private" : "Domain",
                F.fw.firewall_on ? "on" : "off", F.fw.allow_tcp ? "yes" : "no", F.fw.allow_udp ? "yes" : "no",
                F.fw.blocked ? ", and a rule BLOCKS it" : "");
        else out("Windows Firewall: %s", F.fw.error);
    }
    out("");
    mdns_search();
}

int main(int argc, char **argv)
{
    SetConsoleOutputCP(CP_UTF8);
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    char password[64] = "";

    printf("pvs-diag %s - PVS connection test (only reads, changes nothing)\n\n", DIAG_VERSION);
    if (argc > 1) snprintf(g_host, sizeof g_host, "%s", argv[1]);
    else {
        printf("PVS address (the one pvsapp uses, e.g. 192.168.1.50): ");
        fflush(stdout);
        if (!fgets(g_host, sizeof g_host, stdin)) return 1;
    }
    g_host[strcspn(g_host, " \r\n")] = 0;
    if (!*g_host) { printf("No address given.\n"); return 1; }
    if (argc > 2) snprintf(password, sizeof password, "%s", argv[2]);
    else if (argc <= 1) {
        printf("PVS password (press Enter for the usual one, the last 5 characters of its serial): ");
        fflush(stdout);
        if (fgets(password, sizeof password, stdin)) password[strcspn(password, "\r\n")] = 0;
    }

    /* log file next to the exe */
    char path[MAX_PATH];
    GetModuleFileNameA(NULL, path, sizeof path);
    char *slash = strrchr(path, '\\');
    if (slash) slash[1] = 0; else path[0] = 0;
    SYSTEMTIME st;
    GetLocalTime(&st);
    char name[64];
    snprintf(name, sizeof name, "pvs-diag-%04d%02d%02d-%02d%02d%02d.txt", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    strncat(path, name, sizeof path - strlen(path) - 1);
    g_log = fopen(path, "wb");
    if (!g_log) printf("WARNING: cannot write %s, results only on screen\n", path);

    t0 = now_ms();
    out("pvs-diag %s, PVS address %s, %04d-%02d-%02d", DIAG_VERSION, g_host, st.wYear, st.wMonth, st.wDay);
    out("The Diagnosis, a summary in plain words, is at the end of this file.");
    pvs_set_log_handler(lib_log, NULL);
    pvs_set_log_level(PVS_LOG_DEBUG);

    about_computer();

    section("2. TCP ports (80 = old http pages, 443 = https/varserver, 9002 = live stream)");
    tcp_probe(80, &F.port_open[0]);
    tcp_probe(443, &F.port_open[1]);
    tcp_probe(9002, &F.port_open[2]);

    if (!F.port_open[0] && !F.port_open[1] && !F.port_open[2]) {
        out("");
        out("Nothing answered on any port: steps 3 to 7 would only wait for timeouts, so they are skipped.");
        goto done;
    }

    section("3. Plain requests, no login");
    F.vars_https = http_probe("POST", "https", "/vars", "Content-Type: text/plain; charset=utf-8\r\n", "name=/sys/info/serialnum", "new firmware varserver, public value");
    F.vars_http = http_probe("POST", "http",  "/vars", "Content-Type: text/plain; charset=utf-8\r\n", "name=/sys/info/serialnum", "same over http");
    http_probe("GET",  "https", "/auth?login", NULL, NULL, "login page, without password: expect 401");
    F.dlcgi_http = http_probe("GET",  "http",  "/cgi-bin/dl_cgi?Command=DeviceList", NULL, NULL, "OLD firmware device list (PVS5/older PVS6)");
    F.dlcgi_https = http_probe("GET",  "https", "/cgi-bin/dl_cgi?Command=DeviceList", NULL, NULL, "same over https");
    http_probe("GET",  "http",  "/cgi-bin/dl_cgi/devices/list", NULL, NULL, "device list, http");
    http_probe("GET",  "https", "/cgi-bin/dl_cgi/devices/list", NULL, NULL, "device list, https (new firmware wants login)");
    http_probe("GET",  "http",  "/cgi-bin/dl_cgi/supervisor/info", NULL, NULL, "firmware version, http");
    http_probe("GET",  "https", "/cgi-bin/dl_cgi/supervisor/info", NULL, NULL, "firmware version, https");
    http_probe("GET",  "http",  "/", NULL, NULL, "start page, http");

    section("4. Same over https with curl.exe (other TLS code, shows the handshake)");
    F.curl_vars = curl_probe("-X POST -H \"Content-Type: text/plain\" --data \"name=/sys/info/serialnum\"", "/vars");
    curl_probe("", "/cgi-bin/dl_cgi/supervisor/info");
    curl_probe("--tlsv1.0 --tls-max 1.0", "/cgi-bin/dl_cgi/supervisor/info");

    pvs_t *p = libpvs_flow(password);
    live_stream(p);
    repeat_vars(p);
    pvs_free(p);

done:
    pvsapp_here();
    diagnosis();

    section("Done");
    out("took %.0f s", (now_ms() - t0) / 1000);
    if (g_log) {
        fclose(g_log);
        printf("\nEverything above was saved to:\n  %s\nPlease send that file.\n", path);
    }
    if (argc <= 1) {
        printf("\nPress Enter to close.");
        getchar();
    }
    WSACleanup();
    return 0;
}
