/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* settings.c - the Settings window (see settings.h). */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include "settings.h"
#include "firewall.h"
#include "pvs.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <commctrl.h>

#define SETTINGS_CLASS "pvsapp_settings"
#define WM_CHECK_DONE  (WM_APP + 20)   /* lParam = malloc'd check_result */

#define WM_FW_CHECKED  (WM_APP + 21)   /* lParam = malloc'd fw_status */
#define WM_FW_FIXED    (WM_APP + 22)   /* wParam = result, lParam = malloc'd message */

enum { ID_TABS = 200, ID_FIND, ID_TEST, ID_SAVE, ID_CANCEL, ID_BIND, ID_STATUS, ID_AWAY, ID_FWSTATUS, ID_FWFIX, ID_HINT = 300 };
enum { P_PVS, P_PANELS, P_DASH, P_AWAY, P_ADV, N_PAGES };
enum { K_TEXT, K_NUM, K_LAYOUT, K_BIND, K_AWAY };

typedef struct {
    const char *key, *def, *label, *hint;
    int kind, page, width;
    HWND edit;
} field;

static field F[] = {
    { "host", "", "PVS address",
      "The IP address of your PVS on your home network, for example 192.168.1.50. "
      "Find automatically searches your network for it.", K_TEXT, P_PVS, 170, 0 },
    { "password", "", "Password",
      "The last 5 characters of the PVS serial number, printed on its label. "
      "Leave empty to read it from the PVS automatically.", K_TEXT, P_PVS, 170, 0 },
    { "expected_panels", "0", "Number of panels",
      "How many panels are installed. 0 = use the number registered in the PVS.", K_NUM, P_PANELS, 70, 0 },
    { "panel_layout", "", "Roof layout",
      "Optional: draws your roof on the dashboard. One row of panels per line, top row first, "
      "using the last 2 digits of each panel's serial number (the SunStrong app's panel map "
      "shows them) and - for an empty spot. Leave empty for a simple grid.", K_LAYOUT, P_PANELS, 170, 0 },
    { "http_port", "8080", "Dashboard port",
      "The dashboard opens at http://localhost:<port>/. Change it only if another program "
      "already uses this port.", K_NUM, P_DASH, 70, 0 },
    { "http_bind", "127.0.0.1", NULL,
      "Windows may ask once whether to allow pvsapp on your network. The dashboard has no "
      "password, so turn this on only for a network you trust.", K_BIND, P_DASH, 0, 0 },
    { "database", "pvs_data.db", "Database file", NULL, K_TEXT, P_ADV, 330, 0 },
    { "log_file", "pvsapp.log", "Log file", NULL, K_TEXT, P_ADV, 330, 0 },
    { "user", "ssm_owner", "Login user", NULL, K_TEXT, P_ADV, 170, 0 },
    { "poll_interval", "10", "Poll every (seconds)", NULL, K_NUM, P_ADV, 70, 0 },
    { "commit_interval", "10", "Save every (seconds)", NULL, K_NUM, P_ADV, 70, 0 },
    { "compact_after_days", "30", "Compact after (days)",
      "Relative paths are next to pvsapp.exe. Live data older than this is kept as 2 readings "
      "per minute (totals stay exact); 0 = keep every reading.", K_NUM, P_ADV, 70, 0 },
    { "history_dir", "", "Monthly history",
      "Optional: a folder with the yearly CSV files of monthly totals from SunStrong's data "
      "export (2018.csv, 2019.csv, ...). They are imported at start and shown on the "
      "dashboard's History tab.", K_TEXT, P_ADV, 330, 0 },
    /* last, so the fields above keep their positions (save() uses some by index) */
    { "remote_access", "0", NULL,
      "pvsapp asks your router to forward one UDP port to it and answers there only "
      "to phones you paired, through an encrypted WireGuard tunnel. Pair a phone on the "
      "dashboard (System tab > Away from home > Add a phone) while it is on your home Wi-Fi. "
      "This also lets phones on your network open the dashboard, which pairing needs. The "
      "router's forward points at this computer's address: reserve it in the router first.", K_AWAY, P_AWAY, 0, 0 },
};
#define NF ((int)(sizeof F / sizeof F[0]))

static settings_opts g_o;
static HWND g_w, g_owner, g_tabs, g_status, g_btn_find, g_btn_test, g_btn_save, g_fw_status, g_btn_fw;
static int g_fw_kind, g_fw_busy;               /* colour of the firewall line; a check or fix is running */
static HFONT g_font, g_font_bold, g_font_mono;
static int g_dpi = 96, g_busy, g_status_kind;     /* 0 neutral, 1 good, 2 problem */
static char g_bind_orig[64];
static int g_footer_y;
static HBRUSH g_br_footer;
static struct { HWND h; int page; } g_ctl[96];
static int g_nctl;

