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
