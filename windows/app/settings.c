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
#include <commdlg.h>
#include <shlobj.h>

#define SETTINGS_CLASS "pvsapp_settings"
#define WM_CHECK_DONE  (WM_APP + 20)   /* lParam = malloc'd check_result */

#define WM_FW_CHECKED  (WM_APP + 21)   /* lParam = malloc'd fw_status */
#define WM_FW_FIXED    (WM_APP + 22)   /* wParam = result, lParam = malloc'd message */

enum { ID_TABS = 200, ID_FIND, ID_TEST, ID_SAVE, ID_CANCEL, ID_BIND, ID_STATUS, ID_AWAY, ID_FWSTATUS, ID_FWFIX, ID_STARTUP,
       ID_IMPORT, ID_IMPSTATUS, ID_BROWSE, ID_PRICEMODE, ID_PRICELIST, ID_HINT = 300 };
enum { P_PVS, P_PANELS, P_DASH, P_AWAY, P_HIST, P_PRICE, P_ADV, N_PAGES };
enum { K_TEXT, K_NUM, K_LAYOUT, K_BIND, K_AWAY, K_START, K_HIST, K_ADMIN, K_CHECK, K_PRICE };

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
      "shows them) and - for an empty spot. Or the path of a panel layout file (.csv with "
      "serial_number, x, y, rotation) to draw the roof as it is. Leave empty for a simple grid.", K_LAYOUT, P_PANELS, 170, 0 },
    { "panel_groups", "", "Roof faces",
      "Optional: panels facing different ways (east and south, say) are compared only with their own "
      "face. pvsapp works the faces out by itself; to set them, type each face's name, a colon and "
      "its panels (last digits), faces separated by ; - for example East: 12 34 56; South: 78 90 11", K_TEXT, P_PANELS, 330, 0 },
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
    { "history_dir", "", "Folder",
      "Optional. Every .csv file in this folder is imported again each time pvsapp starts, "
      "so a file you add or change there is picked up.", K_HIST, P_HIST, 250, 0 },
    /* last, so the fields above keep their positions (save() uses some by index) */
    { "remote_access", "0", NULL,
      "pvsapp asks your router to forward one UDP port to it and answers there only "
      "to phones you paired, through an encrypted WireGuard tunnel. Pair a phone on the "
      "dashboard (System tab > Away from home > Add a phone) while it is on your home Wi-Fi. "
      "This also lets phones on your network open the dashboard, which pairing needs. The "
      "router's forward points at this computer's address: reserve it in the router first.", K_AWAY, P_AWAY, 0, 0 },
    /* the History tab, below the folder: changes to the history from the dashboard */
    { "admin_password", "", "Password",
      "The dashboard asks for this password to add or remove history files, to save electricity "
      "prices, and to add or remove phones, so guests on your Wi-Fi can't. Empty: adding history "
      "and saving prices there are off, and anyone who can open the dashboard can add a phone. Import files... above always works.", K_ADMIN, P_HIST, 200, 0 },
    /* a checkbox (K_CHECK: label = its text, value "1" / "0"), on the Dashboard tab */
    { "show_everything", "0", "Show everything, even what my PVS doesn't measure",
      "Without this, pvsapp leaves out what your PVS can't measure: home use and the grid when "
      "it has no consumption meter (current clamps), the panel pages when it has no per-panel "
      "data. Solar comes from the panels added up when the production meter reads nothing. A phone "
      "paired for away from home can switch this too (the app's Settings).", K_CHECK, P_DASH, 0, 0 },
    /* the Electricity tab: off / average / a price per kWh / list, and the price list's file */
    { "electricity_price", "off", NULL,
      "The dashboard and the phone app then show what your solar is worth in dollars. The U.S. "
      "average is each year's official average for homes, built into pvsapp. A phone paired for away "
      "from home can switch this too (the app's Settings).", K_PRICE, P_PRICE, 90, 0 },
    /* a checkbox in the footer, on every tab; "" = not chosen yet (asked once) */
    { "start_with_windows", "", NULL, NULL, K_START, -1, 0, 0 },
};
#define NF ((int)(sizeof F / sizeof F[0]))

