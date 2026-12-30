# Back up your data

pvsapp keeps everything it has collected in **one database file** on your computer. Nothing is
stored online, so if that file is deleted, the history it held is gone. **Make a backup before you
reinstall, move pvsapp to another computer, or delete any pvsapp folder.**

You **don't** need to delete anything to update pvsapp: updating keeps your data on every
version (see [Updating without losing anything](#updating-without-losing-anything)). A backup is
for when something goes wrong, or when you start over on purpose.

Pick your version:

* [Windows](#windows) (the easiest: copy one folder)
* [Linux and Raspberry Pi](#linux-and-raspberry-pi)
* [macOS](#macos)
* [Docker](#docker)

## What a backup holds

| File | What's in it | Without it |
|---|---|---|
| `pvs_data.db` | **Your whole history**: every reading, the energy totals, the history you added, your paired phones, electricity prices saved on the dashboard | Everything starts again from today |
| `pvs_data.db-wal`, `pvs_data.db-shm` | The newest readings, not yet moved into `pvs_data.db` (only while pvsapp runs, or after it stopped abruptly) | You may lose the last few minutes (hours with pvsapp 0.4.8 and older on Windows: see below) |
| `pvsapp.ini` | Your settings: the PVS address, password, dashboard password, roof layout | You set pvsapp up again (a few minutes) |
| `electricity_prices.txt` | Your electricity price list, if you made one in this file (one saved on the dashboard is in `pvs_data.db`) | You type it again from your bills |
| `pvsapp-remote.key` | The key of *Away from home* (only if you use it) | Every paired phone must be paired again |
| Your history folder | The CSV files in `history_dir` (only if you set one) | Their data is also in the database: keep the files if you want the originals |

**Stop pvsapp before you copy.** While it runs, it writes to the database every few seconds, and
a copy made at that moment can be incomplete. Every section below starts by stopping it, and
ends by starting it again.

**Copy every file whose name starts with `pvs_data`, together.** New readings go first into
`pvs_data.db-wal` and are moved into `pvs_data.db` from time to time. Since pvsapp 0.4.9 that
happens every 5 minutes and when pvsapp stops, so after a clean stop `pvs_data.db` holds
everything and the `-wal` file is gone. **pvsapp 0.4.8 and older on Windows** could leave the
newest readings, up to several hours of them, only in `pvs_data.db-wal`, even after **Exit**: a
copy of `pvs_data.db` alone then misses them. Never delete a `pvs_data.db-wal` file, and never
copy a `pvs_data.db` without the `-wal` file next to it.

**Keep the backup somewhere else**: a USB stick, another computer, or a cloud folder (OneDrive,
Google Drive, Dropbox). A backup on the same disk doesn't help if that disk fails. The database can
be a few hundred MB, so check there is room.

## Windows

Everything pvsapp has, program and data, is in **one folder**: the `pvsapp-windows` folder you
unzipped when you installed it. Backing up means copying that folder while pvsapp is stopped.

### 1. Find the pvsapp folder

If you don't remember where you put it:

1. Make sure pvsapp is running (its sun icon is in the tray, next to the clock; click the **^**
   arrow there if you don't see it).
2. Press **Ctrl + Shift + Esc** to open the **Task Manager**. If it opens small, click **More
   details**.
3. Find **PVS solar collector and dashboard** in the list (that's pvsapp; in Windows 11, click
   **Processes** on the left first), right-click it and choose **Open file location**.

A File Explorer window opens on the pvsapp folder. Leave it open.

### 2. Stop pvsapp

Right-click the sun icon in the tray and choose **Exit** (or, in pvsapp's window, click **Stop
and exit**). The icon disappears. pvsapp saves every reading before it closes.

### 3. Copy the folder

1. In File Explorer, click the **up arrow** (↑) next to the address bar, or click the name of
   the folder above in the address bar. You now see the `pvsapp-windows` folder as one item.
2. Right-click `pvsapp-windows` and choose **Copy** (in Windows 11, the copy icon at the top of
   the menu).
3. Go to where the backup should be: your USB stick (under **This PC** on the left), or a cloud
   folder such as **OneDrive**.
4. Right-click an empty spot and choose **Paste**. Wait until the copy finishes.
5. Rename the copy so you know what it is: right-click it, **Rename**, and type for example
   `pvsapp backup 2026-12-13`.

**Check it:** open the copy. You should see `pvs_data.db` (shown as just `pvs_data` if Windows hides file
extensions), about the same size as in the original folder.

### 4. Start pvsapp again

Double-click `pvsapp.exe` in the **original** folder (not in the backup). The sun icon comes back
and pvsapp carries on collecting.

### Restore the backup

1. If pvsapp is running, stop it: right-click the sun icon › **Exit**.
2. Copy the backup folder back to where you want pvsapp to live, for example **Documents**.
3. Double-click `pvsapp.exe` in that folder. Your dashboard is back with its whole history,
   settings and paired phones.
4. If you put the folder somewhere new, open **Settings**, tick **Start with Windows** again and
   click **Save and restart**, so Windows starts pvsapp from the new place.

**Only want your data in a fresh download?** Copy just these files from the backup into the new
`pvsapp-windows` folder, while pvsapp is stopped, and say **Replace** if Windows asks: every file
whose name starts with `pvs_data`, `pvsapp.ini` (shown as `pvsapp`, type *Configuration
settings*, if extensions are hidden) and `pvsapp-remote.key` if there is one.

## Linux and Raspberry Pi

Your settings are in `/opt/pvsapp/pvsapp.ini`; the database and the *Away from home* key are in
`/var/lib/pvsapp/`. These lines put all of them in one file in your home folder. On the Pi (or
the server), in a terminal or over SSH:

```bash
sudo systemctl stop pvsapp
sudo tar czf ~/pvsapp-backup-$(date +%F).tar.gz /opt/pvsapp/pvsapp.ini $(ls /opt/pvsapp/electricity_prices.txt 2>/dev/null) /var/lib/pvsapp
sudo systemctl start pvsapp
sudo chown $USER: ~/pvsapp-backup-*.tar.gz
ls -lh ~/pvsapp-backup-*.tar.gz
```

The last line shows the backup and its size (`tar` may say *Removing leading '/'*: that's
normal). The file has today's date in its name, for example `pvsapp-backup-2026-12-13.tar.gz`.

**Copy it off the Pi.** On your Windows PC, open **PowerShell** (Start menu, type
`PowerShell`) and run, with your Pi's user name and address:

```powershell
scp pi@pi.local:pvsapp-backup-*.tar.gz Documents\
```

The backup is now in your **Documents** folder. On a Mac or Linux computer, the same command
works in the Terminal with `~/Documents/` at the end.

### Restore the backup

Install pvsapp first ([linux/README.md](../linux/README.md)), so the `pvsapp` user and folders
exist. Copy the backup to the Pi (from PowerShell:
`scp Documents\pvsapp-backup-2026-12-13.tar.gz pi@pi.local:`), then on the Pi:

```bash
sudo systemctl stop pvsapp
sudo rm -f /var/lib/pvsapp/pvs_data.db-wal /var/lib/pvsapp/pvs_data.db-shm
sudo tar xzf ~/pvsapp-backup-2026-12-13.tar.gz -C /
sudo systemctl start pvsapp
```

`tar` puts every file back where it was, with its owner.

## macOS

Your settings are in `/usr/local/pvsapp/pvsapp.ini`; the database and the *Away from home* key
are in `/usr/local/var/pvsapp/`. In the **Terminal** (Applications › Utilities):

```bash
sudo launchctl bootout system/com.pvsapp.collector
sudo tar czf ~/Desktop/pvsapp-backup-$(date +%F).tar.gz /usr/local/pvsapp/pvsapp.ini $(ls /usr/local/pvsapp/electricity_prices.txt 2>/dev/null) /usr/local/var/pvsapp
sudo launchctl bootstrap system /Library/LaunchDaemons/com.pvsapp.collector.plist
sudo chown $USER ~/Desktop/pvsapp-backup-*.tar.gz
```

`sudo` asks for your Mac password. The backup appears on your **Desktop**; drag it to a USB
stick or a cloud folder.

### Restore the backup

Install pvsapp first ([macos/README.md](../macos/README.md)), then:

```bash
sudo launchctl bootout system/com.pvsapp.collector
sudo rm -f /usr/local/var/pvsapp/pvs_data.db-wal /usr/local/var/pvsapp/pvs_data.db-shm
sudo tar xzf ~/Desktop/pvsapp-backup-2026-12-13.tar.gz -C /
sudo launchctl bootstrap system /Library/LaunchDaemons/com.pvsapp.collector.plist
```

## Docker

Everything is in the `pvsapp-data` volume (`/data` in the container). This makes a backup file in
the current folder:

```bash
docker stop pvsapp
docker run --rm --user root -v pvsapp-data:/data -v "$PWD":/backup --entrypoint sh \
  ghcr.io/pedrofilipini/pvs-c:latest -c 'tar czf /backup/pvsapp-backup-$(date +%F).tar.gz -C /data .'
docker start pvsapp
```

If you keep `/data` in a folder of the host instead (`-v /srv/pvsapp:/data`), stop the container
and copy that folder.

**Careful:** `docker volume rm pvsapp-data` (or `docker compose down -v`) deletes the volume,
and with it all your data. Removing or recreating the container doesn't.

### Restore the backup

From the folder that holds the backup:

```bash
docker stop pvsapp
docker run --rm --user root -v pvsapp-data:/data -v "$PWD":/backup --entrypoint sh \
  ghcr.io/pedrofilipini/pvs-c:latest -c 'rm -f /data/pvs_data.db-wal /data/pvs_data.db-shm; tar xzf /backup/pvsapp-backup-2026-12-13.tar.gz -C /data'
docker start pvsapp
```

## Updating without losing anything

* **Windows:** stop pvsapp (tray icon › **Exit**). Unzip the new download, then copy
  **`pvsapp.exe`** and the **`web`** folder from it into your existing `pvsapp-windows` folder,
  and choose **Replace the files in the destination**. Start `pvsapp.exe` again. Don't delete the
  old folder: your data is in it.
* **Linux and Raspberry Pi:** install the new package over the old one
  ([linux/README.md](../linux/README.md#updating-to-a-new-version)). The database and settings
  stay. Even `sudo apt remove pvsapp` keeps them; only deleting `/var/lib/pvsapp` by hand loses
  them.
* **macOS:** run `install.sh` from the new download ([macos/README.md](../macos/README.md)). It
  keeps your settings and database, and so does `install.sh uninstall`.
* **Docker:** `docker pull` and start a new container with the same volume
  ([docker/README.md](../docker/README.md#updating)).

## Already lost your data?

**A gap of a few hours after updating or moving pvsapp?** You probably copied `pvs_data.db`
without its `pvs_data.db-wal` (see [What a backup holds](#what-a-backup-holds)). If the old
folder still has both files, the missing readings are there:

1. Stop pvsapp in **both** places (the old copy may not be running; the new one is).
2. In the new folder, make a folder named `after-update` and move into it every file whose name
   starts with `pvs_data`, so nothing is overwritten.
3. Copy the old folder's `pvs_data.db`, `pvs_data.db-wal` and `pvs_data.db-shm` together into
   the new folder.
4. Start pvsapp. On its first start it moves the `-wal` file's readings into `pvs_data.db`.

The readings the new copy collected since the update stay in `after-update`; keep that folder.

The readings pvsapp collected can't be recovered without a backup. Your **monthly totals since the system was installed** can come back, though: export
them from SunStrong's app or website and add them on the History tab, as described in
[Adding history](APP.md#adding-history). pvsapp then starts collecting the detailed readings
again from today.
