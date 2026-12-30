/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* settings.h - pvsapp's Settings window.
 *
 * A form for everything in pvsapp.ini: the PVS address (with "Find automatically",
 * which searches the local network for a PVS), the password (with "Test
 * connection"), the panel count and roof layout, dashboard access, and, behind
 * "Show advanced settings", storage and timing. "Save and restart" writes
 * pvsapp.ini (keeping its comments and any setting the form doesn't show) and
 * restarts pvsapp so the new values take effect.
 *
 * Runs on the window thread created by tray.c.
 */
#ifndef PVSAPP_SETTINGS_H
#define PVSAPP_SETTINGS_H

#include <windows.h>

typedef struct {
    const char *ini_path;       /* the file to read and write */
    const char *example_path;   /* template copied when ini_path doesn't exist yet (may be NULL) */
    void (*on_saved)(void);     /* called on the window thread after a successful save */
} settings_opts;

void settings_init(const settings_opts *o);

/* 1 if this pvsapp has remote access built in (defined by pvsapp.c): the Away from home tab
 * is then usable, else it says how to get it */
extern int settings_remote_built;

/* Show everything as pvsapp uses it now (defined by pvsapp.c): the phone app can change it
 * (src/pvsapp_remote.inc), so the checkbox shows that rather than what pvsapp.ini says */
int settings_show_everything_now(void);

/* The same for the electricity price ("off", "average", "0.17" or "list"), and checks of what
 * was typed: 0 = fine, -1 = not, with the reason in err (src/pvsapp_prices.inc) */
void settings_price_now(char *out, size_t n);
int  settings_price_check(const char *setting, char *err, size_t n);
int  settings_price_list_check(const char *text, char *err, size_t n);
/* the price list in use (it can be one saved on the dashboard), malloc'd, or NULL = read the
 * file; and: the file was just written here, so it counts from now on */
char *settings_price_list_now(void);
void  settings_price_list_saved(void);

/* Import one CSV file of monthly history into the database now (defined by pvsapp.c, with
 * src/pvsapp_history.inc). Returns 0 and a short summary in msg, or -1 and the reason. */
int settings_import_file(const char *path, char *msg, size_t n);

/* Open the window (or bring it to the front). Call on the window thread. */
void settings_show(HWND owner, const char *note);

/* Keyboard navigation (Tab, Enter, Esc) for the window; call from the message loop. */
int settings_dialog_message(MSG *m);

/* Start with Windows (pvsapp.ini: start_with_windows = 1 / 0; empty = not chosen yet).
 * The choice is carried out with a value "pvsapp" under HKCU\...\CurrentVersion\Run that
 * starts this pvsapp.exe in the tray (--tray) with `ini_path`; no admin rights needed.
 * settings_apply_startup makes the registry match `choice` ("1" adds or updates the value,
 * so moving the folder is followed on the next start; "0" removes it if it starts this
 * pvsapp.exe; "" changes nothing). settings_ask_startup asks the user once, saves the answer
 * in pvsapp.ini (settings_init's ini_path), applies it, and returns 1 (yes) or 0 (no). The
 * Settings window asks the same when it is saved for the first time without a choice. */
void settings_apply_startup(const char *ini_path, const char *choice);
int  settings_ask_startup(HWND owner);

#endif
