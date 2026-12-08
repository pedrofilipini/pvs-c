# To do

Everything known to be unfinished, in one place. The other documents point here.

| What | Where it matters |
|---|---|
| [Verify the macOS version on a real Mac](#verify-the-macos-version-on-a-real-mac) | macOS |
| [Away from home without UPnP: NAT-PMP and PCP](#away-from-home-without-upnp-nat-pmp-and-pcp) | pvsapp (all versions) |
| [Away from home over IPv6](#away-from-home-over-ipv6) | pvsapp, phone app |
| [Notifications for alerts in the phone app](#notifications-for-alerts-in-the-phone-app) | Android app |
| [Monthly history import on Linux and macOS](#monthly-history-import-on-linux-and-macos) | Linux, macOS |
| [Flag phones that stopped connecting](#flag-phones-that-stopped-connecting) | dashboard |

Ideas, not planned: [below](#ideas-not-planned).

## Verify the macOS version on a real Mac

`macos/` was written on 2026-12-03 but has never been compiled or run. On a Mac, check, in this order:

1. `cd macos && make`: builds without errors or warnings.
2. `make test`: ends with `PASS: 53/53 checks passed`.
3. Run it by hand against a **copy** of an existing database (`./build/pvsapp some.ini` with
   `database` pointing at the copy): the dashboard shows the same history, and live data and polls
   come in.
4. Ctrl+C stops it cleanly (`Stopping: final commit` in the output).
5. A second copy with the same database refuses to start (exit code 3).
6. `sudo make install`, then start the launchd service: it runs after a reboot, and
   `kickstart -k` restarts it.
7. The log rotates: temporarily build with `make CFLAGS="-O2 -DLOG_MAX_BYTES=2000"` and confirm
   `pvsapp.log.1` appears and logging continues in a new `pvsapp.log`.
8. The dashboard opens from a phone (firewall note in `macos/README.md`).
9. **Away from home:** with Go installed (`macos/README.md`, Install step 2), `make` prints
   `Away from home: built in (Go …)` and links (`-framework CoreFoundation -framework
   Security`). With `remote_access = 1`, the dashboard's *System › Away from home* card shows
   the router's port forward, a phone pairs, and the Solar app works over mobile data.
10. **Finding the PVS again:** `pvs_find_on_network` lists the PVS (the log line after 3
    minutes without data, or a short test program), using `getifaddrs` on macOS.

The parts most likely to need fixing, because they are the only macOS-specific code: the event
wait in `src/compat.c` (`#ifdef __APPLE__`), `rotate_log_if_big` and the executable path in
`macos/pvsapp.c`, and the socket options in `macos/http_curl.c` and `macos/httpd.c`. The full
list is in [docs/PORTING.md](docs/PORTING.md#what-the-macos-version-changes).

Without a Mac, a compile-only check is possible from Windows with the Zig compiler
(`zig cc -target aarch64-macos` and `x86_64-macos`). It catches build errors, not runtime ones.

When it's verified, remove the "not tested" notes from `macos/README.md`, the main `README.md` and
`docs/PORTING.md`.

## Away from home without UPnP: NAT-PMP and PCP

pvsapp asks the router to forward its UDP port only with UPnP-IGD (`remote/tunnel/upnp.go`).
Routers that speak NAT-PMP or PCP instead (many Apple and some ISP routers) need the port
forwarded by hand today. Add both (UDP 5351 to the router: map `remote_port`, read the public
address, renew before the lifetime ends), tried when UPnP finds no router, with the result on
the dashboard's *System › Away from home* card like UPnP's. Described as not done in
[docs/REMOTE.md](docs/REMOTE.md#as-built).

## Away from home over IPv6

Only IPv4 is used: the endpoint list holds `remote_address` and the router's public IPv4
address. Homes behind CGNAT often have working IPv6, which would make Away from home possible
for them. Needed: listen on IPv6 too, put the computer's global IPv6 address in
`/api/mobile/endpoints`, open a firewall pinhole on the router (PCP, or UPnP's
`WANIPv6FirewallControl`), and let the app try IPv6 endpoints. The CGNAT message on the
dashboard would then say whether IPv6 can be used instead. See
[docs/REMOTE.md](docs/REMOTE.md#reaching-the-home-from-outside).

## Notifications for alerts in the phone app

The app shows alerts (a silent panel, the collector unable to reach the PVS, ...) only when it
is opened. It could notify instead, reusing the widgets' 15-minute check
(`widget/RefreshWorker.kt`): notify once per new alert, never repeat a known one. No push
service, so no Google dependency. Android 13 and later need the notification permission,
asked when the user turns notifications on in Settings (off by default). Listed in
[android/README.md](android/README.md#not-done-yet).

## Monthly history import on Linux and macOS

Only the Windows version imports SunStrong's monthly CSV export (`history_dir`,
`import_history` in `windows/app/pvsapp.c`); the Linux and macOS READMEs say to import it on
Windows and copy the database. Porting `import_history` to `linux/pvsapp.c` and
`macos/pvsapp.c` (the three copies rule) would remove that detour. Apart from listing the
folder (`FindFirstFileA`, `opendir` there) it is plain file reading and SQLite.

## Flag phones that stopped connecting

The dashboard's phone list shows each paired phone's last connection, but nothing stands out
when a phone hasn't connected for weeks (lost, replaced, app removed). Mark it after, for
example, 30 days, and suggest **Remove**. From
[docs/REMOTE.md](docs/REMOTE.md#open-questions).

## Ideas, not planned

* **More than one home in the phone app:** a phone keeps one pairing; pairing with a second
  collector replaces it. A list of homes was kept possible in the design
  ([docs/REMOTE.md](docs/REMOTE.md#the-phone-app)).
* **Reachability test after pairing:** the design had the app ask the user to switch to mobile
  data and test the tunnel. The dashboard's router and CGNAT checks cover most of it.
* **Settings page on the dashboard** for the Linux and macOS versions, instead of editing
  `pvsapp.ini` ([docs/PORTING.md](docs/PORTING.md)).
* **Dynamic DNS update URL:** not needed so far: the router's own dynamic DNS plus
  `remote_address` does the same.
* No Google Play listing and no iPhone app (store fees): decided, not open.