#define S(x) MulDiv((x), g_dpi, 96)

void settings_init(const settings_opts *o) { g_o = *o; }

/* ------------------------------------------------------------------ */
/* pvsapp.ini                                                         */
/* ------------------------------------------------------------------ */
static char *trim(char *s)
{
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

/* key of an assignment line ("key = value"), or 0 */
static int line_key(const char *line, char *key, size_t n)
{
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s", line);
    char *l = trim(tmp);
    if (!*l || *l == '#' || *l == ';' || *l == '[') return 0;
    char *eq = strchr(l, '=');
    if (!eq) return 0;
    *eq = 0;
    snprintf(key, n, "%s", trim(l));
    return 1;
}

static void read_ini(const char *path, char vals[][1024])
{
    for (int i = 0; i < NF; i++) snprintf(vals[i], 1024, "%s", F[i].def);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[1100], key[64];
    while (fgets(line, sizeof line, f)) {
        if (!line_key(line, key, sizeof key)) continue;
        char *v = trim(strchr(line, '=') + 1);
        for (int i = 0; i < NF; i++)
            if (!_stricmp(key, F[i].key)) snprintf(vals[i], 1024, "%s", v);
    }
    fclose(f);
}

/* Rewrite the assignments of our keys in place, keeping comments, order and
 * any other setting; append keys the file doesn't have yet. A new file starts
 * from the example (so it has every comment). Written to a temporary file and
 * then swapped in, so a failure never leaves half a file. */
static int write_ini(char vals[][1024])
{
    const char *src = GetFileAttributesA(g_o.ini_path) != INVALID_FILE_ATTRIBUTES ? g_o.ini_path : g_o.example_path;
    char tmp[MAX_PATH + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", g_o.ini_path);
    FILE *out = fopen(tmp, "w");
    if (!out) return -1;
    int done[NF] = { 0 };
    FILE *in = src ? fopen(src, "r") : NULL;
    if (in) {
        char line[1100], key[64];
        while (fgets(line, sizeof line, in)) {
            int i = -1;
            if (line_key(line, key, sizeof key))
                for (int k = 0; k < NF; k++) if (!_stricmp(key, F[k].key)) i = k;
            if (i < 0) { fputs(line, out); if (!strchr(line, '\n')) fputc('\n', out); continue; }
            fprintf(out, "%s = %s\n", F[i].key, vals[i]);
            done[i] = 1;
        }
        fclose(in);
    } else {
        fputs("# pvsapp configuration, written by the Settings window.\n"
              "# Every setting is described in pvsapp.ini.example and docs/APP.md.\n", out);
    }
    int header = 0;
    for (int i = 0; i < NF; i++) {
        if (done[i]) continue;
        if (!header++) fputs("\n# added by the Settings window\n", out);
        fprintf(out, "%s = %s\n", F[i].key, vals[i]);
    }
    if (fclose(out)) { DeleteFileA(tmp); return -1; }
    if (!MoveFileExA(tmp, g_o.ini_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { DeleteFileA(tmp); return -1; }
    return 0;
}

/* "- 12 34 - / 21 43 65 87" <-> one row per line */
static void layout_to_lines(const char *v, char *out, size_t n)
{
    size_t o = 0;
    for (const char *p = v; *p && o + 3 < n; p++) {
        if (*p == '/') {
            while (o && out[o - 1] == ' ') o--;
            out[o++] = '\r'; out[o++] = '\n';
            while (p[1] == ' ') p++;
        } else out[o++] = *p;
    }
    out[o] = 0;
}

static void lines_to_layout(const char *v, char *out, size_t n)
{
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", v);
    out[0] = 0;
    for (char *row = strtok(buf, "\r\n"); row; row = strtok(NULL, "\r\n")) {
        char clean[1024] = "";
        size_t c = 0;
        for (char *t = row; *t && c + 2 < sizeof clean; t++) {   /* collapse spaces/commas */
            if (*t == ' ' || *t == '\t' || *t == ',' || *t == '/') { if (c && clean[c - 1] != ' ') clean[c++] = ' '; }
            else clean[c++] = *t;
        }
        while (c && clean[c - 1] == ' ') c--;
        clean[c] = 0;
        if (!c) continue;
        size_t l = strlen(out);
        snprintf(out + l, n - l, "%s%s", l ? " / " : "", clean);
    }
}

/* ------------------------------------------------------------------ */
/* finding and testing the PVS (worker threads)                       */
/* ------------------------------------------------------------------ */
typedef struct {
    int  find;               /* search the network first */
    char host[128], user[64], password[64];
    /* results */
    int  ok;                 /* 1 = logged in */
    char found[128];         /* address found by the search */
    char msg[600];
} check_job;

/* Try one address: is it a PVS (serial readable without login)? Can we log in? */
static int check_pvs(const char *host, const char *user, const char *password, char *msg, size_t n)
{
    pvs_t *p = pvs_new(host, user[0] ? user : NULL, NULL);
    if (!p) { snprintf(msg, n, "Out of memory."); return 0; }
    int ok = 0;
    if (pvs_discover(p)) {
        snprintf(msg, n, "No PVS answered at %s. Check the address, and that this computer is on "
                 "the same network as the PVS.\n(%s)", host, pvs_last_error());
    } else {
        const char *sn = pvs_serial_number(p);
        char pw[64];
        size_t sl = sn ? strlen(sn) : 0;
        if (password[0]) snprintf(pw, sizeof pw, "%s", password);
        else snprintf(pw, sizeof pw, "%s", sl >= 5 ? sn + sl - 5 : "");
        if (pvs_setup(p, pw)) {
            snprintf(msg, n, "Found the PVS at %s (serial ending %s), but the login failed. "
                     "Check the password: the last 5 characters of the serial number.\n(%s)",
                     host, sl >= 5 ? sn + sl - 5 : "?", pvs_last_error());
        } else {
            int panels = 0;
            pvs_device_list l = { 0 };
            if (!pvs_get_device_list(p, &l)) {
                for (size_t i = 0; i < l.count; i++) if (!strcmp(l.items[i].device_type, "Inverter")) panels++;
                pvs_device_list_free(&l);
            }
            if (panels) snprintf(msg, n, "Connected to the PVS at %s (serial ending %s). %d panels are registered.",
                                 host, sl >= 5 ? sn + sl - 5 : "?", panels);
            else snprintf(msg, n, "Connected to the PVS at %s (serial ending %s).", host, sl >= 5 ? sn + sl - 5 : "?");
            ok = 1;
        }
    }
    pvs_free(p);
    return ok;
}

typedef struct { char host[32]; int is_pvs; } probe;

static DWORD WINAPI probe_thread(LPVOID a)
{
    probe *p = a;
    pvs_t *x = pvs_new(p->host, NULL, NULL);
    if (x) {
        if (!pvs_discover(x) && pvs_serial_number(x) && *pvs_serial_number(x)) p->is_pvs = 1;
        pvs_free(x);
    }
    return 0;
}

/* addresses answering on TCP 443 among `addrs` (host byte order), 64 at a time */
static int scan_443(const unsigned long *addrs, int n, unsigned long *open, int max_open)
{
    int found = 0;
    for (int b = 0; b < n; b += FD_SETSIZE) {
        int m = n - b < FD_SETSIZE ? n - b : FD_SETSIZE;
        SOCKET s[FD_SETSIZE];
        for (int i = 0; i < m; i++) {
            s[i] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s[i] == INVALID_SOCKET) continue;
            u_long nb = 1;
            ioctlsocket(s[i], FIONBIO, &nb);
            struct sockaddr_in sa = { 0 };
            sa.sin_family = AF_INET;
            sa.sin_port = htons(443);
            sa.sin_addr.s_addr = htonl(addrs[b + i]);
            connect(s[i], (struct sockaddr *)&sa, sizeof sa);
        }
        DWORD deadline = GetTickCount() + 900;
        for (;;) {
            fd_set wr, ex;
            FD_ZERO(&wr); FD_ZERO(&ex);
            int pending = 0;
            for (int i = 0; i < m; i++) if (s[i] != INVALID_SOCKET) { FD_SET(s[i], &wr); FD_SET(s[i], &ex); pending++; }
            long left = (long)(deadline - GetTickCount());
            if (!pending || left <= 0) break;
            struct timeval tv = { left / 1000, (left % 1000) * 1000 };
            if (select(0, NULL, &wr, &ex, &tv) <= 0) break;
            for (int i = 0; i < m; i++) {
                if (s[i] == INVALID_SOCKET) continue;
                if (FD_ISSET(s[i], &wr) && found < max_open) open[found++] = addrs[b + i];
                if (FD_ISSET(s[i], &wr) || FD_ISSET(s[i], &ex)) { closesocket(s[i]); s[i] = INVALID_SOCKET; }
            }
        }
        for (int i = 0; i < m; i++) if (s[i] != INVALID_SOCKET) closesocket(s[i]);
    }
    return found;
}

/* Search the local networks (each adapter's /24) for a PVS. */
static int find_pvs(char *found, size_t n, char *msg, size_t mn)
{
    static unsigned long addrs[4 * 254 + 1], open[64];
    int na = 0, subnets = 0;
    ULONG len = 32768;
    IP_ADAPTER_ADDRESSES *aa = malloc(len);
    if (aa && GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                   NULL, aa, &len) == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES *a = aa; a && subnets < 4; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u && subnets < 4; u = u->Next) {
                unsigned long ip = ntohl(((struct sockaddr_in *)u->Address.lpSockaddr)->sin_addr.s_addr);
                int priv = (ip >> 24) == 10 || (ip >> 20) == 0xAC1 || (ip >> 16) == 0xC0A8;  /* 10/8 172.16/12 192.168/16 */
                if (!priv) continue;
                unsigned long base = ip & 0xFFFFFF00UL;
                subnets++;
                for (unsigned long h = 1; h < 255; h++) if ((base | h) != ip) addrs[na++] = base | h;
            }
        }
    }
    free(aa);
    addrs[na++] = 0xAC1B9901UL;     /* 172.27.153.1: the PVS's own port, for a PC cabled to it */
    int no = scan_443(addrs, na, open, 64);
    if (!no) {
        snprintf(msg, mn, "No PVS found on this computer's network. Make sure this computer is on the "
                 "same network as the PVS, or type its address (your router's list of connected "
                 "devices shows it).");
        return 0;
    }
    probe *pr = calloc(no, sizeof *pr);
    HANDLE th[64];
    int nt = 0;
    for (int i = 0; i < no; i++) {
        struct in_addr ia;
        ia.s_addr = htonl(open[i]);
        snprintf(pr[i].host, sizeof pr[i].host, "%s", inet_ntoa(ia));
        HANDLE t = CreateThread(NULL, 0, probe_thread, &pr[i], 0, NULL);
        if (t) th[nt++] = t;
    }
    /* devices that hang are given up on; their threads finish on their own
     * (pr is then leaked on purpose: they still write to it) */
    DWORD r = WaitForMultipleObjects(nt, th, TRUE, 20000);
    int pvs = 0;
    for (int i = 0; i < no; i++) {
        if (!pr[i].is_pvs) continue;
        if (!pvs++) snprintf(found, n, "%s", pr[i].host);
    }
    for (int i = 0; i < nt; i++) CloseHandle(th[i]);
    if (r != WAIT_TIMEOUT) free(pr);
    if (!pvs) snprintf(msg, mn, "No PVS found among the %d devices on this computer's network. Type its "
                       "address instead (your router's list of connected devices shows it).", no);
    return pvs;
}

