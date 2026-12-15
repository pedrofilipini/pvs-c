/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "tray.h"
#include "settings.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#define WM_TRAY          (WM_APP + 1)   /* tray icon mouse events */
#define WM_OPEN_SETTINGS (WM_APP + 5)   /* lParam = malloc'd note or 0 */
#define ID_TIMER      1
#define ID_OPEN       100
#define ID_DASHBOARD  101
#define ID_EXIT       102
#define ID_SETTINGS   103
#define ID_LOG        104

/* colours */
#define C_BG      RGB(255, 255, 255)    /* window bottom; the top fades in from C_SKY */
#define C_SKY     RGB(226, 239, 255)    /* light sky blue at the top of the window */
#define C_CARD    RGB(255, 255, 255)
#define C_BORDER  RGB(222, 230, 242)
#define C_TEXT    RGB(32, 27, 24)       /* warm near-black */
#define C_MUTED   RGB(100, 112, 130)
#define C_ACCENT  RGB(242, 114, 22)
#define C_ACCENT2 RGB(210, 92, 8)       /* pressed */
#define C_PRESSED RGB(236, 242, 250)
#define C_GOOD    RGB(22, 128, 58)
#define C_WARN    RGB(176, 106, 8)

static tray_opts g_o;
static tray_snapshot g_s;
static HWND g_wnd;
static HANDLE g_ready;
static NOTIFYICONDATAA g_nid;
static UINT g_taskbar_created;
static HFONT g_f_title, g_f_label, g_f_big, g_f_unit, g_f_value, g_f_small, g_f_button, g_f_icon, g_f_icon_big, g_f_tile_label;
static HICON g_icon_big, g_icon_small, g_icon_big_off, g_icon_small_off;
static HBRUSH g_br_bg;
static int g_dpi = 96;
/* grey icon: while connecting at startup, or after OFFLINE_AFTER_MS without live
 * data (so a quick reconnect of the live stream doesn't make the icon flicker) */
#define OFFLINE_AFTER_MS 30000
static int g_offline = 1, g_ever_live;
static DWORD g_not_live_since;

#define S(x) MulDiv((x), g_dpi, 96)    /* scale a 96-DPI size to the screen */
#define WIN_W S(560)
#define WIN_H S(560)
#define PAD   S(24)

static void add_icon(void) { Shell_NotifyIconA(NIM_ADD, &g_nid); }

static void show_window(void)
{
    ShowWindow(g_wnd, SW_SHOW);
    if (IsIconic(g_wnd)) ShowWindow(g_wnd, SW_RESTORE);
    SetForegroundWindow(g_wnd);
}

static void open_dashboard(void) { ShellExecuteA(NULL, "open", g_o.dashboard_url, NULL, NULL, SW_SHOWNORMAL); }

static void open_log(void)
{
    if (!g_o.log_path) return;
    /* the default app for .log files, or Notepad if there is none */
    if ((INT_PTR)ShellExecuteA(NULL, "open", g_o.log_path, NULL, NULL, SW_SHOWNORMAL) <= 32)
        ShellExecuteA(NULL, "open", "notepad.exe", g_o.log_path, NULL, SW_SHOWNORMAL);
}

static void hide_everything(void)
{
    ShowWindow(g_wnd, SW_HIDE);
    Shell_NotifyIconA(NIM_DELETE, &g_nid);
}

static void do_exit(void)
{
    hide_everything();
    if (g_o.on_exit) g_o.on_exit();
    ExitProcess(0);
}

static void do_restart(void)          /* Settings were saved */
{
    hide_everything();
    if (g_o.on_restart) g_o.on_restart();
    ExitProcess(0);
}

