# Remote access from a phone (design notes)

Status: **implemented and in use** (since 2026-12-06): pvsapp on Linux and Windows (built into
the Windows download since release 0.3.0; PCP, NAT-PMP and IPv6 since 0.4.0), Android app 0.5.2.
The macOS copy has the code but was
never compiled. In the app and on the dashboard it is called **Away from home**. How to set it
up: [docs/APP.md](APP.md#remote-access). [As built](#as-built) says what was done and where it
differs from the design below, which is kept as the reasoning behind it; sections that were
done differently say so.

## As built

* **Server:** wireguard-go + gVisor netstack (the second option in the table below), as a C
  library built from `remote/` (`remote/capi`, `go build -buildmode=c-archive`) and linked
  into pvsapp when Go (1.26 or newer) is installed; without Go pvsapp builds as before,
  without remote access. The C side is `src/pvsapp_remote.inc`, shared by the three
  `pvsapp.c` files. No lwIP or `third_party/` folder: the Go modules are listed in
  `remote/go.mod` and their licences in `THIRD_PARTY_NOTICES.md`.
* **Phone:** the same Go code (`remote/mobile`) as an Android library made with gomobile
  (`android/app/libs/solar-remote.aar`). It runs in userspace: no VPN permission, other apps
  are not affected, and it runs only while the app is on screen (and for one request during a
  home-screen widget update). The app stays a native app
  (no WebView): each request first tries the home address, then the tunnel.
* **Inside the tunnel** there is one address, `10.77.0.1:80`: a proxy to the dashboard that
  allows GET/HEAD only and refuses `/api/remote/`. Phones get `10.77.0.2` upwards.
* **Router:** UPnP-IGD first, then PCP and NAT-PMP (`remote/tunnel/natpmp.go`: UDP 5351 on the
  likely router addresses, PCP MAP first, NAT-PMP when the router answers PCP with "unsupported
  version"; the same port outside, or it counts as failed), mapping renewed every 20 minutes.
  The status says which `method` worked. The router is found with an SSDP search sent both to the whole network
  (`239.255.255.250`) and straight to the likely router addresses: a firewall such as Windows'
  on a network it treats as *Public* drops the router's answer to the network-wide search,
  but lets through the answer to a question sent to the router itself
  (`remote/tunnel/upnp.go`). The public IPv4 address comes from the router; no outside service
  is asked. An address in a private range or `100.64.0.0/10` is flagged on the dashboard
  (CGNAT or a second router).
* **IPv6** (`remote/tunnel/ipv6.go`): the computer's public IPv6 addresses (2000::/3, not
  `fd00::/8` or link-local) are listed in `/api/mobile/endpoints` after the IPv4 ones; the app
  already brackets them (`[addr]:port`). WireGuard listens on IPv4 and IPv6. With `remote_upnp`
  pvsapp asks the router's UPnP `WANIPv6FirewallControl` for a pinhole (`AddPinhole`, renewed
  with `UpdatePinhole`). Tested with unit tests and a tunnel over `::1`; not yet over a real
  IPv6 connection, because the home it was written in has none. On one, the dashboard's
  *System › Away from home* card should list the IPv6 address under "Phones reach home at" and
  say whether the router's IPv6 firewall let the port in, and the Solar app should connect over
  mobile data with Wi-Fi off (`remote/cmd/pairtest -endpoint [address]:51820` does the same from
  a computer outside the home).
* **Phones without IPv4** (app 0.5.2, `android/.../data/Online.kt`): some carriers (T-Mobile and
  its MVNOs) at times give the phone a mobile connection with only IPv6, while the 4G icon shows
  and the browser works. An IPv4-only home is then unreachable (`sendmsg: network is
  unreachable`). When the phone's network has no IPv4 default route but has IPv6, the app sends
  to the home's IPv4 address through the carrier's NAT64: the prefix Android reports, else the
  well-known `64:ff9b::/96` (RFC 6052). Tested over T-Mobile. A phone with no network at all is
  told so (*This phone has no internet connection*) instead of blaming the collector. The
  tunnel logs its starts, the phone's network, handshakes and errors to logcat
  (`adb logcat -s SolarTunnel GoLog`).