static DWORD WINAPI check_thread(LPVOID a)
{
    check_job *j = a;
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    if (j->find) {
        if (find_pvs(j->found, sizeof j->found, j->msg, sizeof j->msg)) {
            snprintf(j->host, sizeof j->host, "%s", j->found);
            j->ok = check_pvs(j->host, j->user, j->password, j->msg, sizeof j->msg);
        }
    } else {
        j->ok = check_pvs(j->host, j->user, j->password, j->msg, sizeof j->msg);
    }
    WSACleanup();
    if (!g_w || !PostMessageA(g_w, WM_CHECK_DONE, 0, (LPARAM)j)) free(j);
    return 0;
}

/* Windows Firewall (firewall.c), on worker threads: the fix waits for Windows' prompt */
static DWORD WINAPI fw_check_thread(LPVOID a)
{
    HWND w = a;
    fw_status *s = calloc(1, sizeof *s);
    if (s) fw_check(s);
    if (!s || !PostMessageA(w, WM_FW_CHECKED, 0, (LPARAM)s)) free(s);
    return 0;
}

static DWORD WINAPI fw_fix_thread(LPVOID a)
{
    HWND w = a;
    char *msg = calloc(1, 400);
    int r = msg ? fw_request_fix(w, msg, 400) : -1;
    if (!msg || !PostMessageA(w, WM_FW_FIXED, (WPARAM)r, (LPARAM)msg)) free(msg);
    return 0;
}

