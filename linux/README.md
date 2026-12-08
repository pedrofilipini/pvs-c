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
> database format and show the same dashboard.

## Which version should I use?

| | **Windows version** (`windows/`) | **Minimal Linux version** (this folder) |
|---|---|---|
| Runs on | Your Windows 10/11 PC | A Linux server or Raspberry Pi, usually without a screen |
| You manage it | With the mouse: window, tray icon, Settings | Over SSH: one config file and a few `systemctl` commands |
| Starts | When you open it (or at login, with a shortcut) | By itself at every boot, restarted automatically if it ever stops |
| Collects while your PC is off | No | **Yes**: that's what it's for |
| Dashboard | http://localhost:8080/ on the PC | http://*server*:8080/ from any device on your network |
| Size | One 0.5 MB program, nothing to install | One 0.5 MB program; about 22 MB of memory and 0.3% of one CPU core while running |

Use the Linux version when you want collection to keep running 24/7 without leaving a PC on.

## What is the same, and what was left out

**The same as Windows:** the collector (live power about once per second, every panel and meter,
the PVS device list, data-logger counters), the database (same tables, same format, so a database
can be copied from one version to the other), the compaction of old live data, the daily, monthly
and yearly energy totals, the JSON API and the dashboard itself (the same `web/` files).

**Left out**, because a server has no desktop, or because Linux already does it better:

| Windows feature | On the minimal Linux version |
|---|---|
| Window and tray icon | None. Check status with `systemctl status pvsapp`, or open the dashboard. |
| Settings window, "Find automatically" | Edit `/opt/pvsapp/pvsapp.ini` over SSH, then restart. Find the PVS's address in your router's device list. |
| Log file `pvsapp.log` with 5 MB rotation | Messages go to the **systemd journal**: `journalctl -u pvsapp`. The journal rotates by itself. |
| Crash dumps, "previous run did not stop cleanly" warning | systemd records how the program ended (`systemctl status pvsapp`) and **restarts it** after 10 s. |
| Restart after saving Settings | `sudo systemctl restart pvsapp` |
| Import of SunStrong's monthly CSV export (`history_dir`) | Not included. Import it once with the Windows version, then copy that database (see [Moving your database from Windows](#moving-your-existing-database-from-windows)). Months already in the database are shown as usual. |
| Starting with Windows (Startup shortcut) | `sudo systemctl enable pvsapp` starts it at every boot. |

## Requirements

* Linux with **systemd**: Raspberry Pi OS, Debian, Ubuntu and most others. 64-bit ARM
  (Raspberry Pi 3/4/5) or x86-64.
* The PVS on the **same network** as the server.
* To build: `gcc`, `make`, and the libcurl and SQLite development files (one `apt` command below).

Tested on a Raspberry Pi 4B with Raspberry Pi OS Lite 64-bit (Debian 13 "trixie"), gcc 14.2,
libcurl 8.14 and SQLite 3.46.

## Install

The steps below use a Raspberry Pi called `pi`, with user `pi`, as an example. Replace these
with your own server's name and user.

**1. Copy the source code to the server.** In PowerShell on your PC, from the `pvs-c` folder:

```powershell
scp -r include src examples tests web linux pi@pi.local:pvs-c/
```

Only these six folders are needed. The `windows` folder and the `docs` folder stay on the PC.

**2. On the server, install the build tools** (once):

```bash
sudo apt install build-essential libcurl4-openssl-dev libsqlite3-dev
```

**3. Build and run the tests:**

```bash
cd ~/pvs-c/linux
make
make test
```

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

Then open the configuration:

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
| Log | the systemd journal: `journalctl -u pvsapp` |
| Service definition | `/etc/systemd/system/pvsapp.service` |

## Configuration

`/opt/pvsapp/pvsapp.ini` uses the same keys as the Windows version. Every key is explained in
[pvsapp.ini.example](pvsapp.ini.example). The ones you're most likely to change:

| Key | Default | Meaning |
|---|---|---|
| `host` | (empty, required) | IP address or hostname of your PVS |
| `password` | (empty) | Empty = derived from the PVS serial number |
| `http_bind` | `0.0.0.0` | `0.0.0.0` = dashboard open to your network; `127.0.0.1` = only through an SSH tunnel |
| `http_port` | `8080` | Dashboard port |
| `expected_panels` | `0` | Number of panels on your roof (0 = the number the PVS knows) |
| `panel_layout` | (empty) | Roof map for the dashboard |
| `compact_after_days` | `30` | Live data older than this keeps 2 readings per minute |

After any change: `sudo systemctl restart pvsapp`.

The Windows-only keys `log_file` and `history_dir` are ignored, so you can reuse a `pvsapp.ini` from
Windows. If you do, change `database` to `/var/lib/pvsapp/pvs_data.db` and `http_bind` to `0.0.0.0`.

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

## Updating to a new version

Copy the new source code as in [Install](#install), step 1, then on the server:

```bash
cd ~/pvs-c/linux
make && make test
sudo make install
sudo systemctl restart pvsapp
```

Your settings (`pvsapp.ini`) and your database are kept.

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
| `systemctl status` shows `failed`, exit code 2 | Configuration problem: the log (`journalctl -u pvsapp -n 20`) names it, often `host` is empty or the file is missing. Fix it, then `sudo systemctl restart pvsapp`. |
| Exit code 3 | Another pvsapp is already using the same database. |
| `Cannot listen on 0.0.0.0:8080` | Another program uses port 8080: choose another `http_port`. |
| `Cannot reach PVS ... Retrying in 60 s` | Wrong `host`, or the PVS is off or unreachable. It keeps retrying by itself. |
| Dashboard doesn't open from the PC | `http_bind` must be `0.0.0.0`; check the address and port; try the IP address instead of `pi.local`. |
| Dashboard shows old data | `journalctl -u pvsapp -f` shows whether live data and polls are coming in. |

## Removing it

```bash
cd ~/pvs-c/linux
sudo make uninstall
```

This removes the program and the service. Your settings (`/opt/pvsapp/pvsapp.ini`) and database
(`/var/lib/pvsapp`) are kept. Delete them by hand if you no longer need them.

## For developers

| File | Purpose |
|---|---|
| `pvsapp.c` | The collector, database, JSON API and `main`. Derived from `windows/app/pvsapp.c` with the desktop parts removed: **a change to the collector, the database or the API must be made in all three `pvsapp.c` files** (`windows/app/`, `linux/`, `macos/`). |
| `http_curl.c` | Network transport for the shared library: HTTPS with libcurl, and a small WebSocket client for the PVS's unencrypted live data (`ws://<pvs>:9002/`). |
| `httpd.c`, `httpd.h` | The dashboard's web server (POSIX sockets, one thread per connection). |
| `Makefile` | Builds `build/pvsapp`, `build/pvs-cli`, `build/test_unit` and `build/web/`; `install` / `uninstall`. |
| `pvsapp.service` | systemd unit: runs as user `pvsapp`, database in `/var/lib/pvsapp`, restarts on failure, limited to the network and its own folder. |
| `pvsapp.ini.example` | Configuration template with Linux defaults. |

The library (`../src`, `../include`), the dashboard (`../web`), `pvs-cli` and the unit tests are
shared with the Windows version. How each Windows part was replaced: [docs/PORTING.md](../docs/PORTING.md).
