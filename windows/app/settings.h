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

/* Open the window (or bring it to the front). Call on the window thread. */
void settings_show(HWND owner, const char *note);

/* Keyboard navigation (Tab, Enter, Esc) for the window; call from the message loop. */
int settings_dialog_message(MSG *m);

#endif