static void fw_start(int fix)
{
    if (g_fw_busy || !g_w) return;
    HANDLE t = CreateThread(NULL, 0, fix ? fw_fix_thread : fw_check_thread, g_w, 0, NULL);
    if (!t) return;
    CloseHandle(t);
    g_fw_busy = 1;
    EnableWindow(g_btn_fw, FALSE);
    if (fix) { g_fw_kind = 0; SetWindowTextA(g_fw_status, "Windows is asking for permission: click Yes in its prompt."); InvalidateRect(g_fw_status, NULL, TRUE); }
}

static void fw_show(const fw_status *s)
{
    char m[600], name[140];
    if (s->network[0]) {                                  /* UTF-8 name -> this window's ANSI text */
        WCHAR wn[128];
        MultiByteToWideChar(CP_UTF8, 0, s->network, -1, wn, 128);
        char an[128];
        WideCharToMultiByte(CP_ACP, 0, wn, -1, an, sizeof an, "?", NULL);
        snprintf(name, sizeof name, "\"%s\"", an);
    } else snprintf(name, sizeof name, "your home network");
    int fix = 0;
    if (!s->checked) snprintf(m, sizeof m, "%s", s->error[0] ? s->error : "Windows Firewall could not be checked.");
    else if (s->ok) snprintf(m, sizeof m, "Windows Firewall lets phones reach pvsapp on %s.", name);
    else if (s->profile == 4) {
        fix = 1;
        snprintf(m, sizeof m, "Windows treats %s as a Public network, so its firewall keeps phones out of pvsapp. "
                 "The button asks Windows for permission once, marks %s as a Private (home) network and "
                 "lets pvsapp in on home networks only.", name, name);
    } else {
        fix = 1;
        snprintf(m, sizeof m, "Windows Firewall %s, so it keeps phones out. The button asks Windows for permission once "
                 "and lets pvsapp in on home networks only.", s->blocked ? "has a rule blocking pvsapp" : "has no rule letting pvsapp in");
    }
    g_fw_kind = !s->checked ? 0 : s->ok ? 1 : 2;
    SetWindowTextA(g_fw_status, m);
    InvalidateRect(g_fw_status, NULL, TRUE);
    EnableWindow(g_btn_fw, fix);
}