* **Phones that stopped connecting:** `remote_peers.last_seen` keeps each phone's latest
  handshake (WireGuard only knows it until a restart) and the time the app last asked
  `/api/mobile/endpoints?pub=<its key>` (it does on the home network too). The dashboard
  marks a phone not seen for 30 days and suggests *Remove*.
* **Windows Firewall** (`windows/app/firewall.c`): Settings › *Away from home*, and the
  dashboard's card when it is opened on that computer, show whether phones can reach pvsapp
  and offer **Allow through Windows Firewall**. After Windows' admin prompt, pvsapp marks the
  home network Private (if it was Public) and adds one rule, *pvsapp (dashboard and Away from
  home)*, for pvsapp.exe on Private and domain networks, never Public. It uses Windows' own interfaces
  (INetFwPolicy2, INetworkListManager); nothing else is run.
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
* **How the phone learns where home is:** the pairing answer, then `GET /api/mobile/endpoints`
  on every refresh (also answered through the tunnel, so a phone away from home picks up a
  new public address while the old one still works). It lists
  `remote_address` if set, the router's public address and the computer's public IPv6
  addresses, plus the UDP port; the home LAN
  address is the one the app already uses at home. (The design
  below called this `/api/remote/endpoints`.)
* **Pairing check:** `/api/mobile/endpoints` also carries `remote` (whether Away from home is
  running) and `server_public_key` (this collector's WireGuard public key, `null` when off;
  public, not a secret). The app follows several places, each with its own pairing. Before it
  uses a place's LAN address it compares that key with the one the place is paired with: at
  another place the same private address can belong to another collector, and then the app
  goes through the tunnel instead. If Away from home is off there, its status line says
  *Away from home won't work: see Settings*.
* **Phone app:** the key is stored in the app's private settings, excluded from backups and
  device transfer. Settings shows whether remote access is set up, with a way to stop it.
  The status line says *Live via internet* while it goes through the tunnel. Pairing uses the
  phone's own camera, not a scanner in the app: the QR code opens `web/phone.html`, which
  hands the address and secret to the app with a `pvsc://pair` link. There is no reachability
  test after pairing; the dashboard's card reports the router and CGNAT checks instead.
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

(The diagram is the original design. As built, both sides use wireguard-go with gVisor's
network stack instead of wireguard-lwip and lwIP, and the phone app draws its own screens
instead of a WebView; the shape is the same.)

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
The dashboard API is read-only (GET only), except one switch: a paired phone may turn Show
everything on or off, with a request signed by its own key (`/api/mobile/setting`, see
APP.md). A stolen phone can read data and flip that switch, but change nothing else;
removing its key cuts it off.

### Who can connect

WireGuard itself is the authentication: each paired phone is a peer with its own key pair.
A packet not signed by a known key gets no reply, so to a port scanner the UDP port looks
closed. There are no passwords, no TLS certificates and no login page. Who may *pair* a phone
is decided on the home network: anyone who can open the dashboard, or, with `admin_password`
set, only who knows it ([PASSWORD.md](PASSWORD.md)).

## Home server side

### Library choice

| Option | For | Against |
|---|---|---|
| **wireguard-lwip + lwIP** (chosen to try first) | C, like the rest of pvs-c; BSD-3 licences; small, no malloc; used on ESP32 | Less widely reviewed than the official implementations; written for one peer per interface on microcontrollers, multi-peer use must be checked |
| wireguard-go + gVisor netstack, linked into pvsapp (`go build -buildmode=c-archive`) | Official implementation, well reviewed; the same code as the phone | Adds the Go toolchain to every build; ~5 MB larger binary |