static settings_opts g_o;
static HWND g_w, g_owner, g_tabs, g_status, g_btn_find, g_btn_test, g_btn_save, g_fw_status, g_btn_fw;
static int g_fw_kind, g_fw_busy;               /* colour of the firewall line; a check or fix is running */
static int g_imp_kind;                         /* colour of the import result line */
static HWND g_imp_status;
static HWND g_price_mode, g_price_list;         /* the Electricity tab */
static char *g_price_orig;                     /* the price list as read, to write it only when changed */
static HFONT g_font, g_font_bold, g_font_mono;
static int g_dpi = 96, g_busy, g_status_kind;     /* 0 neutral, 1 good, 2 problem */
static char g_bind_orig[64], g_start_orig[8];   /* as read; g_start_orig "" = never chosen */
static int g_footer_y, g_start_touched;          /* the user clicked Start with Windows */
static HBRUSH g_br_footer;
static struct { HWND h; int page; } g_ctl[128];
static int g_nctl;

#define S(x) MulDiv((x), g_dpi, 96)

void settings_init(const settings_opts *o) { g_o = *o; }

static field *fld(const char *key);
static void get_text(HWND h, char *buf, size_t n);
static void show_page(int page);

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

/* the price list: electricity_prices.txt next to pvsapp.ini (src/pvsapp_money.inc) */
static void price_path(char *out, size_t n)
{
    size_t k = strlen(g_o.ini_path);
    while (k && g_o.ini_path[k - 1] != '/' && g_o.ini_path[k - 1] != '\\') k--;
    snprintf(out, n, "%.*selectricity_prices.txt", (int)k, g_o.ini_path);
}

/* its text (or the list saved on the dashboard) with \r\n line ends, for the edit box;
 * malloc'd, "" when there is none */
static char *price_read(void)
{
    char path[MAX_PATH + 32];
    price_path(path, sizeof path);
    char *raw = calloc(1, 65537), *out = calloc(1, 131074), *now = settings_price_list_now();
    if (!raw || !out) { free(raw); free(now); return out; }
    FILE *f = now ? NULL : fopen(path, "rb");
    if (now) snprintf(raw, 65537, "%s", now);
    if (f) { raw[fread(raw, 1, 65536, f)] = 0; fclose(f); }
    free(now);
    char *o = out;
    for (const char *p = strncmp(raw, "\xEF\xBB\xBF", 3) ? raw : raw + 3; *p; p++) {
        if (*p == '\r') continue;
        if (*p == '\n') *o++ = '\r';
        *o++ = *p;
    }
    free(raw);
    return out;
}

