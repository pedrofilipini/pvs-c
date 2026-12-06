# pvsapp for Windows: the desktop version

This folder is the **Windows version** of pvsapp, the full desktop app for Windows 10 and 11. It
has a window showing solar power now and today's production, a tray icon, and a **Settings** window
that finds your PVS on the network. You install and configure it with the mouse, with no file to
edit.

It collects data only while your PC is on. To collect around the clock on a small always-on
machine instead, use the [minimal Linux version](../linux/README.md), or the [minimal macOS
version](../macos/README.md) on a Mac that stays on. All versions collect the same
data into the same database format and show the same dashboard.

Full documentation of the app (setup, every setting, the dashboard, the JSON API, the database
tables): [docs/APP.md](../docs/APP.md).

## Build

Requires MinGW-w64 `gcc` on `PATH` (for example from [WinLibs](https://winlibs.com/) or MSYS2).
From the `pvs-c` folder:

```powershell
.\windows\build.bat
```

This produces `windows\build\pvsapp.exe`, `pvs-cli.exe`, `test_unit.exe`, the dashboard files in
`windows\build\web\`, and a `pvsapp.ini` on the first build.

## Run

Double-click `windows\build\pvsapp.exe`. On the first start the Settings window opens: click
**Find automatically**, then **Save and restart**. The dashboard is at http://localhost:8080/.

To stop pvsapp cleanly and start the freshly built copy in the tray (for example after a rebuild):

```powershell
powershell -ExecutionPolicy Bypass -File .\windows\tools\restart-pvsapp.ps1
```

## Files

| File | Purpose |
|---|---|
| `app/pvsapp.c` | Collector, database, JSON API, crash logging, window/terminal modes. The minimal versions' `linux/pvsapp.c` and `macos/pvsapp.c` are derived from it: **a change to the collector, the database or the API must be made in all three files.** |
| `app/tray.c` | Main window (at-a-glance view, buttons) and tray icon |
| `app/settings.c` | Settings window: edits `pvsapp.ini`, finds and tests the PVS |
| `app/httpd.c` | The dashboard's web server (Winsock) |
| `app/sqlite_dyn.c` | Loads Windows' built-in SQLite (`winsqlite3.dll`) |
| `app/pvsapp.rc`, `app/pvsapp.manifest`, `app/icon/` | Icon, version information, modern controls |
| `app/pvsapp.ini.example` | Configuration template |
| `http_win.c` | Network transport for the shared library (WinHTTP: HTTPS and WebSocket) |
| `build.bat` | Builds everything into `windows\build\` |
| `tools/restart-pvsapp.ps1` | Stops any running pvsapp cleanly and starts `windows\build\pvsapp.exe` in the tray |

The library (`../src`, `../include`), the dashboard (`../web`), `pvs-cli` and the unit tests are
shared with the Linux and macOS versions.