/* ------------------------------------------------------------------ */
/* window                                                             */
/* ------------------------------------------------------------------ */
static HWND add(const char *cls, const char *text, DWORD style, int x, int y, int w, int h, int id, int page, HFONT f)
{
    HWND c = CreateWindowExA(!strcmp(cls, "EDIT") ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | style,
                             S(x), S(y), S(w), S(h), g_w, (HMENU)(INT_PTR)id, GetModuleHandleA(NULL), NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)(f ? f : g_font), TRUE);
    if (g_nctl < (int)(sizeof g_ctl / sizeof g_ctl[0])) { g_ctl[g_nctl].h = c; g_ctl[g_nctl].page = page; g_nctl++; }
    return c;
}

static void show_page(int page)
{
    for (int i = 0; i < g_nctl; i++)
        if (g_ctl[i].page >= 0) ShowWindow(g_ctl[i].h, g_ctl[i].page == page ? SW_SHOW : SW_HIDE);
}

static void set_status(int kind, const char *msg)
{
    g_status_kind = kind;
    SetWindowTextA(g_status, msg);
    InvalidateRect(g_status, NULL, TRUE);
}

static void set_busy(int busy)
{
    g_busy = busy;
    EnableWindow(g_btn_find, !busy);
    EnableWindow(g_btn_test, !busy);
    EnableWindow(g_btn_save, !busy);
}

static field *fld(const char *key)
{
    for (int i = 0; i < NF; i++) if (!strcmp(F[i].key, key)) return &F[i];
    return NULL;
}

static void get_text(HWND h, char *buf, size_t n)
{
    GetWindowTextA(h, buf, (int)n);
    char *t = trim(buf);
    memmove(buf, t, strlen(t) + 1);
}

static void start_check(int find)
{
    check_job *j = calloc(1, sizeof *j);
    if (!j) return;
    j->find = find;
    get_text(fld("host")->edit, j->host, sizeof j->host);
    get_text(fld("user")->edit, j->user, sizeof j->user);
    get_text(fld("password")->edit, j->password, sizeof j->password);
    if (!find && !j->host[0]) {
        free(j);
        set_status(2, "Enter the PVS address first, or click Find automatically.");
        SetFocus(fld("host")->edit);
        return;
    }
    set_busy(1);
    set_status(0, find ? "Searching your network for the PVS... This takes a few seconds."
                       : "Connecting to the PVS...");
    HANDLE t = CreateThread(NULL, 0, check_thread, j, 0, NULL);
    if (t) CloseHandle(t);
    else { free(j); set_busy(0); set_status(2, "Could not start the check."); }
}

