# To do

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

The parts most likely to need fixing, because they are the only macOS-specific code: the event
wait in `src/compat.c` (`#ifdef __APPLE__`), `rotate_log_if_big` and the executable path in
`macos/pvsapp.c`, and the socket options in `macos/http_curl.c` and `macos/httpd.c`. The full
list is in [docs/PORTING.md](docs/PORTING.md#what-the-macos-version-changes).

Without a Mac, a compile-only check is possible from Windows with the Zig compiler
(`zig cc -target aarch64-macos` and `x86_64-macos`). It catches build errors, not runtime ones.

When it's verified, remove the "not tested" notes from `macos/README.md`, the main `README.md` and
`docs/PORTING.md`.

## Tell users to give the server and the PVS fixed addresses

Requested 2026-12-06. Every install guide and setup screen should warn, early, that the computer
running pvsapp and the PVS both need an address that never changes:

* **PVS:** pvsapp finds it by IP address (`host =`). If the router hands the PVS a new address,
  collection stops until `host` is updated.
* **pvsapp's computer:** phones on the home network, bookmarks to the dashboard and the router's
  port forward for remote access ([docs/REMOTE.md](docs/REMOTE.md)) all point at its address.

Recommend a **DHCP reservation** in the router ("reserved IP", "static lease", "fixed address";
Google Home app: *Wi-Fi → Settings → Advanced networking → DHCP IP reservations*) rather than
typing a static IP on the device: the PVS has no setting for it, and a hand-set address can
clash with the router's range.

Where to add it:

1. `linux/README.md`, `macos/README.md`, `windows/README.md` and the install section of
   `docs/APP.md`: a short step before "set `host`".
2. `pvsapp.ini.example` (all three): a comment above `host =`.
3. Windows Settings window: a note under the PVS address after **Find automatically**
   succeeds.
4. Remote access setup on the dashboard (REMOTE.md, step 3 of its order of work): check it
   before showing the QR code and the port-forwarding instructions.

Possible later: when the PVS stops answering, look for it again on the local network (like
the Windows **Find automatically**) and log the new address instead of failing silently.
