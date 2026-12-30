# Solar: the Android app

A phone app for pvsapp, which can also show the live values [straight from the PVS](#without-pvsapp),
without pvsapp. It shows what matters at a glance: how much the panels are producing
right now, whether anything is wrong, how today compares with yesterday, and the history. It
draws its own screens for a phone instead of showing the web dashboard.

Status: **version 0.9.0.** Works on the home network, and away from home once the phone is
paired with the collector (WireGuard built into pvsapp and into this app; no separate VPN app):
see [Away from home](#away-from-home). Two [home-screen widgets](#home-screen-widgets) show
solar power at a glance, and the app can [notify](#notifications) about problems. One phone can
follow [several places](#several-places), such as your home and a relative's.

| Now | History | One day | Panels |
|---|---|---|---|
| ![Now](docs/screenshots/now.png) | ![History](docs/screenshots/history.png) | ![One day](docs/screenshots/day.png) | ![Panels](docs/screenshots/panels.png) |

| First start | Night mode | Night mode | Icon |
|---|---|---|---|
| ![Setup](docs/screenshots/setup.png) | ![Now, night](docs/screenshots/now-dark.png) | ![One day, night](docs/screenshots/day-night.png) | ![Icon](docs/screenshots/icon.png) |

*A made-up site (16 panels, one silent), not a real installation: see [Screenshots](#screenshots).*

## What it shows

**Now** (opens here), from top to bottom:

* **Alerts**, only when something needs attention: the collector can't reach the PVS, panels not
  reporting, or no production at a time of day when there was some yesterday. They come from
  pvsapp (`alerts` in the API), so every app and version shows the same ones.
* **Solar right now** in large type, how much of the system's capacity that is, and one plain
  sentence about where the power goes ("Solar covers everything your home uses and sends 2.4 kW
  to the grid").
* **Home** and **grid** (sending or buying) right now.
* **Today:** energy produced and used, compared with yesterday *up to the same time of day*, and
  a chart of today's production and home use with yesterday's production as a dashed line.
  Hold a finger on the chart and slide it to read the values at any time of the day.
* **Panels:** how many are reporting, one dot per panel. Tap for the Panels tab.
* **Solar produced this month, this year and since install**, each with its unit (kWh, or MWh
  from 10,000 kWh up).
* **What your solar is worth** in dollars, once an [electricity price](#what-your-solar-is-worth)
  is set.

**History:** days, months or every year as bars (solar) with a blue mark for home use. It opens
on the latest 30 days or 24 months. Tap the dates to pick the **first** and the **last** day (up
to 366 days) or month to show; **‹ ›** step back and forward by the length shown. The range stays
while you look at a day or another tab. Tap a bar, or hold and slide over the bars, for their
numbers; the list below gives every period, with the best one marked. Months combine SunStrong's
export with pvsapp's own readings, the same way the dashboard does. Days the collector wasn't
running stay empty.

**One day** (tap a day in the list, or *Each panel on this day* under a selected bar): the
day's totals and curve, then every panel: its power through the day as one line per panel, the
roof map coloured by that day's energy, and the panels ranked.

* **Another day:** slide the page sideways for the next or previous day with data.
* **Pick out a panel:** tap a line, a panel on the roof or in the list. Its line turns bold, its
  energy and peak are shown, and it stays picked from day to day.
* **Read a curve:** hold a finger on it (half as long as the phone's usual touch and hold) and
  slide. *Each panel* reads the picked panel, or the line closest to the finger when none is.
* **Days added from hourly files** ([Adding history](../docs/APP.md#adding-history)) are drawn
  too, with straight lines from hour to hour.

Needs pvsapp with `/api/mobile/day` (December 2026 or later).

**Panels:** the roof map from `panel_layout` (see [docs/PANEL_LAYOUT.md](../docs/PANEL_LAYOUT.md)),
each panel coloured by today's energy, silent panels outlined in red. Tap a panel for its
details. Below: every panel ranked by today's energy, with its share of the middle panel's (a
panel well below the others is flagged). On a roof with panels facing different ways (pvsapp
0.4.9), each panel is compared with its own face, and the roof colours go by each face's best
panel ([Roof faces](../docs/APP.md#roof-faces-panel_groups)).

The top bar shows whether the data is live (refreshed every 10 seconds) or, when the collector
can't be reached, how old the data on screen is. Pull down to refresh.

**Settings** (the gear): the collector (or [the PVS itself](#without-pvsapp)), and **Appearance**: *Auto* follows the phone's dark
mode, *Day* and *Night* stay as chosen. The choice is saved on the phone, so the app opens the
same way next time.

**Only what the PVS measures:** some systems lack a meter, and then the app leaves parts out.
See [When your PVS doesn't measure everything](#when-your-pvs-doesnt-measure-everything).

## Without pvsapp

No computer running pvsapp? On the home Wi‑Fi the app can read the **PVS itself** and show what is
happening right now.

| Now | Panels | History |
|---|---|---|
| <img src="docs/screenshots/pvs-now.png" width="260"> | <img src="docs/screenshots/pvs-panels.png" width="260"> | <img src="docs/screenshots/pvs-history.png" width="260"> |

To set it up: on the first screen (or in *Settings*), under **Read the PVS directly**, tap
**Find my PVS** and then **Use**, or type the PVS's IP address. There is no password to type:
the PVS's local login comes from its serial number, which the app asks it for.

| | With pvsapp | PVS only |
|---|---|---|
| Solar, home use and grid right now | yes | yes, about every 5 seconds |
| Solar produced since install | yes | yes |
| Today, yesterday, History, money | yes | no |
| Each panel | energy today, history, roof map | power at its last report (every 5 to 10 minutes) and energy since install |
| Panel that stopped working | shown, with an alert | not shown: the PVS leaves it out of its list |
| [Widgets](#home-screen-widgets) | the day, with the curve | solar and home use right now |
| Alerts, notifications | yes | no |
| Away from home | yes, once paired | no: only on the home Wi‑Fi |

The PVS is read while the app is on screen and, with a widget on the home screen, for the widget's
update. Nothing is saved but the one reading the widget shows, replaced each time. For history,
install [pvsapp](../README.md) on a computer that stays on.

**pvsapp comes first.** The app reads the PVS only when there is a reason to:

| This place has | The app reads |
|---|---|
| only the PVS | the PVS. When a pvsapp that collects from the same PVS (checked by serial number) shows up on the Wi‑Fi, the app switches to it and stays with it |
| the PVS, then a pvsapp | pvsapp. If it stops answering, the PVS fills in, the status line says so, and pvsapp is tried again every minute |
| a pvsapp paired for [Away from home](#away-from-home) | pvsapp only. The PVS is never contacted by itself |
| a pvsapp (set up, or seen on the Wi‑Fi), but you chose the PVS yourself | the PVS only, until you tap **Use pvsapp again** or connect to a pvsapp in *Settings*. The widgets follow; notifications keep using pvsapp |

* **Fixed address:** reserve the PVS's address in the router (DHCP reservation). If it changes, use
  **Find my PVS** again.
* **At another place** a different PVS may have the same address: the app compares the serial
  number before logging in, and says so if it isn't yours.
* **Certificate:** the PVS signs its own, so the app can't check it. That applies only to this
  connection.

## When your PVS doesn't measure everything

A PVS has two meters: one for **solar production** and one for **home use** (consumption). Each
needs current clamps fitted by the installer; a meter without them reads 0 forever. And a
system with one central inverter instead of microinverters has no per-panel data. pvsapp
notices this by itself (`sources` in the API) and the app shows only what is known:

| What's missing | Now | History and One day | Widgets |
|---|---|---|---|
| **Home-use meter** | No *Home is using* and *Grid* tiles; *Today* shows only what was produced; the curve has no home line | Solar bars only, no *Home used* | *Solar today* shows no home use (when solar comes from the panels, "All panels added up" in its place); after sunset they keep the day look, since there is no home use to show |
| **Solar meter** | Solar is every panel's report added up: just as accurate, but updated every few minutes instead of every second. With the home-use meter working, home use is the panels plus the grid | The same, from the panels | The same, from the panels |
| **Per-panel data** | No *Panels* card and no panel alert | No panel sections in *One day* | Unchanged |

Nothing is lost: the collector keeps reading and saving both meters, and if clamps are fitted
later it switches back by itself, within a minute.

**Show everything** (Settings) shows every part anyway, with "not measured" where there is no
value. It changes the setting **on the collector**, so the dashboard, the Windows window, the
widgets and every other phone follow at once, and it stays after the collector restarts. The
same setting is `show_everything` in `pvsapp.ini` and the Windows app's *Settings › Dashboard*;
whichever was changed last counts.

* Only a phone **paired for [away from home](#away-from-home)** can switch it. The app signs
  the request with the key it shares with the collector since pairing (the key never travels),
  so nobody else on the network can change it, and a request can't be sent again later. It
  works at home and over the internet.
* Not paired: the switch is greyed out and says so. A collector older than 0.4.6, or with away
  from home turned off, can't take it from the phone: then use `pvsapp.ini` or the Windows
  Settings.
* When your PVS measures everything, the switch is there but changes nothing you see (the app
  says so).

## What your solar is worth

With an electricity price, **Now** gets a card with what your solar is worth today, this month
and this year, and **History** shows it for the day, month or year you pick. With a price list on
the collector, both also show the month's estimated bill.

<img src="docs/screenshots/price.png" width="260" alt="The money card and the electricity price in Settings">

*Settings › Electricity price*: no money (the default), the U.S. average, your own price per kWh,
or the price list, when the collector has one. The list itself is written on the dashboard
(*History › Prices…*, with its password) or the collector (Windows: *Settings › Electricity*;
otherwise a file), because it has more to it. Each charge of a bill is on the dashboard too: see
[docs/APP.md](../docs/APP.md#electricity-price-electricity_price). Like Show everything, the price is
kept **on the collector**, so the dashboard and other phones follow, and only a phone paired for
[away from home](#away-from-home) can change it. A collector older than pvsapp 0.4.10
shows no money, and Settings says so.

## Home-screen widgets

| Day | Night |
|---|---|
| <img src="docs/screenshots/widget-small.png" width="255" alt="Solar now widget, day"> | <img src="docs/screenshots/widget-small-night.png" width="255" alt="Solar now widget, night"> |
| <img src="docs/screenshots/widget-curve.png" width="375" alt="Solar today widget, day"> | <img src="docs/screenshots/widget-curve-night.png" width="375" alt="Solar today widget, night"> |

*The same made-up site as the screenshots above, at 1:30 PM. The orange dot is the silent panel.*

**After sunset** the widgets switch to a night look (a moon in the corner), since there is no
solar to show:

| Day | Night |
|---|---|
| <img src="docs/screenshots/widget-small-nosun.png" width="255" alt="Solar now widget after sunset, day"> | <img src="docs/screenshots/widget-small-nosun-night.png" width="255" alt="Solar now widget after sunset, night"> |
| <img src="docs/screenshots/widget-curve-nosun.png" width="375" alt="Solar today widget after sunset, day"> | <img src="docs/screenshots/widget-curve-nosun-night.png" width="375" alt="Solar today widget after sunset, night"> |

*The same site at 9:40 PM.*

To add one: touch and hold an empty spot on the home screen, tap **Widgets**, find **Solar**,
and drag the widget onto the screen. Both can be resized.

* **Solar now** (2x1): solar power right now in large type, the energy produced today, the time
  of the data, and a **⟳** button.
* **Solar today** (3x2): solar power now and the energy produced today; today's curve (solar as
  an amber area, home use as a blue line, yesterday's solar dashed for comparison); home use
  now; the time of the data and **⟳**.

**Reading the PVS without pvsapp** ([how](#without-pvsapp)), both widgets show solar and home use
right now, and nothing else: the PVS has no energy per day and no curve. They change when you
switch between the PVS and pvsapp in *Settings*, and away from home they say *Can't reach*.

| Day | Night mode |
|---|---|
| <img src="docs/screenshots/widget-small-pvs.png" width="255" alt="Solar now widget without pvsapp, day"> | <img src="docs/screenshots/widget-small-pvs-night.png" width="255" alt="Solar now widget without pvsapp, night"> |
| <img src="docs/screenshots/widget-curve-pvs.png" width="375" alt="Solar today widget without pvsapp, day"> | <img src="docs/screenshots/widget-curve-pvs-night.png" width="375" alt="Solar today widget without pvsapp, night"> |

**Day and night:** the widgets use the collector's own rule for daylight: the sun is up while
the panels report (some panel reported in the last hour) or solar is producing. After sunset
they show home use right now (at night the home's power all comes from the grid, so it isn't
shown twice) and the last 24 hours: solar produced, home used, and **Net** to grid, signed as on
the dashboard: **+** (in solar's colour) = more made than used, so more sent out than bought;
**−** (in the home's colour) = more used than made. It is net, so less than what was actually
sent out. 24 hours rather than "today", so
the numbers don't drop to zero at midnight. With the first panel report in the morning the
widgets go back to power and the curve. A collector older than 0.4.1 doesn't send the rule,
and the widgets then keep the day look.

**Updating:** every 15 minutes while a widget is on the home screen. Android may wait longer
when the phone is idle or the battery is low, so the time next to ⟳ always says when the data
is from. Tap **⟳** to update right away ("Updating…" shows meanwhile). Tap anywhere else to
open the app. Leaving the app also refreshes the widgets with what it last showed.

**At home and away:** each update first asks the collector on the home network. Away from home,
with remote access set up, it opens the tunnel for that one request and closes it again, so
nothing stays connected between updates. Android's VPN isn't used (no key icon, no effect on
other apps). An update moves about 3 KB at home and about 10 KB over the internet: well under
1 MB a day.

**What the colours mean:** a red or orange dot next to the power appears when the app has an
alert (panels not reporting, the collector can't read the PVS). The time turns orange with
*Can't reach* when the last update failed; the numbers are then the last ones received. The
widgets follow **Appearance** in Settings.

## Notifications

Off until turned on: **Settings › Notifications**. The phone then tells you when something goes
wrong: the collector can't read the PVS, panels stop reporting, or there is no production
during the day (the same alerts as at the top of the app). On Android 13 and later, Android asks
once whether the app may show notifications.

* It checks about every 15 minutes, with the widgets' update (Android may wait longer when the
  phone is idle), on the home Wi‑Fi or, with [Away from home](#away-from-home), over the internet.
  No push service, account or Google service is used.
* Only a **new** problem notifies: one that is still there at the next check doesn't notify again,
  nor one you already saw in the app. One that goes away and comes back does.
* Tapping the notification opens the app. Android's own settings for the app can make them
  silent or turn them off (channel *Problems with the solar system*).

## Install

The app is a free download from this project's GitHub page, not from an app store: you
download it and install it yourself; it takes about two minutes. Needs Android 8.0 or later. [Away from home](#away-from-home)
also needs a 64-bit phone (almost every phone from 2017 on); on an older one the rest of the app
works.

1. **On your phone**, open this link in the browser (Chrome, for example):
   **[solar.apk](https://github.com/pedrofilipini/pvs-c/releases/latest/download/solar.apk)**
   (about 18 MB).
   If the browser says the file *may be harmful*, tap **Download anyway**.
2. **Open the downloaded file:** tap **Open** in the message at the bottom of the screen, or find
   `solar.apk` in your notifications or in the **Files** app, under *Downloads*.
3. **Allow the install, the first time only:** Android says that for your security your phone
   isn't allowed to install unknown apps from this source. Tap **Settings**, turn on **Allow
   from this source**, then go back.
4. Tap **Install**. If Google Play Protect warns about an unknown app, tap **More details**,
   then **Install anyway**. This is normal for an app that isn't from the Play Store.
5. Tap **Open**. On the home Wi‑Fi the app finds pvsapp by itself and lists it under **On
   your network**: tap **Connect**. Or scan the QR code on the dashboard's System tab with the
   phone's camera and tap *Open in the Solar app*, or type the address (for example
   `192.168.1.20:8080`; `:8080` is added if you leave it out). See
   [docs/APP.md](../docs/APP.md#phone-app). No pvsapp? Tap **Find my PVS** further down that
   screen instead: [Without pvsapp](#without-pvsapp).

   **If the phone doesn't connect, pair it with the QR code:** on the dashboard, *System › Away
   from home › **Add a phone***, scan the code with the phone's camera and tap **Set up in the
   Solar app**. The code carries the collector's address, so the app connects straight away, and
   it pairs the phone too: the app then also works away from home. See
   [below](#the-app-doesnt-find-pvsapp-but-the-qr-code-works).

**Prefer not to install a downloaded app?** [Build it yourself](#build) from the source code.

**For others in your home:** put `solar.apk` in pvsapp's `web` folder; the page that the
dashboard's QR code opens then offers it for download too.

**Updating:** download and install the new `solar.apk` the same way; your settings stay.
The app installs as `org.pvsc.solar`. If you built and installed the app yourself before, Android
refuses the download as an update ("App not installed" or "conflicts with an existing package"):
uninstall the old one first, then set it up again. Version 0.1.0 had another id: uninstall that
one first too.

The phone must be able to reach pvsapp: on the same Wi-Fi, with `http_bind = 0.0.0.0` in
`pvsapp.ini` (the Linux and macOS default; on Windows tick *Let phones and other computers on my
network open the dashboard* in Settings).

**Give the computer running pvsapp, and the PVS, a fixed address** in your router (a "DHCP
reservation"). Otherwise the router may hand out a new address after a restart and the app (and
pvsapp) can't find them anymore.

### The app doesn't find pvsapp, but the QR code works

Opened on its own, the app has to *search* the Wi‑Fi for pvsapp: for 10 seconds it asks the
network who offers pvsapp (the same kind of broadcast printers and TVs use to be found, called
mDNS), and only a collector that answers is listed under **On your network**. The QR code on
the dashboard's System tab skips the search: it carries the collector's exact address, so the
app connects straight away. So when **the search finds nothing but the QR code connects at
once**, pvsapp, the Wi‑Fi and the computer's firewall all work, and what fails is only the
search:

* **The router doesn't pass the broadcasts between devices.** Common with mesh Wi‑Fi systems,
  guest networks, the 2.4 GHz and 5 GHz bands treated as separate networks, and settings called
  *client isolation* or *AP isolation*.
* On Windows, **pvsapp isn't allowed in for UDP**: click **Allow through Windows Firewall** in
  pvsapp's Settings.

**What to do: pair the phone with the QR code.** On the dashboard, open *System › Away from
home*, click **Add a phone**, scan the code with the phone's camera and tap **Set up in the Solar
app**, then confirm in the app. It connects at once, and the phone is paired as well, so the app
also works away from home and can use the Show everything switch and set the electricity price. (Away from home must be on
in pvsapp, see [Away from home](#away-from-home). Without it, the QR code at the top of the
System tab connects the phone without pairing it; typing the address works too.)

Nothing else has to be fixed: once connected, the app keeps the address and doesn't search
again, as long as the computer's address stays the same (a fixed address, see above). [pvs-diag](../docs/TROUBLESHOOTING.md#pvs-diag-the-connection-test),
run on the computer with pvsapp, checks that pvsapp answers the search.

Pairing isn't what makes the connection work (at home the app connects to an unpaired pvsapp
as well): the address in the code is. Pairing adds away from home and the
[Show everything](#when-your-pvs-doesnt-measure-everything) switch and the
[electricity price](#what-your-solar-is-worth).

The app needs **pvsapp with `/api/mobile/summary`** (December 2026 or later). With an older pvsapp
it says so. Telling places apart (see [Several places](#several-places)) needs pvsapp from 7 December 2026 or later (release 0.3.0 as
updated that day) with Away from home on; with an older one the app takes whichever pvsapp answers at the address. The dashboard knows a phone used only at
home is still in use from pvsapp 0.4.0 on.

## Away from home

1. Turn on Away from home in pvsapp: on Windows in **Settings › Away from home** (see
   [windows/README.md](../windows/README.md#see-your-data-on-the-phone-away-from-home)); on
   Linux and macOS with `remote_access = 1` in `pvsapp.ini` (see
   [linux/README.md](../linux/README.md#your-data-on-the-phone)). The router must let UDP port
   51820 in: pvsapp asks it to (UPnP, PCP or NAT-PMP), or forward it by hand. If the home has
   public IPv6, phones whose mobile network has IPv6 connect over it, without a forward. Your pvsapp must have been built
   with Go; the Windows download and the Raspberry Pi steps in the Linux README include it.
   Details: [docs/APP.md](../docs/APP.md#remote-access).
2. With the phone on the home Wi‑Fi: dashboard › *System* › *Away from home* › **Add a phone**,
   scan the QR code with the phone's camera, tap **Set up in the Solar app**, confirm in the app.
   If the dashboard asks for a password, it's the dashboard password set on the collector
   ([how to set one](../docs/PASSWORD.md): worth it if guests use your Wi‑Fi).
3. That's all. Whenever the home address doesn't answer, the app goes through the tunnel; the
   status line then says *Live via internet*. While away it tries the home address again about
   once a minute, so it switches back by itself.

The phone makes its own key, which never leaves it (the app is excluded from backups). The
tunnel runs only while the app is on screen, and for a few seconds during a
[widget](#home-screen-widgets) update; it reaches the dashboard read-only (the only changes a
paired phone can make are [Show everything](#when-your-pvs-doesnt-measure-everything) and the
[electricity price](#what-your-solar-is-worth)). Settings shows
whether it is set up and can stop it; remove the phone on the dashboard too.

**Each place pairs on its own** (see [Several places](#several-places)). If Away from home is
turned off on the collector, the status line says *Away from home won't work: see Settings*,
and Settings explains what to do.

**When it can't connect:**

* *This phone has no internet connection*: the phone itself is offline (Wi‑Fi off and no mobile
  data, no signal). The 4G icon can show while mobile data is actually down; turning mobile data
  off and on, or airplane mode on and off, gets a new connection.
* **Mobile data without IPv4.** Some carriers (T-Mobile and its MVNOs) sometimes give the phone
  a connection with only IPv6: the browser still works, but a home with only an IPv4 address
  can't be reached directly. The app then goes through the carrier's NAT64 (the prefix Android
  reports, else the well-known `64:ff9b::/96`), so it keeps working.
* The app writes what the tunnel does to the phone's log: `adb logcat -s SolarTunnel GoLog`
  shows each start, the phone's network (IPv4, IPv6, NAT64), handshakes and errors.

| Settings, paired |
|---|
| <img src="docs/screenshots/settings-remote.png" width="260"> |

## Several places

One phone can follow more than one collector: your home, a relative's, a holiday house. The
name at the top of the app ("Home") is the place shown; tap it to switch, to **Add a place**,
or to **Rename** or **Remove** the place shown. Each place keeps its own collector address,
its own pairing for away from home and its own saved data; switching shows that place's last
data at once and then refreshes. The [widgets](#home-screen-widgets) and
[notifications](#notifications) follow the place shown in the app.

To add one: **Add a place**, give it a name, then connect to its collector (on that place's
Wi‑Fi, or with its dashboard's code). Pairing for away from home works as in
[Away from home](#away-from-home); the pairing dialog asks for the place's name, and a code
from a collector no place uses yet adds a new place by itself. An app from before 0.6.0 keeps
its collector as the place "Home".

**Being at another place.** Most home networks use the same addresses (192.168.1.x and so on),
so at your relative's house, the address of your own collector may belong to some other device
there, even to their pvsapp. Before using a place's address, the app asks the pvsapp that
answers for its key (`server_public_key` in `/api/mobile/endpoints`); if it isn't the collector
the place is paired with, the app goes through the tunnel instead, as if away from home. This
needs the place to be paired and Away from home on at both collectors (a pvsapp with it off
doesn't say its key).

| The place menu |
|---|
| <img src="docs/screenshots/places.png" width="260"> |

## How it works

* **One request for the Now screen:** `GET /api/mobile/summary` (live power, energy for today,
  yesterday, this month and year, today's and yesterday's curves, every panel and the alerts,
  ~8 KB). History uses `GET /api/energy/monthly`, and an open day `GET /api/mobile/day`, also
  for the days next to it, so they are there when you slide. All are described in
  [docs/APP.md](../docs/APP.md#json-api).
* **Only while open:** it refreshes every 10 seconds (5 when reading the PVS itself) while the app is on screen and stops when
  it isn't. Nothing runs in the background.
* **Last data kept:** the last answers are stored on the phone, so the app opens with data even
  when the collector can't be reached, marked with its age. Values read from the PVS itself are
  not stored, except the one reading a widget shows.
* **Without pvsapp** (`data/Pvs.kt`): the PVS's local HTTPS interface, as described in
  [docs/PROTOCOL.md](../docs/PROTOCOL.md): the serial number, a login, then `/sys/livedata` over one
  connection that is kept open; the meters and panels once a minute.
* **No accounts, no analytics, no outside servers:** the app talks only to your pvsapp, at home
  or through the WireGuard tunnel to it, or to your PVS. Its only permission is Internet access.
* **Compatibility:** the summary carries `"api": 1`. pvsapp raises it only for changes an older
  app can't handle; the app tells the user to update when it sees a higher number.

## Build

Needs a JDK 17 or later (21 recommended) and the Android SDK (platform 36). Android Studio has
both; without it, the command-line tools are enough:

1. JDK: for example Eclipse Temurin 21 (`winget install EclipseAdoptium.Temurin.21.JDK` on
   Windows). Set `JAVA_HOME` to it.
2. Android SDK: unpack Google's *command-line tools* into `<sdk>/cmdline-tools/latest`, then
   `sdkmanager --sdk_root=<sdk> "platform-tools" "platforms;android-36" "build-tools;36.0.0"`
   (it asks you to accept the Android SDK license).
3. Tell the build where the SDK is: a file `android/local.properties` with
   `sdk.dir=C\:/Android/sdk` (your path; this file is not committed).

Then, in this folder:

```
gradlew assembleDebug          (Windows)      ./gradlew assembleDebug     (Linux, macOS)
```

The APK is `app/build/outputs/apk/debug/app-debug.apk`. Install it on a phone connected by USB
(with USB debugging on) with `adb install -r app/build/outputs/apk/debug/app-debug.apk`.

The first build downloads Gradle and the libraries (a few hundred MB, cached afterwards).

**Release build** (what the download is): `gradlew assembleRelease -PsolarSigning=<file>`, where
`<file>` is a properties file with `storeFile`, `storePassword`, `keyAlias` and `keyPassword` for
your signing key (never commit the key). The APK is
`app/build/outputs/apk/release/app-release.apk`. Without `-PsolarSigning` the release APK is
unsigned and can't be installed. A phone accepts an update only if it is signed with the same
key as the installed app.

### Tests

```
gradlew testDebugUnitTest
```

Runs on the PC, no phone needed: parses pvsapp answers for a made-up site (`Fixtures.kt`: the same format as
`/api/mobile/summary` and `/api/energy/monthly`, no real data) and checks address handling, and
draws every screen once. `InteractionTest.kt` runs the whole app against a stand-in pvsapp on the
PC, with the same made-up site: picking days and months, sliding between days, holding a curve.
`DirectPvsTest.kt` does the same with a stand-in PVS (`FakePvs.kt`) and no pvsapp.

### Screenshots

```
gradlew testDebugUnitTest --tests "*ScreenshotTest*" -Droborazzi.test.record=true --rerun
```

Redraws `docs/screenshots/*.png` from the made-up site in `app/src/test/.../data/Fixtures.kt` with
Robolectric and Roborazzi, without a phone. Keep real data out of the tests and screenshots: if
the API changes, change `Fixtures.kt` to match rather than pasting answers from your own pvsapp.

```
gradlew testDebugUnitTest --tests "*WidgetPreviewTest*" -Droborazzi.test.record=true --rerun
```

Redraws both widgets from the same made-up site, day and night: the pictures above
(`docs/screenshots/widget-*.png`) and the previews Android shows in the widget picker
(`app/src/main/res/drawable-nodpi/` and `drawable-night-nodpi/`). Run it after changing the
widgets' look.

## Files

```
android/
  app/build.gradle.kts           app id, versions, dependencies
  app/src/main/
    AndroidManifest.xml
    java/org/pvsc/solar/
      MainActivity.kt            tabs, top bar with the live status, pull to refresh, pvsc://connect links
      MainViewModel.kt           address, refresh every 10 s while open, data and settings kept on the phone, places
      data/Models.kt             the API's data and how it's read (summary, history, one day)
      data/Client.kt             HTTP GET to pvsapp; turns what the user typed into an address
      data/Discovery.kt          finds pvsapp on the network (Android's NsdManager, _pvsapp._tcp)
      data/Pvs.kt                reads the PVS itself, without pvsapp; which of the two is used; finding a PVS
      data/Remote.kt             remote access: the pairing kept on the phone, starting the tunnel
      data/Profiles.kt           several places: each one's address, pairing and saved data, one active
      data/HomeLink.kt           the one tunnel per app, shared by the screens and the widgets
      data/Online.kt             is the phone online; its network (IPv4, IPv6, NAT64) for the tunnel
      widget/Widgets.kt          widget updates: every 15 minutes (WorkManager) and the ⟳ button
      widget/RefreshWorker.kt    one widget update: home first, then the tunnel (or the PVS itself); saves it
      widget/WidgetUi.kt         the two widgets (Jetpack Glance) and the curve image
      ui/NowScreen.kt            Now tab
      ui/HistoryScreen.kt        History tab, with the range picker
      ui/DayScreen.kt            one day: curve, each panel's power, roof, ranking; a page per day to slide through
      ui/PanelsScreen.kt         Panels tab (roof map, ranking, panel details)
      ui/Roof.kt                 the roof map, shared by the Panels tab and the day screen
      ui/SetupScreen.kt          first start and Settings: the collector, appearance
      ui/PvsScreens.kt           without pvsapp: its part of Settings, the message on History
      ui/Places.kt               the place name at the top and its menu (switch, add, rename, remove)
      ui/Charts.kt               day curve, panel curves, history bars, reading them by touch (drawn directly, no chart library)
      ui/Format.kt               numbers, dates, the plain-language sentences
      ui/Theme.kt                colours (amber = solar, blue = home, green = sent, violet = bought)
    res/                         icon (pvsapp's sunrise), theme, network security config,
                                 widget definitions (xml/widget_*.xml), backgrounds, and the
                                 widget-picker previews (drawable-nodpi, drawable-night-nodpi)
  app/libs/solar-remote.aar      the WireGuard tunnel (Go, built from ../remote/mobile, see ../remote/README.md)
  app/src/test/                  unit, interaction and screenshot tests, made-up test data (Fixtures.kt)
  docs/screenshots/              images used in this README
```

Versions: Android Gradle Plugin 8.13, Gradle 8.14.3, Kotlin 2.2, Jetpack Compose (BOM 2025.10),
compile and target SDK 36, minimum SDK 26 (Android 8.0). No libraries beyond AndroidX, Compose
and the tunnel library (64-bit ARM and x86 phones; 32-bit-only phones can't use remote access).

## Limits

* **[Without pvsapp](#without-pvsapp)** the values are a few seconds old: the PVS renews the ones the app
  reads about every 5 seconds.
* **Widgets follow the place shown:** a widget can't be set to one place while the app shows
  another, and notifications come only from the place shown.
* **Away from home over IPv6** is built but not yet tried over a real IPv6 connection
  ([details](../docs/REMOTE.md#as-built)).

The app stays a free download from GitHub: no Google Play listing and no iPhone app, since
both stores charge developers to publish.