static void save(void)
{
    char vals[NF][1024];
    for (int i = 0; i < NF; i++) {
        field *f = &F[i];
        if (f->kind == K_AWAY) {
            snprintf(vals[i], 1024, "%s", IsDlgButtonChecked(g_w, ID_AWAY) == BST_CHECKED ? "1" : "0");
            continue;
        }
        if (f->kind == K_BIND) {
            int on = IsDlgButtonChecked(g_w, ID_BIND) == BST_CHECKED;
            if (IsDlgButtonChecked(g_w, ID_AWAY) == BST_CHECKED) on = 1;   /* pairing a phone needs it */
            snprintf(vals[i], 1024, "%s", on ? "0.0.0.0" : !strcmp(g_bind_orig, "0.0.0.0") || !g_bind_orig[0] ? "127.0.0.1" : g_bind_orig);
            continue;
        }
        char buf[1024];
        get_text(f->edit, buf, sizeof buf);
        if (f->kind == K_LAYOUT) lines_to_layout(buf, vals[i], 1024);
        else snprintf(vals[i], 1024, "%s", buf);
        if (f->kind == K_NUM && !vals[i][0]) snprintf(vals[i], 1024, "%s", f->def);
    }
    if (!vals[0][0]) {
        TabCtrl_SetCurSel(g_tabs, P_PVS);
        show_page(P_PVS);
        set_status(2, "Enter the PVS address (or click Find automatically) before saving.");
        SetFocus(F[0].edit);
        return;
    }
    int port = atoi(vals[4]);
    if (port < 1 || port > 65535) {
        TabCtrl_SetCurSel(g_tabs, P_DASH);
        show_page(P_DASH);
        MessageBoxA(g_w, "The dashboard port must be a number from 1 to 65535.", "Settings", MB_OK | MB_ICONWARNING);
        SetFocus(F[4].edit);
        return;
    }
    if (write_ini(vals)) {
        char m[MAX_PATH + 120];
        snprintf(m, sizeof m, "Could not write the settings file:\n%s\n\nIs the folder read-only?", g_o.ini_path);
        MessageBoxA(g_w, m, "Settings", MB_OK | MB_ICONERROR);
        return;
    }
    DestroyWindow(g_w);
    if (g_o.on_saved) g_o.on_saved();
}

