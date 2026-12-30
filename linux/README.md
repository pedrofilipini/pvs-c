# pvsapp for Linux: the minimal version for a remote server

This folder is the **minimal, headless version** of pvsapp. It is meant for a Linux machine that
runs unattended, without a screen, and that you manage **remotely over SSH**: a Raspberry Pi in a
cupboard, a home server, any always-on Linux box on the same network as your PVS.

It does the job pvsapp exists for: it **collects your solar data around the clock** and **serves the
dashboard**. You open the dashboard in a browser on your PC or phone. Nothing runs on the server's
own screen, because it doesn't have one.

> Looking for the app with a window, tray icon and Settings window? That is the
> [Windows version](../windows/README.md); for a Mac, the [macOS version](../macos/README.md). All
> versions collect the same data into the same
> database format and show the same dashboard. Already running containers on the server? This
> version also comes as a [Docker image](../docker/README.md).

## Which version should I use?

| | **Windows version** (`windows/`) | **Minimal Linux version** (this folder) |
|---|---|---|
| Runs on | Your Windows 10/11 PC | A Linux server or Raspberry Pi, usually without a screen |
| You manage it | With the mouse: window, tray icon, Settings | Over SSH: one config file and a few `systemctl` commands |
| Starts | When you open it, or when you sign in to Windows (**Start with Windows** in Settings) | By itself at every boot, restarted automatically if it ever stops |
| Collects while your PC is off | No | **Yes**: that's what it's for |
| Dashboard | http://localhost:8080/ on the PC | http://*server*:8080/ from any device on your network |
| Size | One program of about 12.5 MB (with Away from home built in), nothing to install | One program of about 12.5 MB with Away from home built in (about 0.5 MB without Go); about 37 MB of memory and under 1% of one CPU core on a Raspberry Pi 4 while running |

Use the Linux version when you want collection to keep running 24/7 without leaving a PC on.

## What is the same, and what was left out

