# pvsapp for macOS: the minimal version for a Mac

This folder is the **minimal, headless version** of pvsapp for a Mac. It runs **in the background**,
started by macOS itself at every boot. It has no window and no menu-bar icon, and you manage it from
**Terminal**. Use it on a Mac that stays on, for example a Mac mini, on the same network as your PVS.

It does the job pvsapp exists for: it **collects your solar data around the clock** and **serves the
dashboard**. You open the dashboard in a browser on the Mac itself, or on your phone or another
computer on the same network.

> Looking for the app with a window, tray icon and Settings window? That is the
> [Windows version](../windows/README.md). For a Raspberry Pi or another Linux machine, use the
> [Linux version](../linux/README.md). All three collect the same data into the same database format
> and show the same dashboard.

## Which version should I use?

| | **Windows version** (`windows/`) | **Minimal Linux version** (`linux/`) | **Minimal macOS version** (this folder) |
|---|---|---|---|
| Runs on | Your Windows 10/11 PC | A Linux server or Raspberry Pi | A Mac that stays on |
| You manage it | With the mouse: window, tray icon, Settings | Over SSH: one config file, `systemctl` | In Terminal: one config file, `launchctl` |
| Starts | When you open it, or when you sign in (**Start with Windows**) | By itself at every boot | By itself at every boot, before anyone logs in |
| Dashboard | http://localhost:8080/ | http://*server*:8080/ | http://localhost:8080/ on the Mac, http://*mac*:8080/ from other devices |

## What is the same, and what was left out

