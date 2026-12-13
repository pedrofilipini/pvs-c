/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* tray.h - pvsapp's window and notification-area (tray) icon.
 *
 * Used when pvsapp is started by double-click or from a shortcut. The window
 * shows, at a glance: solar power now, energy produced today, what the home is
 * using, what goes to or comes from the grid, and how many panels report. Its
 * buttons open the dashboard, the Settings window (settings.c), the log file,
 * and stop the app.
 *
 * Minimizing or closing the window hides it to the tray; double-click the tray
 * icon to show it again; right-click for Open / Open dashboard / Settings / Exit.
 * "Stop and exit" and the tray's "Exit" stop the whole app. The icon is grey
 * while connecting and after 30 s without live data.
 */
#ifndef PVSAPP_TRAY_H
#define PVSAPP_TRAY_H

#include <stddef.h>

#define TRAY_WINDOW_CLASS "pvsapp_window"
/* message an already-running pvsapp window understands: show yourself */
#define TRAY_MSG_SHOW (0x8000 + 4)  /* WM_APP + 4 */

/* what the window shows; filled by the app every 2 s */
typedef struct {
    int    configured;            /* 0 = no PVS address set yet */
    int    live;                  /* live stream connected and sending data */
    double solar_kw, home_kw;     /* NaN = unknown */
    double grid_kw;               /* > 0 buying from the grid, < 0 sending to it; NaN = unknown */
    double solar_today_kwh;       /* NaN = unknown */
    int    panels_reporting;      /* microinverters with data since the PVS started */
    int    panels_total;          /* expected (configured or registered); 0 = unknown */
    char   host[128];             /* PVS address */
    char   problem[256];          /* last connection error, "" if none */
    /* what this system measures (src/pvsapp_sources.inc), with show_everything applied */
    int    show_home;             /* 0 = no consumption meter: no Home and Grid tiles */
    int    show_panels;           /* 0 = no per-panel data: no Panels tile */
    int    from_panels;           /* 1 = no production meter: solar is the panels added up */
    double lifetime_kwh;          /* solar since the system was installed; NaN = unknown */
} tray_snapshot;

typedef struct {
    const char *title;            /* window title */
    const char *dashboard_url;    /* opened by "Open dashboard" */
    const char *log_path;         /* opened by "View log" */
    const char *config_path;      /* pvsapp.ini, edited by Settings */
    const char *config_example;   /* template for a new pvsapp.ini (may be NULL) */
    int start_hidden;             /* 1 = start in the tray only */
    const char *open_settings;    /* non-NULL: open Settings at start, with this note */
    void (*on_exit)(void);        /* "Stop and exit", tray "Exit" or Windows shutdown; must not return */
    void (*on_restart)(void);     /* after Settings were saved; must not return */
    void (*get_snapshot)(tray_snapshot *s);
} tray_opts;

/* Create the window and tray icon on their own thread. Returns 0 on success. */
int tray_start(const tray_opts *o);

/* Open the Settings window from any thread, with an optional note at its top. */
void tray_open_settings(const char *note);

#endif