**The same as Windows:** the collector (live power about once per second, every panel and meter,
the PVS device list, data-logger counters), the database (same tables, same format, so a database
can be copied from one version to the other), the compaction of old live data, the daily, monthly
and yearly energy totals, the JSON API and the dashboard itself (the same `web/` files), the
Solar phone app with [Away from home](#your-data-on-the-phone) (when built with Go), and
[finding the PVS again](../docs/APP.md#when-the-pvss-address-changes) when its address changes, and
[adding monthly history](../docs/APP.md#adding-history) from CSV files (on the dashboard's History tab, or
from a `history_dir` folder).

**Left out**, because a server has no desktop, or because Linux already does it better:

| Windows feature | On the minimal Linux version |
|---|---|
| Window and tray icon | None. Check status with `systemctl status pvsapp`, or open the dashboard. |
| Settings window, "Find automatically" | With `host` empty (as installed), pvsapp looks for the PVS on the local network by itself at the first start. Other settings: edit `/opt/pvsapp/pvsapp.ini` over SSH, then restart. If the PVS later gets a new address, pvsapp [finds it again by itself](../docs/APP.md#when-the-pvss-address-changes). |
| Log file `pvsapp.log` with 5 MB rotation | Messages go to the **systemd journal**: `journalctl -u pvsapp`. The journal rotates by itself. |
| Crash dumps, "previous run did not stop cleanly" warning | systemd records how the program ended (`systemctl status pvsapp`) and **restarts it** after 10 s. |
| Restart after saving Settings | `sudo systemctl restart pvsapp` |
| Start with Windows (box in Settings) | `sudo systemctl enable pvsapp` starts it at every boot. |

## Requirements

* Linux with **systemd**: Raspberry Pi OS, Debian, Ubuntu and most others. 64-bit ARM
  (Raspberry Pi 3/4/5) or x86-64.
* The PVS on the **same network** as the server.
* **The ready-made package** (easiest): Debian 12 or newer, Ubuntu 22.04 or newer, Raspberry Pi
  OS 12 ("bookworm") or newer, 64-bit, and the systems based on them (Linux Mint, say). Away from
  home is built in.
* **To build it yourself** (any other Linux, or 32-bit Raspberry Pi OS): `gcc`, `make`, and the
  libcurl and SQLite development files (one `apt` command below). For **Away from home** (the
  phone app reaching the server over the internet): **Go 1.26 or newer**, only to build. Without
  it pvsapp works the same, except for that. Step 2 explains it.

Tested on a Raspberry Pi 4B with Raspberry Pi OS Lite 64-bit (Debian 13 "trixie"), gcc 14.2,
libcurl 8.14, SQLite 3.46 and Go 1.27. The package was tested on Ubuntu 26.04 (install, update,
switch from `make install`, removal), on the Raspberry Pi above (switch from `make install`,
update), and its programs on Ubuntu 22.04, the oldest system it is built for.

## Install the package (easiest)

On the server (over SSH), this downloads the package for its processor (64-bit ARM or x86-64)
and installs it:

```bash
A=$(dpkg --print-architecture)
curl -LO "https://github.com/pedrofilipini/pvs-c/releases/latest/download/pvsapp-linux-$A.deb"
sudo apt install "./pvsapp-linux-$A.deb"
rm "pvsapp-linux-$A.deb"
```

(Or download `pvsapp-linux-arm64.deb` for a Raspberry Pi, `pvsapp-linux-amd64.deb` for a PC,
from [Releases](https://github.com/pedrofilipini/pvs-c/releases/latest), copy it to the server,
and run the `sudo apt install` line.) `apt` may add a note that the download was "performed
unsandboxed as root": that's normal for a package file in your home folder.

That's all: pvsapp is installed and **running**, and starts at every boot. It **looks for the
PVS** on the local network by itself (`Found the PVS at …` in the log). Open
**http://pi.local:8080/** (your server's name or IP address, port 8080) in a browser on your PC
or phone. The places, settings and commands are the same as below: from
[Everyday commands](#everyday-commands) on, everything applies.

In your router, give the PVS and this server fixed addresses (a **DHCP reservation**; see
[step 5](#build-and-install-it-yourself) below for why). If pvsapp finds more than one PVS
(a shared network), it waits for you to set `host` in `/opt/pvsapp/pvsapp.ini`; the dashboard
lists the ones it found.

**Already installed with `sudo make install`?** The package uses the same places, and keeps your
settings, database and paired phones. Remove the old service file first, so the package's is
used: `sudo rm /etc/systemd/system/pvsapp.service`, then install as above. The package restarts
pvsapp with the new program (a few seconds without live data; nothing is lost). From then on,
update with the package, not `sudo make install` ([Updating](#updating-to-a-new-version)).

## Build and install it yourself

The steps below use a Raspberry Pi called `pi`, with user `pi`, as an example. Replace these
with your own server's name and user.

**1. Get the source code onto the server.** Either download it on the server with git:

```bash
sudo apt install git
git clone https://github.com/pedrofilipini/pvs-c.git ~/pvs-c
```

or copy it from your PC: download it from GitHub (**Code › Download ZIP**), extract it, and in
PowerShell, from the extracted `pvs-c` folder:

```powershell
scp -r include src examples tests web remote linux pi@pi.local:pvs-c/
```

Only these seven folders are needed (`remote` only for Away from home). The `windows`,
`macos`, `android` and `docs` folders can stay on the PC.

**2. On the server, install the build tools** (once):

```bash
sudo apt install build-essential libcurl4-openssl-dev libsqlite3-dev
```

**For Away from home, also install Go** (once). The `golang-go` package from `apt` is too old
(Debian 13 has Go 1.24), so install the official one from [go.dev](https://go.dev/dl/) into
`/usr/local/go`, where the build looks for it. On a Raspberry Pi (64-bit ARM):

```bash
GOV=$(curl -s 'https://go.dev/VERSION?m=text' | head -n 1)
curl -LO "https://go.dev/dl/$GOV.linux-arm64.tar.gz"
sudo rm -rf /usr/local/go && sudo tar -C /usr/local -xzf "$GOV.linux-arm64.tar.gz"
rm "$GOV.linux-arm64.tar.gz"
/usr/local/go/bin/go version
```

On an x86-64 server, use `linux-amd64` instead of `linux-arm64` in the three places. The last
line should print `go version go1.26` or newer. To update Go later, run the same lines again.

**3. Build and run the tests:**

```bash
cd ~/pvs-c/linux
make
make test
```

`make` prints `Away from home: built in (Go …)` or, without Go,
`Away from home: not built in (Go not found, see README.md)`. With Go, the first build also downloads the Go
modules it needs (from the internet; a few MB) and takes a few minutes on a Raspberry Pi.
`make test` should end with `PASS: 53/53 checks passed`.

**4. Install:**

```bash
sudo make install
```

This copies the program to `/opt/pvsapp`, creates a system user `pvsapp` that the collector runs
as, and installs the systemd service. It does **not** start anything yet.

**5. Set your PVS's address.** First, in your router, give the PVS and this server fixed
addresses: add a **DHCP reservation** for each (also called "reserved IP", "static lease" or
"fixed address"; in the Google Home app: *Wi-Fi > Settings > Advanced networking > DHCP IP
reservations*). pvsapp reaches the PVS by its IP address. If the router hands the PVS a new
one, pvsapp finds the same PVS again after a few minutes without data
([how](../docs/APP.md#when-the-pvss-address-changes)), but a reservation avoids the gap. Phones, bookmarks to the dashboard and the
router's port forward for [remote access](../docs/APP.md#remote-access) all use this server's
address. A reservation in the router is better than typing a static IP on the device: the PVS
has no setting for it, and a hand-set address can clash with the router's own range.

pvsapp **finds the PVS by itself** on the local network at the first start (`host` empty, as
installed), so nothing needs to be set. To give the address yourself (on a network with more
than one PVS, say), open the configuration:

```bash
sudo nano /opt/pvsapp/pvsapp.ini
```

and fill in `host =` with the PVS's IP address, for example `host = 192.168.1.50`. Everything
else can stay as it is: the password is worked out automatically, and the dashboard is open to
your network (`http_bind = 0.0.0.0`). Save with **Ctrl+O**, **Enter**, then exit with **Ctrl+X**.

**6. Start it, now and at every boot:**

```bash
sudo systemctl enable --now pvsapp
```

**7. Check that it works:**

```bash
systemctl status pvsapp
```

It should say `active (running)`. Then open **http://pi.local:8080/** (your server's name or IP
address, port 8080) in a browser on your PC or phone.

## Everyday commands

| To | Run |
|---|---|
| See if it's running | `systemctl status pvsapp` |
| Follow the log live (Ctrl+C to leave) | `journalctl -u pvsapp -f` |
| See today's log | `journalctl -u pvsapp --since today` |
| Restart (after changing the configuration) | `sudo systemctl restart pvsapp` |
| Stop it (until the next boot) | `sudo systemctl stop pvsapp` |
| Stop it from starting at boot | `sudo systemctl disable pvsapp` |
| Read a PVS value by hand | `/opt/pvsapp/pvs-cli -h <pvs-ip> update` |

Stopping is always clean: pending readings are saved first (`Stopping: final commit` in the log).

## Where everything is

| What | Where |
|---|---|
| Program, dashboard files, this README | `/opt/pvsapp/` |
| Your settings | `/opt/pvsapp/pvsapp.ini` (readable only by root and the service, because it can hold the PVS password) |
| Database | `/var/lib/pvsapp/pvs_data.db` (owned by the `pvsapp` user) |
| Away from home key | `/var/lib/pvsapp/pvsapp-remote.key` (readable only by the service; paired phones are in the database) |
| Log | the systemd journal: `journalctl -u pvsapp` |
| Service definition | `/lib/systemd/system/pvsapp.service` (package), `/etc/systemd/system/pvsapp.service` (`make install`) |

## Configuration

`/opt/pvsapp/pvsapp.ini` uses the same keys as the Windows version. Every key is explained in
[pvsapp.ini.example](pvsapp.ini.example). The ones you're most likely to change:

| Key | Default | Meaning |
|---|---|---|
| `host` | (empty) | IP address or hostname of your PVS. Empty = pvsapp looks for it on the local network |
| `password` | (empty) | Empty = derived from the PVS serial number |
| `http_bind` | `0.0.0.0` | `0.0.0.0` = dashboard open to your network; `127.0.0.1` = only through an SSH tunnel |
| `http_port` | `8080` | Dashboard port |
| `expected_panels` | `0` | Number of panels on your roof (0 = the number the PVS knows) |
| `panel_layout` | (empty) | Roof map for the dashboard |
| `compact_after_days` | `30` | Live data older than this keeps 2 readings per minute |
| `remote_access` | `0` | `1` = [Away from home](#your-data-on-the-phone) for the phone app (needs a pvsapp built with Go) |
| `remote_port`, `remote_upnp`, `remote_address` | `51820`, `1`, (empty) | WireGuard's UDP port; ask the router to forward it (UPnP, PCP or NAT-PMP) and to let it in over IPv6; a fixed public name or address instead of the one the router reports |
| `history_dir` | (empty) | A folder of CSV files with [monthly history](../docs/APP.md#adding-history), imported at every start (readable by pvsapp). Files can also be added on the dashboard's History tab. |
| `show_everything` | `0` | `1` = show home use, the grid and the panel pages even when [your PVS doesn't measure them](#when-your-pvs-doesnt-measure-everything) |
| `electricity_price` | `off` | What your solar is worth in dollars: `average` (U.S.), a price per kWh such as `0.17`, or `list` for your own [price list](../docs/APP.md#electricity-price-electricity_price) (`sudo nano /opt/pvsapp/electricity_prices.txt`, or *History › Prices…* on the dashboard) |

After any change: `sudo systemctl restart pvsapp`.

The Windows-only key `log_file` is ignored, so you can reuse a `pvsapp.ini` from
Windows. If you do, change `database` to `/var/lib/pvsapp/pvs_data.db` and `http_bind` to `0.0.0.0`.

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

## Moving your existing database from Windows

To keep your whole history, copy the database the Windows version has been building.

1. On Windows, stop pvsapp: right-click the tray icon and choose **Stop and exit**, so every
   reading is saved and the files are complete.
2. Copy the database to the server. In PowerShell, from the folder that holds `pvs_data.db`:

   ```powershell
   scp pvs_data.db pi@pi.local:
   ```

   If a file `pvs_data.db-wal` sits next to it, it holds the newest readings. Copy it too, in
   the same command: `scp pvs_data.db pvs_data.db-wal pi@pi.local:`

3. On the server, put it in place, while the service is stopped:

   ```bash
   sudo systemctl stop pvsapp
   sudo install -o pvsapp -g pvsapp -m 644 ~/pvs_data.db /var/lib/pvsapp/
   sudo install -o pvsapp -g pvsapp -m 644 ~/pvs_data.db-wal /var/lib/pvsapp/   # only if you copied it
   sudo systemctl start pvsapp
   rm ~/pvs_data.db*
   ```

4. Keep only one collector running. If both the Windows and the Linux version collect, each
   stores everything in its own database, and the two histories split. Once the server is
   collecting, stop using pvsapp on Windows, or use it only to look at an old copy.

The first start on a large database takes a few seconds longer while it checks the indexes and
recalculates the energy totals.

## Opening the dashboard

From any device on the same network: **http://*server*:8080/**, for example http://pi.local:8080/.
If `.local` names don't work on a device (some Android phones), use the server's IP address
(`hostname -I` on the server shows it).

The dashboard has **no login**. Anyone on your network can see it, but it can't change anything.
Don't forward port 8080 on your router to the internet. To keep the dashboard private to the
server, set `http_bind = 127.0.0.1` and reach it through SSH instead:

```powershell
ssh -L 8080:localhost:8080 pi@pi.local
```

then open http://localhost:8080/ on the PC while that SSH session is open.

## Your data on the phone

**On the home Wi‑Fi**, any phone can open the dashboard in its browser (above). The **Solar**
Android app shows the same data with screens made for a phone, and two home-screen widgets:
see [android/README.md](../android/README.md). Open it on the home Wi‑Fi and it finds this
server by itself. The dashboard's *System* tab also has a **Phone app** card with a QR code that
opens it with this server's address filled in.

That page also has a button to download the app: it always gets the newest version from this
project's releases page. Only if phones at that place have no internet, put a copy of the APK
into pvsapp's `web` folder as well, and the page offers it too (updates of the package and
`sudo make install` keep it, so download it again after a new app release):

```bash
curl -L -o solar.apk https://github.com/pedrofilipini/pvs-c/releases/latest/download/solar.apk
sudo install -m 644 solar.apk /opt/pvsapp/web/solar.apk && rm solar.apk
```

**Away from home**, the app reaches the server over the internet, through WireGuard built
into pvsapp: no VPN app, no account, nothing in the cloud. It needs Away from home built into
pvsapp (the package has it; built yourself, it needs Go: [step 2](#build-and-install-it-yourself))
and a router that lets one UDP port in. To turn it on:

1. In `/opt/pvsapp/pvsapp.ini`, set `remote_access = 1` (and `http_bind = 0.0.0.0`, the
   default), then `sudo systemctl restart pvsapp`. pvsapp listens on UDP port 51820
   (`remote_port`) and asks the router to forward it to this server (UPnP, `remote_upnp = 1`).
   If the router has no UPnP, forward UDP 51820 to this server by hand and set `remote_upnp = 0`.
   Never forward port 8080 or SSH.
2. If the server has a firewall (Raspberry Pi OS has none by default; with `ufw`:
   `sudo ufw allow 51820/udp` and `sudo ufw allow 8080/tcp`), let those ports in.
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

Updating keeps your data. To have a copy anyway, or before you reinstall or move to another
computer: [docs/BACKUP.md](../docs/BACKUP.md#linux-and-raspberry-pi).

**Installed from the package:** run the same lines as in
[Install the package](#install-the-package-easiest). `apt` replaces the program and restarts it.

**Built yourself:** get the new source code: `cd ~/pvs-c && git pull` if you used git, or copy it again as in
[Install](#build-and-install-it-yourself), step 1. Then on the server:

```bash
cd ~/pvs-c/linux
make && make test
sudo make install
sudo systemctl restart pvsapp
```

Your settings (`pvsapp.ini`), your database (with the paired phones), the Away from home key
(`/var/lib/pvsapp/pvsapp-remote.key`) and `web/solar.apk` are kept, so paired phones keep
working. If a new version needs a newer Go than the one installed, Go downloads that version
by itself during the build (it needs the internet); updating Go as in step 2 avoids that.

**Installed from the package, but trying a newer source code** (a fix not released yet): build
a package from it instead of using `sudo make install`, so `apt` keeps track of what is
installed. You need the build tools and Go from [step 2](#build-and-install-it-yourself):

```bash
cd ~/pvs-c/linux
make deb
sudo apt install ./build/pvsapp_*_$(dpkg --print-architecture).deb
```

The next released package replaces it as usual. (A package built on the server itself needs
that system's libraries, so it only installs on systems as new as it; the released packages
are built on an older one.)

## Clock (Raspberry Pi)

A Raspberry Pi has no clock battery. After a power cut it starts with the time it had when it last
shut down, and corrects it from the internet a few seconds later. pvsapp stores the PVS's own
timestamp with every live reading, so energy totals are not affected. Only the "received at"
times of the first few seconds can be off.

To make pvsapp wait until the clock is right, at the cost of not starting at all while the
internet is down:

```bash
sudo systemctl enable systemd-time-wait-sync
```

## SD cards and power cuts

**After a power cut, collection comes back by itself.** A Raspberry Pi has no power button: it
boots as soon as power returns. `sudo systemctl enable pvsapp` (install step 6) makes pvsapp start
at every boot, and on the test Pi collection was running again about 50 seconds after a restart.
If the router or the PVS take longer to come back than the Pi, pvsapp logs `Cannot reach PVS` and
retries every 60 seconds until they are up. Nothing needs to be done by hand.

The log of the run before a restart is lost unless the journal is kept on disk (Raspberry Pi OS
sets `Storage=volatile`, keeping it in memory to spare the SD card). To keep it, which helps to
find out why a restart happened:

```bash
sudo mkdir -p /etc/systemd/journald.conf.d
printf '[Journal]\nStorage=persistent\nSystemMaxUse=50M\n' | sudo tee /etc/systemd/journald.conf.d/zz-persistent.conf
sudo systemctl restart systemd-journald
```

After that, `journalctl -u pvsapp -b -1` shows the log of the previous boot.

* The database is written every `commit_interval` seconds (10 by default), in SQLite's WAL mode.
  A power cut loses at most those last seconds and never damages the database.
* Live power adds about 86,000 rows a day. After `compact_after_days` (30) each day shrinks to
  2 rows per minute. With the panel and meter readings, the database grows by very roughly
  20-30 MB a month in the long run: a 32 GB card has room for decades.
* For the SD card's sake, shut the server down with `sudo poweroff` before unplugging it.

## Troubleshooting

| Symptom | What to check |
|---|---|
| `systemctl status` shows `failed`, exit code 2 | Configuration problem: the log (`journalctl -u pvsapp -n 20`) names it, often a missing `pvsapp.ini`. Fix it, then `sudo systemctl restart pvsapp`. |
| `No PVS found on the local network yet` | The server must be on the same network as the PVS (not a guest Wi-Fi, say). pvsapp keeps looking every minute; or set `host` in `pvsapp.ini`. |
| `Found 2 PVSs on the local network` | Set `host` in `pvsapp.ini` to yours (the message lists their addresses), then restart. |
| Exit code 3 | Another pvsapp is already using the same database. |
| `Cannot listen on 0.0.0.0:8080` | Another program uses port 8080: choose another `http_port`. |
| `Cannot reach PVS ... Retrying in 60 s` | Wrong `host`, or the PVS is off or unreachable. It keeps retrying by itself, and after 3 minutes [looks for the same PVS](../docs/APP.md#when-the-pvss-address-changes) on the network (`The PVS moved from … to …`). |
| Dashboard doesn't open from the PC | `http_bind` must be `0.0.0.0`; check the address and port; try the IP address instead of `pi.local`. |
| Dashboard shows old data | `journalctl -u pvsapp -f` shows whether live data and polls are coming in. |
| *Away from home*: "built without remote access" | Go wasn't found when pvsapp was built: install it ([Install](#build-and-install-it-yourself), step 2), then build and install again ([Updating](#updating-to-a-new-version)). |
| The phone says *Can't reach* away from home | On the dashboard, *System › Away from home*: the port must be forwarded and the address public. The phone must be paired with this server (the app's Settings warns if it is paired with another one). |

Still stuck? [docs/TROUBLESHOOTING.md](../docs/TROUBLESHOOTING.md) explains more, including
**pvs-diag**, a connection test (run on a Windows PC on the same network) that ends with a
plain-language diagnosis.

## Removing it

Installed from the package: `sudo apt remove pvsapp`. Built yourself:

```bash
cd ~/pvs-c/linux
sudo make uninstall
```

Either removes the program and the service. (`sudo apt purge pvsapp` also deletes the settings.) Your settings (`/opt/pvsapp/pvsapp.ini`) and database
(`/var/lib/pvsapp`) are kept. Delete them by hand if you no longer need them.

## For developers

| File | Purpose |
|---|---|
| `pvsapp.c` | The collector, database, JSON API and `main`. Derived from `windows/app/pvsapp.c` with the desktop parts removed: **a change to the collector, the database or the API must be made in all three `pvsapp.c` files** (`windows/app/`, `linux/`, `macos/`). |
| `http_curl.c` | Network transport for the shared library: HTTPS with libcurl, and a small WebSocket client for the PVS's unencrypted live data (`ws://<pvs>:9002/`). |
| `httpd.c`, `httpd.h` | The dashboard's web server (POSIX sockets, one thread per connection). |
| `Makefile` | Builds `build/pvsapp`, `build/pvs-cli`, `build/test_unit` and `build/web/`; `install` / `uninstall`. With Go it also builds `../remote` (Away from home) into `build/libpvsremote.a`; `make REMOTE=0` leaves it out. |
| `pvsapp.service` | systemd unit: runs as user `pvsapp`, database in `/var/lib/pvsapp`, restarts on failure, limited to the network and its own folder. |
| `pvsapp.ini.example` | Configuration template with Linux defaults. |
| `deb/make-deb.sh` | `make deb`: packs what `make` built into `build/pvsapp_VERSION-REVISION_ARCH.deb` (same places as `make install`), with `deb/postinst`, `prerm` and `postrm` (user, settings, service; the service is restarted on every install and update). The version is `VERSION` in the `Makefile`; `DEB_REVISION` counts changes to the package alone (raise it when only `deb/` changes, back to 1 with a new `VERSION`). |
| `deb/build-release.sh` | Builds the release package inside Ubuntu 22.04 (no root, no Docker), so it installs on older systems too: arm64 on a Raspberry Pi, amd64 on a PC (in WSL: `wsl -u root bash linux/deb/build-release.sh /root/pvsapp-release-build`). Released as `pvsapp-linux-ARCH.deb`. |

The library (`../src`, `../include`), the dashboard (`../web`), `pvs-cli` and the unit tests are
shared with the Windows version. How each Windows part was replaced: [docs/PORTING.md](../docs/PORTING.md).
