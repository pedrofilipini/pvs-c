# pvsapp with Docker

The [minimal Linux version](../linux/README.md) of pvsapp in a container: the collector and the
dashboard, with Away from home built in. Use it on a Linux machine that already runs Docker (a
home server, a NAS, a Raspberry Pi with other containers). Otherwise the
[Linux package](../linux/README.md#install-the-package-easiest) is simpler and does the same.

It's the same program as the Linux version: the same dashboard, the same settings
(`pvsapp.ini`), the same database format (a database can be copied between all versions), and
the same Solar phone app.

## Requirements

* **Linux** with Docker, 64-bit: a PC or server (x86-64) or a Raspberry Pi 3/4/5 (64-bit
  Raspberry Pi OS). The image is published for both.
* The machine on the **same network as the PVS**.
* **The host's network** for the container (`--network host`). pvsapp looks for the PVS on the
  local network, announces itself so the phone app finds it, and asks the router to forward
  Away from home's port: with Docker's own private network, none of that reaches your home
  network. Docker Desktop on Windows and macOS doesn't give containers the home network this
  way: there, use the [Windows app](../windows/README.md) (or see
  [Without the host's network](#without-the-hosts-network)).

## Run it

```bash
docker run -d --name pvsapp --network host --restart unless-stopped \
  -e TZ=America/Los_Angeles \
  -v pvsapp-data:/data \
  ghcr.io/pedrofilipini/pvs-c:latest
```

* **`TZ`**: your time zone ([list](https://en.wikipedia.org/wiki/List_of_tz_database_time_zones),
  the "TZ identifier" column). pvsapp counts days and months in it; without it they follow UTC.
* **`-v pvsapp-data:/data`**: a Docker volume for the settings (`pvsapp.ini`), the database and
  the Away from home key. It outlives the container: updates keep everything.
* **`--restart unless-stopped`**: starts again after a reboot or a crash.

At the first start pvsapp writes `/data/pvsapp.ini` and **looks for the PVS** on the local
network by itself (`Found the PVS at …` in the log). Then open **http://*server*:8080/** in a
browser on your PC or phone.

In your router, give the PVS and this server fixed addresses (a **DHCP reservation**; also called
"reserved IP" or "static lease"). If the router hands them new ones, pvsapp finds the PVS again
after a few minutes without data, but phones and bookmarks use this server's address.

### With Docker Compose

[compose.yaml](compose.yaml) does the same. Copy it into a folder of its own, set your time zone
in it, and run:

```bash
docker compose up -d
```

## Everyday commands

| To | Run |
|---|---|
| See if it's running | `docker ps --filter name=pvsapp` |
| Follow the log (Ctrl+C to leave) | `docker logs -f pvsapp` |
| Restart (after changing the settings) | `docker restart pvsapp` |
| Stop it | `docker stop pvsapp` (it saves pending readings first) |
| Read a PVS value by hand | `docker exec pvsapp /opt/pvsapp/pvs-cli -h <pvs-ip> update` |

## Settings

The settings are in `/data/pvsapp.ini`, in the volume. The keys are the Linux version's, every
one explained in [pvsapp.ini.example](../linux/pvsapp.ini.example). The image has no text editor,
so copy the file out, edit it, copy it back and restart:

```bash
docker cp pvsapp:/data/pvsapp.ini .
nano pvsapp.ini
docker cp pvsapp.ini pvsapp:/data/pvsapp.ini
docker restart pvsapp
```

To edit it in place instead, keep `/data` in a folder of the host rather than a volume:
`-v /srv/pvsapp:/data`, after `sudo mkdir -p /srv/pvsapp && sudo chown 10001:10001 /srv/pvsapp`
(pvsapp runs as user 10001 in the container, not as root).

**When your PVS doesn't measure everything** (a meter without current clamps reads 0), pvsapp
leaves out what it can't know: home use and the grid, or the panel pages. `show_everything = 1`
shows every part anyway, or the Solar app's **Settings › Show everything** on a phone paired for
away from home. See [the Linux version](../linux/README.md#when-your-pvs-doesnt-measure-everything).

**What your solar is worth** in dollars: set `electricity_price` to `average` (U.S.), a price per
kWh such as `0.17`, or `list` for a [price list](../docs/APP.md#electricity-price-electricity_price)
in `/data/electricity_prices.txt`. Once money is shown, the dashboard's *History › Prices…* can
also write the list, with the dashboard password.

## Updating

```bash
docker pull ghcr.io/pedrofilipini/pvs-c:latest
docker rm -f pvsapp
```

then the same `docker run` as above. With Compose: `docker compose pull && docker compose up -d`.
Settings, database and paired phones are in the volume and stay (`docker volume rm` would
delete them: [back them up](../docs/BACKUP.md#docker) first). Each release is also tagged
with its version (`ghcr.io/pedrofilipini/pvs-c:0.4.10`), to stay on one or go back to it.

## Moving an existing database

From the Windows or Linux version: stop pvsapp there first (Windows: tray icon › **Stop and
exit**; Linux: `sudo systemctl stop pvsapp`), so the database is complete. Copy `pvs_data.db`,
`pvs_data.db-wal` if there is one, and `pvsapp-remote.key` if you use Away from home (all three
are in the same folder: `/var/lib/pvsapp` on Linux) into an empty folder on the Docker server.
Then, in that folder:

```bash
docker stop pvsapp
docker run --rm --user root -v pvsapp-data:/data -v "$PWD":/in --entrypoint sh \
  ghcr.io/pedrofilipini/pvs-c:latest -c '
  rm -f /data/pvs_data.db-wal /data/pvs_data.db-shm
  for f in /in/pvs_data.db*; do install -o pvsapp -g pvsapp -m 644 "$f" /data/; done
  if [ -f /in/pvsapp-remote.key ]; then install -o pvsapp -g pvsapp -m 600 /in/pvsapp-remote.key /data/; fi'
docker start pvsapp
```

With the key, paired phones keep working (their pairings are in the database); without it
pvsapp makes a new key, and phones need pairing again once. Keep only one collector running, or
the history splits between two databases.

## Your data on the phone

The **Solar** Android app ([android/README.md](../android/README.md)) finds the container on
the home Wi-Fi by itself, as with the other versions. **Away from home**: set
`remote_access = 1` in the settings and restart; pvsapp listens on UDP port 51820 and asks the
router to forward it (UPnP). Then pair the phone on the dashboard: *System › Away from home ›
Add a phone*. Details: [linux/README.md](../linux/README.md#your-data-on-the-phone) and
[docs/REMOTE.md](../docs/REMOTE.md). Share your Wi‑Fi with guests? Set `admin_password` so only
you can pair phones: [docs/PASSWORD.md](../docs/PASSWORD.md#docker).

## Without the host's network

If `--network host` isn't possible, publish the dashboard's port and give the PVS's address by
hand:

```bash
docker run -d --name pvsapp -p 8080:8080 --restart unless-stopped \
  -e TZ=America/Los_Angeles -v pvsapp-data:/data ghcr.io/pedrofilipini/pvs-c:latest
```

then set `host` in the settings ([above](#settings)) and restart. The dashboard and the
collection work. Not available this way: finding the PVS by itself, the phone app finding the
server on the Wi-Fi (type its address in the app instead), and Away from home's automatic port
forward.

## Building the image yourself

From the top folder of pvs-c:

```bash
docker build -f docker/Dockerfile -t pvsapp .
```

and use `pvsapp` instead of `ghcr.io/pedrofilipini/pvs-c:latest` above. The build compiles
pvsapp with the [Linux Makefile](../linux/Makefile) (with Go, for Away from home), runs the unit
tests, and keeps only the program, the dashboard files and the libraries they need (Debian 12
slim). The published images are built by [.github/workflows/docker.yml](../.github/workflows/docker.yml)
for each release.

| File | Purpose |
|---|---|
| `Dockerfile` | Build (Debian 12 with gcc, libcurl, SQLite and Go) and the small image that runs it, as user `pvsapp` (10001), with `/data` as its volume. |
| `entrypoint.sh` | Makes `/data/pvsapp.ini` from the example the first time, then starts pvsapp with it. |
| `compose.yaml` | The same as the `docker run` command, for Docker Compose. |
| `../.dockerignore` | Leaves out what the build doesn't need (Android, Windows, builds). |

Tested with Docker 29.7 on x86-64: first start without settings, collection, clean stop
(`docker stop` saves pending readings first), settings and database kept when the container is
recreated, Away from home's WireGuard starting in the container, and moving a database and key
in. That was Docker Desktop, whose containers have a network of their own: `--network host` on a
Linux server (finding the PVS, the phone app finding the server, the router's port forward) is
the same program as the Linux package, which does all three on a Raspberry Pi, but it wasn't
tried in a container. The arm64 image is built by the same Dockerfile (emulated, by the
publishing workflow).