A spike (see [Order of work](#order-of-work)) was to decide. **Outcome: wireguard-go** (see
[As built](#as-built)): the official, well-reviewed implementation, and the same code as the
phone side.

### Code layout

Shared by all three pvsapp versions (the remote code must not be copied three times like
`pvsapp.c` is). As built: `remote/` (Go: WireGuard, the in-tunnel proxy, UPnP) and
`src/pvsapp_remote.inc` (C: settings, key file, peer storage, pairing, the `/api/remote/`
endpoints), which each `pvsapp.c` `#include`s.

### Settings (`pvsapp.ini`)

The design below; as built, the names are `remote_access` (0/1), `remote_port`, `remote_upnp`
and `remote_address`, with no DDNS update URL (see [As built](#as-built)).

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
  (`pvsapp-remote.key`, for example `/var/lib/pvsapp/pvsapp-remote.key` on Linux), readable
  only by pvsapp. Never shown, never sent. Reinstalling or updating pvsapp keeps it, so paired
  phones keep working.
* **Paired phones:** a `remote_peers` table in the database: public key, tunnel address,
  name ("Kitchen tablet"), paired at, last seen (handshake or app check-in).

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
   connection (as built: `/api/mobile/endpoints`), so the phone stays up to date while it can
   connect. As built: `remote_address`, then the router's public IPv4, then the public IPv6
   addresses.
3. **When the public address changes while the user is away:** with `remote_hostname` plus
   `remote_ddns_update_url` (or the router's own DDNS), the phone keeps finding home.
   Without them, remote access stops until the phone is next on home Wi-Fi, where it picks
   up the new address automatically. Home addresses often stay the same for months.

### CGNAT: not supported

If the internet provider shares one public IPv4 among many customers (CGNAT) and there is no
IPv6, nothing outside can reach the home and remote access is not possible. As built, the
dashboard's warning says when the computer has a public IPv6 address, which phones on an IPv6
mobile network can still use. pvsapp detects
the likely case (the router reports an external address in `100.64.0.0/10` or a private
range) and says so plainly on the dashboard: *"Your internet provider doesn't allow incoming
connections, so the app can only show your data on your home Wi-Fi."* The local dashboard
works as before.

## Pairing

At home, once per phone. The phone's private key never leaves the phone.

**Before the first pairing**, the dashboard's *System › Away from home* card (and the Windows
Settings tab) reminds the user to give the server a fixed address in the router (DHCP
reservation): the router's port forward points at it, so if the server's address changes,
remote access breaks. The install guides for every version say the same.

1. On the dashboard: ***System › Away from home › Add a phone.*** pvsapp shows a QR code valid
   for 10 minutes. With `admin_password` set, making the code (and removing a phone) needs it
   ([PASSWORD.md](PASSWORD.md)); without one, anyone who can open the dashboard can make one.
   For 14 days after a phone pairs, the dashboard shows a banner naming it until someone clicks
   *I know this phone*. As built it holds a link to `phone.html` on the home LAN address with a
   one-time pairing secret; the app gets the server's public key, the endpoint list and the
   UDP port in the pairing answer.
2. The phone's camera opens the link, which hands it to the app; the app generates its own
   key pair, and sends over the home network to
   `/api/remote/pair`: its public key, a name, and `HMAC(pairing secret, public key)`. The
   secret itself is never sent, so someone watching the Wi-Fi can't use it or swap in their
   own key.
3. pvsapp checks the HMAC, adds the peer with the next free tunnel address and replies with
   that address. The secret is then spent.
4. **Reachability test:** not built. Instead the dashboard's card checks the router's port
   forward and flags CGNAT before pairing, and the app's status line shows *via internet* the
   first time it goes through the tunnel.

**Removing a phone:** *System › Away from home* lists paired phones with their last
connection time; **Remove** deletes the peer, which takes effect immediately.

**Who may pair:** as built, only someone who opens the dashboard and asks for a pairing code:
the code is one-time, for one phone, valid 10 minutes. Being on the home network alone is not
enough. The phone list makes an unexpected phone visible.

## The phone app

**Android first**, native Kotlin: built (December 2026), at home and away from home, see
[android/README.md](../android/README.md). No iPhone app: publishing one needs Apple's paid
developer account (decided 2026-12-07); iPhone users use the dashboard in Safari at home.

* **WireGuard core:** wireguard-go with its `tun/netstack` package (in-process TCP/IP stack),
  built with `gomobile`. It opens a local proxy on `127.0.0.1:<random port>` that forwards
  through the tunnel to `10.77.0.1:80`.
* **Screens:** the app's own, designed for a phone (decided 2026-12-06 instead of showing the
  dashboard in a WebView), fed by `/api/mobile/summary` and `/api/energy/monthly`. The
  tunnel only changes the address the app talks to: the local proxy instead of the LAN
  address. Pairing goes through the phone's camera and a `pvsc://pair` link (no scanner in
  the app), and the status line says *Live via internet* while the tunnel is used.
* **Lifecycle:** the tunnel starts when the app comes to the foreground and stops when it
  goes to the background. Nothing runs when the app is closed, except a few seconds during
  each home-screen widget update.
* **Several homes:** keep the design open for more than one paired home (a list), but ship
  with one. As built (app 0.6.0): several places, each with its own collector and pairing,
  one shown at a time; widgets and notifications follow it. Nothing changed in pvsapp: each
  collector sees the phone as one more paired phone, with a key made for that place
  ([android/README.md](../android/README.md#several-places)).
* **Distribution:** APK on the GitHub releases page only. No Google Play listing (it charges
  a developer fee; decided 2026-12-07).

## Security summary

* Only paired phones can complete a WireGuard handshake; others get silence.
* The tunnel reaches one thing: the dashboard, read-only apart from two settings (Show
  everything and the electricity price), which a paired phone signs with its key.
* Keys: the server's private key stays on the server; each phone's stays on the phone.
* `remote_access = off` (the default) opens nothing.
* The official wireguard-go is used on both sides, so the earlier concern about the less
  reviewed wireguard-lwip no longer applies.

## Rejected options

| Option | Why not |
|---|---|
| Sync through the user's cloud drive (the earlier design) | Depends on Google, Microsoft or Dropbox accounts and APIs; the user wants nothing from outside. |
| Port-forwarded HTTPS straight to the dashboard | Exposes the web server to every scanner on the internet; needs certificates. WireGuard exposes nothing. |
| Android's system VPN (`VpnService`) | Only one VPN at a time: it would disconnect the user's own VPN, or fail with an always-on VPN. |
| Operating-system WireGuard on the home server | Needs root/admin and a different setup per OS (kernel, WireGuard for Windows driver). |
| Headscale / Tailscale, NetBird, ZeroTier | Extra server and parts; Tailscale's relays are company-run. |
| Tor onion service | Works behind CGNAT, but many users associate Tor with illegal activity. |
| A relay server run by the project | Costs money and maintenance; the service stops if the project does. |

## Open questions

Settled:

* **Pairing trust:** a one-time code from the dashboard, valid 10 minutes, for one phone
  (see [Pairing](#pairing)).
* **wireguard-lwip vs wireguard-go:** wireguard-go.
* **Offline copy on the phone:** done; the app keeps the last answers and shows their age.
* **Flagging phones that stopped connecting:** after 30 days, with a note suggesting *Remove*.
* **NAT-PMP, PCP and IPv6:** built (see [As built](#as-built)).

## Order of work

The plan, with what happened to each step:

1. **Network check, no code:** done.
2. **Server spike:** decided wireguard-go instead of wireguard-lwip.
3. **pvsapp integration (Linux first):** done (`remote/`, `src/pvsapp_remote.inc`, settings,
   key file, `remote_peers`, `/api/remote/*`, the *Away from home* card with the QR code and
   phone list).
4. **Android app:** done, with the app's own screens instead of a WebView, and pairing through
   the phone's camera; no reachability test.
5. **Router and address:** UPnP-IGD, PCP, NAT-PMP, IPv6 addresses and pinholes, and CGNAT
   detection done (in Go, no miniupnpc); a DDNS update URL not done (use the router's own dynamic DNS and
   `remote_address`).
6. **Windows and macOS:** Windows done (in the download, with the Windows Firewall button);
   macOS done (built and tested on GitHub's Macs, see [macos/README.md](../macos/README.md)).