static void build(HWND w, const char *note)
{
    g_w = w;
    g_nctl = 0;
    char vals[NF][1024];
    read_ini(g_o.ini_path, vals);
    snprintf(g_bind_orig, sizeof g_bind_orig, "%s", vals[5]);

    int y0 = 12;
    if (note && *note) {
        add("STATIC", note, WS_VISIBLE, 20, 14, 520, 40, ID_HINT + 99, -1, g_font_bold);
        y0 = 58;
    }
    const int x0 = 40, fx = 196, fw = 324;
    int page_y[N_PAGES];
    for (int p = 0; p < N_PAGES; p++) page_y[p] = y0 + 44;

    for (int i = 0; i < NF; i++) {
        field *f = &F[i];
        int y = page_y[f->page];
        if (f->kind == K_AWAY) {
            add("BUTTON", "Let the Solar phone app reach this computer when I'm away from home",
                WS_TABSTOP | BS_AUTOCHECKBOX | (settings_remote_built ? 0 : WS_DISABLED), x0, y, 480, 24, ID_AWAY, f->page, NULL);
            CheckDlgButton(w, ID_AWAY, settings_remote_built && atoi(vals[i]) ? BST_CHECKED : BST_UNCHECKED);
            y += 28;
            add("STATIC", settings_remote_built ? f->hint
                : "This copy of pvsapp was built without remote access (building it needs Go).",
                0, x0 + 20, y, 460, 100, ID_HINT + i, f->page, NULL);
            y += 112;
            /* Windows Firewall: read when the window opens, fixed with one Windows prompt */
            add("STATIC", "Windows Firewall", 0, x0, y, 460, 20, -1, f->page, g_font_bold);
            y += 24;
            g_fw_status = add("STATIC", "Checking whether Windows Firewall lets phones in...", 0, x0, y, 460, 70, ID_FWSTATUS, f->page, NULL);
            y += 76;
            g_btn_fw = add("BUTTON", "Allow through Windows Firewall", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, x0, y, 230, 30, ID_FWFIX, f->page, NULL);
            page_y[f->page] = y + 40;
            continue;
        }
        if (f->kind == K_BIND) {
            add("BUTTON", "Let phones and other computers on my network open the dashboard",
                WS_TABSTOP | BS_AUTOCHECKBOX, x0, y, 480, 24, ID_BIND, f->page, NULL);
            CheckDlgButton(w, ID_BIND, !strcmp(vals[i], "0.0.0.0") ? BST_CHECKED : BST_UNCHECKED);
            y += 28;
            add("STATIC", f->hint, 0, x0 + 20, y, 460, 40, ID_HINT + i, f->page, NULL);
            page_y[f->page] = y + 48;
            continue;
        }
        add("STATIC", f->label, 0, x0, y + 4, fx - x0 - 8, 20, -1, f->page, NULL);
        if (f->kind == K_LAYOUT) {
            char lines[1200];
            layout_to_lines(vals[i], lines, sizeof lines);
            f->edit = add("EDIT", lines, WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                          fx, y, f->width, 104, 1000 + i, f->page, g_font_mono);
            /* a small example beside the box: 2 + 4 + 4 panels, gaps at the top corners */
            add("STATIC", "Example:", 0, fx + f->width + 16, y + 2, 130, 18, ID_HINT + 60, f->page, NULL);
            add("STATIC", "- 12 34 -\n21 43 65 87\n18 29 30 47", 0, fx + f->width + 16, y + 22, 130, 56,
                ID_HINT + 61, f->page, g_font_mono);
            y += 110;
        } else {
            f->edit = add("EDIT", vals[i], WS_TABSTOP | ES_AUTOHSCROLL | (f->kind == K_NUM ? ES_NUMBER : 0),
                          fx, y, f->width, 26, 1000 + i, f->page, NULL);
            SendMessageA(f->edit, EM_SETLIMITTEXT, f->kind == K_NUM ? 6 : 1000, 0);
            y += 32;
        }
        if (!strcmp(f->key, "host"))
            g_btn_find = add("BUTTON", "Find automatically", WS_TABSTOP | BS_PUSHBUTTON, fx + f->width + 10, y - 33, 144, 28, ID_FIND, f->page, NULL);
        if (f->hint) {
            int lines = (int)strlen(f->hint) / 52 + 1;
            add("STATIC", f->hint, 0, fx, y, fw, 17 * lines, ID_HINT + i, f->page, NULL);
            y += 17 * lines + 10;
        } else y += 2;
        page_y[f->page] = y;
    }
    /* Your PVS: Test connection and the result */
    int y = page_y[P_PVS] + 2;
    g_btn_test = add("BUTTON", "Test connection", WS_TABSTOP | BS_PUSHBUTTON, fx, y, 144, 30, ID_TEST, P_PVS, NULL);
    g_status = add("STATIC", "", 0, fx, y + 40, fw, 120, ID_STATUS, P_PVS, NULL);

    int tab_h = 0;
    for (int p = 0; p < N_PAGES; p++) if (page_y[p] - y0 > tab_h) tab_h = page_y[p] - y0;
    if (y + 160 - y0 > tab_h) tab_h = y + 160 - y0;

    /* the tab control goes behind the page controls */
    g_tabs = CreateWindowExA(0, WC_TABCONTROLA, "", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP,
                             S(20), S(y0), S(520), S(tab_h), w, (HMENU)(INT_PTR)ID_TABS, GetModuleHandleA(NULL), NULL);
    SendMessageA(g_tabs, WM_SETFONT, (WPARAM)g_font, TRUE);
    const char *names[N_PAGES] = { "Your PVS", "Panels", "Dashboard", "Away from home", "Advanced" };
    for (int p = 0; p < N_PAGES; p++) {
        TCITEMA it = { TCIF_TEXT, 0, 0, (char *)names[p], 0, 0, 0 };
        TabCtrl_InsertItem(g_tabs, p, &it);
    }
    /* only the row of tabs is shown; the pages sit on the window's plain background */
    RECT ir, lr;
    TabCtrl_GetItemRect(g_tabs, 0, &ir);
    TabCtrl_GetItemRect(g_tabs, N_PAGES - 1, &lr);
    SetWindowPos(g_tabs, HWND_BOTTOM, 0, 0, lr.right + 2, ir.bottom + 1, SWP_NOMOVE);

    int by = y0 + tab_h + 14;
    g_footer_y = S(by - 14);
    g_btn_save = add("BUTTON", "Save and restart", WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 300, by, 140, 32, ID_SAVE, -1, NULL);
    add("BUTTON", "Cancel", WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 448, by, 92, 32, ID_CANCEL, -1, NULL);

    RECT r = { 0, 0, S(560), S(by + 32 + 18) };
    AdjustWindowRectEx(&r, GetWindowLongA(w, GWL_STYLE), FALSE, GetWindowLongA(w, GWL_EXSTYLE));
    SetWindowPos(w, NULL, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
    show_page(P_PVS);
    g_fw_busy = 0;
    fw_start(0);
    if (!vals[0][0]) set_status(0, "Tip: click Find automatically. The password can usually stay empty.");
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_NOTIFY:
        if (((NMHDR *)lp)->idFrom == ID_TABS && ((NMHDR *)lp)->code == TCN_SELCHANGE)
            show_page(TabCtrl_GetCurSel(g_tabs));
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_FIND: if (!g_busy) start_check(1); break;
        case ID_FWFIX: fw_start(1); break;
        case ID_AWAY:                 /* pairing a phone needs the dashboard on the network */
            if (IsDlgButtonChecked(h, ID_AWAY) == BST_CHECKED) CheckDlgButton(h, ID_BIND, BST_CHECKED);
            break;
        case ID_TEST: if (!g_busy) start_check(0); break;
        case ID_SAVE: case IDOK: if (!g_busy) save(); break;
        case ID_CANCEL: case IDCANCEL: DestroyWindow(h); break;
        }
        return 0;
    case WM_CHECK_DONE: {
        check_job *j = (check_job *)lp;
        if (j->found[0]) SetWindowTextA(fld("host")->edit, j->found);
        if (j->ok) {                  /* found it: now is the moment to make the address stick */
            char m[sizeof j->msg + 200];
            snprintf(m, sizeof m, "%s\n\nIn your router, reserve this address for the PVS, and one for this "
                     "computer (\"DHCP reservation\"), so they never change.", j->msg);
            set_status(1, m);
        } else set_status(2, j->msg);
        if (j->ok) SetFocus(g_btn_save);
        free(j);
        set_busy(0);
        return 0;
    }
    case WM_FW_CHECKED: {
        fw_status *s = (fw_status *)lp;
        g_fw_busy = 0;
        fw_show(s);
        free(s);
        return 0;
    }
    case WM_FW_FIXED: {
        char *msg = (char *)lp;
        g_fw_busy = 0;
        if ((int)wp != 0) {           /* declined or failed: say so, offer the button again */
            g_fw_kind = 2;
            SetWindowTextA(g_fw_status, msg);
            InvalidateRect(g_fw_status, NULL, TRUE);
            EnableWindow(g_btn_fw, TRUE);
        } else fw_start(0);           /* done: show the new state */
        free(msg);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        HWND c = (HWND)lp;
        int id = GetDlgCtrlID(c);
        SetBkMode(dc, TRANSPARENT);
        if (id == ID_FWSTATUS) SetTextColor(dc, g_fw_kind == 1 ? RGB(22, 128, 58) : g_fw_kind == 2 ? RGB(190, 60, 20) : RGB(90, 89, 84));
        else if (id == ID_STATUS) SetTextColor(dc, g_status_kind == 1 ? RGB(22, 128, 58) : g_status_kind == 2 ? RGB(190, 60, 20) : RGB(90, 89, 84));
        else if (id == ID_HINT + 99) SetTextColor(dc, RGB(196, 92, 14));
        else if (id >= ID_HINT) SetTextColor(dc, RGB(110, 109, 104));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    case WM_CTLCOLORBTN:              /* buttons in the footer */
        return (LRESULT)g_br_footer;
    case WM_PAINT: {                  /* footer band behind Save / Cancel */
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        r.top = g_footer_y;
        FillRect(dc, &r, g_br_footer);
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(228, 226, 221)), op = SelectObject(dc, pen);
        MoveToEx(dc, 0, r.top, NULL);
        LineTo(dc, r.right, r.top);
        SelectObject(dc, op);
        DeleteObject(pen);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        g_w = NULL;                   /* a running check frees its own job */
        g_busy = 0;
        return 0;
    }
    return DefWindowProcA(h, msg, wp, lp);
}

