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
 * The log never contains the password or the session cookie. It does contain device serial
 * numbers (as pvsapp's own pages do). */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>

#include "pvs.h"
#include "pvs_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DIAG_VERSION "1.0"
#define BODY_MAX (256 * 1024)          /* most of a response body that goes into the log */

static FILE *g_log;
static char g_host[256];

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
            }
        }
    }
    free(aa);
}

/* ------------------------------------------------------------------ */
/* 2. raw TCP connects                                                */
/* ------------------------------------------------------------------ */
static void tcp_probe(int port)
{
    for (int i = 1; i <= 3; i++) {
        struct addrinfo hints = {0}, *res = NULL;
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        char ps[8];
        snprintf(ps, sizeof ps, "%d", port);
        int gai = getaddrinfo(g_host, ps, &hints, &res);
        if (gai) { out("port %d try %d: cannot resolve %s (error %d)", port, i, g_host, gai); return; }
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
        } else out("port %d try %d: open, connected in %.0f ms", port, i, ms);
        closesocket(s);
        freeaddrinfo(res);
        Sleep(300);
    }
}

/* ------------------------------------------------------------------ */
/* 3. plain HTTP(S) requests through libpvs' transport (WinHTTP)      */
/* ------------------------------------------------------------------ */
static void http_probe(const char *method, const char *scheme, const char *path,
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
    if (rc) { out("    -> FAILED after %.0f ms: %s", ms, pvs_last_error()); return; }
    out("    -> HTTP %d after %.0f ms, %zu bytes, %zu Set-Cookie header(s)", r.status, ms, r.body_len, r.n_set_cookies);
    out_body("body", r.body, r.body_len);
    pvs_http_response_free(&r);
}

/* ------------------------------------------------------------------ */
/* 4. curl.exe (ships with Windows 10 1803+)                          */
/* ------------------------------------------------------------------ */
static void curl_probe(const char *args, const char *path)
{
    char cmd[1024];
    snprintf(cmd, sizeof cmd, "curl.exe -sS -v -k --max-time 15 %s \"https://%s%s\" 2>&1", args, g_host, path);
    out("%s", cmd);
    FILE *p = _popen(cmd, "r");
    if (!p) { out("    -> could not run curl.exe"); return; }
    char *buf = malloc(BODY_MAX + 1);
    size_t n = 0, k;
    while (buf && n < BODY_MAX && (k = fread(buf + n, 1, BODY_MAX - n, p)) > 0) n += k;
    int rc = _pclose(p);
    if (!buf) return;
    buf[n] = 0;
    out("    -> curl exit code %d%s", rc, rc == 0 ? "" : " (7 = could not connect, 28 = timeout, 35 = TLS handshake failed)");
    out_body("curl output", buf, n);
    free(buf);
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

static pvs_t *libpvs_flow(const char *password)
{
    section("5. libpvs, the way pvsapp connects");
    pvs_t *p = pvs_new(g_host, NULL, NULL);
    out("discover (reads /sys/info/serialnum, ssid, lmac without login) ...");
    pvs_err e = pvs_discover(p);
    if (e) { out("discover FAILED: %s %s", pvs_err_name(e), pvs_last_error()); }
    else {
        const pvs_firmware *fw = pvs_get_firmware(p);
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
        if (e) out("setup FAILED: %s %s", pvs_err_name(e), pvs_last_error());
        else out("setup OK (logged in)");
    }
    if (!e) {
        out("probe (which device kinds this PVS has) ...");
        e = pvs_probe(p);
        if (e) out("probe FAILED: %s %s", pvs_err_name(e), pvs_last_error());
        else out("probe OK, supported features bitmask 0x%x", pvs_supported_features(p));
    }
    if (!e) {
        out("update (gateway, meters, inverters, batteries ...) ...");
        const pvs_data_t *d = NULL;
        e = pvs_update(p, &d);
        if (e) out("update FAILED: %s %s", pvs_err_name(e), pvs_last_error());
        else if (d)
            out("update OK: gateway %s, %zu inverters, %zu meters, %zu batteries, %zu transfer switches",
                d->has_gateway ? "yes" : "NO", d->n_inverters, d->n_meters, d->n_ess, d->n_transfer_switches);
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
        for (size_t i = 0; i < dl.count; i++) {
            const pvs_device_t *dv = &dl.items[i];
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
    pvs_err e = pvs_ws_connect(ws);
    if (e) out("connect returned %s %s", pvs_err_name(e), pvs_last_error());
    for (int i = 0; i < 20; i++) Sleep(1000);
    out("after 20 s: state %s, %d messages", pvs_conn_state_str(pvs_ws_state(ws)), g_ws_msgs);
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
    pvs_set_log_handler(lib_log, NULL);
    pvs_set_log_level(PVS_LOG_DEBUG);

    about_computer();

    section("2. TCP ports (80 = old http pages, 443 = https/varserver, 9002 = live stream)");
    tcp_probe(80);
    tcp_probe(443);
    tcp_probe(9002);

    section("3. Plain requests, no login");
    http_probe("POST", "https", "/vars", "Content-Type: text/plain; charset=utf-8\r\n", "name=/sys/info/serialnum", "new firmware varserver, public value");
    http_probe("POST", "http",  "/vars", "Content-Type: text/plain; charset=utf-8\r\n", "name=/sys/info/serialnum", "same over http");
    http_probe("GET",  "https", "/auth?login", NULL, NULL, "login page, without password: expect 401");
    http_probe("GET",  "http",  "/cgi-bin/dl_cgi?Command=DeviceList", NULL, NULL, "OLD firmware device list (PVS5/older PVS6)");
    http_probe("GET",  "https", "/cgi-bin/dl_cgi?Command=DeviceList", NULL, NULL, "same over https");
    http_probe("GET",  "http",  "/cgi-bin/dl_cgi/devices/list", NULL, NULL, "device list, http");
    http_probe("GET",  "https", "/cgi-bin/dl_cgi/devices/list", NULL, NULL, "device list, https (new firmware wants login)");
    http_probe("GET",  "http",  "/cgi-bin/dl_cgi/supervisor/info", NULL, NULL, "firmware version, http");
    http_probe("GET",  "https", "/cgi-bin/dl_cgi/supervisor/info", NULL, NULL, "firmware version, https");
    http_probe("GET",  "http",  "/", NULL, NULL, "start page, http");

    section("4. Same over https with curl.exe (other TLS code, shows the handshake)");
    curl_probe("-X POST -H \"Content-Type: text/plain\" --data \"name=/sys/info/serialnum\"", "/vars");
    curl_probe("", "/cgi-bin/dl_cgi/supervisor/info");
    curl_probe("--tlsv1.0 --tls-max 1.0", "/cgi-bin/dl_cgi/supervisor/info");

    pvs_t *p = libpvs_flow(password);
    live_stream(p);
    repeat_vars(p);
    pvs_free(p);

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