static void tray_menu(void)
{
    HMENU m = CreatePopupMenu();
    AppendMenuA(m, MF_STRING, ID_OPEN, "Open");
    AppendMenuA(m, MF_STRING, ID_DASHBOARD, "Open dashboard");
    AppendMenuA(m, MF_STRING, ID_SETTINGS, "Settings");
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m, MF_STRING, ID_EXIT, "Exit");
    SetMenuDefaultItem(m, ID_OPEN, FALSE);
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_wnd);     /* so the menu closes when clicking elsewhere */
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, g_wnd, NULL);
    PostMessageA(g_wnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

static void set_offline(int off)
{
    g_offline = off;
    g_nid.hIcon = off ? g_icon_small_off : g_icon_small;
    g_nid.uFlags = NIF_ICON;
    Shell_NotifyIconA(NIM_MODIFY, &g_nid);
    SendMessageA(g_wnd, WM_SETICON, ICON_SMALL, (LPARAM)g_nid.hIcon);
    SendMessageA(g_wnd, WM_SETICON, ICON_BIG, (LPARAM)(off ? g_icon_big_off : g_icon_big));
}

/* ------------------------------------------------------------------ */
/* what to show                                                       */
/* ------------------------------------------------------------------ */
static int known(double v) { return !isnan(v); }

static void fmt_kw(char *b, size_t n, double kw)
{
    if (!known(kw)) snprintf(b, n, "\xe2\x80\x94");   /* em dash (UTF-8, drawn with DrawTextW) */
    else snprintf(b, n, "%.2f kW", fabs(kw) < 0.005 ? 0.0 : kw);
}

enum { ST_SETUP, ST_CONNECTING, ST_OFFLINE, ST_LIVE };
static int state(void)
{
    if (!g_s.configured) return ST_SETUP;
    if (g_s.live) return ST_LIVE;
    return g_offline && (g_ever_live || g_s.problem[0]) ? ST_OFFLINE : ST_CONNECTING;
}

static void refresh(void)
{
    memset(&g_s, 0, sizeof g_s);
    g_s.solar_kw = g_s.home_kw = g_s.grid_kw = g_s.solar_today_kwh = g_s.lifetime_kwh = NAN;
    g_s.show_home = g_s.show_panels = 1;
    if (g_o.get_snapshot) g_o.get_snapshot(&g_s);
    DWORD now = GetTickCount();
    if (g_s.live) { g_ever_live = 1; g_not_live_since = 0; }
    else if (!g_not_live_since) g_not_live_since = now ? now : 1;
    int off = !g_s.live && (!g_ever_live || now - g_not_live_since >= OFFLINE_AFTER_MS);
    if (off != g_offline) set_offline(off);

    char kw[32];
    fmt_kw(kw, sizeof kw, g_s.solar_kw);
    switch (state()) {
    case ST_SETUP:   snprintf(g_nid.szTip, sizeof g_nid.szTip, "Solar collector\nNot set up yet: open Settings"); break;
    case ST_OFFLINE: snprintf(g_nid.szTip, sizeof g_nid.szTip, "Solar collector\nPVS not reachable, retrying"); break;
    case ST_CONNECTING: snprintf(g_nid.szTip, sizeof g_nid.szTip, "Solar collector\nConnecting to the PVS..."); break;
    default:
        if (known(g_s.solar_today_kwh))
            snprintf(g_nid.szTip, sizeof g_nid.szTip, "Solar collector\n%s now, %.1f kWh today",
                     known(g_s.solar_kw) ? kw : "-", g_s.solar_today_kwh);
        else snprintf(g_nid.szTip, sizeof g_nid.szTip, "Solar collector\n%s now", known(g_s.solar_kw) ? kw : "-");
    }
    g_nid.uFlags = NIF_TIP;
    Shell_NotifyIconA(NIM_MODIFY, &g_nid);
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    InvalidateRect(g_wnd, NULL, FALSE);
}

/* ------------------------------------------------------------------ */
/* drawing                                                            */
/* ------------------------------------------------------------------ */
static void rrect(HDC dc, int l, int t, int r, int b, int rad, COLORREF fill, COLORREF border)
{
    HBRUSH br = CreateSolidBrush(fill), ob = SelectObject(dc, br);
    HPEN pen = CreatePen(PS_SOLID, 1, border), op = SelectObject(dc, pen);
    RoundRect(dc, l, t, r, b, rad, rad);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(pen);
}

/* UTF-8 text, so dashes and dots render on any code page */
static int text(HDC dc, HFONT f, COLORREF c, int x, int y, int w, int h, const char *s, UINT fmt)
{
    wchar_t ws[512];
    if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, ws, 512)) ws[0] = 0;
    HFONT of = SelectObject(dc, f);
    SetTextColor(dc, c);
    RECT r = { x, y, x + w, y + h };
    int out = DrawTextW(dc, ws, -1, &r, fmt | DT_NOPREFIX);
    if (fmt & DT_CALCRECT) out = r.right - r.left;
    SelectObject(dc, of);
    return out;
}

