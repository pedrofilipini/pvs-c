# Remote access from a phone (design notes)

Status: **design only, not implemented.** Planned together with the Raspberry Pi port
([PORTING.md](PORTING.md)), since remote access needs an always-on device at the site.

## Goal

A user anywhere in the world opens **one app** on their phone and sees the solar data that
pvsapp has stored: live power, daily/monthly/yearly energy, history, per-panel data.

Constraints:

* **Simple:** no VPN apps (such as Tailscale), no router configuration by hand, no
  networking knowledge. Setup is "sign in" and "scan a QR code".
* **Free:** no paid service and no server that the project has to run.
* **No new outside service:** nothing the user has to sign up for beyond what they already
  use.
* **Private:** nobody but the user can read the data.
* Tor was considered and **ruled out**: it would meet every technical requirement (see
  [Rejected options](#rejected-options)), but many people associate it with illegal
  activity, which would put users off.

The site runs pvsapp on a Raspberry Pi (or a PC) with an internet connection.

## The core problem: reaching the site

The phone and the Pi are both behind routers that block incoming connections. Two network
conditions decide what is possible at a given site:

| Condition | Effect |
|---|---|
| **CGNAT** (the provider shares one public IPv4 address among many customers; common with Starlink, 4G/5G home internet and a growing share of cable and fibre providers) | Nothing on the internet can open a connection to the site over IPv4. No setting at home can change this. |
| **IPv6** (if the provider offers it) | Every device has a public address, so a direct connection is possible if the router allows one incoming port, but only from networks that also have IPv6 (many hotel, café and office networks do not). |

Whether a site can be reached directly therefore depends on the provider, and changes over
time (providers move customers to CGNAT; routers get replaced). The design has to work
everywhere and use direct connections where they are possible.

## Decision

**Two paths, chosen automatically:**

1. **B — Direct connection (fast lane), wherever the network allows it.** The phone talks to
   the Pi directly: instant, full detail (including second-by-second charts), nothing in
   between.
2. **A — Sync through the user's own cloud drive (always works).** The Pi uploads an
   encrypted data file to a private app folder in the user's Google Drive, OneDrive or
   Dropbox; the phone app reads it. Works behind CGNAT, costs nothing, and the provider
   only stores data it cannot read.

At home on the same Wi-Fi the app talks to the Pi directly over the local network.

### Why not B alone

B is the best experience but cannot be the only path:

1. **CGNAT** makes incoming IPv4 connections impossible, with no fix the user can apply.
2. **Changing addresses:** the site's public address changes (router restarts, provider
   schedule). Without a dynamic DNS service (an outside service) the phone cannot learn the
   new address and the user would have to re-pair at home.
3. **IPv6 must work at both ends:** a phone on an IPv4-only network (common in hotels) cannot
   reach an IPv6-only site.
4. **Routers refuse:** automatic port opening (UPnP/NAT-PMP/PCP) is off on many routers,
   especially provider-supplied ones, and some cannot be changed (rented homes, locked
   boxes).
5. **Exposure:** an open port is probed by bots within minutes, so every user's Pi carries
   the security burden of facing the internet.

A removes problems 1–4 and keeps the Pi closed to the internet. With A in place, B can be
added where it works, and A also solves B's address problem (see below).

## A. Sync through the user's cloud drive

### What is synced

pvsapp's database has three layers; only the small ones leave the site:

| Layer | Size | Synced |
|---|---|---|
| Totals: `energy_daily`, `energy_monthly`, `energy_yearly`, `monthly_history` (SunStrong export), per-panel daily energy | a few hundred KB for many years | yes: in full once, then only changes |
| "Right now": solar, home, grid, panels reporting, PVS status | < 1 KB | yes, every minute |
| Recent detail: per-minute power for the last 7 days | ~200 KB compressed | yes, rolling |
| Raw readings: per-second live data, 5-minute panel reports | millions of rows | no (direct path only) |

The phone keeps its own copy, so history is available even when the Pi is off; it shows
"last update: …" when data is stale.

### Files

In the provider's per-app folder (the app can see nothing else in the drive):

* `snapshot.bin`: the "right now" data and recent per-minute power; overwritten every
  minute.
* `totals-<period>.bin`: totals, split by year so a change rewrites only one small file.
* `site.bin`: site description (name, panel layout, version), the current direct address
  for path B, and the TLS certificate fingerprint.

All files are encrypted (see [Security](#security)).

### Providers and permissions

| Provider | Scope / folder | Notes |
|---|---|---|
| Google Drive | `drive.file` (only files the app created) | Non-sensitive scope: no Google security review needed to publish. Both the Pi and the phone must use the same OAuth client (project) to see the same files. |
| OneDrive | Microsoft Graph `Files.ReadWrite.AppFolder` | Dedicated app folder `Apps/<app name>`. |
| Dropbox | App folder access | Dedicated app folder. |
| iCloud | **not possible** | Apple offers no API for a Raspberry Pi; iPhone users choose one of the others (their apps work on iPhone). |

**Sign-in on the Pi** (no browser): the OAuth *device code* flow. pvsapp shows "Go to
microsoft.com/devicelogin and enter ABCD-1234"; the user does that on any device, once.
pvsapp stores the refresh token next to `pvsapp.ini` (never in the synced files).

**Rate:** one upload per minute is ~1,440 requests a day, far inside the free quotas of all
three providers.

## B. Direct connection

* **Opening a port:** pvsapp asks the router with UPnP-IGD, NAT-PMP or PCP (IPv4 port
  mapping, or an IPv6 firewall pinhole). If none works, B is simply unavailable.
* **Reachability test at setup:** pvsapp tells the user plainly whether remote direct access
  works on their connection (for example "Your internet provider doesn't allow incoming
  connections (CGNAT); the app will use your cloud drive"). Detecting CGNAT needs the public
  address as seen from the internet; options that avoid a third-party "what is my IP"
  service: the router's own report (UPnP `GetExternalIPAddress`; an address in
  100.64.0.0/10 or a private range means CGNAT), or the phone reporting the address it sees
  during pairing.
* **Finding the site after the address changes:** the Pi writes its current address into
  `site.bin` (path A). The phone reads it and connects; no dynamic DNS service.
* **Encryption:** HTTPS with a self-signed certificate generated on the Pi. Its fingerprint
  is pinned at pairing (QR code), so no certificate authority or domain name is needed.
* **Authentication:** every request is signed with a key from pairing; the dashboard API
  that serves the LAN today gets this as a requirement when reachable from the internet.
* **Hardening** (the port faces the internet): only the API is exposed (no SSH, no other
  services), rate limiting, automatic security updates on the Pi.

## Pairing

At home, once per phone. pvsapp shows a **QR code** (in its window, on the dashboard, or on
the Pi's screen) containing:

* the site ID,
* the encryption key for path A (32 random bytes),
* the signing key for path B,
* the TLS certificate fingerprint,
* the local address for use on the home network.

The phone app scans it, then the user signs in to the same cloud account. Nothing secret is
ever typed or sent through the cloud provider.

Each paired phone gets its own keys, so a lost phone can be removed in pvsapp without
re-pairing the others (path A: re-encrypt with a new data key, distributed to the remaining
phones through their own key).

## Security

* **Path A:** files are encrypted on the Pi with an authenticated cipher (XChaCha20-Poly1305
  or AES-256-GCM, random nonce per file) under a data key that only paired phones have. The
  cloud provider stores ciphertext; tampering is detected.
* **Path B:** TLS with a pinned certificate, plus signed requests; an unpaired client gets
  no response at all.
* **No new attack surface by default:** path A uses only outgoing connections from the Pi.
  Path B opens a port only if the user enables remote direct access and the test succeeds.

## The phone app

| | Web app (PWA) | Native app (Flutter or React Native) |
|---|---|---|
| Distribution | none (open a link, add to home screen) | app stores; Apple charges a yearly developer fee |
| Cloud sign-in, decryption, QR scan | possible (WebCrypto, camera API) | yes |
| Pinned self-signed TLS (path B) | **not possible** in a browser | yes |
| Push notifications, home-screen widget | limited | yes |

Path B's pinned certificate needs a native app, so the full design means a native app. A
PWA could ship path A alone first, reusing the dashboard's charts.

## Rejected options

| Option | Why not |
|---|---|
| Tor onion service | Meets every technical requirement (works behind CGNAT, free, no accounts, end-to-end encrypted), but many users associate Tor with illegal activity. |
| A relay server run by the project | Costs money and maintenance; the service stops if the project does. |
| Tunnel services (Cloudflare Tunnel, ngrok) | An outside company and account; stable addresses need more setup; exposes the dashboard publicly. |
| Peer-to-peer networks (libp2p, BitTorrent DHT) | Still depend on volunteer relays when direct connections fail; complex and less reliable. |
| Email as transport | Slow, awkward to set up (app passwords, OAuth), poor fit for live data. |
| VPN apps (Tailscale, ZeroTier, WireGuard) | A second app and account for the user; the goal is one app. |

## Open questions

* Does the reference site sit behind CGNAT? Check later by comparing the router's external
  address with the public one (see the reachability test above).
* Which cloud providers to support first (Google Drive and OneDrive cover most users).
* Native framework choice, and whether to publish in the stores or distribute privately.
* Sync format details: binary vs. compressed JSON, file split by year vs. by month.

## Order of work

1. Raspberry Pi port ([PORTING.md](PORTING.md)): pvsapp running always-on at the site.
2. Local network access with QR pairing (the dashboard on the phone at home).
3. Path A: device-code sign-in on the Pi, encrypted sync, a minimal phone app that reads it.
4. Path B: port mapping, reachability test, pinned TLS, signed requests.
5. Push notifications (for example "a panel stopped reporting") and a home-screen widget.