/* written like pvsapp.ini: to a temporary file, then swapped in; an emptied box removes it */
static int price_write(const char *text)
{
    char path[MAX_PATH + 32], tmp[MAX_PATH + 40];
    price_path(path, sizeof path);
    if (!*text) return DeleteFileA(path) || GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    size_t n = strlen(text);
    int ok = fwrite(text, 1, n, f) == n;
    if (fclose(f)) ok = 0;
    if (ok && MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return 0;
    DeleteFileA(tmp);
    return -1;
}

/* only the chosen way's box can be typed in; the list stays readable */
static void price_enable(void)
{
    int mode = (int)SendMessageA(g_price_mode, CB_GETCURSEL, 0, 0);
    EnableWindow(fld("electricity_price")->edit, mode == 2);
    SendMessageA(g_price_list, EM_SETREADONLY, mode != 3, 0);
}

/* the Electricity tab's values: the setting into `val`, the list into *list (malloc'd).
 * 0 = fine; -1 = a mistake, shown to the user */
static int price_collect(char *val, size_t n, char **list)
{
    int mode = (int)SendMessageA(g_price_mode, CB_GETCURSEL, 0, 0);
    char one[64], err[256] = "", m[400];
    HWND at = fld("electricity_price")->edit;
    get_text(at, one, sizeof one);
    int len = GetWindowTextLengthA(g_price_list);
    *list = calloc(1, (size_t)len + 1);
    if (!*list) return -1;
    GetWindowTextA(g_price_list, *list, len + 1);
    if (strspn(*list, " \t\r\n") == strlen(*list)) (*list)[0] = 0;
    snprintf(val, n, "%s", mode == 1 ? "average" : mode == 2 ? one : mode == 3 ? "list" : "off");
    if (mode == 2) {
        if (!one[0]) snprintf(err, sizeof err, "type the price of one kWh in dollars, for example 0.17");
        else settings_price_check(one, err, sizeof err);
    } else if (mode == 3 && settings_price_list_check(*list, err, sizeof err)) at = g_price_list;
    if (!err[0]) return 0;
    TabCtrl_SetCurSel(g_tabs, P_PRICE);
    show_page(P_PRICE);
    snprintf(m, sizeof m, at == g_price_list ? "The price list has a mistake:\n\n%s" : "Electricity price:\n\n%s", err);
    MessageBoxA(g_w, m, "Settings", MB_OK | MB_ICONWARNING);
    SetFocus(at);
    free(*list);
    *list = NULL;
    return -1;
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
    {   /* the path of a layout file (SunStrong's panel map, src/pvsapp_map.inc): kept as typed */
        char *s = buf + strspn(buf, " \t\r\n\"");
        size_t l = strcspn(s, "\r\n");
        while (l && (s[l - 1] == ' ' || s[l - 1] == '\t' || s[l - 1] == '"')) l--;
        if (l > 4 && !_strnicmp(s + l - 4, ".csv", 4)) { snprintf(out, n, "%.*s", (int)l, s); return; }
    }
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

/* Search the local networks for a PVS (src/pvs_find.c). */
static int find_pvs(char *found, size_t n, char *msg, size_t mn)
{
    pvs_found f[8];
    int devices = 0;
    int pvs = pvs_find_on_network(f, 8, &devices);
    if (pvs) { snprintf(found, n, "%s", f[0].host); return pvs; }
    if (!devices)
        snprintf(msg, mn, "No PVS found on this computer's network. Make sure this computer is on the "
                 "same network as the PVS, or type its address (your router's list of connected "
                 "devices shows it).");
    else
        snprintf(msg, mn, "No PVS found among the %d devices on this computer's network. Type its "
                 "address instead (your router's list of connected devices shows it).", devices);
    return 0;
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

/* the height (in 96-dpi units, like add()'s) that `text` needs when wrapped at `w`: the hints
 * are sized to their text, so a longer text or another font never gets cut off */
static int text_h(const char *text, int w, HFONT f)
{
    HDC dc = GetDC(g_w);
    HGDIOBJ old = SelectObject(dc, f ? f : g_font);
    RECT r = { 0, 0, S(w), 0 };
    DrawTextA(dc, text, -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_EXPANDTABS);
    SelectObject(dc, old);
    ReleaseDC(g_w, dc);
    return MulDiv(r.bottom, 96, g_dpi) + 2;
}

/* a grey hint sized to its text; returns its height */
static int hint_at(const char *text, int x, int y, int w, int id, int page)
{
    int h = text_h(text, w, NULL);
    add("STATIC", text, 0, x, y, w, h, id, page, NULL);
    return h;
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

/* ------------------------------------------------------------------ */
/* Start with Windows: a value under HKCU\...\Run (no admin rights)    */
/* ------------------------------------------------------------------ */
#define RUN_KEY   "Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_VALUE "pvsapp"

/* case-insensitive "does `hay` contain `needle`" */
static int contains_i(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    if (!n) return 0;
    for (; *hay; hay++) if (!_strnicmp(hay, needle, n)) return 1;
    return 0;
}

void settings_apply_startup(const char *ini_path, const char *choice)
{
    if (!choice || (strcmp(choice, "1") && strcmp(choice, "0"))) return;
    char exe[MAX_PATH], ini[MAX_PATH], cmd[3 * MAX_PATH + 32];
    if (!GetModuleFileNameA(NULL, exe, sizeof exe)) return;
    if (!GetFullPathNameA(ini_path, sizeof ini, ini, NULL)) snprintf(ini, sizeof ini, "%s", ini_path);
    HKEY k;
    if (RegCreateKeyExA(HKEY_CURRENT_USER, RUN_KEY, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &k, NULL))
        return;
    if (!strcmp(choice, "1")) {
        snprintf(cmd, sizeof cmd, "\"%s\" --tray \"%s\"", exe, ini);
        char cur[sizeof cmd] = "";
        DWORD n = sizeof cur - 1, type = 0;
        if (RegQueryValueExA(k, RUN_VALUE, NULL, &type, (BYTE *)cur, &n) || strcmp(cur, cmd))
            RegSetValueExA(k, RUN_VALUE, 0, REG_SZ, (const BYTE *)cmd, (DWORD)strlen(cmd) + 1);
    } else {                          /* remove it, but only if it starts this copy */
        char cur[3 * MAX_PATH + 32] = "";
        DWORD n = sizeof cur - 1, type = 0;
        if (!RegQueryValueExA(k, RUN_VALUE, NULL, &type, (BYTE *)cur, &n) && contains_i(cur, exe))
            RegDeleteValueA(k, RUN_VALUE);
    }
    RegCloseKey(k);
}

static int ask_startup(HWND owner)
{
    return MessageBoxA(owner,
        "Start pvsapp automatically when you sign in to Windows?\n\n"
        "pvsapp collects your solar data only while it is running. With Yes, it starts in the "
        "tray every time you sign in, so no data is missed.\n\n"
        "You can change this at any time with the \"Start with Windows\" box at the bottom of "
        "Settings.",
        "pvsapp", MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND | (owner ? 0 : MB_TOPMOST)) == IDYES;
}

int settings_ask_startup(HWND owner)
{
    int yes = ask_startup(owner);
    char vals[NF][1024];
    read_ini(g_o.ini_path, vals);
    snprintf(vals[fld("start_with_windows") - F], 1024, "%s", yes ? "1" : "0");
    write_ini(vals);
    settings_apply_startup(g_o.ini_path, yes ? "1" : "0");
    return yes;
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
        if (f->kind == K_CHECK) {
            snprintf(vals[i], 1024, "%s", IsDlgButtonChecked(g_w, 1000 + i) == BST_CHECKED ? "1" : "0");
            continue;
        }
        if (f->kind == K_PRICE) continue;      /* below: it can have a mistake to show */
        if (f->kind == K_START) {     /* "" until the user chose: then asked below */
            snprintf(vals[i], 1024, "%s", g_start_touched || g_start_orig[0]
                     ? (IsDlgButtonChecked(g_w, ID_STARTUP) == BST_CHECKED ? "1" : "0") : "");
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
    int port = atoi(vals[fld("http_port") - F]);   /* by name: settings were added before it */
    if (port < 1 || port > 65535) {
        TabCtrl_SetCurSel(g_tabs, P_DASH);
        show_page(P_DASH);
        MessageBoxA(g_w, "The dashboard port must be a number from 1 to 65535.", "Settings", MB_OK | MB_ICONWARNING);
        SetFocus(fld("http_port")->edit);
        return;
    }
    char *list;
    if (price_collect(vals[fld("electricity_price") - F], 1024, &list)) return;
    int changed = strcmp(list, g_price_orig ? g_price_orig : "") != 0;
    if (changed && !price_write(list)) settings_price_list_saved();
    else if (changed) {
        free(list);
        MessageBoxA(g_w, "Could not write electricity_prices.txt next to pvsapp.ini.\n\nIs the folder read-only?",
                    "Settings", MB_OK | MB_ICONERROR);
        return;
    }
    free(list);
    field *st = fld("start_with_windows");
    char *start = vals[st - F];
    if (!start[0])                    /* never chosen (the first setup): ask now, once */
        snprintf(start, 1024, "%s", ask_startup(g_w) ? "1" : "0");
    if (write_ini(vals)) {
        char m[MAX_PATH + 120];
        snprintf(m, sizeof m, "Could not write the settings file:\n%s\n\nIs the folder read-only?", g_o.ini_path);
        MessageBoxA(g_w, m, "Settings", MB_OK | MB_ICONERROR);
        return;
    }
    settings_apply_startup(g_o.ini_path, start);
    DestroyWindow(g_w);
    if (g_o.on_saved) g_o.on_saved();
}

/* History tab: pick one or more CSV files and import them into the database right away */
static void import_files(void)
{
    static char buf[32768];
    buf[0] = 0;
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = g_w;
    ofn.lpstrFilter = "CSV files (*.csv, *.txt)\0*.csv;*.txt\0All files\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = sizeof buf;
    ofn.lpstrTitle = "Import monthly history";
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameA(&ofn)) return;
    /* one file: the full path; several: the folder, then each name, then an empty string */
    char dir[MAX_PATH];
    snprintf(dir, sizeof dir, "%s", buf);
    const char *name = buf + strlen(buf) + 1;
    int several = *name != 0, ok = 0, bad = 0;
    char out[1024] = "", path[2 * MAX_PATH], msg[300];
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    do {
        if (several) snprintf(path, sizeof path, "%s\\%s", dir, name);
        else snprintf(path, sizeof path, "%s", dir);
        const char *base = strrchr(path, '\\');
        base = base ? base + 1 : path;
        int r = settings_import_file(path, msg, sizeof msg);
        if (r == 0) ok++; else bad++;
        size_t l = strlen(out);
        if (l < sizeof out - 80)
            snprintf(out + l, sizeof out - l, "%s%s: %s", l ? "\n" : "", base, msg);
        if (several) name += strlen(name) + 1;
    } while (several && *name);
    SetCursor(old);
    g_imp_kind = bad ? 2 : 1;
    SetWindowTextA(g_imp_status, out);
    InvalidateRect(g_imp_status, NULL, TRUE);
    (void)ok;
}

static int CALLBACK browse_cb(HWND h, UINT msg, LPARAM lp, LPARAM data)
{
    (void)lp;
    if (msg == BFFM_INITIALIZED && data && *(const char *)data)
        SendMessageA(h, BFFM_SETSELECTIONA, TRUE, data);
    return 0;
}

static void browse_folder(void)
{
    field *f = fld("history_dir");
    char cur[MAX_PATH], path[MAX_PATH];
    get_text(f->edit, cur, sizeof cur);
    for (char *p = cur; *p; p++) if (*p == '/') *p = '\\';   /* the picker wants backslashes */
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    BROWSEINFOA bi;
    memset(&bi, 0, sizeof bi);
    bi.hwndOwner = g_w;
    bi.lpszTitle = "Folder with CSV files of monthly history";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    bi.lpfn = browse_cb;
    bi.lParam = (LPARAM)cur;
    PIDLIST_ABSOLUTE id = SHBrowseForFolderA(&bi);
    if (id) {
        if (SHGetPathFromIDListA(id, path)) SetWindowTextA(f->edit, path);
        CoTaskMemFree(id);
    }
}

static void build(HWND w, const char *note)
{
    g_w = w;
    g_nctl = 0;
    char vals[NF][1024];
    read_ini(g_o.ini_path, vals);
    snprintf(vals[fld("show_everything") - F], 1024, "%d", settings_show_everything_now());
    settings_price_now(vals[fld("electricity_price") - F], 1024);
    snprintf(g_bind_orig, sizeof g_bind_orig, "%s", vals[fld("http_bind") - F]);
    snprintf(g_start_orig, sizeof g_start_orig, "%s", vals[fld("start_with_windows") - F]);
    g_start_touched = 0;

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
        if (f->kind == K_START) continue;      /* in the footer, below */
        int y = page_y[f->page];
        if (f->kind == K_AWAY) {
            add("BUTTON", "Let the Solar phone app reach this computer when I'm away from home",
                WS_TABSTOP | BS_AUTOCHECKBOX | (settings_remote_built ? 0 : WS_DISABLED), x0, y, 480, 24, ID_AWAY, f->page, NULL);
            CheckDlgButton(w, ID_AWAY, settings_remote_built && atoi(vals[i]) ? BST_CHECKED : BST_UNCHECKED);
            y += 28;
            y += hint_at(settings_remote_built ? f->hint
                         : "This copy of pvsapp was built without remote access (building it needs Go).",
                         x0 + 20, y, 460, ID_HINT + i, f->page) + 12;
            /* Windows Firewall: read when the window opens, fixed with one Windows prompt */
            add("STATIC", "Windows Firewall", 0, x0, y, 460, 20, -1, f->page, g_font_bold);
            y += 24;
            g_fw_status = add("STATIC", "Checking whether Windows Firewall lets phones in...", 0, x0, y, 460, 70, ID_FWSTATUS, f->page, NULL);
            y += 76;
            g_btn_fw = add("BUTTON", "Allow through Windows Firewall", WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED, x0, y, 230, 30, ID_FWFIX, f->page, NULL);
            page_y[f->page] = y + 40;
            continue;
        }
        if (f->kind == K_HIST) {       /* the History tab: import files now, or name a folder */
            y += hint_at("Add history from before pvsapp started collecting: the yearly files from "
                "SunStrong's data export, a spreadsheet saved as CSV, or any CSV the dashboard's History "
                "tab downloaded (from this computer or another pvsapp). A file only fills gaps: what "
                "pvsapp measured itself is never changed.", x0, y, 470, ID_HINT + 70, f->page) + 8;
            add("BUTTON", "Import files...", WS_TABSTOP | BS_PUSHBUTTON, x0, y, 150, 30, ID_IMPORT, f->page, NULL);
            y += 38;
            g_imp_status = add("STATIC", "", 0, x0, y, 470, 54, ID_IMPSTATUS, f->page, NULL);
            y += 58;
            y += hint_at("A spreadsheet needs a column with the year, month or day (2019, 2019-01, "
                "2019-01-31) and kWh columns for solar, home use or grid (\"Solar kWh\", "
                "\"Consumption\", \"Grid\"). The dashboard explains more under What a file can hold.",
                x0, y, 470, ID_HINT + 71, f->page) + 8;
            add("STATIC", "Folder imported at every start", 0, x0, y, 470, 20, -1, f->page, g_font_bold);
            y += 26;
            f->edit = add("EDIT", vals[i], WS_TABSTOP | ES_AUTOHSCROLL, x0, y, 370, 26, 1000 + i, f->page, NULL);
            SendMessageA(f->edit, EM_SETLIMITTEXT, 1000, 0);
            add("BUTTON", "Browse...", WS_TABSTOP | BS_PUSHBUTTON, x0 + 378, y - 1, 92, 28, ID_BROWSE, f->page, NULL);
            y += 32;
            page_y[f->page] = y + hint_at(f->hint, x0, y, 470, ID_HINT + i, f->page) + 8;
            continue;
        }
        if (f->kind == K_ADMIN) {      /* the History tab: password for changes on the dashboard */
            add("STATIC", "Changes on the dashboard", 0, x0, y, 470, 20, -1, f->page, g_font_bold);
            y += 26;
            add("STATIC", f->label, 0, x0, y + 4, 80, 20, -1, f->page, NULL);
            f->edit = add("EDIT", vals[i], WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, x0 + 84, y, f->width, 26, 1000 + i, f->page, NULL);
            SendMessageA(f->edit, EM_SETLIMITTEXT, 120, 0);
            y += 32;
            page_y[f->page] = y + hint_at(f->hint, x0, y, 470, ID_HINT + i, f->page) + 8;
            continue;
        }
        if (f->kind == K_PRICE) {      /* the Electricity tab */
            static const char *way[] = { "Don't show money", "U.S. average price", "One price per kWh", "Price list" };
            add("STATIC", "Electricity price", 0, x0, y + 4, 120, 20, -1, f->page, NULL);
            g_price_mode = add("COMBOBOX", "", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, x0 + 124, y, 180, 200, ID_PRICEMODE, f->page, NULL);
            for (int k = 0; k < 4; k++) SendMessageA(g_price_mode, CB_ADDSTRING, 0, (LPARAM)way[k]);
            const char *v = vals[i];
            int mode = !v[0] || !_stricmp(v, "off") ? 0 : !_stricmp(v, "average") ? 1 : !_stricmp(v, "list") ? 3 : 2;
            SendMessageA(g_price_mode, CB_SETCURSEL, (WPARAM)mode, 0);
            add("STATIC", "$", 0, x0 + 316, y + 4, 12, 20, -1, f->page, NULL);
            f->edit = add("EDIT", mode == 2 ? v : "", WS_TABSTOP | ES_AUTOHSCROLL, x0 + 330, y, f->width, 26, 1000 + i, f->page, NULL);
            SendMessageA(f->edit, EM_SETLIMITTEXT, 12, 0);
            add("STATIC", "per kWh", 0, x0 + 426, y + 4, 60, 20, -1, f->page, NULL);
            y += 34;
            y += hint_at(f->hint, x0, y, 470, ID_HINT + i, f->page) + 10;
            add("STATIC", "Price list", 0, x0, y, 470, 20, -1, f->page, g_font_bold);
            y += 24;
            y += hint_at("For prices that depend on use, with other charges or a solar credit, as on your bill. "
                "Start each change of prices with its date. pvsapp then also estimates each month's bill, before taxes.",
                x0, y, 470, ID_HINT + 72, f->page) + 6;
            free(g_price_orig);
            g_price_orig = price_read();
            g_price_list = add("EDIT", g_price_orig ? g_price_orig : "", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                               x0, y, 250, 196, ID_PRICELIST, f->page, g_font_mono);
            add("STATIC", "Example (dollars):", 0, x0 + 264, y, 206, 18, ID_HINT + 73, f->page, NULL);
            add("STATIC", "[2026-07-01]\nmonthly = 12\nup to 400 = 0.05\nup to 1000 = 0.06\nabove 1000 = 0.08\n"
                "per_kwh = 0.07\nsolar = 0.13", 0, x0 + 264, y + 20, 206, 112, ID_HINT + 74, f->page, g_font_mono);
            hint_at("solar = 0.13: credit per kWh made.\nsolar = same: worth the same as the electricity you buy.",
                    x0 + 264, y + 136, 206, ID_HINT + 75, f->page);
            page_y[f->page] = y + 204;
            price_enable();
            continue;
        }
        if (f->kind == K_CHECK) {
            add("BUTTON", f->label, WS_TABSTOP | BS_AUTOCHECKBOX, x0, y, 480, 24, 1000 + i, f->page, NULL);
            CheckDlgButton(w, 1000 + i, atoi(vals[i]) ? BST_CHECKED : BST_UNCHECKED);
            y += 28;
            page_y[f->page] = y + hint_at(f->hint, x0 + 20, y, 460, ID_HINT + i, f->page) + 10;
            continue;
        }
        if (f->kind == K_BIND) {
            add("BUTTON", "Let phones and other computers on my network open the dashboard",
                WS_TABSTOP | BS_AUTOCHECKBOX, x0, y, 480, 24, ID_BIND, f->page, NULL);
            CheckDlgButton(w, ID_BIND, !strcmp(vals[i], "0.0.0.0") ? BST_CHECKED : BST_UNCHECKED);
            y += 28;
            page_y[f->page] = y + hint_at(f->hint, x0 + 20, y, 460, ID_HINT + i, f->page) + 10;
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
            y += hint_at(f->hint, fx, y, fw, ID_HINT + i, f->page) + 10;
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
    const char *names[N_PAGES] = { "Your PVS", "Panels", "Dashboard", "Away from home", "History", "Electricity", "Advanced" };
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
    add("BUTTON", "Start with Windows", WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 22, by + 4, 220, 24, ID_STARTUP, -1, NULL);
    CheckDlgButton(w, ID_STARTUP, !strcmp(g_start_orig, "1") ? BST_CHECKED : BST_UNCHECKED);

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
        case ID_IMPORT: import_files(); break;
        case ID_BROWSE: browse_folder(); break;
        case ID_PRICEMODE: if (HIWORD(wp) == CBN_SELCHANGE) price_enable(); break;
        case ID_AWAY:                 /* pairing a phone needs the dashboard on the network */
            if (IsDlgButtonChecked(h, ID_AWAY) == BST_CHECKED) CheckDlgButton(h, ID_BIND, BST_CHECKED);
            break;
        case ID_STARTUP: g_start_touched = 1; break;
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
        if (id == ID_STARTUP) return (LRESULT)g_br_footer;   /* the checkbox sits on the footer */
        if (id == ID_FWSTATUS) SetTextColor(dc, g_fw_kind == 1 ? RGB(22, 128, 58) : g_fw_kind == 2 ? RGB(190, 60, 20) : RGB(90, 89, 84));
        else if (id == ID_IMPSTATUS) SetTextColor(dc, g_imp_kind == 1 ? RGB(22, 128, 58) : g_imp_kind == 2 ? RGB(190, 60, 20) : RGB(90, 89, 84));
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
    /* a Settings window minimized along with the app (started minimized, as at sign-in, with no
       PVS address yet) must come back too: SW_SHOW alone leaves it minimized, off-screen */
    if (g_w) {
        ShowWindow(g_w, SW_SHOW);
        if (IsIconic(g_w)) ShowWindow(g_w, SW_RESTORE);
        SetForegroundWindow(g_w);
        return;
    }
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
    if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
    SetForegroundWindow(w);
    SetFocus(F[0].edit);
}

int settings_dialog_message(MSG *m)
{
    return g_w && IsDialogMessageA(g_w, m);
}
