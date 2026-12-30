# Troubleshooting

Something isn't working: pvsapp can't find or read the PVS, or parts of the dashboard stay
empty. Start with the quick checks, then pvsapp's own log. If that doesn't explain it, run
**pvs-diag**, a connection test that writes everything it sees, with a plain-language
diagnosis at the end.

## Quick checks

| What you see | What it usually means |
|---|---|
| *Home using* and *Grid* are missing, or "not measured" | The PVS's consumption meter has no current clamps, so it reads 0. Not a fault: see [When your PVS doesn't measure everything](../windows/README.md#when-your-pvs-doesnt-measure-everything). |
| Solar updates only every few minutes | The production meter reads 0, so solar comes from the panels' own reports (same link). |
| *Not all panels reporting* | At night every panel is silent. In daylight, the silent ones are listed on the dashboard (*Panels*) and in the Windows window. |
| *Cannot reach PVS ... Retrying* in the log | Wrong address, the PVS is off, or it's on another network. After 3 minutes pvsapp [looks for the same PVS](APP.md#when-the-pvss-address-changes) on the network by itself. |
| The phone says *Can't reach* | At home: the phone must be on the same Wi-Fi as the computer running pvsapp. Away: see *System › Away from home* on the dashboard. |
| The phone app says *Can't read your PVS* | You chose to read the PVS directly ([Without pvsapp](../android/README.md#without-pvsapp)): that works only on the home Wi-Fi. At home, the router may have given the PVS a new address: *Settings › Find my PVS*. To go back to pvsapp: *Settings › Use pvsapp again*. |
| The phone app doesn't find or connect to pvsapp | Pair the phone with the QR code: dashboard › *System › Away from home › **Add a phone***, scan it with the phone's camera, tap **Set up in the Solar app**. The code carries pvsapp's address, so the app connects at once (and also works away from home). Usually the router blocks only the app's search (mesh Wi-Fi, guest networks, *client isolation*); once connected, the app keeps the address. See [the phone app's README](../android/README.md#the-app-doesnt-find-pvsapp-but-the-qr-code-works). |

## pvsapp's log

pvsapp writes what it does, and every error, to its log:

| Version | Where |
|---|---|
| Windows | `pvsapp.log` in the pvsapp folder (the *log_file* setting) |
| Linux | `journalctl -u pvsapp -n 50` (follow it: `journalctl -u pvsapp -f`) |
| macOS | `/usr/local/var/pvsapp/pvsapp.log` |
| Docker | `docker logs pvsapp` |

Each platform's README has a table of the usual messages:
[Linux](../linux/README.md#troubleshooting), [macOS](../macos/README.md#troubleshooting).
The dashboard's *System* tab shows the PVS and when pvsapp last read it.

## pvs-diag: the connection test

pvs-diag tries, one after another, every way pvsapp (and older PVS firmware) can talk to a
PVS, and saves all of it in a text file. It is for Windows, it **only reads** from the PVS
(it changes and installs nothing) and it takes about 2 minutes (under a minute when nothing
answers at the address: then it skips the steps that need an answer).

### Running it

1. Download **pvs-diag-windows-x64.zip** from the
   [pvs-diag release](https://github.com/pedrofilipini/pvs-c/releases/tag/pvs-diag-1.2) and unzip
   it anywhere (or build it: `windows\build.bat` makes `build\pvs-diag.exe`).
2. Double-click `pvs-diag.exe`. If Windows says *Windows protected your PC*: **More info**,
   then **Run anyway**.
3. Type the PVS address (the one pvsapp uses, for example `192.168.1.50`) and press Enter.
4. For the password, just press Enter: it uses the usual one, the last 5 characters of the PVS
   serial number.
5. Wait until it says *Press Enter to close*. The file `pvs-diag-<date>-<time>.txt` is next to
   `pvs-diag.exe`.

Run it on the computer that runs pvsapp, with pvsapp running: the last step checks pvsapp's
settings and whether the phone app can find it. From a command prompt:
`pvs-diag <address> [password]`.

**What the file contains:** no password and no login cookie. It does contain the serial
numbers of the PVS, its meters and the microinverters, the PVS's Wi-Fi name, this computer's
local network addresses and Windows' name for its network, the names of pvsapp collectors on
the network, and three of pvsapp's settings (the PVS address, `http_bind`, `http_port`; never
the password). Your user folder is shown as `%USERPROFILE%`. Look through it before posting it
anywhere public.

### Read the Diagnosis first

The last section of the file, **Diagnosis**, sums up the steps in plain words. Each line
starts with:

* **OK**: works.
* **NOTE**: worth knowing, but pvsapp works.
* **PROBLEM**: stops pvsapp, or part of it, from working. The line says what to do.

It ends with *No problems found* or the number of problems. What each finding means:

| Finding | Meaning, and what to do |
|---|---|
| PROBLEM: the address could not be looked up | A typing mistake, or a name the computer can't resolve. Use the IP address. |
| PROBLEM: nothing answered | Wrong address, the PVS is off, or it's on another network. The router's list of connected devices shows the PVS (often named *PVS*, or after its serial number, which starts with *ZT*). |
| PROBLEM: outside this computer's networks | The PVS is on another network, for example behind another router, or on its own installer network. pvsapp must run on a computer that reaches it. |
| NOTE: reached through a router | It works across networks, but the PVS's address must not change: reserve it in the router. |
| OK: answers on its newer interface (varserver) | The firmware pvsapp needs. |
| PROBLEM: only answers on the old interface (dl_cgi) | Firmware older than pvsapp supports. PVS firmware is updated over the internet by SunStrong; ask SunStrong support or the installer. |
| PROBLEM: curl.exe worked but Windows' HTTPS didn't | A TLS problem between Windows and this PVS. Send the file to the pvs-c project. |
| PROBLEM: the PVS refused the login | The password was changed. Give pvsapp the right one: *password* in `pvsapp.ini`, or Settings on Windows. |
| NOTE: no microinverters | One central inverter, or panels not commissioned yet. pvsapp leaves out the panel pages. |
| NOTE: N microinverters never sent data | At night, normal. In daylight, those panels (or their microinverters) are worth checking. |
| NOTE: production meter reads 0 | No current clamps on it. pvsapp adds up the panels for solar, just as accurate but updated every few minutes. |
| NOTE: consumption meter reads 0 | No current clamps on it. Home use and the grid can't be known and are left out. An electrician or the installer can fit clamps; pvsapp notices them by itself. |
| NOTE: the PVS refused to turn on its live stream | Some firmware (seen on a PVS5) doesn't let the owner account turn on the stream: port 9002 stays closed. pvsapp 0.4.7 and newer notice after a minute and read the live values every 5 s instead; the dashboard shows **Live · every 5 s**. Everything works, including home use, the grid and the energy totals. When neither meter measures (no current clamps) there is nothing live to read: from 0.4.8 the dashboard shows **Connected · every few min** and pvsapp doesn't poll. |
| NOTE: the live stream sent nothing | pvsapp 0.4.7 and newer read the live values every 5 s instead (older versions show no live view). |
| OK: reading the live values directly works | Step 6 read them 3 times without the stream and they changed: pvsapp 0.4.7's way around a missing stream works on this PVS. |
| PROBLEM: the live values can't be read directly either | No live view at all. Send the file to the pvs-c project. |
| NOTE: pvsapp isn't running on this computer | Step 8 was skipped. Run the test on the computer that runs pvsapp to check it too. |
| PROBLEM: this pvsapp needs the live stream, which this PVS refuses | Update pvsapp to 0.4.7 or newer. |
| PROBLEM: pvsapp reads the PVS at another address, which doesn't answer | Put the address this test reached into pvsapp's Settings (PVS address). |
| NOTE: phones can't open pvsapp | It only lets this computer in. Tick *Let phones and other computers on my network open the dashboard* in pvsapp's Settings, if you use the phone app. |
| PROBLEM: Windows Firewall stops phones | Click **Allow through Windows Firewall** in pvsapp's Settings. It also marks the home network Private if Windows has it as Public. |
| OK: pvsapp answers the phone app's search | If the app still finds nothing, the router doesn't pass these broadcasts between devices (mesh Wi-Fi, guest networks and *client isolation* often don't). Pair the phone with the QR code (*System › Away from home › Add a phone*): it carries the address. |
| NOTE: pvsapp didn't answer the phone app's search | Same remedy: pair the phone with the QR code, or type the address. |
| NOTE or PROBLEM: only N of 6 requests worked | The connection drops out: weak Wi-Fi, a powerline adapter, or a busy PVS. pvsapp retries, but the history can get gaps. |

The meter rule is the same one pvsapp uses: a meter *measures* when it has counted some
energy or carries some current now; one without clamps reads 0 for everything.

### The steps, for a closer look

Every line has the time; `[libpvs ...]` lines are the library's own debug log.

1. **This computer:** the Windows version and every network adapter with its address and
   prefix (`192.168.1.20/24`). The PVS's address should be in one of these networks.
2. **TCP ports**, 3 tries each. *open* is good. *NO ANSWER within 5 s* means nothing replies at
   that address (or a firewall drops it); *REFUSED* means a device is there but that port is
   closed. A current PVS has 443 (https) open; 9002 is the live stream; 80 is used by old
   firmware.
3. **Plain requests, no login.** The first one, `POST https://<pvs>/vars` asking for the serial
   number, should give `HTTP 200` with a small JSON body: that is the varserver pvsapp uses.
   `/auth?login` without a password should give `401`. The `dl_cgi` lines are the old
   firmware's pages: on current firmware they fail or give an error, which is fine; if they
   answer `200` with a device list while `/vars` doesn't, the firmware is old.
4. **The same with curl.exe**, a second, independent HTTPS implementation that prints the TLS
   handshake. If curl works and step 3 doesn't, it's a Windows TLS problem. Exit codes: 7 =
   could not connect, 28 = timeout, 35 = TLS handshake failed.
5. **libpvs, the way pvsapp connects:** *discover* (serial number, no login), *setup* (login),
   *probe* (which kinds of devices the PVS has) and *update* (reads them all), each with OK or
   FAILED and the reason. Then one line per **meter**: production or consumption, *MEASURES* or
   *READS ZERO*, with its power, lifetime energy and currents. Then the raw varserver values
   behind the dashboard's Overview (`/sys/livedata/...`, `/sys/devices/meter/...`), and the
   **device list**: every device the PVS knows, with *(never sent data)* after a silent one.
   Useful values: `pv_p` (solar kW), `site_load_p` (home kW), `net_p` (grid kW, + = buying).
6. **Live stream** (websocket, port 9002) for 20 s: its states (*connecting*, *connected*) and
   the first messages. pvsapp's dashboard updates every second from it. *Failed to enable
   telemetry websocket* right after a successful login means the PVS refused to turn it on
   (see the table above). Without the stream, it then reads the live values directly 3 times,
   5 s apart (*read 1: time ..., solar ... kW*): the time should go up.
7. **/vars 6 times, 10 s apart:** does the connection hold? Every try gives its time; a few
   hundred ms is normal, failures in between point to an unsteady network.
8. **pvsapp on this computer, and the phone app's search:** the running pvsapp (or the one set
   to start with Windows), its version and settings file, the PVS address it uses,
   `http_bind` (`127.0.0.1` = only this computer may open the dashboard) and `http_port`, and
   Windows Firewall: whether Windows treats the network as Public or Private and whether
   pvsapp's rules let TCP and UDP in. Then it asks the network the phone app's question, *who
   offers `_pvsapp._tcp`?*, for 3 s and lists every collector that answers.

### Building it

`windows\build.bat` builds `build\pvs-diag.exe` along with pvsapp (source:
`windows/diag/pvs_diag.c`). It uses libpvs exactly as pvsapp does, pvsapp's own firewall check,
and Windows' own WinHTTP and curl.exe (Windows 10 1803 or newer). For testing,
`PVS_DIAG_NO_STREAM=1` makes it act as if the PVS refused the live stream.
