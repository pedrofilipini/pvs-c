# Porting to Linux and macOS

## Status

* **Linux: done** (2026-12-03), as a deliberately **minimal headless version** in
  [`linux/`](../linux/README.md), for a remote always-on machine run by systemd. Tested on a
  Raspberry Pi 4B (Raspberry Pi OS Lite 64-bit, Debian 13). It has the same collector, database
  schema, JSON API and dashboard as the Windows version. The desktop parts (sections 5 and 6
  below) were left out rather than ported; see [What the Linux version does](#what-the-linux-version-does).
* **macOS: done**, in [`macos/`](../macos/README.md): the same minimal version as Linux, run by
  launchd, built and tested on GitHub's Macs
  ([.github/workflows/macos.yml](../.github/workflows/macos.yml)); see
  [What the macOS version changes](#what-the-macos-version-changes).

Since the split the project has one folder per version: `windows/` (`http_win.c`, `app/`,
`build.bat`, `tools/`), `linux/` and `macos/`. The library (`src/`, `include/`), the dashboard
(`web/`), `examples/` and `tests/` are shared. In the tables below, `src/http_win.c` is now
`windows/http_win.c`, and `app/...` is `windows/app/...`.

### What the Linux version does

| Section below | Linux version |
|---|---|
| 1. Network transport | `linux/http_curl.c`: libcurl for HTTPS (same stale-connection retry, raw `Set-Cookie`, self-signed certificate accepted), and its own small RFC 6455 WebSocket client on a plain socket; `abort` uses `shutdown()` to wake a blocked receive |
| 2. Threads, locks, time | `src/compat.h`/`compat.c`, used by the shared library on every platform (recursive mutexes, manual-reset events on a monotonic clock, threads, sleep, `gmtime_r`/`localtime_r`) |
| 3. Web server | `linux/httpd.c` (POSIX sockets, same IPv4 + IPv6 twin, `SO_REUSEADDR`) |
| 4. SQLite | linked directly (`-lsqlite3`) |
| 5. Collector main | `linux/pvsapp.c`, derived from `windows/app/pvsapp.c`: folder from `/proc/self/exe`, single instance by `flock` on `<database>.lock`, `SIGTERM`/`SIGINT` taken by `sigwait` in `main` and then the clean stop. **Left out:** log file and rotation (standard error → systemd journal), crash logging and the unclean-stop check (systemd records the exit and restarts), self-restart and window/terminal modes. The monthly CSV import was added later (2026-12-07), shared with Windows and macOS (`src/pvsapp_history.inc`) |
| 6. Desktop integration | not included: no tray or Settings; edit `pvsapp.ini` and `systemctl restart pvsapp` |
| 7. Build | `linux/Makefile` (`make`, `make test`, `sudo make install`/`uninstall`, `make deb`), `linux/pvsapp.service`, `linux/deb/` (Debian package) |
| 8. Verification | done on the Pi against a copy of the Windows database: `test_unit` 53/53; every API endpoint identical to the Windows app apart from poll timestamps (daily, monthly and panel energy byte-for-byte equal); a second copy refuses to start (exit 3); clean stop on `SIGTERM`; about 22 MB of memory and 0.3% of one CPU core (then; with Away from home and the phone app added since, about 37 MB and under 1%) |

### What the macOS version changes

`macos/` is a separate copy of `linux/`, so a user can take one folder (plus the shared ones). The
differences, all because macOS lacks a Linux call:

| Linux | macOS | Where |
|---|---|---|
| `pthread_condattr_setclock(CLOCK_MONOTONIC)` for event waits | not available: `pthread_cond_timedwait_relative_np`, with the time left recomputed from the monotonic clock after every wake-up | `src/compat.c` (`#ifdef __APPLE__`; the only change in shared code) |
| `SOCK_CLOEXEC`, `accept4` | `fcntl(FD_CLOEXEC)` after `socket` / `accept` | `macos/http_curl.c`, `macos/httpd.c` |
| `send(..., MSG_NOSIGNAL)` | `SO_NOSIGPIPE` on each socket (plus `SIGPIPE` ignored in `main`, as on Linux) | `macos/http_curl.c`, `macos/httpd.c` |
| `readlink("/proc/self/exe")` | `_NSGetExecutablePath` + `realpath` | `macos/pvsapp.c` |
| systemd unit, journal | launchd daemon `/Library/LaunchDaemons/com.pvsapp.collector.plist` (boot, restart after an error, runs as the installing user); standard error to `/usr/local/var/pvsapp/pvsapp.log` | `macos/com.pvsapp.collector.plist` |
| journald rotates the log | the program rotates its own log at 5 MB (`rotate_log_if_big`: finds the file with `fcntl(F_GETPATH)`, renames it to `.1`, reopens with `dup2`), as the Windows version does | `macos/pvsapp.c` |
| `gcc`, `apt` packages, system user `pvsapp` | Apple's `cc` and Command Line Tools; libcurl and SQLite are part of macOS; no separate user | `macos/Makefile` |

Not verified yet (section 8 below): building, `test_unit`, a run against a copy of the database,
the clean stop, and a second copy refusing to start.

The original guide follows.

## Original guide

The goal of a port is **identical behaviour**: the same database schema and contents, the
same JSON API, the same dashboard files (`web/` needs no changes), and the same
configuration file.

## Overview

| Layer | Files | Windows API used | Linux / macOS replacement | Effort |
|---|---|---|---|---|
| HTTPS + WebSocket client | `src/http_win.c` | WinHTTP | libcurl (HTTP) + a WebSocket client (libcurl ≥ 7.86 `CURLOPT_CONNECT_ONLY=2` + `curl_ws_*`, or libwebsockets) | Medium |
| Threads and locks (library) | `src/fcgi.c`, `src/websocket.c` | `CRITICAL_SECTION`, `CreateThread`, events | pthreads (`pthread_mutex_t`, `pthread_create`, `pthread_cond_t`) | Small |
| Small helpers | `src/models.c`, `src/util.c` | `_stricmp`, `QueryPerformanceCounter` | `strcasecmp`, `clock_gettime(CLOCK_MONOTONIC)` | Trivial |
| Web server | `app/httpd.c` | Winsock, `CreateThread` | BSD sockets (`socket`, `close`), pthreads | Small |
| SQLite loading | `app/sqlite_dyn.c` | `LoadLibrary`/`GetProcAddress` on `winsqlite3.dll` | link the system `libsqlite3` directly (or `dlopen`) | Small |
| Collector main | `app/pvsapp.c` | threads, locks, console, mutex, paths | pthreads, signals, lock file, `/proc/self/exe` / `_NSGetExecutablePath` | Medium |
| Window and tray icon | `app/tray.c`, `app/tray.h` | Win32 window and GDI drawing, `Shell_NotifyIcon` | optional; see [Desktop integration](#6-desktop-integration) | Large (optional) |
| Settings window | `app/settings.c`, `app/settings.h` | Win32 controls; `GetAdaptersAddresses` (iphlpapi) for Find | optional: `pvsapp.ini` by hand, or a web settings page; Find itself is shared, in `src/pvs_find.c` (`getifaddrs` there) | Medium (optional) |
| Icon, version, manifest | `app/pvsapp.rc`, `app/pvsapp.manifest`, `app/icon/*.ico` | Windows resources | not needed (see packaging) | None |
| Build | `build.bat` | MinGW-w64, `windres` | a `Makefile` or CMake | Small |

## 1. Network transport (`src/http_win.c`)

The library talks to the network only through the functions declared in
`src/pvs_internal.h`. A port provides a new file (for example `src/http_curl.c`)
implementing exactly these, and nothing else in `src/` changes:

```c
pvs_http *pvs_http_new(void);
void      pvs_http_free(pvs_http *h);
int       pvs_http_request(pvs_http *h, const char *method, const char *url,
                           const char *headers, const char *body, size_t body_len,
                           int ignore_tls, pvs_http_response *out);
void      pvs_http_response_free(pvs_http_response *r);

pvs_wsconn *pvs_wsconn_open(const char *host, int port, int connect_timeout_ms, int total_timeout_ms);
int         pvs_wsconn_recv(pvs_wsconn *c, char **out, size_t *len);   /* 1 text, 2 binary, 0 closed, -1 error */
void        pvs_wsconn_abort(pvs_wsconn *c);                          /* unblock recv from another thread */
void        pvs_wsconn_close(pvs_wsconn *c);
```

Behaviour the replacement must keep (all in `http_win.c` today, with comments):

* **TLS:** the PVS has a self-signed certificate. When `ignore_tls` is set, skip
  verification (`CURLOPT_SSL_VERIFYPEER = 0`, `CURLOPT_SSL_VERIFYHOST = 0`).
* **Cookies:** return every `Set-Cookie` header raw in `set_cookies`; the login code
  (`src/fcgi.c`) parses them. Don't let the HTTP library manage cookies itself.
* **Stale keep-alive connections:** the PVS's web server drops idle keep-alive connections.
  If a request fails before any response arrives (WinHTTP: "invalid server response" or
  "connection error"; libcurl: `CURLE_GOT_NOTHING`, `CURLE_SEND_ERROR`,
  `CURLE_RECV_ERROR`), resend it **once** on a fresh connection. Without this, about 1 poll
  in 30 fails.
* **Error messages:** on a transport error, return -1 and set the message with
  `pvs_raise(PVS_ERR, "%s %s: %s", method, url, reason)`. Messages appear in the log and
  the dashboard.
* **WebSocket:** plain `ws://<host>:9002/` (no TLS). The receive call blocks; `abort` must
  make a blocked `recv` return -1 promptly (close the socket from the other thread).
  WinHTTP's 30-second keep-alive pings are not required by the PVS; the 90-second
  silence check lives in `src/websocket.c` and is portable.

## 2. Threads, locks and time (library and app)

| Windows | POSIX |
|---|---|
| `CRITICAL_SECTION`, `InitializeCriticalSection`, `Enter…`/`LeaveCriticalSection` | `pthread_mutex_t` with `PTHREAD_MUTEX_RECURSIVE` (critical sections are re-entrant) |
| `CreateThread(NULL, 0, fn, arg, 0, NULL)` returning `DWORD WINAPI` | `pthread_create` + `pthread_detach`; functions return `void *` |
| `CreateEvent`, `SetEvent`, `WaitForSingleObject(ev, ms)` (`src/websocket.c`) | `pthread_cond_t` + flag + `pthread_cond_timedwait` |
| `Sleep(ms)` | `nanosleep` / `usleep` |
| `GetTickCount()` (`app/tray.c`) | `clock_gettime(CLOCK_MONOTONIC)` |
| `QueryPerformanceCounter` (`src/util.c`) | `clock_gettime(CLOCK_MONOTONIC)` |
| `localtime_s(&tm, &t)` / `gmtime_s(&tm, &t)` (argument order is reversed) | `localtime_r(&t, &tm)` / `gmtime_r(&t, &tm)` |
| `_stricmp` | `strcasecmp` (`<strings.h>`) |

A small `compat.h` with these wrappers (`pvs_mutex`, `pvs_thread_start`, `pvs_sleep_ms`, …)
keeps the rest of the code identical on every platform.

## 3. Web server (`app/httpd.c`)

Blocking sockets with one thread per connection; Winsock is nearly identical to BSD
sockets. Replace `WSAStartup` (not needed), `closesocket` → `close`, `SOCKET` → `int`,
`INVALID_SOCKET` → `-1`, `SO_EXCLUSIVEADDRUSE` → `SO_REUSEADDR`, and the receive timeout
(`SO_RCVTIMEO` takes a `struct timeval` on POSIX, milliseconds on Windows). Keep:

* the IPv4 + IPv6 pair: `127.0.0.1` also listens on `::1`, `0.0.0.0` also on `::`, each
  with `IPV6_V6ONLY = 1` (so `http://localhost` doesn't stall on IPv6);
* path handling: requests containing `..` are refused. File paths use `/` on POSIX
  (`serve_static` converts `/` to `\` for Windows only).

## 4. SQLite (`app/sqlite_dyn.c`)

Windows ships `winsqlite3.dll`, so pvsapp loads SQLite at run time through a table of
function pointers (`SQ.open_v2`, `SQ.prepare_v2`, …). On Linux and macOS, link
`-lsqlite3` and fill the same table with the real functions (or replace `SQ.x` with
`sqlite3_x`). Requirements: SQLite ≥ 3.24 (UPSERT, `ON CONFLICT … DO UPDATE`) and WAL
mode; window functions are not used.

## 5. Collector main (`app/pvsapp.c`)

| Feature | Windows today | POSIX replacement |
|---|---|---|
| Folder of the executable (for `pvsapp.ini`, `web/`, relative paths) | `GetModuleFileNameA` | Linux: `readlink("/proc/self/exe")`; macOS: `_NSGetExecutablePath` |
| Absolute path of the database (for the single-instance lock) | `GetFullPathNameA` | `realpath` |
| Single instance per database | named mutex `Local\pvsapp-<hash>` (`CreateMutexA`) | lock file next to the database (`<db>.lock`) held with `flock(fd, LOCK_EX \| LOCK_NB)`; released automatically when the process exits |
| Restart after Settings (`restart_now`) | `CreateProcessA` with `--restarted <pid>`; the new copy waits on the old PID with `OpenProcess`/`WaitForSingleObject` | `execv` on the same binary after closing the database and the listening sockets (the lock file can be kept: same process), or exit and let systemd/launchd restart it |
| Log rotation (`logf_`) | `MoveFileExA(..., MOVEFILE_REPLACE_EXISTING)` | `rename` (replaces atomically) |
| Crash logging (`crash_filter`, `raw_log`) | `SetUnhandledExceptionFilter`, `MiniDumpWriteDump` (dbghelp, loaded at run time), `GetModuleHandleExA` for module + offset | `sigaction` for `SIGSEGV`/`SIGBUS`/`SIGFPE`/`SIGILL`/`SIGABRT` with `SA_SIGINFO` (log `si_addr`, `dladdr` for module + offset, `backtrace_symbols_fd`); write with `open`/`write` only; a core file replaces the dump. The unclean-stop check (`running`/`alive_at` in `app_meta`) is portable |
| Monthly history import (`import_history`, now in the shared `src/pvsapp_history.inc`) | `FindFirstFileA`/`FindNextFileA` over `history_dir\*.csv` | done: `opendir`/`readdir` for `*.csv`, in the same shared file; the CSV parsing is the same code |
| First start without a PVS address | waits for the Settings window | a service has no window: exit with a clear message (as terminal mode does today) |
| Clean stop | `SetConsoleCtrlHandler` → `shutdown_now()` | `sigaction` for `SIGINT`/`SIGTERM`; set a flag (or write to a pipe) and call `shutdown_now()` from a normal thread, not from the signal handler |
| Window mode vs. terminal mode | `GetConsoleProcessList`, `FreeConsole` | not needed: a service or terminal always runs in terminal mode |
| Fatal startup errors | `MessageBoxA` in window mode | log + exit code (and a desktop notification if desktop integration is added) |
| Relative path test | `X:`, `\` or `/` prefix | `/` prefix |

Everything else in `pvsapp.c` (the polling, live-data and device-list threads, the
database schema and compaction, the JSON API) is platform-neutral.

## 6. Desktop integration

`app/tray.c` provides the window with status and buttons and the notification-area icon.
It is optional: on a Raspberry Pi or a server, run pvsapp as a background service and use
the dashboard. The interface the app needs is small (`app/tray.h`):

```c
int  tray_start(const tray_opts *o);       /* window + tray icon; callbacks on_exit, on_restart, get_snapshot */
void tray_open_settings(const char *note); /* open Settings from any thread */
```

`get_snapshot` (`app_snapshot` in `pvsapp.c`, portable) fills a `tray_snapshot`: solar,
home and grid power, solar produced today, panels reporting / expected, PVS address and
the last connection error. A port of the window only has to draw it; the same values
could also be served as JSON for a separate tray program.

The Settings window (`app/settings.c`) has portable parts that can be reused as they are:
reading and rewriting `pvsapp.ini` in place (`read_ini`, `write_ini`: comments and unknown
keys kept, written to `.tmp` and renamed), the roof-layout line conversion, and
`check_pvs` (libpvs only). The network search (`find_pvs`) uses `GetAdaptersAddresses`
(replace with `getifaddrs`) and non-blocking `connect` + `select` on port 443 (BSD sockets,
nearly unchanged). On a headless Raspberry Pi the simplest equivalent is to edit
`pvsapp.ini` by hand, or to add a settings page to the dashboard.

| Platform | Background service | Tray / menu-bar icon (optional) |
|---|---|---|
| Linux, Raspberry Pi | systemd unit (below) | GTK + `libayatana-appindicator`, or a separate small tray program that reads `/api/state` |
| macOS | `launchd` daemon (done: `macos/com.pvsapp.collector.plist`) | `NSStatusItem` (Objective-C), or a separate menu-bar app that reads `/api/state` |

Behaviour to keep in any tray version: closing or minimizing the window hides it; the
icon menu offers **Open**, **Open dashboard**, **Settings** and **Exit**; **Exit** calls
`shutdown_now()` (commit, then stop); the icon is grey while connecting and after 30 s
without live data; the tooltip shows solar now and today; starting a second copy brings
the first to the front; with no PVS address Settings opens by itself; saving Settings
restarts the app.

Example systemd unit (`/etc/systemd/system/pvsapp.service`):

```ini
[Unit]
Description=pvsapp PVS collector and dashboard
After=network-online.target
Wants=network-online.target

[Service]
ExecStart=/opt/pvsapp/pvsapp /opt/pvsapp/pvsapp.ini
WorkingDirectory=/opt/pvsapp
Restart=on-failure
User=pvsapp

[Install]
WantedBy=multi-user.target
```

## 7. Build and packaging

Replace `build.bat` with a `Makefile` (or CMake) that builds the same targets:

| Target | Sources | Linux / macOS link flags |
|---|---|---|
| `libpvs.a` | `src/*.c` (with the new transport instead of `http_win.c`) | |
| `pvs-cli` | `examples/pvs_cli.c` + `libpvs.a` | `-lcurl -lpthread` |
| `test_unit` | `tests/test_unit.c` + `libpvs.a` | `-lcurl -lpthread` |
| `pvsapp` | `app/pvsapp.c app/httpd.c` (+ tray and settings if ported) + `libpvs.a` | `-lsqlite3 -lcurl -lpthread` |

Also copy `app/web/*` to `web/` next to the executable and `app/pvsapp.ini.example` as on
Windows. `pvsapp.rc`, `pvsapp.manifest` and the `.ico` files are Windows-only; for a macOS
app bundle, convert `app/icon/preview.png` (or regenerate with `app/icon/make_icon.py`)
to `.icns`.

## 8. Verifying a port

1. `test_unit` passes (Python-compatible parsing; transport-independent).
2. `python tests/parity.py <pvs-ip> <password>` matches pypvs field for field.
3. `python tests/audit_raw.py <pvs-ip> <password> http://<pvsapp-host>:8080` reports no
   missing devices or variables.
4. Run the port against a **copy** of an existing Windows database: the dashboard shows the
   same history, `/api/energy/daily` returns the same values as on Windows, and new rows
   keep the same format (`received_at` in UTC ISO-8601).
5. Start a second copy with the same database: it must refuse to run.
6. Fill the log past 5 MB (or lower `LOG_MAX_BYTES` temporarily): `pvsapp.log.1` appears
   and logging continues in a new `pvsapp.log`.
7. If Settings is ported: a first start with no `pvsapp.ini` opens it; Find automatically
   finds the PVS; Save writes only the changed lines and restarts the app.