void settings_show(HWND owner, const char *note)
{
    if (g_w) { ShowWindow(g_w, SW_SHOW); SetForegroundWindow(g_w); return; }
    g_owner = owner;
    HINSTANCE hi = GetModuleHandleA(NULL);
    static int registered;
    if (!registered++) {
        HDC dc = GetDC(NULL);
        g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
        ReleaseDC(NULL, dc);
        g_font = CreateFontA(-MulDiv(9, g_dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
        g_font_bold = CreateFontA(-MulDiv(9, g_dpi, 72), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
        g_br_footer = CreateSolidBrush(RGB(246, 245, 242));
        g_font_mono = CreateFontA(-MulDiv(10, g_dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Consolas");
        WNDCLASSEXA wc = { sizeof wc, 0, wndproc, 0, 0, hi, (HICON)SendMessageA(owner, WM_GETICON, ICON_BIG, 0),
                           LoadCursor(NULL, IDC_ARROW), (HBRUSH)(COLOR_WINDOW + 1), NULL, SETTINGS_CLASS, NULL };
        RegisterClassExA(&wc);
    }
    RECT orc;
    GetWindowRect(owner, &orc);
    HWND w = CreateWindowExA(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, SETTINGS_CLASS, "Settings",
                             WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN,
                             orc.left + S(30), orc.top + S(30), S(560), S(500), owner, NULL, hi, NULL);
    if (!w) return;
    build(w, note);
    if (note && strstr(note, "Dashboard tab")) {     /* port problem: open on that tab */
        TabCtrl_SetCurSel(g_tabs, P_DASH);
        show_page(P_DASH);
    }
    ShowWindow(w, SW_SHOW);
    SetForegroundWindow(w);
    SetFocus(F[0].edit);
}

int settings_dialog_message(MSG *m)
{
    return g_w && IsDialogMessageA(g_w, m);
}
