# To do

Everything known to be unfinished, in one place. The other documents point here.

| What | Where it matters |
|---|---|
| [Verify the macOS version on a real Mac](#verify-the-macos-version-on-a-real-mac) | macOS |
| [Try Away from home over a real IPv6 connection](#try-away-from-home-over-a-real-ipv6-connection) | pvsapp, phone app |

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
    With `host` empty in `pvsapp.ini`, the first start finds the PVS (`Found the PVS at …`).
11. **History import:** a folder in `history_dir` is imported at start (`opendir`), and the
    dashboard's *History › Add your history* card adds and removes files.

The parts most likely to need fixing, because they are the only macOS-specific code: the event
wait in `src/compat.c` (`#ifdef __APPLE__`), `rotate_log_if_big` and the executable path in
`macos/pvsapp.c`, and the socket options in `macos/http_curl.c` and `macos/httpd.c`. The full
list is in [docs/PORTING.md](docs/PORTING.md#what-the-macos-version-changes).

Without a Mac, a compile-only check is possible from Windows with the Zig compiler
(`zig cc -target aarch64-macos` and `x86_64-macos`). It catches build errors, not runtime ones.

When it's verified, remove the "not tested" notes from `macos/README.md`, the main `README.md` and
`docs/PORTING.md`.

## Try Away from home over a real IPv6 connection

pvsapp lists the computer's public IPv6 addresses as endpoints and asks the router for an IPv6
pinhole (UPnP `WANIPv6FirewallControl`), and the app connects to IPv6 endpoints. This was tested
with unit tests and a tunnel over the IPv6 loopback address (`::1`), not from a phone on a
mobile network with IPv6 to a home with public IPv6, because the home it was written in has
none. On such a connection, check: the dashboard's *System › Away from home* card lists the
IPv6 address under "Phones reach home at", says whether the router's IPv6 firewall let the port
in, and the Solar app connects over mobile data with Wi-Fi off (`remote/cmd/pairtest -endpoint
[address]:51820` does the same from a computer outside the home).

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