static int text_width(HDC dc, HFONT f, const char *s)
{
    return text(dc, f, 0, 0, 0, 2000, 200, s, DT_SINGLELINE | DT_CALCRECT);
}

/* one icon from Segoe MDL2 Assets (built into Windows 10 and 11) */
static void glyph(HDC dc, HFONT f, COLORREF c, int x, int y, int w, int h, wchar_t g)
{
    wchar_t ws[2] = { g, 0 };
    HFONT of = SelectObject(dc, f);
    SetTextColor(dc, c);
    RECT r = { x, y, x + w, y + h };
    DrawTextW(dc, ws, 1, &r, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
    SelectObject(dc, of);
}

/* rounded rectangle filled with a left-to-right gradient */
static void grad_rrect(HDC dc, int l, int t, int r, int b, int rad, COLORREF c1, COLORREF c2)
{
    HRGN rg = CreateRoundRectRgn(l, t, r + 1, b + 1, rad, rad);
    SelectClipRgn(dc, rg);
    TRIVERTEX v[2] = {
        { l, t, (COLOR16)(GetRValue(c1) << 8), (COLOR16)(GetGValue(c1) << 8), (COLOR16)(GetBValue(c1) << 8), 0 },
        { r, b, (COLOR16)(GetRValue(c2) << 8), (COLOR16)(GetGValue(c2) << 8), (COLOR16)(GetBValue(c2) << 8), 0 },
    };
    GRADIENT_RECT g = { 0, 1 };
    GradientFill(dc, v, 2, &g, 1, GRADIENT_FILL_RECT_H);
    SelectClipRgn(dc, NULL);
    DeleteObject(rg);
}

/* a white card: coloured icon badge, label in the accent colour, big value */
static void tile(HDC dc, int x, int y, int w, int h, const char *label, const char *value,
                 COLORREF value_color, const char *sub, wchar_t icon, COLORREF accent, COLORREF tint)
{
    rrect(dc, x, y, x + w, y + h, S(16), C_CARD, C_BORDER);
    int bs = S(36), bx = x + w - S(16) - bs, by = y + S(14);       /* icon badge, top right */
    rrect(dc, bx, by, bx + bs, by + bs, bs, tint, tint);
    glyph(dc, g_f_icon, accent, bx, by, bs, bs, icon);
    text(dc, g_f_tile_label, accent, x + S(18), y + S(14), w - S(36) - bs, S(20), label, DT_SINGLELINE | DT_END_ELLIPSIS);
    text(dc, g_f_value, value_color, x + S(18), y + S(36), w - S(36), S(34), value, DT_SINGLELINE | DT_END_ELLIPSIS);
    if (sub && *sub)
        text(dc, g_f_small, C_MUTED, x + S(18), y + h - S(28), w - S(36), S(18), sub, DT_SINGLELINE | DT_END_ELLIPSIS);
}

static void paint(HDC dc, int W, int H)
{
    /* background: sky blue at the top fading to white */
    TRIVERTEX v[2] = {
        { 0, 0, (COLOR16)(GetRValue(C_SKY) << 8), (COLOR16)(GetGValue(C_SKY) << 8), (COLOR16)(GetBValue(C_SKY) << 8), 0 },
        { W, H, (COLOR16)(GetRValue(C_BG) << 8), (COLOR16)(GetGValue(C_BG) << 8), (COLOR16)(GetBValue(C_BG) << 8), 0 },
    };
    GRADIENT_RECT gr = { 0, 1 };
    GradientFill(dc, v, 2, &gr, 1, GRADIENT_FILL_RECT_V);
    SetBkMode(dc, TRANSPARENT);
    int st = state();
    char b1[160], b2[160];

    /* header: icon, title, status pill, PVS address */
    int icon = S(40);
    DrawIconEx(dc, PAD, S(22), g_offline ? g_icon_big_off : g_icon_big, icon, icon, 0, NULL, DI_NORMAL);
    int tx = PAD + icon + S(14);
    text(dc, g_f_title, C_TEXT, tx, S(18), S(300), S(28), "Solar collector", DT_SINGLELINE);
    const char *pill = st == ST_LIVE ? "Live" : st == ST_SETUP ? "Not set up" :
                       st == ST_OFFLINE ? "PVS not reachable" : "Connecting\xe2\x80\xa6";
    COLORREF pc = st == ST_LIVE ? C_GOOD : st == ST_OFFLINE ? C_WARN : st == ST_SETUP ? C_MUTED : C_WARN;
    COLORREF pbg = st == ST_LIVE ? RGB(228, 244, 232) : st == ST_OFFLINE || st == ST_CONNECTING ? RGB(251, 240, 218) : RGB(236, 235, 231);
    int pw = text_width(dc, g_f_small, pill) + S(30), py = S(46);
    rrect(dc, tx, py, tx + pw, py + S(20), S(20), pbg, pbg);
    HBRUSH dot = CreateSolidBrush(pc), od = SelectObject(dc, dot);
    HPEN np = SelectObject(dc, GetStockObject(NULL_PEN));
    Ellipse(dc, tx + S(9), py + S(7), tx + S(16), py + S(14));
    SelectObject(dc, np);
    SelectObject(dc, od);
    DeleteObject(dot);
    text(dc, g_f_small, pc, tx + S(21), py + S(2), pw, S(18), pill, DT_SINGLELINE);
    if (g_s.configured) {
        snprintf(b1, sizeof b1, "PVS at %s", g_s.host);
        text(dc, g_f_small, C_MUTED, W - PAD - S(240), S(26), S(240), S(18), b1, DT_SINGLELINE | DT_RIGHT | DT_END_ELLIPSIS);
    }

    /* hero card: solar now and a plain-language sentence */
    /* its colours tell the situation at a glance: sunny orange while producing (and
     * for setup), deep blue at night, slate while connecting or unreachable */
    int hy = S(92), hh = S(150);
    int night = st == ST_LIVE && known(g_s.solar_kw) && g_s.solar_kw < 0.05;
    COLORREF g1, g2, t_label, t_main, t_soft, t_deco;
    wchar_t deco;
    if (st == ST_OFFLINE || st == ST_CONNECTING) {
        g1 = RGB(84, 94, 112); g2 = RGB(124, 134, 152);
        t_label = RGB(214, 220, 230); t_main = RGB(255, 255, 255); t_soft = RGB(226, 231, 238);
        t_deco = RGB(142, 152, 170); deco = st == ST_OFFLINE ? 0xE7BA : 0xE895;   /* warning / sync */
    } else if (night) {
        g1 = RGB(30, 41, 99); g2 = RGB(84, 62, 156);
        t_label = RGB(196, 202, 245); t_main = RGB(255, 255, 255); t_soft = RGB(222, 225, 250);
        t_deco = RGB(124, 112, 196); deco = 0xE708;                                /* moon */
    } else {
        g1 = RGB(255, 178, 36); g2 = RGB(244, 100, 30);
        t_label = RGB(255, 243, 220); t_main = RGB(255, 255, 255); t_soft = RGB(255, 246, 232);
        t_deco = RGB(255, 202, 110); deco = st == ST_SETUP ? 0xE713 : 0xE706;      /* gear / sun */
    }
    grad_rrect(dc, PAD, hy, W - PAD, hy + hh, S(20), g1, g2);
    glyph(dc, g_f_icon_big, t_deco, W - PAD - S(124), hy + S(10), S(100), S(88), deco);   /* above the sentence */
    int hx = PAD + S(24), hw = W - 2 * PAD - S(48);
    const char *sentence = b2, *detail = NULL;
    if (st == ST_SETUP) {
        text(dc, g_f_tile_label, t_label, hx, hy + S(18), hw, S(20), "Welcome", DT_SINGLELINE);
        text(dc, g_f_unit, t_main, hx, hy + S(46), hw, S(36), "Let\xe2\x80\x99s connect to your PVS", DT_SINGLELINE);
        sentence = "Click Settings and enter your PVS\xe2\x80\x99s address, or let the app find it on your network.";
    } else {
        text(dc, g_f_tile_label, t_label, hx, hy + S(18), hw, S(20), "Solar right now", DT_SINGLELINE);
        if (st == ST_LIVE && known(g_s.solar_kw)) {
            snprintf(b1, sizeof b1, "%.2f", fabs(g_s.solar_kw) < 0.005 ? 0.0 : g_s.solar_kw);
            text(dc, g_f_big, t_main, hx, hy + S(30), hw, S(70), b1, DT_SINGLELINE);
            int nw = text_width(dc, g_f_big, b1);
            text(dc, g_f_unit, t_label, hx + nw + S(8), hy + S(56), S(80), S(36), "kW", DT_SINGLELINE);
        } else {
            text(dc, g_f_big, t_label, hx, hy + S(34), hw, S(64), "\xe2\x80\x94", DT_SINGLELINE);
        }
        if (st == ST_CONNECTING) snprintf(b2, sizeof b2, "Connecting to your PVS at %s\xe2\x80\xa6", g_s.host);
        else if (st == ST_OFFLINE) {
            snprintf(b2, sizeof b2, "Can\xe2\x80\x99t reach your PVS at %s. Retrying every minute.", g_s.host);
            detail = g_s.problem[0] ? g_s.problem : "Check that the PVS is powered and on your network, or its address in Settings.";
        } else if (!known(g_s.solar_kw) || !known(g_s.home_kw)) {
            /* no consumption meter (or no production meter: solar is the panels added up) */
            if (known(g_s.solar_kw) && g_s.solar_kw < 0.05) snprintf(b2, sizeof b2, "No solar production right now.");
            else if (g_s.from_panels) snprintf(b2, sizeof b2, "Your panels are producing power (each panel's report added up).");
            else snprintf(b2, sizeof b2, "Receiving live data from your PVS.");
        }
        else if (g_s.solar_kw < 0.05)
            snprintf(b2, sizeof b2, "No solar production right now. Your home is running on grid power.");
        else if (known(g_s.grid_kw) && g_s.grid_kw < -0.05)
            snprintf(b2, sizeof b2, "Your panels cover all of your home and send %.2f kW extra to the grid.", -g_s.grid_kw);
        else if (g_s.home_kw > 0.05) {
            double pct = 100.0 * g_s.solar_kw / g_s.home_kw;
            snprintf(b2, sizeof b2, "Solar covers %.0f%% of what your home is using right now.", pct > 100 ? 100 : pct);
        } else snprintf(b2, sizeof b2, "Your panels are producing power.");
    }
    text(dc, g_f_label, t_main, hx, hy + S(104), hw, S(20), sentence, DT_SINGLELINE | DT_END_ELLIPSIS);
    if (detail) text(dc, g_f_small, t_soft, hx, hy + S(124), hw, S(18), detail, DT_SINGLELINE | DT_END_ELLIPSIS);

    /* the tiles, two per row: Produced today, then Home and Grid where the PVS measures
     * them (else Lifetime production), then Panels where the PVS has per-panel data. An odd
     * last tile takes the whole row. src/pvsapp_sources.inc decides what is measured. */
    typedef struct { const char *label, *sub; char value[64]; COLORREF color, accent, tint; wchar_t glyph; } tile_t;
    tile_t T[4];
    int nt = 0;
    int gy = hy + hh + S(14), gap = S(14), tw = (W - 2 * PAD - gap) / 2, th = S(100);
    int have = st == ST_LIVE;
    static char psub_buf[128];
    tile_t *t = &T[nt++];
    if (have && known(g_s.solar_today_kwh)) snprintf(t->value, sizeof t->value, "%.1f kWh", g_s.solar_today_kwh);
    else snprintf(t->value, sizeof t->value, "\xe2\x80\x94");
    t->label = "Produced today"; t->sub = g_s.from_panels ? "Since midnight, from the panels" : "Since midnight";
    t->color = C_TEXT; t->glyph = 0xE706; t->accent = RGB(222, 120, 0); t->tint = RGB(255, 240, 210);   /* sun, amber */

    if (g_s.show_home) {
        t = &T[nt++];
        if (have) fmt_kw(t->value, sizeof t->value, g_s.home_kw); else snprintf(t->value, sizeof t->value, "\xe2\x80\x94");
        t->label = "Home is using"; t->sub = "Right now"; t->color = C_TEXT;
        t->glyph = 0xE80F; t->accent = RGB(37, 99, 235); t->tint = RGB(224, 233, 255);                 /* home, blue */

        t = &T[nt++];
        t->label = "Grid"; t->sub = "Right now"; t->color = C_TEXT;
        t->accent = RGB(124, 58, 237); t->tint = RGB(238, 231, 255); t->glyph = 0xE945;               /* lightning, violet: buying */
        if (have && known(g_s.grid_kw)) {
            if (g_s.grid_kw < -0.005) {
                snprintf(t->value, sizeof t->value, "Sending %.2f kW", -g_s.grid_kw);
                t->color = t->accent = C_GOOD; t->tint = RGB(220, 246, 228); t->sub = "Extra solar going to the grid";
            } else if (g_s.grid_kw > 0.005) {
                snprintf(t->value, sizeof t->value, "Buying %.2f kW", g_s.grid_kw);
                t->color = t->accent; t->sub = "Power coming from the grid";
            } else snprintf(t->value, sizeof t->value, "Balanced");
        } else snprintf(t->value, sizeof t->value, "\xe2\x80\x94");
    } else {
        t = &T[nt++];
        if (known(g_s.lifetime_kwh) && g_s.lifetime_kwh >= 1000) snprintf(t->value, sizeof t->value, "%.2f MWh", g_s.lifetime_kwh / 1000);
        else if (known(g_s.lifetime_kwh)) snprintf(t->value, sizeof t->value, "%.0f kWh", g_s.lifetime_kwh);
        else snprintf(t->value, sizeof t->value, "\xe2\x80\x94");
        t->label = "Lifetime production"; t->sub = g_s.from_panels ? "All panels added up" : "Production meter";
        t->color = C_TEXT; t->glyph = 0xE9D2; t->accent = RGB(22, 163, 74); t->tint = RGB(220, 246, 228);   /* chart, green */
    }

    if (g_s.show_panels) {
        t = &T[nt++];
        t->sub = NULL;
        t->color = C_TEXT;
        if (g_s.configured && g_ever_live && (g_s.panels_reporting || g_s.panels_total)) {
            if (g_s.panels_total) {
                snprintf(t->value, sizeof t->value, "%d of %d", g_s.panels_reporting, g_s.panels_total);
                if (g_s.panels_reporting < g_s.panels_total) {
                    snprintf(psub_buf, sizeof psub_buf, "%d not reporting: see the dashboard", g_s.panels_total - g_s.panels_reporting);
                    t->sub = psub_buf;
                    t->color = C_WARN;
                } else t->sub = "All panels are reporting";
            } else snprintf(t->value, sizeof t->value, "%d", g_s.panels_reporting);
        } else snprintf(t->value, sizeof t->value, "\xe2\x80\x94");
        t->label = "Panels reporting"; t->glyph = 0xE80A;                                              /* grid of panels, teal */
        t->accent = t->color == C_WARN ? C_WARN : RGB(13, 148, 136);
        t->tint = t->color == C_WARN ? RGB(255, 240, 210) : RGB(212, 245, 240);
    }
    for (int i = 0; i < nt; i++) {
        int row = i / 2, col = i % 2;
        int wide = i == nt - 1 && col == 0;           /* odd one out: the whole row */
        tile(dc, PAD + col * (tw + gap), gy + row * (th + gap), wide ? 2 * tw + gap : tw, th,
             T[i].label, T[i].value, T[i].color, T[i].sub, T[i].glyph, T[i].accent, T[i].tint);
    }
}

static void draw_button(const DRAWITEMSTRUCT *d)
{
    HDC dc = d->hDC;
    RECT r = d->rcItem;
    FillRect(dc, &r, g_br_bg);
    SetBkMode(dc, TRANSPARENT);
    int pressed = d->itemState & ODS_SELECTED;
    char label[64];
    GetWindowTextA(d->hwndItem, label, sizeof label);
    COLORREF tc;
    if (d->CtlID == ID_LOG) {                      /* text link */
        tc = pressed ? C_ACCENT2 : C_MUTED;
    } else if (d->CtlID == ID_DASHBOARD) {         /* primary */
        COLORREF f = pressed ? C_ACCENT2 : C_ACCENT;
        rrect(dc, r.left, r.top, r.right, r.bottom, S(10), f, f);
        tc = RGB(255, 255, 255);
    } else {                                       /* secondary */
        rrect(dc, r.left, r.top, r.right, r.bottom, S(10), pressed ? C_PRESSED : C_CARD, C_BORDER);
        tc = C_TEXT;
    }
    text(dc, g_f_button, tc, r.left, r.top, r.right - r.left, r.bottom - r.top, label,
         DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    if ((d->itemState & ODS_FOCUS) && !(d->itemState & ODS_NOFOCUSRECT)) {
        RECT f = { r.left + S(4), r.top + S(4), r.right - S(4), r.bottom - S(4) };
        DrawFocusRect(dc, &f);
    }
}

static HFONT make_font(int pt10, int weight, const char *face)
{
    return CreateFontA(-MulDiv(pt10, g_dpi, 720), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                       CLEARTYPE_QUALITY, 0, face);
}

static HWND button(HWND parent, const char *label, int id, int x, int y, int w, int h)
{
    return CreateWindowExA(0, "BUTTON", label, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                           x, y, w, h, parent, (HMENU)(INT_PTR)id, GetModuleHandleA(NULL), NULL);
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g_taskbar_created && msg) { add_icon(); return 0; }  /* Explorer restarted */
    switch (msg) {
    case WM_CREATE: {
        g_f_title = make_font(165, FW_BOLD, "Segoe UI");
        g_f_label = make_font(100, FW_NORMAL, "Segoe UI");
        g_f_big = make_font(400, FW_BOLD, "Segoe UI");
        g_f_unit = make_font(170, FW_NORMAL, "Segoe UI");
        g_f_value = make_font(180, FW_BOLD, "Segoe UI");
        g_f_tile_label = make_font(95, FW_SEMIBOLD, "Segoe UI");
        g_f_icon = make_font(130, FW_NORMAL, "Segoe MDL2 Assets");
        g_f_icon_big = make_font(540, FW_NORMAL, "Segoe MDL2 Assets");
        g_f_small = make_font(90, FW_NORMAL, "Segoe UI");
        g_f_button = make_font(100, FW_SEMIBOLD, "Segoe UI");
        g_br_bg = CreateSolidBrush(C_BG);
        RECT r;
        GetClientRect(h, &r);
        int by = r.bottom - PAD - S(38), bh = S(38);
        button(h, "Open dashboard", ID_DASHBOARD, PAD, by, S(160), bh);
        button(h, "Settings", ID_SETTINGS, PAD + S(172), by, S(110), bh);
        button(h, "Stop and exit", ID_EXIT, r.right - PAD - S(126), by, S(126), bh);
        button(h, "View log", ID_LOG, r.right - PAD - S(126) - S(96), by, S(88), bh);
        return 0;
    }
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) { ShowWindow(h, SW_HIDE); return 0; }   /* minimize -> tray */
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        HDC mem = CreateCompatibleDC(dc);                 /* double-buffered: no flicker */
        HBITMAP bmp = CreateCompatibleBitmap(dc, r.right, r.bottom), ob = SelectObject(mem, bmp);
        paint(mem, r.right, r.bottom);
        BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_DRAWITEM:
        draw_button((const DRAWITEMSTRUCT *)lp);
        return TRUE;
    case WM_CLOSE:
        ShowWindow(h, SW_HIDE);       /* close -> tray; "Stop and exit" stops the app */
        return 0;
    case WM_TRAY:
        if (lp == WM_LBUTTONDBLCLK) show_window();
        else if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) tray_menu();
        return 0;
    case TRAY_MSG_SHOW:               /* another copy was started: show this one */
        show_window();
        return 0;
    case WM_OPEN_SETTINGS:
        show_window();
        settings_show(h, (const char *)lp);
        free((char *)lp);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_OPEN: show_window(); break;
        case ID_DASHBOARD: open_dashboard(); break;
        case ID_SETTINGS: show_window(); settings_show(h, NULL); break;
        case ID_LOG: open_log(); break;
        case ID_EXIT: do_exit(); break;
        }
        return 0;
    case WM_TIMER:
        if (wp == ID_TIMER) refresh();
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:               /* Windows is shutting down or signing out */
        if (wp) do_exit();
        return 0;
    }
    return DefWindowProcA(h, msg, wp, lp);
}

