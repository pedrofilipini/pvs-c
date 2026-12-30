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

There are two ways to get it: **download it ready to use** (easiest, about a minute), or
[build it yourself](#build-it-yourself) from the source code.

## Download and run (easiest)

You don't need to install anything else.

1. **Download:** [pvsapp-windows-x64.zip](https://github.com/pedrofilipini/pvs-c/releases/latest/download/pvsapp-windows-x64.zip)
   (about 5 MB).
   If your browser says the file *isn't commonly downloaded*, choose **Keep**. In Microsoft
   Edge: point at the download, click the **…** (three dots) button, then **Keep**.
2. **Unzip it:** open your Downloads folder, right-click `pvsapp-windows-x64.zip`, choose
   **Extract All…**, then **Extract**. A folder named `pvsapp-windows` opens. You can move this
   folder anywhere, for example to Documents; keep its files together.
   Don't start the program from inside the ZIP without extracting it: it won't find its
   dashboard files there.
3. **Start it:** in the `pvsapp-windows` folder, double-click `pvsapp.exe`.
4. **Allow it the first time:** Windows may show a blue box titled **Windows protected your
   PC**. This is normal for a free program that is not from a large company. Click **More
   info**, then click **Run anyway**. Windows asks only once.
   If you prefer not to run a downloaded program, [build it yourself](#build-it-yourself)
   instead: you get the same program, made on your own computer from the source code.
5. **Connect to your PVS:** the Settings window opens. Click **Find automatically** (or type
   your PVS's IP address), then click **Save and restart**.
   pvsapp then asks whether it should **start with Windows**. pvsapp collects only while it
   runs, so **Yes** is usually what you want: it then starts in the tray every time you sign in.
   You can change this later with the **Start with Windows** box at the bottom of Settings
   ([details](../docs/APP.md#start-with-windows)).
6. **See your solar data:** click **Open dashboard**, or open http://localhost:8080/ in your
   browser.

Also read [Before the first run: fixed addresses](#before-the-first-run-fixed-addresses).

### Updating to a new version

**Don't delete your `pvsapp-windows` folder:** your whole history is in it (`pvs_data.db`).

1. Stop pvsapp: right-click the sun icon in the tray and choose **Exit**.
2. Download and unzip the new version, as in steps 1 and 2 above.
3. From the new folder, copy **`pvsapp.exe`** and the **`web`** folder into your existing
   `pvsapp-windows` folder, and choose **Replace the files in the destination**.
4. Double-click `pvsapp.exe` in your existing folder. Your history, settings and paired phones
   are all still there.

To be safe, make a backup first: it's one folder to copy, step by step in
[docs/BACKUP.md](../docs/BACKUP.md#windows).

### Add your history from before pvsapp

pvsapp measures from the day it first runs. To see the years before that on the dashboard's
**History** tab, add CSV files: SunStrong's yearly export files, another monitoring site's
export, a spreadsheet saved as CSV (a year, month or date column, and Solar, Consumption or
Grid columns in kWh), or any CSV the dashboard's History tab downloaded. A file only fills
gaps: what pvsapp measured itself is never changed.

* In **Settings**, on the **History** tab, click **Import files…** and pick one or more files.
  It says what each file added, or why a file couldn't be read.
* Or drag the files onto *History › Add your history* on the dashboard. That needs a
  password, so others on your home network can't change your history: in **Settings** ›
  **History**, type one under **Changes on the dashboard** and click **Save and restart**.
  The dashboard asks for it every time you add or remove files.

What a file may look like: [docs/APP.md](../docs/APP.md#adding-history).

### When your PVS doesn't measure everything

A meter without current clamps reads 0 forever, and a system with one central inverter has no
per-panel data. pvsapp notices by itself and leaves out what it can't know, in its window, on
the dashboard, in the phone app and in its widgets: home use and the grid without a home-use
(consumption) meter, the panel pages without per-panel data. Without a working solar
(production) meter it adds up what the panels report. Both meters are still read and saved, and
if clamps are fitted later pvsapp switches back by itself.

To show everything anyway, tick **Show everything** on the **Dashboard** tab of **Settings**,
or turn on **Settings › Show everything** in the Solar app on a phone paired for away from
home (it works at once). Whichever was changed last counts.

### See what your solar is worth

In **Settings**, on the **Electricity** tab, choose the U.S. average price, type one price per
kWh, or fill in the price list from your bill (prices that depend on use, other charges, the
monthly charge, the solar credit; an example is next to the box), then click **Save and
restart**. The dashboard and the phone app then show dollars, and with a price list an estimate
of each month's bill. The list is kept in `electricity_prices.txt` next to `pvsapp.ini`.
The dashboard's *History* tab then shows every charge of a month (click it), and **Prices…** there
changes the list with the dashboard password.
[How it is worked out](../docs/APP.md#electricity-price-electricity_price).

### See your data on the phone away from home

The download includes remote access for the Solar phone app (since 0.3.0):

1. In **Settings**, on the **Away from home** tab, tick **Let the Solar phone app reach this
   computer when I'm away from home**, then click **Save and restart**. pvsapp asks your router
   to forward one UDP port to it (UPnP, or PCP / NAT-PMP). That forward points at this computer's address, so
   give it a fixed one first (see [fixed addresses](#before-the-first-run-fixed-addresses)).
2. On the same tab, **Windows Firewall** says whether phones can reach pvsapp. If Windows
   asked *"Allow pvsapp on your network?"* when pvsapp first started and you clicked
   **Allow**, it already says so. If not (you clicked Cancel, or Windows treats your home
   network as **Public**), click **Allow through Windows Firewall** and answer **Yes** in
   Windows' prompt. pvsapp then marks your home network as Private (if it was Public) and adds
   one rule that lets pvsapp in on home networks only. The dashboard's *System > Away from
   home* card has the same button when it is opened on this computer.
3. On the dashboard, *System > Away from home > Add a phone* shows a QR code: scan it with the
   phone on your home Wi-Fi.

**Share your Wi‑Fi with guests?** Without a password, anyone on your home Wi‑Fi can pair a phone
of their own and keep seeing your solar data and home use from anywhere. Set a dashboard password
in Settings › **History** › *Changes on the dashboard* (then **Save and restart**), and *Add a
phone* asks for it: [docs/PASSWORD.md](../docs/PASSWORD.md) explains it.

The dashboard's card also tells you if the router didn't forward the port, or if your
internet provider doesn't give your home a public address (CGNAT), in which case remote
access works only over IPv6, if your home has it. Details: [docs/APP.md](../docs/APP.md#remote-access).

## Build it yourself

### Install the compiler

Building needs the MinGW-w64 C compiler, `gcc`, and Windows must be able to find it (it must be
on `PATH`). You do this once. To check whether you already have it, open PowerShell and run
`gcc --version`: if it prints a version number, skip to [Build](#build).

The steps below use MSYS2, a free installer for open-source tools on Windows.

**1. Install MSYS2.** Download the installer from [msys2.org](https://www.msys2.org/) and run
it, keeping the default folder `C:\msys64`. When it finishes, untick *Run MSYS2 now*.

MSYS2 on its own is only the package manager: the compiler comes in the next step.

**2. Install gcc.** From the Start menu open **MSYS2 UCRT64**. Use that one, not "MSYS2 MSYS"
or the others, which install a different compiler. In that window type:

```
pacman -S mingw-w64-ucrt-x86_64-gcc
```

and press Enter, then Enter again (or `Y`) to confirm. When the prompt comes back, close the
window.

**3. Add gcc to `PATH`.** The compiler is now in `C:\msys64\ucrt64\bin`, but Windows doesn't look
there yet.

1. Press Start, type **environment variables**, and open **Edit the system environment
   variables**.
2. Click **Environment Variables…**.
3. Under *User variables for (your name)*, select **Path** and click **Edit…**.
4. Click **New**, paste `C:\msys64\ucrt64\bin`, and click **OK** on all three windows.

**4. Check it.** Close any PowerShell windows you have open (they keep the old `PATH`), open a
new one, and run:

```powershell
gcc --version
```

It should print a line starting with `gcc.exe (Rev…, Built by MSYS2 project)` and a version
number.

If it says *gcc is not recognized*: the `PATH` entry is missing or misspelled, or this
PowerShell window was opened before you changed it. Also check that the folder
`C:\msys64\ucrt64\bin` exists and contains `gcc.exe`; if it doesn't, step 2 was run in a window
other than **MSYS2 UCRT64**.

**Another option:** [WinLibs](https://winlibs.com/) offers the same compiler as a ZIP file with
no installer. Extract it and add its `mingw64\bin` folder to `PATH` as in step 3.

### Get the source

On the GitHub page click the green **Code** button, then **Download ZIP**, and extract it, for
example to `C:\pvs-c`. You don't need git. (If you use git: `git clone` the repository instead.)

### Build

In PowerShell, go to the `pvs-c` folder (the one containing `windows`, `src` and `web`) and run
the build:

```powershell
cd C:\pvs-c
```

```powershell
.\windows\build.bat
```

It ends with `Build OK`. This produces `windows\build\pvsapp.exe`, `pvs-cli.exe`,
`test_unit.exe`, the dashboard files in `windows\build\web\`, and a `pvsapp.ini` on the first
build.

* *Go not found: building pvsapp without remote access* is fine: everything works except
  **Away from home** ([remote access](../docs/REMOTE.md) for the Solar phone app). To build it
  in, install Go 1.26 or newer: download the Windows installer (`.msi`, *amd64*) from
  [go.dev/dl](https://go.dev/dl/) and run it; it puts Go on `PATH` by itself. Open a **new**
  PowerShell window, check with `go version`, and run `.\windows\build.bat` again. The first
  build with Go downloads the Go modules it needs (WireGuard), so it needs the internet once.
  If your Go is older than the version in `remote\go.mod`, Go downloads the right version by
  itself during the build.
* SQLite needs no install: pvsapp uses the copy built into Windows 10 and 11.
* *'gcc' is not recognized*: see step 4 of [Install the compiler](#install-the-compiler).

## Before the first run: fixed addresses

In your router, add a **DHCP reservation** (also called "reserved IP", "static lease" or "fixed
address") for the PVS and for this computer. pvsapp reaches the PVS by its IP address. If the
router hands it a new one, pvsapp finds the same PVS again after a few minutes without data
([how](../docs/APP.md#when-the-pvss-address-changes)), but a reservation avoids the gap. Phones and
bookmarks that open the dashboard use this computer's address.

## Run a copy you built

Double-click `windows\build\pvsapp.exe`. On the first start the Settings window opens: click
**Find automatically**, then **Save and restart**, and answer whether it should start with
Windows. The dashboard is at http://localhost:8080/

To stop pvsapp cleanly and start the freshly built copy in the tray (for example after a rebuild):

```powershell
powershell -ExecutionPolicy Bypass -File .\windows\tools\restart-pvsapp.ps1
```

## Troubleshooting

* **pvsapp's log** is `pvsapp.log` in the pvsapp folder: every error is in it.
* **pvs-diag** tests every way of reaching the PVS and ends its report with a plain-language
  diagnosis (what works, what doesn't, and what to do). Download it from the
  [pvs-diag release](https://github.com/pedrofilipini/pvs-c/releases/tag/pvs-diag-1.2), or find
  it as `build\pvs-diag.exe` after building.

How to read both: [docs/TROUBLESHOOTING.md](../docs/TROUBLESHOOTING.md).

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
| `diag/pvs_diag.c`, `diag/README.txt` | pvs-diag, the connection test ([docs/TROUBLESHOOTING.md](../docs/TROUBLESHOOTING.md)) |
| `build.bat` | Builds everything into `windows\build\` |
| `tools/restart-pvsapp.ps1` | Stops any running pvsapp cleanly and starts `windows\build\pvsapp.exe` in the tray |

The library (`../src`, `../include`), the dashboard (`../web`), `pvs-cli` and the unit tests are
shared with the Linux and macOS versions.
