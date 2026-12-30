# pvs-c

Tools for reading a SunStrong (formerly SunPower) PVS5 or PVS6 gateway over its local
API, written in C. There are three versions of the collector app:

| Version | For | Folder |
|---|---|---|
| **Windows version** | Your Windows PC: a desktop app with a window, tray icon and Settings window. Collects while the PC is on. | [windows/](windows/README.md) |
| **Minimal Linux version** | A **remote, always-on Linux machine without a screen** (a Raspberry Pi, a home server), managed over SSH. No window or tray: it runs as a systemd service, collects 24/7 and serves the dashboard to your PC and phone. | [linux/](linux/README.md) |
| **Minimal macOS version** | A **Mac that stays on** (for example a Mac mini). No window or menu-bar icon: it runs in the background as a launchd service, collects 24/7 and serves the dashboard. | [macos/](macos/README.md) |

All three collect the same data into the same database format (a database can be copied between
them) and serve the same dashboard. Everything else in this folder is shared by all three. The
Linux version also comes as a **Docker image**, for a Linux server that already runs Docker
([docker/](docker/README.md)).

> **Downloads, ready to use:**
>
> * **Windows:** [pvsapp-windows-x64.zip](https://github.com/pedrofilipini/pvs-c/releases/latest/download/pvsapp-windows-x64.zip)
>   (no install needed). Step-by-step help: [Download and run](windows/README.md#download-and-run-easiest).
> * **Linux** (Raspberry Pi OS, Debian, Ubuntu; 64-bit):
>   [pvsapp-linux-arm64.deb](https://github.com/pedrofilipini/pvs-c/releases/latest/download/pvsapp-linux-arm64.deb)
>   for a Raspberry Pi, [pvsapp-linux-amd64.deb](https://github.com/pedrofilipini/pvs-c/releases/latest/download/pvsapp-linux-amd64.deb)
>   for a PC or server. Step-by-step help: [Install the package](linux/README.md#install-the-package-easiest).
> * **macOS** (12 or newer):
>   [pvsapp-macos-arm64.tar.gz](https://github.com/pedrofilipini/pvs-c/releases/latest/download/pvsapp-macos-arm64.tar.gz)
>   for Apple silicon, [pvsapp-macos-x86_64.tar.gz](https://github.com/pedrofilipini/pvs-c/releases/latest/download/pvsapp-macos-x86_64.tar.gz)
>   for Intel. Step-by-step help: [Install the download](macos/README.md#install-the-download-easiest).
> * **Docker** (Linux, 64-bit): `ghcr.io/pedrofilipini/pvs-c`. Step-by-step help: [pvsapp with Docker](docker/README.md).
> * **Android phone app:** [solar.apk](https://github.com/pedrofilipini/pvs-c/releases/latest/download/solar.apk)
>   (open this link on the phone). Step-by-step help: [Install](android/README.md#install).
>
> All downloads: [Releases](https://github.com/pedrofilipini/pvs-c/releases/latest).

| Component | Description | Documentation |
|---|---|---|
| **pvsapp** | Data collector and web dashboard. Stores live power, per-panel and meter readings in SQLite and serves a dashboard on your local network. | [docs/APP.md](docs/APP.md) (Windows), [linux/README.md](linux/README.md) (Linux), [macos/README.md](macos/README.md) (macOS) |
| **pvs-cli** | Command-line tool: read any variable, list every device, stream live power. | [below](#pvs-cli) |
| **libpvs** | C library: a port of SunStrong's [pypvs](https://github.com/SunStrong-Management/pypvs) 0.2.9 with the same API and behaviour, plus access to the PVS's full device list. | [docs/LIBRARY.md](docs/LIBRARY.md) |
| **Protocol notes** | The PVS local API request by request, with `curl` examples. | [docs/PROTOCOL.md](docs/PROTOCOL.md) |
| **Porting notes** | How each Windows-specific part was replaced on Linux and macOS. | [docs/PORTING.md](docs/PORTING.md) |
| **Android app** | "Solar": the data on a phone, with screens of its own: what's happening now, alerts (and notifications for them), today vs yesterday, history, roof map, and two home-screen widgets. At home, and away from home with remote access. Without pvsapp it shows the live values, each panel included, straight from the PVS. | [android/README.md](android/README.md) |
| **Away from home** (remote access) | The Solar phone app reaches pvsapp from anywhere through WireGuard built into pvsapp and the app: self-hosted, free, no separate VPN app or account. Turned on in Settings (Windows) or `pvsapp.ini` (Linux, macOS). | [docs/APP.md](docs/APP.md#remote-access) (setup), [docs/REMOTE.md](docs/REMOTE.md) (design) |

## Features

![The dashboard's Overview tab](docs/screenshots/overview.png)

More pictures of the dashboard: [docs/APP.md](docs/APP.md#dashboard). They show made-up
demo data, not a real system.

* **No runtime to install.** On Windows, HTTPS and WebSocket use Windows' WinHTTP and the
  database uses Windows' built-in `winsqlite3.dll`; the executables are statically linked. On
  Linux and macOS, pvsapp uses the system's libcurl and SQLite (on macOS both come with the system).
* **Live dashboard** with power flow, daily energy, per-panel output, a roof map of your
  panels ([typed in or from a layout file](docs/PANEL_LAYOUT.md)) and every raw PVS variable.
* **Panel health over time.** Each panel's daily energy against the middle panel, with
  shade that comes back every year told apart from a panel losing output, and each
  microinverter's heatsink temperature over time the same way. Roofs with
  [panels facing different ways](docs/APP.md#roof-faces-panel_groups) compare each panel
  with its own face, found by itself.
* **Full history.** Monthly totals from before pvsapp started (SunStrong's export back to
  installation, another site's CSV, or a spreadsheet) are added by dropping the files on the
  dashboard's History tab (or Settings › History on Windows), and combined with pvsapp's own
  measurements. [Templates](docs/import-templates/README.md) to fill in with your own yearly,
  monthly, daily or hourly figures.
* **Shows only what your PVS measures.** A meter without current clamps reads 0: pvsapp
  notices, leaves home use and the grid out (or takes solar from the panels added up) and
  switches back by itself when clamps are fitted. *Show everything* (pvsapp.ini, Windows
  Settings, or the phone app) shows every part anyway.
* **What your solar is worth.** Set your electricity price, or use the U.S. average, and the
  dashboard and the phone app show it in dollars. With a
  [price list](docs/APP.md#electricity-price-electricity_price) (prices by use, fees, solar credit,
  dated changes) pvsapp also estimates each month's bill, charge by charge, and the prices can be
  edited on the dashboard with its password.
  [Example with real prices](docs/price-templates/austin-energy.txt). Off by default.
* **Works without the live stream.** Some PVS firmware won't turn on its live stream for the
  owner account; pvsapp then reads the live values every 5 s instead, so everything still works.
* **Silent-panel detection.** pypvs only sees a microinverter after it has sent data, so a
  failed microinverter is invisible to it. libpvs also reads the PVS's full device list, which
  includes every commissioned inverter, and pvsapp cross-checks panel totals against the
  production meter.
* **Windows: easy setup.** Double-click, click *Find automatically*, then *Save*, and choose
  whether it starts with Windows. It runs quietly
  in the tray, with a window that shows solar power now, today's production, home use, grid and
  panels at a glance.
* **Linux: unattended.** Starts at boot, restarts itself if it ever stops, logs to the systemd
  journal, and uses about 37 MB of memory and under 1% of one CPU core on a Raspberry Pi 4. The macOS version works the same
  way with launchd.
* **Bounded database size.** Per-second live data older than 30 days is compacted to two
  readings per minute, keeping energy totals exact.
* **Compatible database.** pvsapp reads and extends databases written by the Python
  `pvs_collector.py`, so existing history is kept.
* **Phone app.** The Android app "Solar" finds pvsapp on the home network by itself, and with
  **Away from home** turned on it also works over mobile data, through WireGuard built into
  pvsapp: no VPN app, account or cloud service. The router forward is set up by itself (UPnP,
  PCP or NAT-PMP), and over IPv6 none is needed. The app can also notify about problems (the
  PVS offline, panels silent), checked every 15 minutes, without a push service. On the home
  Wi-Fi it can also show the live values without pvsapp, straight from the PVS
  ([how](android/README.md#without-pvsapp)).
* **Follows the PVS.** If the router gives the PVS a new address, pvsapp finds the same PVS
  (checked by serial number) on the local network after a few minutes and carries on.

## Requirements

* A PVS5 or PVS6 on the same network as the computer, with firmware new enough for the local
  API (`ssm_owner` login). The minimums are pypvs's, since libpvs is a port of pypvs 0.2.9:
  **PVS6: 2025.06, build 61839**; **PVS5: 2025.11, build 5412**. Tested on a PVS6 with
  2025.10.20, build 61846. The firmware version is in the SunStrong Connect app (*Profile ›
  System Info › PVS Firmware Version*), and once pvsapp runs, on the dashboard's *System* tab.
  pvsapp finds its IP address on the local network (or you type it in). The password (the last
  5 characters of its serial number) is worked out automatically.
* **Windows version:** Windows 10 or 11 (x64). Nothing to install if you
  [download it](windows/README.md#download-and-run-easiest). To build: MinGW-w64 `gcc` on `PATH` (step-by-step
  with MSYS2 in [windows/README.md](windows/README.md#install-the-compiler), or use
  [WinLibs](https://winlibs.com/)).
* **Linux version:** Linux with systemd. Nothing to build with the
  [package](linux/README.md#install-the-package-easiest) (Debian 12+, Ubuntu 22.04+, Raspberry Pi
  OS 12+, 64-bit). To build: `gcc`, `make`, libcurl and SQLite development files (see
  [linux/README.md](linux/README.md#build-and-install-it-yourself)). Or, as a container: Docker
  on 64-bit Linux, with the host's network ([docker/README.md](docker/README.md)).
* **macOS version:** a Mac that doesn't sleep, macOS 12 or newer. Nothing to build with the
  [download](macos/README.md#install-the-download-easiest). To build: Apple's Command Line Tools
  (`xcode-select --install`); see [macos/README.md](macos/README.md#build-and-install-it-yourself).
* **Away from home, when you build it yourself:** [Go](https://go.dev/dl/) 1.26 or newer, on
  any of the three systems (the Windows, Linux and macOS downloads already include it). Without Go,
  pvsapp is built and works the same, only without Away from home. How to install Go is in each version's
  README: [Windows](windows/README.md#build), [Linux](linux/README.md#build-and-install-it-yourself),
  [macOS](macos/README.md#build-and-install-it-yourself). On Linux, Debian's and Raspberry Pi OS's `golang-go`
  package is too old: install Go from go.dev as described there.
* **Away from home, to use it:** a router with UPnP (or one UDP port forwarded by hand) and a
  public IPv4 address from your internet provider (not CGNAT).

## Quick start

**Windows, the easiest way (download):**

1. Download [pvsapp-windows-x64.zip](https://github.com/pedrofilipini/pvs-c/releases/latest/download/pvsapp-windows-x64.zip).
2. Right-click it, choose **Extract All…**, then **Extract**.
3. In the folder that opens, double-click `pvsapp.exe`.
4. If Windows shows **Windows protected your PC**: click **More info**, then **Run anyway**.
   This is normal for a free program that is not from a large company, and Windows asks only
   once. If you prefer not to run a downloaded program, build it yourself (below).
5. In Settings, click **Find automatically**, then **Save and restart**. Then click **Open
   dashboard**.

More help, with every step explained: [Download and run](windows/README.md#download-and-run-easiest).

**Windows, building it yourself:**

1. **Install the C compiler** (once). Skip this if `gcc --version` already works in PowerShell.
   Otherwise follow [Install the compiler](windows/README.md#install-the-compiler): install
   MSYS2, run `pacman -S mingw-w64-ucrt-x86_64-gcc` in **MSYS2 UCRT64**, and add
   `C:\msys64\ucrt64\bin` to `PATH`.

2. **Get the source:** on GitHub click **Code › Download ZIP** and extract it, for example to
   `C:\pvs-c` (no git needed). In PowerShell, go to that folder, the one that contains
   `windows`, `src` and `web`:

   ```powershell
   cd C:\pvs-c
   ```

3. **Build:**

   ```powershell
   .\windows\build.bat
   ```

   It ends with `Build OK`. "Go not found: building pvsapp without remote access" is fine: Go
   is only needed for **Away from home** in the phone app. To build that in, install Go 1.26 or
   newer from [go.dev/dl](https://go.dev/dl/) (the Windows `.msi`), open a new PowerShell
   window and build again ([details](windows/README.md#build)). SQLite needs no install
   (Windows 10/11 include it).

4. **Give the PVS and this computer fixed addresses:** in your router, add a *DHCP reservation*
   (also called "reserved IP", "static lease" or "fixed address") for both. pvsapp reaches the
   PVS by its IP address; if the router hands it a new one, pvsapp finds the same PVS again
   after a few minutes without data, but a reservation avoids the gap. Phones and Away from
   home use this computer's address.

5. Double-click `windows\build\pvsapp.exe`. The Settings window opens: click **Find
   automatically** (or type your PVS's IP address), then **Save and restart**.

6. Click **Open dashboard**, or open http://localhost:8080/.

All settings, including the roof map, can be changed later from **Settings** in the app.
They are stored in `pvsapp.ini` next to the exe (see
[windows/app/pvsapp.ini.example](windows/app/pvsapp.ini.example) and [docs/APP.md](docs/APP.md#configuration)).

**Linux (Raspberry Pi or server), the easiest way:** on the server, download and install the
package. It starts right away, finds the PVS by itself and starts at every boot:

```bash
A=$(dpkg --print-architecture)
curl -LO "https://github.com/pedrofilipini/pvs-c/releases/latest/download/pvsapp-linux-$A.deb"
sudo apt install "./pvsapp-linux-$A.deb"
```

Then open http://*server*:8080/ (http://pi.local:8080/, say). Step-by-step help:
[Install the package](linux/README.md#install-the-package-easiest).

**Linux, building it yourself:** follow [linux/README.md](linux/README.md#build-and-install-it-yourself):
get the source (git clone or copy over SSH), install the build tools and, for Away from home,
Go, then `make`, `sudo make install` and `sudo systemctl enable --now pvsapp`.

**Docker (a Linux server that already runs Docker):** set your time zone and run:

```bash
docker run -d --name pvsapp --network host --restart unless-stopped \
  -e TZ=America/Los_Angeles -v pvsapp-data:/data ghcr.io/pedrofilipini/pvs-c:latest
```

It finds the PVS by itself; the dashboard is at http://*server*:8080/. Step-by-step help and
Compose: [pvsapp with Docker](docker/README.md).

**macOS:** in Terminal (`arm64` on Apple silicon, `x86_64` on Intel, as `uname -m` says):

```bash
A=$(uname -m)
curl -fLO https://github.com/pedrofilipini/pvs-c/releases/latest/download/pvsapp-macos-$A.tar.gz
tar xzf pvsapp-macos-$A.tar.gz && sudo pvsapp-macos-$A/install.sh
```

It finds the PVS by itself; the dashboard is at http://localhost:8080/. Step-by-step help, and
building it yourself: [macos/README.md](macos/README.md).

## Backups and updates

Your whole history is in **one file** on your computer, `pvs_data.db`, and nowhere else.
**Back it up before you reinstall, move pvsapp or delete any of its folders:**
[docs/BACKUP.md](docs/BACKUP.md) shows how, step by step, for every version.

Updating never needs deleting anything, and keeps your data: see *Updating* in the
[Windows](windows/README.md#updating-to-a-new-version),
[Linux](linux/README.md#updating-to-a-new-version), [macOS](macos/README.md) or
[Docker](docker/README.md#updating) README.

Share your Wi‑Fi with guests? Set a dashboard password so only you can pair phones:
[docs/PASSWORD.md](docs/PASSWORD.md).

## Troubleshooting

Parts of the dashboard missing, or pvsapp can't reach the PVS? [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md)
has quick checks, where each version keeps its log, and **pvs-diag**: a Windows connection test
that tries every way of reaching the PVS, only reads, and ends its report with a plain-language
diagnosis (what works, what doesn't, and what to do). Download it from the
[pvs-diag release](https://github.com/pedrofilipini/pvs-c/releases/tag/pvs-diag-1.2).

## pvs-cli

```
pvs-cli [-v] -h <host> [-u user] [-p password] <command>

  info              serial, Wi-Fi SSID, MAC          (no password needed)
  features          which device types the PVS has
  update            every device with every field, as tables
  update-json       the same as JSON (pypvs field names)
  var  <name>       one variable, e.g. /sys/info/uptime
  vars <prefix>     all variables under a prefix, e.g. /sys/devices/inverter/
  json <prefix>     the same as JSON
  ws   [seconds]    stream live power from the WebSocket
  devices           full PVS device list, including inverters that never report
  devices-raw       the same with every field the PVS sends
```

`-v` enables debug logging (every request). If `-p` is omitted, the password is derived
from the PVS serial number. The environment variables `PVS_HOST`, `PVS_USER` and
`PVS_PASSWORD` can be used instead of the options, which keeps the password out of your
command history:

```powershell
$env:PVS_HOST = "192.168.1.50"
```
```powershell
.\windows\build\pvs-cli.exe update
```

On Linux, it is `linux/build/pvs-cli`, or `/opt/pvsapp/pvs-cli` once installed; on macOS,
`macos/build/pvs-cli` or `/usr/local/pvsapp/pvs-cli`.

## Project layout

```
include/pvs.h          public API, documented                         (shared)
src/                   library implementation                         (shared)
  pvsapp_mobile.inc      /api/mobile/summary, day and pair, #included by all three pvsapp.c (not libpvs)
  pvsapp_panels.inc      panel energy per day (panel_daily), #included the same way
  pvsapp_refind.inc      finds the PVS again when its address changes, #included the same way
  pvsapp_remote.inc      Away from home: phones, pairing, /api/remote/*, #included the same way
  pvsapp_history.inc     monthly history from CSV files: history_dir, /api/history/*, #included the same way
  pvsapp_mdns.c, .h      announces pvsapp on the home network so the phone app finds it (pvsapp only)
  fcgi.c                 login and /vars requests          (pypvs: pvs_fcgi.py)
  pvs.c                  PVS object, firmware, probe       (pvs.py, firmware.py)
  updaters.c             gateway/inverter/meter/ESS/TS     (updaters/*.py)
  models.c               data models and live data         (models/*.py)
  websocket.c            live telemetry client             (pvs_websocket.py)
  devices.c              full device list via dl_cgi       (libpvs extension)
  pvs_find.c             finds PVSs on the local networks  (libpvs extension)
  util.c                 errors, logging, Python-compatible number parsing
  json.c                 JSON parser
  compat.c, compat.h     locks, threads, events, sleep, time for Windows, Linux, macOS
web/                   the dashboard (index.html, qr.js, favicon.ico) and phone.html, the page its QR code opens (shared)
examples/pvs_cli.c     pvs-cli, also a usage example for the library  (shared)
tests/test_unit.c      offline checks of Python-compatible behaviour  (shared)
tests/parity.py        live comparison against pypvs
tests/audit_raw.py     independent check of what pvsapp reports
docs/                  APP.md, LIBRARY.md, PROTOCOL.md, PORTING.md, REMOTE.md, TROUBLESHOOTING.md, PASSWORD.md, BACKUP.md
  screenshots/         the dashboard pictures, made from made-up data by make_screenshots.py (demo_server.py)
remote/                Away from home in Go (WireGuard), built into pvsapp when Go is installed -> remote/README.md
  tunnel/                server and client side, keys, pairing, UPnP, PCP / NAT-PMP, IPv6
  capi/                  C functions for pvsapp, built as a C archive
  mobile/                the phone side (gomobile library for the Android app)

windows/               WINDOWS VERSION (desktop app)          -> windows/README.md
  http_win.c             network transport (WinHTTP: HTTPS and WebSocket)
  app/                   pvsapp: collector, window, tray, Settings, web server, icons
  diag/                  pvs-diag: connection test for troubleshooting (docs/TROUBLESHOOTING.md)
  build.bat              builds everything into windows\build\
  tools/restart-pvsapp.ps1   stops the running pvsapp cleanly and starts the new build

linux/                 MINIMAL LINUX VERSION (headless server) -> linux/README.md
  http_curl.c            network transport (libcurl HTTPS + small WebSocket client)
  pvsapp.c               collector, database, JSON API (no desktop parts)
  httpd.c                web server
  Makefile               make, make test, sudo make install / uninstall
  pvsapp.service         systemd service
  pvsapp.ini.example     configuration template with Linux defaults
  deb/                   Debian package: make deb, build-release.sh (release build in Ubuntu 22.04)

docker/                THE LINUX VERSION IN A CONTAINER      -> docker/README.md
  Dockerfile             builds pvsapp (with Go) and the small image that runs it
  entrypoint.sh          makes /data/pvsapp.ini the first time, starts pvsapp
  compose.yaml           the same for Docker Compose
.github/workflows/docker.yml   publishes the image (ghcr.io/pedrofilipini/pvs-c) for each release

macos/                 MINIMAL MACOS VERSION (background)     -> macos/README.md
  http_curl.c            network transport (as linux/, with macOS socket options)
  pvsapp.c               collector, database, JSON API (no desktop parts)
  httpd.c                web server
  Makefile               make, make test, sudo make install / uninstall
  com.pvsapp.collector.plist   launchd service
  pvsapp.ini.example     configuration template with macOS paths
  install.sh             installs the download (sudo ./install.sh), or removes it
.github/workflows/macos.yml    builds and tests it on GitHub's Macs, packages the downloads

android/               ANDROID APP ("Solar", Kotlin + Jetpack Compose) -> android/README.md
  app/src/main/          the app: screens, charts, talking to pvsapp
  app/src/test/          tests on real (anonymised) pvsapp data, screenshots
  docs/screenshots/      images for its README
```

## Security notes

* `pvsapp.ini` can contain your PVS password. Keep it out of version control (the included
  `.gitignore` excludes it) and don't share it. On Linux it is readable only by root and the
  service; on macOS only by the user the service runs as.
* The PVS uses a self-signed certificate, so certificate checks are disabled for
  connections to it, as in pypvs. Only point the tools at your own PVS on your own network.
* The dashboard has no login. On Windows keep `http_bind = 127.0.0.1` unless you trust every
  device on your network. The Linux and macOS versions open it to your network by default (`0.0.0.0`),
  so your phone can reach it: never forward its port to the internet. Turning on Away from home
  in the Windows Settings also opens it to your network, because pairing a phone needs that.
* Away from home forwards only one UDP port (51820 by default) to pvsapp. Only paired phones
  can use it: WireGuard ignores everything else, and through the tunnel a phone can only read
  the dashboard's data, not change settings. The dashboard's *System › Away from home* lists
  the paired phones and can remove them.

## Support this project

pvs-c is free and stays free. If you like it and want to support my work, you can send a
donation on Venmo: [`@Pedro-F-Santos`](https://venmo.com/u/Pedro-F-Santos). Thank you!

## License

Copyright (C) 2026 the pvs-c authors. This project is free software under the
[GNU Affero General Public License v3.0 or later](LICENSE) (AGPL-3.0-or-later): you may use,
copy, modify and share it, but any version you distribute, or run as a network service for
others, must be released under the same license with its source code.

The parts ported from pypvs are also covered by pypvs's MIT License; see Credits below.

## Credits

libpvs is a C port of [pypvs](https://github.com/SunStrong-Management/pypvs) by Aleksandar
Mitev / SunStrong Management, used under the MIT License. See
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for the license text and which files it covers.

## Disclaimer

This project is not affiliated with or endorsed by SunStrong Management or SunPower. It
uses the PVS's documented local owner API (`ssm_owner`) in read-only fashion, except for
enabling the live-telemetry WebSocket, which pypvs does as well.