**The same as the other versions:** the collector (live power about once per second, every panel
and meter, the PVS device list, data-logger counters), the database (same tables, same format, so a
database can be copied between versions), the compaction of old live data, the daily, monthly and
yearly energy totals, the JSON API and the dashboard itself (the same `web/` files), the Solar
phone app with [Away from home](#your-data-on-the-phone) (when built with Go), and
[finding the PVS again](../docs/APP.md#when-the-pvss-address-changes) when its address changes, and
[adding monthly history](../docs/APP.md#adding-history) from CSV files (on the dashboard's History tab, or
from a `history_dir` folder).

**Left out**, as in the Linux version:

| Windows feature | On the minimal macOS version |
|---|---|
| Window and tray icon | None. Check the status in Terminal, or open the dashboard. |
| Settings window, "Find automatically" | Edit `/usr/local/pvsapp/pvsapp.ini`, then restart. Find the PVS's address in your router's device list. If the PVS later gets a new address, pvsapp [finds it again by itself](../docs/APP.md#when-the-pvss-address-changes). |
| Log file with 5 MB rotation | Kept: the log is `/usr/local/var/pvsapp/pvsapp.log`. At 5 MB it becomes `pvsapp.log.1`, replacing the previous one. |
| Crash dumps, "previous run did not stop cleanly" warning | launchd **restarts it** 10 s after it stops with an error. |

## Requirements

* A Mac with Apple silicon (M1 and later) or Intel: macOS 12 (Monterey) or newer for the download.
* The PVS on the **same network** as the Mac.
* Only to build it yourself: Apple's **Command Line Tools** (the compiler and `make`; libcurl and
  SQLite are part of macOS), and for **Away from home** (the phone app reaching the Mac over the
  internet) **Go 1.26 or newer**. Without Go pvsapp works the same, except for that. The
  download has Away from home built in.
* The Mac **must not sleep**: a sleeping Mac collects nothing. See [Keeping the Mac awake](#keeping-the-mac-awake).

## Install the download (easiest)

Needs macOS 12 (Monterey) or newer, Apple silicon or Intel; nothing else to install. In
**Terminal**:

```bash
cd ~/Downloads
A=$(uname -m)        # arm64 on Apple silicon, x86_64 on Intel
curl -fLO https://github.com/pedrofilipini/pvs-c/releases/latest/download/pvsapp-macos-$A.tar.gz
tar xzf pvsapp-macos-$A.tar.gz
sudo pvsapp-macos-$A/install.sh
```

`sudo` asks for your Mac password. `install.sh` copies pvsapp to `/usr/local/pvsapp`, sets up
the launchd service to run as **your** user, and starts it, now and at every boot. With Away
from home built in. At the first start it **looks for the PVS** on the local network by itself
(`Found the PVS at …` in `/usr/local/var/pvsapp/pvsapp.log`). Then open
**http://localhost:8080/**.

In your router, give the PVS and this Mac fixed addresses (a **DHCP reservation**; see step 5
below for why). If you downloaded the file with a browser instead of `curl`, `install.sh`
removes the "downloaded from the internet" mark from it, which would stop launchd from starting
an app that isn't from the App Store or signed by a registered developer.

**Updating:** the same commands with the new download (`install.sh` stops the running copy,
replaces it and starts it again; settings, database and paired phones stay). To keep a copy
of your data, for example before reinstalling: [docs/BACKUP.md](../docs/BACKUP.md#macos).
**Removing:** `sudo pvsapp-macos-$A/install.sh uninstall` (keeps your settings and database).

Everything else in this README applies the same: the settings in `/usr/local/pvsapp/pvsapp.ini`,
the [everyday commands](#everyday-commands), [Keeping the Mac awake](#keeping-the-mac-awake).

## Build and install it yourself

To build from the source code instead, for example to try changes that aren't released yet:

**1. Get the source code onto the Mac**, into one folder, for example `~/pvs-c`. Either with git
(part of the Command Line Tools, step 2), in Terminal:

```bash
git clone https://github.com/pedrofilipini/pvs-c.git ~/pvs-c
```

or download it from GitHub (**Code › Download ZIP**) and extract it. Only these seven folders are
needed (`remote` only for Away from home):

```
include  src  examples  tests  web  remote  macos
```

**2. Install the Command Line Tools** (once). In Terminal:

```bash
xcode-select --install
```

and click **Install** in the window that opens. If it says they are already installed, go on.

**For Away from home, also install Go** (once): download the macOS installer from
[go.dev/dl](https://go.dev/dl/) (the `.pkg` for Apple silicon, `arm64`, or for Intel, `amd64`)
and open it. It installs Go into `/usr/local/go`, where the build looks for it. Check in a new
Terminal window:

```bash
/usr/local/go/bin/go version
```

It should print `go version go1.26` or newer. (Homebrew's `brew install go` works too.)

**3. Build and run the tests:**

```bash
cd ~/pvs-c/macos
make
make test
```

`make` prints `Away from home: built in (Go …)` or, without Go,
`Away from home: not built in (Go not found, see README.md)`. With Go, the first build also
downloads the Go modules it needs (from the internet; a few MB).
`make test` should end with `PASS: 53/53 checks passed`.

**4. Install:**

```bash
sudo make install
```

This copies the program to `/usr/local/pvsapp` and installs the launchd service, which will run as
**your** user. It does **not** start anything yet. `sudo` asks for your Mac password.

**5. Set your PVS's address.** First, in your router, give the PVS and this Mac fixed
addresses: add a **DHCP reservation** for each (also called "reserved IP", "static lease" or
"fixed address"; in the Google Home app: *Wi-Fi > Settings > Advanced networking > DHCP IP
reservations*). pvsapp reaches the PVS by its IP address. If the router hands the PVS a new
one, pvsapp finds the same PVS again after a few minutes without data
([how](../docs/APP.md#when-the-pvss-address-changes)), but a reservation avoids the gap. Phones, bookmarks to the dashboard and the
router's port forward for [remote access](../docs/APP.md#remote-access) all use this Mac's
address. A reservation in the router is better than typing a static IP on the device: the PVS
has no setting for it, and a hand-set address can clash with the router's own range.

With `host` empty, as installed, pvsapp looks for the PVS on the local network by itself at the
first start. To give the address yourself (on a network with more than one PVS, say), open the
configuration:

```bash
nano /usr/local/pvsapp/pvsapp.ini
```

and fill in `host =` with the PVS's IP address, for example `host = 192.168.1.50`. Everything else
can stay as it is: the password is worked out automatically, and the dashboard is open to your
network (`http_bind = 0.0.0.0`). Save with **Ctrl+O**, **Enter**, then exit with **Ctrl+X**.

**6. Start it, now and at every boot:**

```bash
sudo launchctl bootstrap system /Library/LaunchDaemons/com.pvsapp.collector.plist
```

**7. Check that it works:**

```bash
tail -n 20 /usr/local/var/pvsapp/pvsapp.log
```

You should see `Dashboard: http://...` and, within a minute, `Poll #1`. Then open
**http://localhost:8080/** in a browser on the Mac.

## Keeping the Mac awake

The collector only runs while the Mac is awake. Two settings, in Terminal:

```bash
sudo pmset -a sleep 0
sudo pmset -a autorestart 1
```

* `sleep 0`: the Mac never sleeps by itself. The display still turns off as usual.
* `autorestart 1`: after a power cut the Mac starts by itself, and pvsapp with it. This only works
  on desktop Macs (Mac mini, iMac, Mac Studio, Mac Pro).

The same settings are in **System Settings → Energy** (or **Energy Saver** on older macOS):
"Prevent automatic sleeping when the display is off" and "Start up automatically after a power
failure". A MacBook with its lid closed sleeps anyway, unless it is plugged in with an external
display.

## Everyday commands

| To | Run |
|---|---|
| See if it's running | `sudo launchctl print system/com.pvsapp.collector \| grep state` (should say `state = running`) |
| Follow the log live (Ctrl+C to leave) | `tail -f /usr/local/var/pvsapp/pvsapp.log` |
| Restart (after changing the configuration) | `sudo launchctl kickstart -k system/com.pvsapp.collector` |
| Stop it (until the next boot) | `sudo launchctl bootout system/com.pvsapp.collector` |
| Stop it from starting at boot | `sudo launchctl disable system/com.pvsapp.collector`, then stop it as above |
| Let it start at boot again | `sudo launchctl enable system/com.pvsapp.collector`, then step 6 of Install |
| Read a PVS value by hand | `/usr/local/pvsapp/pvs-cli -h <pvs-ip> update` |

Stopping is always clean: pending readings are saved first (`Stopping: final commit` in the log).

## Where everything is

| What | Where |
|---|---|
| Program, dashboard files, this README | `/usr/local/pvsapp/` |
| Your settings | `/usr/local/pvsapp/pvsapp.ini` (readable only by you, because it can hold the PVS password) |
| Database | `/usr/local/var/pvsapp/pvs_data.db` |
| Away from home key | `/usr/local/var/pvsapp/pvsapp-remote.key` (readable only by your user; paired phones are in the database) |
| Log | `/usr/local/var/pvsapp/pvsapp.log` (and `pvsapp.log.1`, the previous 5 MB) |
| Service definition | `/Library/LaunchDaemons/com.pvsapp.collector.plist` |

## Configuration

`/usr/local/pvsapp/pvsapp.ini` uses the same keys as the other versions. Every key is explained in
[pvsapp.ini.example](pvsapp.ini.example). The ones you're most likely to change:

| Key | Default | Meaning |
|---|---|---|
| `host` | (empty) | IP address or hostname of your PVS. Empty = pvsapp looks for it on the local network |
| `password` | (empty) | Empty = derived from the PVS serial number |
| `http_bind` | `0.0.0.0` | `0.0.0.0` = dashboard open to your network; `127.0.0.1` = this Mac only |
| `http_port` | `8080` | Dashboard port |
| `expected_panels` | `0` | Number of panels on your roof (0 = the number the PVS knows) |
| `panel_layout` | (empty) | Roof map for the dashboard |
| `compact_after_days` | `30` | Live data older than this keeps 2 readings per minute |
| `remote_access` | `0` | `1` = [Away from home](#your-data-on-the-phone) for the phone app (needs a pvsapp built with Go) |
| `remote_port`, `remote_upnp`, `remote_address` | `51820`, `1`, (empty) | WireGuard's UDP port; ask the router to forward it (UPnP, PCP or NAT-PMP) and to let it in over IPv6; a fixed public name or address instead of the one the router reports |
| `history_dir` | (empty) | A folder of CSV files with [monthly history](../docs/APP.md#adding-history), imported at every start (readable by pvsapp). Files can also be added on the dashboard's History tab. |
| `show_everything` | `0` | `1` = show home use, the grid and the panel pages even when [your PVS doesn't measure them](#when-your-pvs-doesnt-measure-everything) |
| `electricity_price` | `off` | What your solar is worth in dollars: `average` (U.S.), a price per kWh such as `0.17`, or `list` for your own [price list](../docs/APP.md#electricity-price-electricity_price) (`sudo nano /usr/local/pvsapp/electricity_prices.txt`, or *History › Prices…* on the dashboard) |

After any change: `sudo launchctl kickstart -k system/com.pvsapp.collector`.

The Windows-only key `log_file` is ignored, so you can reuse a `pvsapp.ini` from
another version. If you do, change `database` to `/usr/local/var/pvsapp/pvs_data.db`.

## When your PVS doesn't measure everything

A meter without current clamps reads 0 forever, and a system with one central inverter has no
per-panel data. pvsapp notices by itself and leaves out what it can't know, on the dashboard,
in the phone app and in its widgets: home use and the grid without a home-use (consumption)
meter, the panel pages without per-panel data. Without a working solar (production) meter it
adds up what the panels report. Both meters are still read and saved, and if clamps are fitted
later pvsapp switches back by itself. The dashboard's FAQ (*Why are some parts
missing, like Home using or Grid?*) explains it.

To show everything anyway, either set `show_everything = 1` in `pvsapp.ini` and restart pvsapp,
or turn on **Settings › Show everything** in the Solar app on a phone paired for
[away from home](#your-data-on-the-phone). The phone's switch works at once and stays after a
restart; whichever was changed last, `pvsapp.ini` or the phone, counts.

## Moving an existing database

To keep your whole history, copy the database another version has been building.

1. Stop the other collector, so every reading is saved: on Windows, right-click the tray icon and
   choose **Stop and exit**; on Linux, `sudo systemctl stop pvsapp`.
2. Copy `pvs_data.db` to the Mac, for example to your home folder. From a Linux machine, in
   Terminal on the Mac: `scp user@pi.local:/var/lib/pvsapp/pvs_data.db ~/` (the file belongs to
   the `pvsapp` user on Linux; copy it to your home folder there first with `sudo cp` if `scp` is
   refused). If a file `pvs_data.db-wal` sits next to it, copy it too: it holds the newest readings.
3. On the Mac, put it in place while pvsapp is stopped:

   ```bash
   sudo launchctl bootout system/com.pvsapp.collector
   cp ~/pvs_data.db /usr/local/var/pvsapp/
   cp ~/pvs_data.db-wal /usr/local/var/pvsapp/      # only if you copied it
   sudo launchctl bootstrap system /Library/LaunchDaemons/com.pvsapp.collector.plist
   ```

4. Keep only one collector running. If two collect at once, each stores everything in its own
   database, and the history splits.

## Opening the dashboard

On the Mac: **http://localhost:8080/**. From your phone or another computer on the same network:
**http://*mac-name*.local:8080/**, or the Mac's IP address (System Settings → Network shows it).

The dashboard has **no login**. Anyone on your network can see it, but it can't change anything.
Don't forward port 8080 on your router to the internet. To keep it to the Mac only, set
`http_bind = 127.0.0.1`.

If the macOS **firewall** is on (System Settings → Network → Firewall), other devices may not get
through. Allow pvsapp once:

```bash
sudo /usr/libexec/ApplicationFirewall/socketfilterfw --add /usr/local/pvsapp/pvsapp
sudo /usr/libexec/ApplicationFirewall/socketfilterfw --unblockapp /usr/local/pvsapp/pvsapp
```

Repeat this after installing a new version.

## Your data on the phone

**On the home Wi‑Fi**, any phone can open the dashboard in its browser (above). The **Solar**
Android app shows the same data with screens made for a phone, and two home-screen widgets:
see [android/README.md](../android/README.md). Open it on the home Wi‑Fi and it finds this Mac by
itself. The dashboard's *System* tab also has a **Phone app** card with a QR code that opens it
with this Mac's address filled in. There is no iPhone app; on an iPhone, use the dashboard in
Safari.

That page also has a button to download the app: it always gets the newest version from this
project's releases page. Only if phones at that place have no internet, put a copy of the APK
into pvsapp's `web` folder as well, and the page offers it too (`sudo make install` keeps it,
so download it again after a new app release):

```bash
curl -L -o solar.apk https://github.com/pedrofilipini/pvs-c/releases/latest/download/solar.apk
sudo install -m 644 solar.apk /usr/local/pvsapp/web/solar.apk && rm solar.apk
```

**Away from home**, the app reaches the Mac over the internet, through WireGuard built into
pvsapp: no VPN app, no account, nothing in the cloud. It needs the download, or a pvsapp built with Go
([Build and install it yourself](#build-and-install-it-yourself), step 2), and a router that lets one UDP port in. To turn it on:

1. In `/usr/local/pvsapp/pvsapp.ini`, set `remote_access = 1` (and `http_bind = 0.0.0.0`, the
   default), then `sudo launchctl kickstart -k system/com.pvsapp.collector`. pvsapp listens on
   UDP port 51820 (`remote_port`) and asks the router to forward it to this Mac (UPnP,
   `remote_upnp = 1`). If the router has no UPnP, forward UDP 51820 to this Mac by hand and set
   `remote_upnp = 0`. Never forward port 8080.
2. If the macOS firewall is on, allow pvsapp as in [Opening the dashboard](#opening-the-dashboard):
   that covers the WireGuard port too.
3. On the dashboard, *System › Away from home* shows whether the router forwarded the port and
   the home's public address. If it warns that the address is not public, your internet
   provider uses CGNAT and Away from home can't work.
4. With the phone on the home Wi‑Fi: *System › Away from home › **Add a phone***, scan the QR
   code with the phone's camera, and confirm in the app. Away from home, the app's status line
   says *Live via internet*.

**Share your Wi‑Fi with guests?** Without a password, anyone on your home Wi‑Fi can pair a phone of their own and keep seeing your solar data and home use from anywhere. Set the dashboard password (`admin_password`) so only you can: [docs/PASSWORD.md](../docs/PASSWORD.md) shows how, step by step.

A phone can follow several collectors (your home, a relative's): each is a place in the app,
paired on its own; tap the name at the top of the app to switch. How it works and why it's safe: [docs/REMOTE.md](../docs/REMOTE.md).

## Updating to a new version

The download: see [Install the download](#install-the-download-easiest). Built yourself: get the new source code: `cd ~/pvs-c && git pull` if you used git, or download it again as in
[Install](#build-and-install-it-yourself), step 1. Then:

```bash
cd ~/pvs-c/macos
make && make test
sudo make install
sudo launchctl kickstart -k system/com.pvsapp.collector
```

Your settings, database (with the paired phones), log, the Away from home key and
`web/solar.apk` are kept, so paired phones keep working. If a new version needs a newer Go than
the one installed, Go downloads that version by itself during the build (it needs the internet);
updating Go as in step 2 avoids that.

## Troubleshooting

| Symptom | What to check |
|---|---|
| `make` says `xcrun: error: invalid active developer path` | The Command Line Tools are missing: `xcode-select --install`. |
| The log repeats a configuration error every 10 s | Exit code 2: often `pvsapp.ini` is missing or unreadable. Fix `pvsapp.ini`; it picks it up at the next retry. |
| `pvsapp is already running` | Another pvsapp is already using the same database (exit code 3). |
| `Cannot listen on 0.0.0.0:8080` | Another program uses port 8080: choose another `http_port`. AirPlay Receiver uses ports 5000 and 7000, not 8080. |
| `Cannot reach PVS ... Retrying in 60 s` | Wrong `host`, or the PVS is off or unreachable. It keeps retrying by itself, and after 3 minutes [looks for the same PVS](../docs/APP.md#when-the-pvss-address-changes) on the network (`The PVS moved from … to …`). |
| Started by hand from Terminal, it can't reach the PVS (`No route to host`) | macOS 15 and newer ask before an app may use the local network. Allow **Terminal** in System Settings → Privacy & Security → Local Network. The background service isn't affected. |
| Dashboard works on the Mac but not from the phone | `http_bind` must be `0.0.0.0`; see the firewall note in [Opening the dashboard](#opening-the-dashboard). |
| Gaps in the data | The Mac was asleep: see [Keeping the Mac awake](#keeping-the-mac-awake). |
| *Away from home*: "built without remote access" | Go wasn't found when pvsapp was built: install it ([Install](#build-and-install-it-yourself), step 2), then build and install again ([Updating](#updating-to-a-new-version)). |
| The phone says *Can't reach* away from home | On the dashboard, *System › Away from home*: the port must be forwarded and the address public. The phone must be paired with this Mac (the app's Settings warns if it is paired with another computer). |

Still stuck? [docs/TROUBLESHOOTING.md](../docs/TROUBLESHOOTING.md) explains more, including
**pvs-diag**, a connection test (run on a Windows PC on the same network) that ends with a
plain-language diagnosis.

## Removing it

The download: `sudo pvsapp-macos-$(uname -m)/install.sh uninstall` from the folder you
downloaded it to. Built yourself:

```bash
cd ~/pvs-c/macos
sudo make uninstall
```

This removes the program and the service. Your settings (`/usr/local/pvsapp/pvsapp.ini`), database
(`/usr/local/var/pvsapp`) and log are kept. Delete them by hand if you no longer need them.

## For developers

| File | Purpose |
|---|---|
| `pvsapp.c` | The collector, database, JSON API and `main`. A copy of `linux/pvsapp.c` with the macOS changes: the executable's folder from `_NSGetExecutablePath` (no `/proc`), and its own log rotation (`rotate_log_if_big`). **A change to the collector, the database or the API must be made in all three `pvsapp.c` files.** |
| `http_curl.c` | Network transport for the shared library: HTTPS with libcurl, and a small WebSocket client for the PVS's live data. As on Linux, except `SO_NOSIGPIPE` and `FD_CLOEXEC` replace `MSG_NOSIGNAL` and `SOCK_CLOEXEC`, which macOS lacks. |
| `httpd.c`, `httpd.h` | The dashboard's web server. As on Linux, except `accept` instead of `accept4`, with the same two socket options. |
| `Makefile` | Builds `build/pvsapp`, `build/pvs-cli`, `build/test_unit` and `build/web/` with Apple's `cc`; `install` / `uninstall`. With Go it also builds `../remote` (Away from home) into `build/libpvsremote.a`; `make REMOTE=0` leaves it out. |
| `com.pvsapp.collector.plist` | launchd service: starts at boot, runs as the installing user, restarts after an error, logs to `/usr/local/var/pvsapp/pvsapp.log`. |
| `pvsapp.ini.example` | Configuration template with macOS paths. |
| `install.sh` | Part of the download: installs (or updates) the prebuilt pvsapp like `make install` and starts the service; `install.sh uninstall` removes it. |
| `../.github/workflows/macos.yml` | Builds and tests this version on GitHub's Macs (Apple silicon and Intel) at every change, and packages the downloads for each release. |

The library (`../src`, `../include`), the dashboard (`../web`), `pvs-cli` and the unit tests are
shared with the other versions. In the library, only `pvs_event_wait` in `src/compat.c` differs on
macOS: it has no `pthread_condattr_setclock`, so it waits a relative time measured with the
monotonic clock. How each Windows part was replaced: [docs/PORTING.md](../docs/PORTING.md).

There is no Mac where it was written, so this version is built and tested on GitHub's Macs, for
Apple silicon and Intel: the build (with Away from home, without warnings), the unit tests, the
first start without settings, a second copy refused, a clean stop, Away from home's WireGuard
starting, the log rotation, and the download's `install.sh` with launchd (start as the user,
restart, update, restart after a crash, uninstall). Those Macs have no PVS and no home router, so
collecting from a real PVS, the phone app and the router's port forward were tried with the Linux
and Windows versions, which share that code, not on a Mac.
