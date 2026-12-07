# Remote access from a phone (design notes)

Status: **implemented 2026-12-06** (pvsapp on Linux and Windows, Android app 0.3.0; the macOS
copy has the code but was never compiled). [As built](#as-built) says what was done and where
it differs from the design below, which is kept as the reasoning behind it.

## As built

* **Server:** wireguard-go + gVisor netstack (the second option in the table below), as a C
  library built from `remote/` (`remote/capi`, `go build -buildmode=c-archive`) and linked
  into pvsapp when Go is installed; without Go pvsapp builds as before, without remote access.
  The C side is `src/pvsapp_remote.inc`, shared by the three `pvsapp.c` files.
* **Phone:** the same Go code (`remote/mobile`) as an Android library made with gomobile
  (`android/app/libs/solar-remote.aar`). It runs in userspace: no VPN permission, other apps
  are not affected, and it runs only while the app is on screen (and for one request during a
  home-screen widget update). The app stays a native app
  (no WebView): each request first tries the home address, then the tunnel.
* **Inside the tunnel** there is one address, `10.77.0.1:80`: a proxy to the dashboard that
  allows GET/HEAD only and refuses `/api/remote/`. Phones get `10.77.0.2` upwards.
* **Router:** UPnP-IGD only (no NAT-PMP, PCP or IPv6 pinholes yet), mapping renewed every
  20 minutes. The public IPv4 address comes from the router; no outside service is asked.
  An address in a private range or `100.64.0.0/10` is flagged on the dashboard (CGNAT or a
  second router).
* **Settings:** `remote_access` (0/1, default 0), `remote_port` (51820), `remote_upnp` (1),
  `remote_address` (a fixed public name/address; replaces `remote_hostname`). No DDNS update
  URL: use the router's own dynamic DNS and put that name in `remote_address`.
* **Pairing** needs a one-time code from the dashboard (*System › Away from home › Add a
  phone*), valid 10 minutes, for one phone, which answers the first open question below: being
  on the home network is not enough. The app makes its own key pair and proves it holds the code
  with HMAC-SHA256(code, public key). Pairing and phone management (`/api/remote/...`) answer
  only to requests addressed by IP, a single-label name or a `.local`/`.lan`/`.home` name (stops
  DNS rebinding), and changes need a token only the dashboard page can read.
* **Key:** `pvsapp-remote.key` next to the database, mode 0600. Peers: `remote_peers` table.
* **Phone app:** the key is stored in the app's private settings, excluded from backups and
  device transfer. Settings shows whether remote access is set up, with a way to stop it.
* Tested: Go unit tests (tunnel, read-only proxy, removed and unknown phones cut off) and
  `remote/cmd/pairtest`, which pairs like the phone and reads the summary through the tunnel,
  against pvsapp on the Pi over the home network. Also tested from outside the home: the phone app
  and its home-screen widgets over 4G mobile data, away from the home network.

## Goal

A user anywhere in the world opens **one app** on their phone and sees the dashboard that
pvsapp serves at home: live power, daily/monthly/yearly energy, history, per-panel data.

Constraints:

* **Self-hosted and free:** no service run by the project, no cloud drive, no account with
  anyone. The only optional outside piece is a dynamic DNS name the user chooses themselves.
* **One app:** the user never installs or switches on a separate VPN app. Setup is "scan a
  QR code at home".
* **Private:** only phones the user paired can reach the dashboard; nothing on the internet
  can tell that pvsapp is there.
* Tor is ruled out (many people associate it with illegal activity).

## Decision

**WireGuard, built into both ends, with no operating-system VPN on either side.**

```
Phone app                                         Home server (pvsapp, 24/7)
─────────────────────────────                    ──────────────────────────────────
WebView → http://127.0.0.1:<p>                    lwIP: TCP listener 10.77.0.1:80
  → in-app TCP/IP stack                             → proxy to 127.0.0.1:<http_port>
  → in-app WireGuard          ── UDP 51820 ──►    in-app WireGuard (wireguard-lwip)
  → ordinary UDP socket          (internet)       ← ordinary UDP socket
```

* **Home server:** WireGuard runs **inside pvsapp** as a userspace library. No admin rights,
  no kernel module, no driver, no routing changes, identical on Linux, Windows and macOS.
* **Phone:** WireGuard runs **inside the app** with its own TCP/IP stack, only while the app
  is open. Android's `VpnService` is not used, so there is no VPN permission prompt, no key
  icon, and **no conflict with a VPN the user already runs** (Android allows only one). The
  WireGuard packets simply travel through the user's other VPN, if any.
* Because neither side touches the operating system's network, the tunnel addresses
  (`10.77.0.0/24`) can never clash with the user's own networks.

The tunnel carries standard WireGuard, so the server side can be tested with the official
WireGuard app before the phone app exists.

### What the tunnel can reach

Only the dashboard. pvsapp's in-tunnel network stack has a single TCP listener
(`10.77.0.1:80`) that proxies to its own HTTP server on `127.0.0.1`. Nothing else on the
home server or the home network (SSH, the PVS, the router) is reachable through the tunnel.
The dashboard API is read-only (GET only), so a stolen phone can read data but change
nothing; removing its key cuts it off.

### Who can connect

WireGuard itself is the authentication: each paired phone is a peer with its own key pair.
A packet not signed by a known key gets no reply, so to a port scanner the UDP port looks
closed. There are no passwords, no TLS certificates and no login page.

## Home server side

### Library choice

| Option | For | Against |
|---|---|---|
| **wireguard-lwip + lwIP** (chosen to try first) | C, like the rest of pvs-c; BSD-3 licences; small, no malloc; used on ESP32 | Less widely reviewed than the official implementations; written for one peer per interface on microcontrollers, multi-peer use must be checked |
| wireguard-go + gVisor netstack, linked into pvsapp (`go build -buildmode=c-archive`) | Official implementation, well reviewed; the same code as the phone | Adds the Go toolchain to every build; ~5 MB larger binary |

A spike (see [Order of work](#order-of-work)) decides. If wireguard-lwip falls short on
correctness, multiple peers or maintenance, switch to wireguard-go; the rest of the design is
the same.

### Code layout

Shared by all three pvsapp versions (the remote code must not be copied three times like
`pvsapp.c` is): a new `src/remote/` (or `remote/`) with the WireGuard + lwIP glue, the
in-tunnel proxy, peer storage and pairing; each `pvsapp.c` only starts it and passes the
settings. Third-party code goes under `third_party/` and into `THIRD_PARTY_NOTICES.md`.

### Settings (`pvsapp.ini`)

```ini
# Remote access from the phone app. off = no UDP port is opened at all.
remote_access = off
# UDP port WireGuard listens on; forward this port on the router.
remote_port = 51820
# Optional: a hostname that always points at this home (your own domain or a dynamic
# DNS name). Empty = phones use the public address pvsapp last saw.
remote_hostname =
# Optional: URL pvsapp calls when the public address changes, to update remote_hostname
# (most dynamic DNS services take a simple HTTPS GET with a token).
remote_ddns_update_url =
```

### Stored state

* **Server private key:** generated on first start, in a file next to the database
  (`/var/lib/pvsapp/remote.key` on Linux), readable only by pvsapp. Never shown, never sent.
* **Paired phones:** a `remote_peers` table in the database: public key, tunnel address,
  name ("Kitchen tablet"), paired at, last handshake.

### Reaching the home from outside

1. **Port:** pvsapp asks the router to forward UDP `remote_port` with UPnP-IGD, NAT-PMP or
   PCP (IPv4 mapping, or an IPv6 firewall pinhole), and renews the mapping. If the router
   refuses, the dashboard shows step-by-step manual port-forwarding instructions.
2. **Address:** candidates, in the order the phone tries them:
   1. the home LAN address (when the phone is on home Wi-Fi; avoids routers that can't loop
      back to their own public address),
   2. `remote_hostname`, if set,
   3. the server's public IPv6 address, if it has one,
   4. the router's public IPv4 address (from UPnP/NAT-PMP `GetExternalIPAddress`).

   No "what is my IP" service is used. pvsapp sends the current list to the phone on every
   connection (`/api/remote/endpoints`), so the phone stays up to date while it can connect.
3. **When the public address changes while the user is away:** with `remote_hostname` plus
   `remote_ddns_update_url` (or the router's own DDNS), the phone keeps finding home.
   Without them, remote access stops until the phone is next on home Wi-Fi, where it picks
   up the new address automatically. Home addresses often stay the same for months.

### CGNAT: not supported

If the internet provider shares one public IPv4 among many customers (CGNAT) and there is no
IPv6, nothing outside can reach the home and remote access is not possible. pvsapp detects
the likely case (the router reports an external address in `100.64.0.0/10` or a private
range) and says so plainly on the dashboard: *"Your internet provider doesn't allow incoming
connections, so the app can only show your data on your home Wi-Fi."* The local dashboard
works as before.

## Pairing

At home, once per phone. The phone's private key never leaves the phone.

**Before the first pairing**, the Remote access screen reminds the user to give the server a
fixed address in the router (DHCP reservation): the router's port forward points at it, so if
the server's address changes, remote access breaks. (Also part of the install guides, see
[TODO.md](../TODO.md).)

1. On the dashboard: **Remote access → Add a phone.** pvsapp shows a QR code valid for 10
   minutes containing: the server's public key, the home LAN address, the endpoint list, a
   one-time pairing secret (32 random bytes), and the UDP port.
2. The app scans it, generates its own key pair, and sends over the home network to
   `/api/remote/pair`: its public key, a name, and `HMAC(pairing secret, public key)`. The
   secret itself is never sent, so someone watching the Wi-Fi can't use it or swap in their
   own key.
3. pvsapp checks the HMAC, adds the peer with the next free tunnel address and replies with
   that address. The secret is then spent.
4. **Reachability test:** the app asks the user to switch the phone to mobile data and
   connects through the tunnel. Success: "Remote access works." Failure: the app shows the
   likely cause (port not forwarded, CGNAT, no IPv6 on the mobile network).

**Removing a phone:** Remote access lists paired phones with their last connection time;
**Remove** deletes the peer, which takes effect immediately.

**Who may pair:** anyone who can open the dashboard on the home network, the same trust the
dashboard already has today. The phone list makes an unexpected phone visible. (Open
question below.)

## The phone app

**Android first**, native Kotlin: built (December 2026, home network only), see
[android/README.md](../android/README.md). No iPhone app: publishing one needs Apple's paid
developer account (decided 2026-12-07); iPhone users use the dashboard in Safari.

* **WireGuard core:** wireguard-go with its `tun/netstack` package (in-process TCP/IP stack),
  built with `gomobile`. It opens a local proxy on `127.0.0.1:<random port>` that forwards
  through the tunnel to `10.77.0.1:80`.
* **Screens:** the app's own, designed for a phone (decided 2026-12-06 instead of showing the
  dashboard in a WebView), fed by `/api/mobile/summary` and `/api/energy/monthly`. The
  tunnel only changes the address the app talks to: the local proxy instead of the LAN
  address. To add: scan QR, and the status line saying "via home Wi-Fi" or "via internet".
* **Lifecycle:** the tunnel starts when the app comes to the foreground and stops when it
  goes to the background. Nothing runs when the app is closed.
* **Several homes:** keep the design open for more than one paired home (a list), but ship
  with one.
* **Distribution:** APK on the GitHub releases page only. No Google Play listing (it charges
  a developer fee; decided 2026-12-07).

## Security summary

* Only paired phones can complete a WireGuard handshake; others get silence.
* The tunnel reaches one thing: the read-only dashboard.
* Keys: the server's private key stays on the server; each phone's stays on the phone.
* `remote_access = off` (the default) opens nothing.
* Risk to watch: wireguard-lwip is less reviewed than the official WireGuard code. The spike
  should include interoperability tests against the official apps and a review of its
  handshake and replay-protection code.

## Rejected options

| Option | Why not |
|---|---|
| Sync through the user's cloud drive (the earlier design) | Depends on Google, Microsoft or Dropbox accounts and APIs; the user wants nothing from outside. |
| Port-forwarded HTTPS straight to the dashboard | Exposes the web server to every scanner on the internet; needs certificates. WireGuard exposes nothing. |
| Android's system VPN (`VpnService`) | Only one VPN at a time: it would disconnect the user's own VPN, or fail with an always-on VPN. |
| Operating-system WireGuard on the home server | Needs root/admin and a different setup per OS (kernel, WireGuard for Windows driver). |
| Headscale / Tailscale, NetBird, ZeroTier | Extra server and parts; Tailscale's relays are company-run. (Headscale runs on the reference Pi only as a temporary stopgap.) |
| Tor onion service | Works behind CGNAT, but many users associate Tor with illegal activity. |
| A relay server run by the project | Costs money and maintenance; the service stops if the project does. |

## Open questions

* **Pairing trust:** is "anyone on the home network can pair" acceptable, or should pairing
  need a confirmation pvsapp can only get locally (for example the Windows window, or a code
  printed in the Linux journal)?
* wireguard-lwip vs wireguard-go on the server (decided by the spike).
* How long a phone may go without connecting before it is flagged on the phone list.
* Offline copy on the phone (show the last data when home can't be reached): later.

## Order of work

1. **Network check, no code:** on the reference Pi, temporarily run Linux's own WireGuard
   with the official WireGuard Android app; forward UDP 51820 on the router; confirm the
   phone reaches the dashboard over mobile data. Remove afterwards.
2. **Server spike:** a small standalone C program on the Pi with wireguard-lwip + lwIP and
   the proxy to `127.0.0.1:8080`; connect with the official WireGuard app (two phones at
   once, to test multiple peers). Decide wireguard-lwip vs wireguard-go.
3. **pvsapp integration (Linux first):** `src/remote/`, settings, key file, `remote_peers`,
   `/api/remote/pair` and `/api/remote/endpoints`, Remote access section on the dashboard
   with the QR code and phone list.
4. **Android app:** gomobile WireGuard core, local proxy, WebView, QR pairing, reachability
   test. APK on GitHub.
5. **Router and address:** UPnP-IGD / NAT-PMP / PCP (miniupnpc, libnatpmp), CGNAT detection,
   DDNS update URL.
6. **Windows and macOS** builds of the remote code.