static DWORD WINAPI ui_thread(LPVOID p)
{
    (void)p;
    HINSTANCE hi = GetModuleHandleA(NULL);
    HDC sdc = GetDC(NULL);
    g_dpi = GetDeviceCaps(sdc, LOGPIXELSY);
    ReleaseDC(NULL, sdc);
    g_icon_big = (HICON)LoadImageA(hi, MAKEINTRESOURCEA(1), IMAGE_ICON, S(48), S(48), 0);
    g_icon_small = (HICON)LoadImageA(hi, MAKEINTRESOURCEA(1), IMAGE_ICON,
                                     GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    g_icon_big_off = (HICON)LoadImageA(hi, MAKEINTRESOURCEA(2), IMAGE_ICON, S(48), S(48), 0);
    g_icon_small_off = (HICON)LoadImageA(hi, MAKEINTRESOURCEA(2), IMAGE_ICON,
                                         GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    if (!g_icon_big_off) g_icon_big_off = g_icon_big;        /* fall back to the normal icon */
    if (!g_icon_small_off) g_icon_small_off = g_icon_small;
    WNDCLASSEXA wc = { sizeof wc, 0, wndproc, 0, 0, hi, g_icon_big, LoadCursor(NULL, IDC_ARROW),
                       NULL, NULL, TRAY_WINDOW_CLASS, g_icon_small };
    RegisterClassExA(&wc);
    g_taskbar_created = RegisterWindowMessageA("TaskbarCreated");

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT wr = { 0, 0, WIN_W, WIN_H };
    AdjustWindowRectEx(&wr, style, FALSE, 0);
    g_wnd = CreateWindowExA(0, TRAY_WINDOW_CLASS, g_o.title, style, CW_USEDEFAULT, CW_USEDEFAULT,
                            wr.right - wr.left, wr.bottom - wr.top, NULL, NULL, hi, NULL);
    if (!g_wnd) { SetEvent(g_ready); return 1; }

    memset(&g_nid, 0, sizeof g_nid);
    g_nid.cbSize = sizeof g_nid;
    g_nid.hWnd = g_wnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = g_icon_small_off;   /* grey until the live stream connects */
    snprintf(g_nid.szTip, sizeof g_nid.szTip, "Solar collector\nStarting...");
    add_icon();
    SendMessageA(g_wnd, WM_SETICON, ICON_SMALL, (LPARAM)g_icon_small_off);
    SendMessageA(g_wnd, WM_SETICON, ICON_BIG, (LPARAM)g_icon_big_off);
    refresh();
    SetTimer(g_wnd, ID_TIMER, 2000, NULL);
    if (!g_o.start_hidden || g_o.open_settings) {
        ShowWindow(g_wnd, SW_SHOWNORMAL);
        /* started minimized (a shortcut or sign-in): Windows applies that to the first ShowWindow,
           which would minimize the window and the Settings it opens on a first start too */
        if (IsIconic(g_wnd)) ShowWindow(g_wnd, SW_RESTORE);
    }
    if (g_o.open_settings) settings_show(g_wnd, g_o.open_settings);
    SetEvent(g_ready);

    MSG m;
    while (GetMessageA(&m, NULL, 0, 0) > 0) {
        if (settings_dialog_message(&m)) continue;   /* Tab / Enter / Esc in Settings */
        if (IsDialogMessageA(g_wnd, &m)) continue;   /* Tab between the buttons */
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }
    return 0;
}

int tray_start(const tray_opts *o)
{
    g_o = *o;
    settings_opts so = { o->config_path, o->config_example, do_restart };
    settings_init(&so);
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);       /* themed (modern) controls */
    g_ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    HANDLE t = CreateThread(NULL, 0, ui_thread, NULL, 0, NULL);
    if (!t) return -1;
    CloseHandle(t);
    WaitForSingleObject(g_ready, 10000);
    return g_wnd ? 0 : -1;
}

void tray_open_settings(const char *note)
{
    if (!g_wnd) return;
    char *copy = note ? _strdup(note) : NULL;
    if (!PostMessageA(g_wnd, WM_OPEN_SETTINGS, 0, (LPARAM)copy)) free(copy);
}
