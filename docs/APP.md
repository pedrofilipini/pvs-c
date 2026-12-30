# pvsapp: collector and dashboard

> This page documents the **Windows version** (`windows/`). The **minimal Linux version** for a
> remote headless server (`linux/`) and the **minimal macOS version** (`macos/`) have their own
> guides, [linux/README.md](../linux/README.md) and [macos/README.md](../macos/README.md). The
> sections [Dashboard](#dashboard), [JSON API](#json-api) and the database tables apply to all
> versions unchanged; the window, tray, Settings, log file, crash logging and monthly CSV import
> are Windows only.

`pvsapp.exe` is a single program that:

* streams live power (solar, home, grid) from the PVS WebSocket into a SQLite database,
* polls every device the PVS reports (panels, meters, gateway, and battery or transfer switch
  if installed) and stores each new reading,
* reads the PVS's full device list to find microinverters that are registered but silent,
* serves a web dashboard and a JSON API.

It is a drop-in replacement for the Python `pvs_collector.py`: it uses the same database
schema and adds tables of its own, so existing history appears in the dashboard.

## Installation

Before you start: in your router, give the PVS and the computer that will run pvsapp fixed
addresses (a **DHCP reservation**, also called "reserved IP" or "static lease"). pvsapp reaches
the PVS by its IP address; when that changes, pvsapp
[looks for the same PVS on the network](#when-the-pvss-address-changes), but only after
minutes without data, and only once it has connected to it before; phones,
bookmarks and the port forward for [remote access](#remote-access) use the computer's address.

1. [Download the ready-made ZIP](../windows/README.md#download-and-run-easiest) and extract it
   into a folder of your choice, or build with `windows\build.bat` (output in `windows\build\`,
   see [Build it yourself](../windows/README.md#build-it-yourself)).
2. Double-click `pvsapp.exe`. On the first start the **Settings** window opens: click
   **Find automatically** (or type the PVS's IP address), then **Save and restart**.
   The password can usually stay empty. Settings creates `pvsapp.ini` next to the exe.
3. Click **Open dashboard**, or open http://localhost:8080/.

Editing `pvsapp.ini` by hand works as well (copy `pvsapp.ini.example`); both describe the
same settings.

### Window and tray icon

Started by double-click or from a shortcut, pvsapp opens a window and adds an icon to the
notification area (system tray). The window shows, at a glance:

* **Solar right now** in kW, with a plain-language line such as *"Solar covers 63% of what
  your home is using right now"* or *"Can't reach your PVS at … Retrying every minute."*
  The card's colour shows the situation: sunny orange while the panels produce, deep blue
  with a moon at night, slate grey while connecting or when the PVS can't be reached.
* **Produced today** (kWh since local midnight), **Home is using**, **Grid** (*Sending* or
  *Buying*, in kW) and **Panels reporting** (for example *12 of 14*, in amber when some are
  silent).
* Buttons: **Open dashboard**, **Settings**, **View log** (opens the log file) and
  **Stop and exit**.

It refreshes every 2 seconds.

* **Minimize** or **close** the window: it hides to the tray and keeps running.
* **Stop and exit** (in the window) or **Exit** (in the tray menu): stops pvsapp completely.
* **Double-click** the tray icon: the window opens again.
* **Right-click** the tray icon: **Open**, **Open dashboard**, **Settings**, **Exit**.
* Hover over the icon to see the current solar power and today's production.
* The icon turns **grey** while pvsapp is connecting at startup, and when the PVS has sent
  no live data for 30 seconds (for example the PVS is off or the network is down). It
  returns to colour as soon as data arrives. The window shows the same state.
* A shortcut set to *Run: Minimized* starts pvsapp directly in the tray.
* Starting pvsapp again while it runs brings the running window to the front.

Stopping commits pending rows to the database first.

### Settings window

**Settings** (window button or tray menu) edits `pvsapp.ini` without opening the file:

| Tab | Settings |
|---|---|
| **Your PVS** | PVS address, password. **Find automatically** searches this computer's networks for a PVS (see below). **Test connection** logs in and reports the PVS serial (last 5 characters) and how many panels are registered. |
| **Panels** | Number of panels; roof layout, one row of panels per line. Rainy and very cloudy days are drawn in panel health too, but its status goes by sunny days only. **Panel temperature over time**: the hottest each microinverter's heatsink got every day, against the middle panel of its face, with the same allowances as panel health (faces, the same time in earlier years), and a status: OK, Warm (5+ °C warmer than usual), Hot (10+ °C, or 85 °C reached); **Temperature by panel**: every microinverter's heatsink temperature over 24 h, 3 or 7 days, like Power by panel. Click a row in either table to colour its line in the chart. |
| **Dashboard** | Port; *Let phones and other computers on my network open the dashboard* (`http_bind = 0.0.0.0`). |
| **Away from home** | *Let the Solar phone app reach this computer when I'm away from home* (`remote_access`; ticking it also ticks the Dashboard tab's network option, which pairing needs), and whether Windows Firewall lets phones in, with **Allow through Windows Firewall** (see [Windows Firewall](#windows-firewall)). |
| **History** | **Import files…** adds CSV files to the History tab right away (one or several at once; the result says what each added, or why a file couldn't be read). A folder imported at every start (`history_dir`), with **Browse…**. **Changes on the dashboard**: the password (`admin_password`) that adding and removing files, and saving electricity prices, on the dashboard asks for; empty = that is off. See [Adding history](#adding-history). |
| **Electricity** | What your solar is worth in dollars: no money, the U.S. average, one price per kWh, or a price list (`electricity_price`, and the list's file `electricity_prices.txt`; see [Electricity price](#electricity-price-electricity_price)). Mistakes in the list are pointed out before saving. |
| **Advanced** | Database file, log file, login user, poll and save intervals, compaction age. |
| *(bottom of every tab)* | **Start with Windows**: start pvsapp in the tray when you sign in (`start_with_windows`; see [Start with Windows](#start-with-windows)). |

**Save and restart** writes `pvsapp.ini` and restarts pvsapp so the new values take effect
(the restart takes a second; no data is lost). Only the changed lines are rewritten:
comments and settings the window doesn't show (`web_root`) are kept. If the file doesn't
exist yet, it starts from `pvsapp.ini.example`.

**Find automatically** checks each private IPv4 network this computer is on (one /24 per
network adapter, up to four) plus `172.27.153.1` (the PVS's own installer port, for a
computer cabled to it). It looks for devices answering on HTTPS (port 443), asks each one
for a PVS serial number, which needs no login, then logs in to the PVS it finds. It takes
a few seconds and sends nothing to devices that aren't on port 443. If the network is
larger than a /24 and the PVS is outside this computer's /24, type the address instead.

### When the PVS's address changes

Without a DHCP reservation, the router may give the PVS a new address, after a power cut for
example. Every version of pvsapp (Windows, Linux, macOS) then finds it again by itself:

* Once connected, pvsapp remembers the PVS's serial number (in the database, `app_meta`).
* When the PVS hasn't answered for 3 minutes, pvsapp searches the local network the same way
  **Find automatically** does, at most once every 10 minutes.
* It switches only to a PVS with the **same serial number**, never to another PVS on the
  network, and logs `The PVS moved from … to …`. Data and live readings resume within seconds.
* The new address is kept in the database, not written into `pvsapp.ini`: after a restart
  pvsapp starts on it while `host` in `pvsapp.ini` still says the old address
  (`Using the PVS's new address …`). Change `host` yourself and your setting wins again.

On Linux and macOS, `host` can also be left **empty** (the Linux package installs it that way):
pvsapp then searches the local network at the first start, every minute until a PVS answers,
and takes it if it is the only one (`Found the PVS at …`); with more than one, it waits for
`host` to be set and the dashboard lists their addresses. The address found is kept the same
way, so later starts go straight to it. (The Windows version does this with **Find
automatically** in Settings.)

It can't find a PVS outside this computer's /24 network, and it needs one successful
connection first, so a DHCP reservation is still the reliable fix.

pvsapp also opens Settings by itself when:

* there is no `pvsapp.ini` or no PVS address yet (first start): nothing is collected until
  you save;
* the dashboard port is taken by another program: collection continues, and Settings opens
  on the Dashboard tab so you can pick another port.

Started from a terminal (PowerShell, Command Prompt), pvsapp logs to that terminal
instead and stops with **Ctrl+C**. `--console` forces this mode. `--tray` starts it in the tray
without showing the window ([Start with Windows](#start-with-windows) uses it).

To use a configuration file elsewhere, pass its path: `pvsapp.exe D:\solar\pvsapp.ini`.

### Start with Windows

pvsapp collects only while it runs, so it can start by itself when you sign in to Windows,
straight into the tray. It asks once:

* **New install:** when you first click **Save and restart** in Settings, unless you already
  ticked or unticked the box.
* **Updating from a version without this option:** the first time it starts, in a small
  *Start pvsapp automatically when you sign in to Windows?* box.

Your answer is saved in `pvsapp.ini` (`start_with_windows = 1` or `0`) and can be changed at any
time with the **Start with Windows** box at the bottom of Settings.

How it works: pvsapp adds a value named `pvsapp` under
`HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run` (your user only, no admin
rights) that runs `"…\pvsapp.exe" --tray "…\pvsapp.ini"`. `--tray` starts it in the tray
without showing the window. At every start pvsapp updates the value, so moving the
`pvsapp-windows` folder is followed. Turning the option off removes the value. It also appears
in Task Manager's *Startup apps* (as pvsapp), where Windows lets you disable it too; pvsapp
leaves that switch alone.

If you made a shortcut in the Startup folder (`shell:startup`) with an older version, delete
it after turning this on. A second copy started that way would only stop at once, since
pvsapp runs one copy per database.

To remove pvsapp completely, untick **Start with Windows** and save before deleting its folder.
Otherwise Windows keeps a startup entry that points at a missing program and does nothing.

### Notes

* Don't run `pvs_collector.py` against the same database at the same time: both would store
  the same live readings.
* The first start on a large existing database takes up to a minute while indexes are built.

## Configuration

`pvsapp.ini` is a plain `key = value` file, edited by the [Settings window](#settings-window)
or by hand. Lines starting with `#` or `;` are comments; comments must be on their own line.
Relative paths are relative to the folder containing `pvsapp.exe`. Changes made by hand
take effect at the next start.

| Key | Default | Description |
|---|---|---|
| `host` | *(required)* | IP address or hostname of the PVS. |
| `user` | `ssm_owner` | Local API user. |
| `password` | *(derived)* | Last 5 characters of the PVS serial number. If empty, pvsapp reads the serial from the PVS and derives it. |
| `database` | `pvs_data.db` | SQLite database file. Created if missing. |
| `log_file` | `pvsapp.log` | Log file (also printed to the terminal in terminal mode). At 5 MB it is renamed to `pvsapp.log.1`, replacing the previous one, and a new log starts, so the log never takes more than about 10 MB. |
| `http_bind` | `127.0.0.1` | Address the dashboard listens on. `127.0.0.1` = this computer only; `0.0.0.0` = the whole network. Both also listen on the IPv6 equivalent (`::1` / `::`). |
| `http_port` | `8080` | Dashboard port. |
| `web_root` | `web` | Folder with the dashboard files. |
| `expected_panels` | `0` | Number of panels installed. `0` uses the number of microinverters registered in the PVS. |
| `panel_layout` | *(empty)* | Roof map for the dashboard; see below. |
| `poll_interval` | `10` | Seconds between device polls (minimum 2). |
| `commit_interval` | `10` | Seconds between database commits. |
| `history_dir` | *(empty)* | Folder of CSV files with history (energy totals, readings or panel reports), imported at every start and shown on the History tab; see [Adding history](#adding-history). Files can also be added without it (dashboard, or Settings on Windows). |
| `admin_password` | *(empty)* | The dashboard password: asked for to add or remove history files (*History › Add your history*), to save electricity prices (*History › Prices…*) and to add or remove phones (*System › Away from home*). Empty = adding history and saving prices there are off, and anyone who can open the dashboard can add a phone. On Windows, set it in Settings › History › *Changes on the dashboard*. See [PASSWORD.md](PASSWORD.md). |
| `compact_after_days` | `30` | Live data older than this is compacted to the first and last reading of each minute; see [Database size](#database-size). `0` keeps every reading. |
| `start_with_windows` | *(empty)* | `1` = start pvsapp in the tray when you sign in to Windows, `0` = don't; empty = not chosen yet (pvsapp asks once). See [Start with Windows](#start-with-windows). Windows version only. |
| `electricity_price` | `off` | What solar is worth in dollars: `off`, `average`, a price per kWh such as `0.17`, or `list`; see [Electricity price](#electricity-price-electricity_price). |
| `remote_access` | `0` | `1` = Away from home for the phone app; see [Remote access](#remote-access). |
| `remote_port` | `51820` | UDP port for WireGuard (Away from home). |
| `remote_upnp` | `1` | `1` = ask the router to forward `remote_port` (UPnP, else PCP / NAT-PMP) and to let it in over IPv6 (UPnP pinhole); `0` = forward it by hand. |
| `remote_address` | *(empty)* | A fixed public name or address for the home, instead of the one the router reports. |

### Roof map (`panel_layout`)

The full guide, with the layout file format and troubleshooting, is
[PANEL_LAYOUT.md](PANEL_LAYOUT.md). In short:

The dashboard can draw your panels in their physical arrangement. Describe the roof row by
row: rows are separated by `/`, panels within a row by spaces. Each panel is identified by
the last digits of its microinverter serial number, using enough digits to be unique; `-`
marks a position without a panel.

```ini
panel_layout = - 12 34 - / 21 43 65 87 / 18 29 30 47 / 52 63 74 96
```

draws:

```
      [..12] [..34]
[..21] [..43] [..65] [..87]
[..18] [..29] [..30] [..47]
[..52] [..63] [..74] [..96]
```

The serial numbers are listed on the dashboard (Panels, Grid view) and by
`pvs-cli devices`. The panel map in the SunStrong app shows which serial is where. Panels
reported by the PVS but missing from the layout are shown under "Not placed". Without a
layout, the roof view shows the panels in serial order.

Optionally, `panel_layout` can instead be the path of a panel layout file: a `.csv` whose
first line names the columns `serial_number` (or `serial`), `x`, `y` and `rotation` (degrees),
then one line per panel, with x growing to the right and y downwards (the SunStrong app's panel
map has them in this form). The dashboard and the Solar app then draw the roof as it is laid
out, each panel at its place and angle, and pvsapp works out the rows from the positions for the
row and position labels used elsewhere. The file is read when pvsapp starts.

```ini
panel_layout = /var/lib/pvsapp/panels_layout.csv
```

### Roof faces (`panel_groups`)

Panels that face different ways, an east and a south face say, make different amounts of
energy. Compared with the whole roof's middle panel, one whole face would read **Low** and
the other excellent, while a panel that really is shaded could hide among the strong ones. So
when the roof has more than one face, panel health, the panels' % (History, the phone app) and
the roof colours compare **each panel with the middle panel of its own face**. A roof with
one face, the usual case, sees no change.

pvsapp finds the faces by itself, taking the first of these that applies:

1. **`panel_groups` in pvsapp.ini**, if you set it: each face a name, a colon and its panels
   (the end of their serial numbers, as in `panel_layout`), faces separated by `;`. Panels you
   leave out are compared among themselves as *Other panels*. On Windows: **Settings ›
   Panels › Roof faces**.

   ```ini
   panel_groups = East: 12 34 21 43; South: 65 87 18 29 30 47
   ```

2. **The layout file's `azimuth` column** (which way each panel faces, in degrees), when every
   panel in it has one: panels with the same azimuth (to 10°) are a face, named by direction,
   for example *East (90°)*.
3. **From the panels' own reports.** On the clear days of the last 3 weeks pvsapp notes when
   each panel has made half of its day's energy. Panels facing east get there earlier than
   panels facing south or west, typically by an hour or more, while panels facing the same way
   are within a few minutes of each other. A jump of 20 minutes or more between two runs of
   at least 3 panels each makes two faces (up to 4), named by the order in the day: *Earlier
   panels*, *Later panels*. One or two shaded panels can't form a face of their own, so they
   still stand out. This needs about a week of sunny days with panel reports.

The faces are worked out again every 6 hours. The log says when they change (*Panel groups
(auto): Earlier panels 6, Later panels 6*), and Panel health lists them with each face's
"half its energy by" time.

### Electricity price (`electricity_price`)

With a price, the dashboard and the phone app show what your solar is worth in dollars. Off by
default. Three ways to set it, and nothing is ever looked up online:

| `electricity_price` | Meaning |
|---|---|
| `off` | No money anywhere. |
| `average` | The U.S. average price for homes, each year with its own (EIA, *Electric Power Monthly*, table 5.3; built into pvsapp from 2016 on. Earlier years use 2016, later ones the newest year pvsapp has). |
| `0.17` | One price per kWh in dollars, for every month. |
| `list` | Your own price list, in the file `electricity_prices.txt` next to `pvsapp.ini`. |

On the dashboard, **Prices…** (or **Enter my prices…**) on *History › What solar was worth* shows
the price list as a form; see [below](#prices-on-the-dashboard). On Windows, *Settings ›
Electricity* has all of these, with the price list in a box. In the phone app, *Settings › Electricity price* on a phone paired for away from home can choose between them
and set a single price (the list itself is written on the dashboard or the collector). Whichever was changed last
counts.

**The price list** is for prices that depend on how much you use, with other charges or a solar
credit. One part per date the prices changed:

```ini
[2025-01-01]
price = 0.12              # one price for every kWh

[2026-07-01]
monthly = 12              # Customer charge
up to 400 = 0.05          # the first 400 kWh of a month
up to 1000 = 0.06         # the next 600
up to 2000 = 0.08
above 2000 = 0.12         # the rest
per_kwh = 0.04            # Fuel
per_kwh = 0.01            # City fee
per_kwh = 0.02            # Grid
solar = 0.13              # credit for every kWh your panels make
```

A complete one to start from, with a real utility's prices:
[Austin Energy](price-templates/austin-energy.txt) (prices from October 2026).

* Everything is in dollars: 17 cents is `0.17`. `#` starts a comment.
* `per_kwh` lines are other charges on every kWh, and `monthly` lines are fixed charges; several
  add up (16 of them per date at most). The comment after one is its name in the list of charges.
* Each part needs `price`, or `up to` and `above` lines. The rest is optional.
* `solar = same` (also without a `solar` line) means solar is worth the electricity it replaces;
  a number is a fixed credit for every kWh produced, whether you use it or send it out.
* A month uses the prices valid on its first day, so a change in the middle of a month counts
  from the next one. Months before the first date use the first prices, and get no bill.
* The file is read when pvsapp starts, not while it runs. A mistake is named in the log and on the dashboard, and
  no money is shown until it's fixed.

<a name="prices-on-the-dashboard"></a>**Prices on the dashboard.** When money is shown, *History › What solar was worth* has:

* **Each charge.** Click a month in the table of estimated bills to see it line by line: the kWh
  in every step, the other charges, the monthly charge, and the solar credit.
* **Prices…**, the price list as a form. Anyone who can open the dashboard can look at it. Saving
  asks for the [dashboard password](PASSWORD.md) every time; without one set, nothing can be saved
  there. *My prices changed: add a date* copies the newest prices to a new date, so the older
  months keep theirs. The new amounts count at once, without a restart, and the price is set to
  `list`.

It works on your home network; from away from home the dashboard can't be changed. pvsapp keeps a
list saved there in its database and leaves `electricity_prices.txt` as it is (on Linux and macOS
the service can't write next to `pvsapp.ini`). If you edit that file later, the file counts again
from the next start. Comments that aren't the name of a charge are not kept.

**How it is worked out** (`src/pvsapp_prices.inc`), per calendar month, from the stored
[energy totals](#energy-totals) and [added history](#adding-history):

* *What solar is worth.* With a fixed credit: the credit × every kWh produced. Otherwise: what
  the home's use would have cost, minus what it cost with solar, so the most expensive kWh are
  saved first; what's made beyond the home's use counts at the lowest price. When home use isn't
  measured, every kWh counts at the lowest price. A day counts at its month's average.
* *The estimated bill*, for months with a price list that has more than a plain `price`, measured
  from their first day, with home use. With a fixed credit: charges on **all** the home's use plus the monthly
  charge, minus the credit. With `solar = same`: the credit can't pay the monthly charge. Credit
  beyond that is kept for later months, never paid out.
* Example with the prices above: 900 kWh used and 400 kWh produced are $125 in charges and a
  $52 credit, so a bill of $73.

Not covered yet: prices by the hour (peak times) or by season, and credit only for the energy
sent to the grid. With such a plan, use one average price. Taxes aren't included, and a
utility's billing days rarely match the calendar month.

## Dashboard

| | |
|---|---|
| ![Overview: production now, home use, the grid, and the power flow of the last 24 hours](screenshots/overview.png) | ![The same in night mode](screenshots/overview-dark.png) |
| **Overview** | **Overview**, night mode |
| ![History: totals, Through the day, and Each panel with two panels picked](screenshots/history.png) | ![History: energy per year, the change against a year earlier, and month by month](screenshots/history-energy.png) |
| **History**: totals, Through the day, Each panel | **History**: energy per year, month by month |
| ![The roof map: one tile per panel, with power now and energy today](screenshots/roof-map.png) | ![Panels: energy and temperature per panel, and panel health over time, with one panel losing output](screenshots/panels.png) |
| **Overview**: the roof map | **Panels**, with a panel slowly losing output |
| ![System: the PVS, the collector, the phone app and remote access](screenshots/system.png) | |
| **System** | |

The pictures show made-up data from a demo system (12 panels), not a real one. To make them
again after changing the dashboard: `python docs/screenshots/make_screenshots.py` (needs
Chrome or Edge, and Pillow). `docs/screenshots/demo_server.py` serves the dashboard with that
data on its own, for trying out changes.

| Tab | Contents |
|---|---|
| **Overview** | The header chip says how fresh the data is: **Live** (the live stream), **Live · every 5 s** (the PVS refuses the stream; pvsapp reads the live values every 5 s), **Connected · every few min** (no meter measures, so solar is the panels' reports), amber while connecting, and red **No contact since …** only when pvsapp can't read the PVS. Current solar production with a capacity gauge, home use, grid import/export, energy today, panels online and lifetime production; power-flow chart (6 h to 30 days); the last 7 days as rings (outer: solar, inner: home use, a full ring = the week's highest value, with kWh and net to the grid; solar only when home use isn't shown); with an [electricity price](#electricity-price-electricity_price), what your solar is worth today, this month, this year and all together, and this month's estimated bill; panel map with a *Roof* / *Grid* toggle, coloured by power now or energy today. |
| **History** | Monthly energy since the system was installed: totals, last month and last year each against the same period a year before, records. **Through the day**: solar, home use and the grid as curves for the days you pick (1, 3, 7 or 30 days ending on a date chosen with the date box or ‹ ›), with their totals; days without readings link to the nearest days that have some. **Each panel**: every panel's power on the same days as grey lines, with up to eight panels picked out in colour (three in accessibility mode, remembered by the browser; click a panel chip or its line, point at a line to see which panel it is), each panel's energy on those days, and a table of the picked panels (energy, % of the middle panel, peak). Both parts have a **CSV** button that saves the picked days in full detail (see below). Then an energy chart per year (shown first), month or day (30 days or 24 months at a time, with ‹ › to page back through all of them), showing solar and home use, or solar or home against the same period a year earlier. Under it, a chart of the % change vs. a year earlier: solar and home side by side, or (in the "vs last year" modes) that one in green (up) or orange (down); the period in progress is left out. Daily comparisons need a year of stored days; until then the chart says when they start and links to months. With an [electricity price](#electricity-price-electricity_price), what solar was worth per month or year, and with a price list a table of estimated bills: click a month to see each charge. **Prices…** there shows the price list as a form, and saves changes with the dashboard password. Then each month compared across years (click a year chip, or the year's line, to colour up to eight years, or three in accessibility mode, remembered by the browser; point at a year or a line to pick it out; the other years stay as grey context), and a table of every month. Solar, home or grid. See [Adding history](#adding-history). |
| **Panels** | Energy today and temperature per panel, side by side in the same panel order (most energy first), so each row is one panel; panel health over time (each panel's daily energy as a % of the median panel, or of its own face's median panel on a roof with more than one face, see [Roof faces](#roof-faces-panel_groups), sunny days only, gaps marked) with a table per panel: last 7 days' share, change since the start, lifetime kWh and lifetime vs median, and a status: OK, Watch (fell 5+ points or under 92%), Low (under 85%) or Silent; one small chart per panel on a shared scale, which makes a weak or failing panel stand out. |
| **System** | PVS gateway (firmware, uptime, CPU, RAM, flash), collector status, the **Phone app** card (a QR code that opens the phone app with this collector's address, see [Phone app](#phone-app)), both meters, and a searchable list of every PVS variable (the Wi-Fi password is hidden). |
| **FAQ** | Silent-panel analysis and answers to common questions. |

**CSV downloads.** The **CSV** buttons save the data behind a chart as a spreadsheet file
(comma-separated, `.` decimals, UTF-8; empty cell = no data):

| Button | File | Columns |
|---|---|---|
| History, energy chart | `solar-energy-daily/monthly/yearly-<date>.csv`: every day, month or year of the view shown (the whole range, not just the page on screen) | period, `solar_kwh`, `home_kwh`, `net_grid_kwh` (negative = sent to the grid), `source` (measured by pvsapp / SunStrong export) or `months_with_data`, `note` ("so far" for the period in progress) |
| History, Every month | `solar-energy-monthly-<date>.csv` | as above, every month |
| History, Through the day | `solar-power-<day>.csv` or `solar-power-<first day>-to-<last day>.csv`: the days picked (up to 30), one row a minute: the finest detail kept for every day, since readings older than `compact_after_days` are compacted to it; about 100 KB a day | `time_local` (start of the minute), `unix_time`, the minute's average `solar_kw`, `grid_kw` (+ import / − export) and `home_kw`, and the meters' lifetime counters at the end of the minute `solar_lifetime_kwh`, `grid_net_lifetime_kwh`, `home_lifetime_kwh` |
| History, Each panel | `solar-panels-power-<days>.csv`: every report of every panel on the days picked (one each 5 minutes) | `time_local`, `unix_time`, `serial`, `roof_position`, `ac_kw`, `dc_kw`, `dc_v`, `dc_a`, `ac_v`, `ac_a`, `freq_hz`, `temp_c`, `lifetime_kwh` |
| Panels, Energy today by panel | `solar-panels-daily-<date>.csv`: the days the dashboard keeps (120) | `day`, `serial`, `roof_position` (`R2-3` = row 2, position 3), `kwh` |

Excel shows the 15-digit panel serials in scientific notation until the column is widened;
the digits are all kept.

**Accessibility** (the eye button in the header) switches to colour-blind friendly colours,
remembered by the browser. Changes against a year earlier (the change chart, the History
cards, net grid in the month table) use blue for up and orange for down instead of green and
orange, which red-green colour-blind readers can't tell apart, and the month-by-month chart
colours at most three years: the three colours that every type of colour vision can tell
apart. Solar, home and grid keep their colours (blue, orange, green), which already pass.

Click any panel for its details: AC and DC readings, inverter efficiency, temperature,
lifetime energy and its power history.

When there is little recent data (for example right after the first start), charts offer a
**Show that period** link that jumps to the most recent stored history.

### Adding history

pvsapp only measures from the day it first runs. History from before that, or from times it
was off, can be added from CSV files. **The easiest way to make one:** fill in a template from
[docs/import-templates](import-templates/README.md) (per year, month, day, hour, or hour per
panel) in a spreadsheet; the guide there shows how, step by step.

Files can be added in three ways:

* **On the dashboard:** *History › Add your history*: choose files, or drop them on the card.
  The list below it shows what each file added, with **Remove**. This needs the password set
  as `admin_password` in `pvsapp.ini` (on Windows: Settings › **History** › *Changes on the
  dashboard*), asked for on every change (once for a drop of several files) and never stored
  in the browser; without one, adding
  and removing on the dashboard is off. Anyone on your home network can open the dashboard,
  so the password is what keeps them from changing your history.
* **On Windows:** Settings › **History** › **Import files…** (no password: it runs on the
  computer itself).
* **A folder** (`history_dir` in `pvsapp.ini`, or *Folder imported at every start* on the
  Windows History tab): every `.csv` in it is imported again at each start, so a file you add
  or change there is picked up. A file removed on the dashboard that is still in the folder
  comes back at the next start.

A file holds one of three kinds of data, found from its first line:

* **Energy totals** per year, month or day: SunStrong's export, the dashboard's *Energy per*
  CSV (day, month or year), or a table you made. Stored in `monthly_history` (months) and
  `yearly_history` (years; shown only for years without any months).
* **Readings, one a minute:** the dashboard's *Through the day* CSV (`unix_time`, `solar_kw`,
  …, `solar_lifetime_kwh`, …). Stored in `live_data` one row a minute, the same detail
  compaction keeps, so the charts, the day, month and year totals and the comparisons treat
  them like pvsapp's own readings.
* **Panel reports:** the dashboard's *Each panel* CSV (`unix_time`, `serial`, `ac_kw`, …,
  `lifetime_kwh`). Stored in `inverter_data`, for panels this system has (in the PVS's device
  list or seen before); each panel's daily energy is worked out again from them.

Instead of `unix_time` (seconds since 1970), readings and panel reports can give a local date
and time in a column named `time_local` (or `time`, `date`, `datetime`, `timestamp`):
`2019-06-15 13:00`, `6/15/2019 1:00 PM`, `15.06.2019 13:00` and the like, in the time zone of
the computer pvsapp runs on. Whether `5/6/2019` is day or month first is worked out from the
whole file (month first if nothing tells).

Only `unix_time` and one value are needed in a row: `solar_lifetime_kwh` in readings, `ac_kw`
in panel reports. Other columns can be left out or empty, and are then stored as missing (a
panel report from another source with only power and a lifetime counter, say). Text that
isn't a number, or an impossible value, still leaves the row out.

So every CSV on the History tab (*Through the day*, *Each panel*, *Energy per*, *Every month*)
can be dropped back in as it is, into this pvsapp or another one (after a new SD card, say):
the easiest way to keep a copy of your data. Each panel's energy per day (the CSV under
*Energy today by panel* on the Panels tab) isn't needed: it is worked out again from the
*Each panel* file. A file can be up to 16 MB, more than the largest download (30 days).

Rules that keep a file from damaging what pvsapp has:

* **What pvsapp measured itself is never changed or removed.** A file only fills gaps: rows
  for minutes, panel reports or periods pvsapp already has are left out and counted.
* **Every file can be removed again.** Each row a file adds carries its name (`import_source`
  in `live_data` and `inverter_data`, `source` in `monthly_history` and `yearly_history`), and
  **Remove** takes out exactly those rows; the day, month and year totals are then worked out
  again. Compaction leaves added rows alone. Importing a file with the same name again
  replaces what it added before.
* **Overlaps between files are your choice.** The dashboard first checks a file
  (`mode=check`); where another file already added the same times, it asks whether to keep
  what's there or use the new file. The `history_dir` folder and Windows Settings keep what's
  there.
* **Nothing from the future.** Readings and reports with a time that hasn't passed yet, days
  from today on, and the month and year still running are left out, so a wrong clock or a bad
  file can't put data ahead of today. Times before 2000 and impossible values (more than
  1000 kW, a panel over 10 kW, a non-number) are left out too.

pvsapp reads most energy files as they are:

* **SunStrong's export:** one CSV per year (`2018.csv`, …), header
  `Date Time,Solar (kWh),Consumption (kWh),Grid (kWh)`, one row per month, `No Data` where
  there is none. Request it from SunStrong (for example as a data-access request).
* **The dashboard's own CSV** (*Energy per* › CSV), from this or another pvsapp.
* **A spreadsheet saved as CSV**, or another monitoring site's export. The first line names the
  columns; a column with the date, month or year, and at least one of solar, home use or grid in kWh.
  Columns are found by name: solar (*Solar*, *Production*, *Generation*, *Yield*, *PV*, and the
  German, Dutch, French, Spanish and Portuguese words), home (*Consumption*, *Usage*, *Home*,
  *Load*, …), grid (*Grid*, *Net*, …). *Wh* or *MWh* in the name is converted; power (kW),
  battery and lifetime columns are ignored. The separator can be `,`, `;` or a tab; numbers
  can be written `1,234.5` or `1.234,5`.
* **Dates:** `2019`, `2019-01`, `2019/01`, `01/2019`, or a full date (`2019-01-31`, `31.01.2019`,
  `1/31/2019`; day or month first is worked out from the file). Rows of days are added up into
  months; a month with missing days is left out (and counted in the result), so a partial
  month never looks like a bad one. A file with one row per month dated on the 1st is read as
  months. Rows marked "so far" (the period in progress in the dashboard's CSV) are skipped.

The History tab combines the two sources month by month: the imported total, or pvsapp's
own stored total (`energy_monthly`, see [Energy totals](#energy-totals)), whichever is more complete (more solar
energy). So the history keeps growing after the export goes stale, and a partly measured
month never replaces a complete one. Grid is net: positive = taken from the grid, negative =
more sent to it than taken. The month in progress is left out of the month-by-month chart
and marked "so far" in the table.

### Detailed data from another site

Readings and panel reports don't have to come from pvsapp. Data from another monitoring site
(SunStrong's cloud, say) can be converted into the two CSV forms above. They are the best way
to fill a time pvsapp wasn't running, because they give days and hours, not just months.
What to know when converting:

* **Any spacing works.** Rows don't have to be a minute apart: hourly rows are fine, and the
  charts draw an hourly stretch as a curve, also on a day where it meets pvsapp's own minutes.
* **Energy comes from the lifetime counters, not from the power columns.** pvsapp works out
  the energy of a day, month or year as the counter's last value in it minus its last value
  before it (or its first value inside it, when there is none in the 36 hours before). Each
  panel's daily energy is worked out the same way from its `lifetime_kwh`. So a file of
  readings needs `solar_lifetime_kwh` (and `home_lifetime_kwh` and `grid_net_lifetime_kwh` for
  home use and grid), and a file of panel reports needs `lifetime_kwh`, rising with the energy
  in each row. Power alone draws the curves but adds no energy.
* **If the site only has energy per hour, add it up into a counter.** Give each row the total
  so far. Where the imported stretch meets pvsapp's own readings, start or end the counter at
  pvsapp's value at that moment. Otherwise the jump between the two counters is counted as
  energy on the day they meet. Before a long gap where no counter is known, carrying the
  counter flat across the gap keeps it from being counted.
* **Check what an hour's label means.** Some sites label an hour by its end: SunStrong's
  "15:00" is the energy from 14:00 to 15:00. Read the wrong way, every day's energy is
  shifted by an hour, which shows up as a small difference on the day the file meets
  pvsapp's own readings. Also check how far behind the hour its counters are read: some
  sites read their meter several minutes after the hour.
* **Check the units against a day you know.** Column names aren't always right: SunStrong's
  `energy_wh` columns hold kWh. Compare one day's total in the file with the same day on the
  site before importing.
* **Leave out what the site doesn't have.** A column can be empty or missing (see above).
  Where there was no consumption meter, give solar only and leave home use and grid empty,
  rather than 0. Leave out days where everything is 0 because the site had no data.
* **Panel reports are taken only for panels this system has:** in the PVS's device list, or
  seen by pvsapp before. A panel that was replaced still counts once pvsapp has seen it, so its
  older reports can be imported. Rows for unknown serial numbers are left out and counted.
* **Split large data into one file per year.** A file can hold up to 16 MB and
  400,000 rows. Several years of hourly reports for a dozen panels is more than that. A file
  with the same name as one imported before replaces what that one added, so a corrected
  year can be dropped in again under the same name.
* **Check the result.** After importing, compare a few days' totals on the History tab, and a
  few panels' energy per day on the Panels tab, with the site's figures. With the counters
  joined right they match to the hundredth of a kWh, except on the days the import meets
  pvsapp's own readings.

### Silent-panel analysis

The FAQ tab explains any difference between the panels you have and the panels reporting:

1. **Device list.** Every 60 seconds pvsapp reads the PVS's full device list
   (`/cgi-bin/dl_cgi/devices/list`). It includes every commissioned microinverter, even one
   that has never sent data. pypvs reads only `/sys/devices/inverter/...`, where an inverter
   appears after its first measurement.
2. **Energy cross-check.** The production meter measures the whole solar circuit
   independently. If the reporting panels add up to what the meter measured, the silent
   panels produce nothing; if the meter reads more, they produce power but don't report.
3. **Communication errors.** The PVS's data logger counts failed device polls. A counter that
   keeps rising in daylight means the PVS is polling inverters that don't answer.
4. **History.** Lifetime production per panel shows whether panels were added or replaced.

Every microinverter reports state `error` at night because it has no sunlight; compare
states in daylight. Every state change is logged in the `device_state_log` table.

## JSON API

All endpoints return JSON, for example `curl.exe http://localhost:8080/api/state`. They are
`GET`, except the three that change the monthly history (`POST`, see below); other methods get
`405`.

| Endpoint | Returns |
|---|---|
| `/api/state` | Current data: live power, gateway, inverters (with PVS index), meters, ESS, transfer switches, collector status, configuration, and `registered_inverters` from the device list (`state`, `has_data`, `data_time`, `lifetime_kwh`). |
| `/api/history/live?hours=24[&end=<unix>]` | `[t, pv_kw, net_kw, load_kw]` averaged into about 720 buckets, plus `latest`, `earliest`, `prev_latest`. With `&per_minute=1`: one row a minute, `[t, pv_kw, net_kw, load_kw, pv_kwh, net_kwh, load_kwh]`: the minute's average power and the meters' lifetime counters at its last reading, at most 31 days per request. |
| `/api/history/panels?hours=24[&end=…][&serial=…][&full=1]` | Per-panel 5-minute readings `[serial, t, ac_kw, dc_v, dc_a, temp_c, lte_kwh]` (DC and temperature only with `serial`). With `full=1`: every panel with all values, `[…, dc_kw, ac_v, ac_a, freq_hz]` added, placed by measurement time. |
| `/api/panels/health` | Per-panel energy per local day for the last year: `[day, serial, kWh, lifetime kWh at the day's last report]` (cached 10 minutes). |
| `/api/energy/monthly` | Monthly kWh: the imported SunStrong history (`history`), and this app's stored months and years (`own`, `own_years`, and every stored day as `own_days`, each with the first and last reading time). `money` (`src/pvsapp_money.inc`): `mode` (`off`, `average`, `price`, `list`), `setting` (as in `pvsapp.ini`), `has_list`, `error`, and unless off `rate` (dollars per kWh of solar this month), `total`, `months` (`[month, rate, earned, charges, credit, bill, carry, lines]`, the last five `null` without a bill; `lines`: `[kind, name, kWh, price, amount, tier from, tier to]` for each charge, `kind` being `t` (a step of use; `tier to` 0 = no end), `k` (another charge per kWh) or `m` (per month), and then `s`, the month's solar) and `years` (`[year, earned]`). A day is worth its solar × its month's `rate`. Cached 1 minute. |
| `/api/energy/daily?days=120` | Daily kWh from `energy_daily` (`meter`: day, solar, home, first and last reading time), and per panel (cached 5 minutes). |
| `/api/diagnostics` | Panel registry and the energy cross-check figures. |
| `/api/vars` | Every `/sys` variable, read live (cached 30 seconds). |
| `/api/devices` | The PVS's full device list with every field, the last 500 device state changes, and data-logger counters. |
| `/api/mobile/summary` | Everything the phone app's main screen needs in one request (~8 KB): see below. |
| `/api/mobile/day?date=YYYY-MM-DD` | One local day in detail, for the phone app's day screen: see below. |
| `/api/mobile/pair` | What the dashboard's Phone app card shows: `addresses` (this computer's addresses on the local network), `port`, `name` (as announced on the network), `local_only` (`true` when `http_bind` lets only this computer in), `apk` (`true` when `web/solar.apk` exists: the phone page then offers that copy next to the GitHub download). |
| `/api/mobile/setting?name=&value=&t=&pub=&mac=` | Changes a setting from the app's Settings (`src/pvsapp_remote.inc`): `show_everything` (`0` or `1`) or `electricity_price` (`off`, `average`, a price such as `0.17`, or `list`). Only from a phone paired for away from home: `mac` is HMAC-SHA256 of `setting\n<name>\n<value>\n<t>` with a key from X25519 of the phone's private key and pvsapp's public key (`remote/tunnel` `PairMac`), so the key never travels. `t` (Unix time) must be within 5 minutes and newer than that phone's last request. Kept in the database (`app_settings`) with what `pvsapp.ini` said then; when `pvsapp.ini` changes later, it counts again. Answers `{"ok":true,"show_everything":…}`, else 403/409 with `error`. `sources.phone_can_change` says whether the collector takes it (remote access running). |
| `/api/mobile/endpoints[?pub=]` | Remote access: `port` and `endpoints`, the home's public names/addresses for phones (IPv4, then the computer's public IPv6 addresses). With `pub` (the phone's public key) the phone's `last_seen` is set to now: the app sends it, so a phone used only at home isn't flagged as gone. Also answered through the tunnel, so phones learn a new address. `remote` (on or off) and `server_public_key` let the app see whether its pairing is with this collector. |
| `/api/remote/status` | Remote access state for the dashboard's *Away from home* card: `built`, `enabled`, `running`, `port`, `error`, `endpoints`, `not_public` (CGNAT), `tunnel` (WireGuard peers with last handshake and traffic; `upnp`: the port forward, with `method` UPnP, PCP or NAT-PMP; `ipv6`: this computer's public IPv6 `addresses` and those the router's firewall `opened`), `phones` (`[public_key, tunnel_ip, name, paired_at, last_seen]`), and the `token` the two calls below need. |
| `/api/remote/invite?token=` | Makes a one-time pairing code (`secret`, valid `valid_s` = 600 s). |
| `/api/remote/pair?pub=&name=&mac=` | Called by the phone app on the home network: pairs the phone's public key when `mac` = HMAC-SHA256(code, key). Returns `server_public_key`, `tunnel_ip`, `port`, `endpoints`. |
| `/api/remote/remove?token=&pub=` | Removes a paired phone; it is cut off at once. |
| `/api/history/imports` | The added history files: `sources` (`[file, kind, count, first, last, imported at]`, one row per file and kind: `months`, `years`, `readings`, `panel_reports`), `folder` (`history_dir`), `password_set`, and the `token` the two calls below need. |
| `/api/prices` | The price list in use, for the form: `setting`, `password_set`, and `dates`: for each, `from` (`""` = from the beginning), `tiers` (`[up to, price]`, the last with `null`), `per_kwh` and `monthly` (`[name, price]`) and `solar` (`null` = `same`). |
| `POST /api/prices?token=` | Saves the request body, the text of an `electricity_prices.txt`, as the price list, and sets the price to `list`. Needs the token of `/api/history/imports` and the `X-Pvsapp-Password` header, like an import. A list with a mistake is refused (`error`) and nothing changes. |
| `POST /api/history/import?token=&name=&mode=` | Imports the request body (a CSV file, at most 16 MB) as the file `name`. Needs the `X-Pvsapp-Password` header (`admin_password`, percent-encoded); 5 wrong passwords in 15 minutes lock changes for 15 minutes. `mode`: `check` (only count, change nothing), `keep` (default: where another file has the same times, keep its rows) or `replace` (use this file's). Returns `kind` (`energy`, `readings`, `panel_reports`), `added`, `months`, `years`, `first`, `last`, and what was left out: `measured` (pvsapp has it), `kept`, `replaced`, `future`, `invalid`, `unknown` (panels this system doesn't have), `skipped_incomplete`; `conflicts` lists the other files with the same times (`source`, `count`). Or `error`. |
| `POST /api/history/remove?token=&source=` | Needs the password too. Removes everything one file added. Returns `removed` and `readings`, `panel_reports`, `months`, `years`. |

### `/api/mobile/summary`

Made for the [Android app](../android/README.md) and anything else that wants the state of the
system in one small request. Shared by all three versions (`src/pvsapp_mobile.inc`).

| Field | Content |
|---|---|
| `api` | Version of this response, now `1`. Raised only for changes an older app can't handle (a field removed or changing meaning); new fields don't raise it. |
| `now`, `utc_offset_s` | Server time (unix seconds) and its offset from UTC. |
| `status` | `state`: `ok` (live data from the last 2 minutes), `connecting` or `offline`; `pvs` (the live values: `connected` = the live stream, `polling` = read every 5 s because the PVS refuses the stream, `idle` = neither, as no meter measures, else the stream's state), `live_at`, `polled_at`, `last_error`. |
| `live` | `solar_kw`, `home_kw`, `grid_kw` (positive = buying, negative = sending), `battery_kw`, `battery_soc`; `null` before the first live reading. |
| `capacity_kw`, `lifetime_solar_kwh` | Panels × panel watts (from the model name, e.g. `SPR-X22-360-…` = 360 W), and the production meter's lifetime counter (every panel's counter added up when solar comes from the panels, or when the meter is newer than the panels: see `solar.lifetime_source`). |
| `sources`, `solar` | What the PVS measures (`src/pvsapp_sources.inc`): `production_meter`, `consumption_meter`, `panels` (`true` when it measures / has them; a meter without current clamps reads 0 forever), `solar`: `meter` or `panels`, `show_everything` (from `pvsapp.ini`, or the app's Settings switch), `phone_can_change` (a paired phone may switch it: `/api/mobile/setting`), `known` (`false` before the first poll). With `solar` = `panels`, `live.solar_kw`, `curve` and the solar energy come from adding up the panels' reports, and `status.state` is `ok` while polls arrive even without the live stream. Without a consumption meter `home_kw`, `grid_kw`, the curve's `home_kw` and every `home_kwh` / `grid_kwh` are `null`. `solar` repeats the solar figures: `source`, `kw`, `lifetime_kwh`, `lifetime_source`, `at`. `lifetime_source` is `panels` when `lifetime_kwh` is every panel's counter added up: without a production meter, or when the panels' total is more than 10 % ahead of the meter's (a meter fitted or replaced after the panels counts only from then on). `/api/state` carries the same two objects. |
| `today`, `yesterday`, `this_month`, `this_year` | `solar_kwh`, `home_kwh`, `grid_kwh` from the energy totals (see [Energy totals](#energy-totals)); `null` if there's no data. |
| `money` | The [electricity price](#electricity-price-electricity_price) and what solar is worth, in dollars: `mode`, `setting`, `has_list`, `error` as in `/api/energy/monthly`; unless off also `rate`, `today`, `yesterday`, `this_month`, `this_year`, `total`, and `bill`: this month's `charges`, `credit`, `bill` and `carry` so far, or `null`. |
| `curve` | 10-minute averages `[t, solar_kw, home_kw]` from local midnight: `today` and `yesterday`, with `today_start` and `yesterday_start`. |
| `last_24h` | `solar_kwh`, `home_kwh`, `grid_kwh` (net: positive = bought more than sent out) over the last 24 hours, from the meters' lifetime counters, and `from`, when the data starts (later than 24 hours ago if there's less data); `null` without data. Unlike `today`, it doesn't drop to zero at midnight. |
| `daylight` | `true` while panels are reporting (some panel reported in the last hour) or solar produces at least 0.02 kW: the same rule as the silent panels. The phone's widgets show the night view when it's `false`. |
| `panels` | `expected`, `registered`, `reporting`, `layout` (`panel_layout`, or the rows worked out from a layout file), `map` (only with a layout file: `w` and `h`, the spacing of panels in a row and of rows, and `panels`, each `[serial, x, y, rotation]`), and `list`: per panel `serial`, `state` (from the PVS's device list), `reporting`, `kw` at the last report, `today_kwh`, `last_report`. A panel whose last report is more than 1 hour older than the newest report of any panel counts as not reporting. Panels report only while the sun is up and all stop together at dusk, so night never makes a panel silent. |
| `alerts` | Most serious first, each with `level` (`critical`, `warning`, `info`), a stable `code`, and `title` and `detail` to show as they are. Codes: `pvs_offline` (no live data for 2 minutes), `panels_silent` (fewer panels reporting than expected), `no_production` (producing under 0.05 kW while yesterday at the same time of day it was over 0.5 kW). |

### `/api/mobile/day`

| Field | Content |
|---|---|
| `api`, `now`, `utc_offset_s` | As in the summary. |
| `date`, `start`, `end` | The day asked for, and its local midnight to midnight (unix seconds). |
| `energy` | The day's `solar_kwh`, `home_kwh`, `grid_kwh` (`energy_daily`); `null` without data. |
| `curve` | 10-minute averages, `rows: [t, solar_kw, home_kw]`. |
| `panels` | `expected`, `layout`, `list: [serial, kwh]` for every panel the PVS lists or that has data that day (`kwh` from `panel_daily`, `null` = no data), and `curves: [serial, t, kw]`: each panel's 10-minute average power from its own reports. About 20 KB for 14 panels. |

A bad or missing `date` returns HTTP 400.

## Phone app

The [Android app](../android/README.md) needs the address of the computer running pvsapp.
There are three ways to get it there, and none involves anything outside the home network:

* **It finds pvsapp by itself.** pvsapp announces itself on the local network with multicast
  DNS (mDNS / DNS-SD, the way printers and TVs do), as `pvsapp on <computer name>`, service
  `_pvsapp._tcp`, host name `<computer name>-pvsapp.local` (`src/pvsapp_mdns.c`). It shares
  UDP port 5353 with the system's own responder (Avahi, mDNSResponder, Windows). Nothing is
  announced while `http_bind` is `127.0.0.1`: the dashboard is then for this computer only.
  The log says `Announced on the network as "pvsapp on …"`, or why not.
* **QR code.** The dashboard's System tab has a **Phone app** card with a QR code for
  `http://<address>:<port>/phone.html`. Scanned with the phone's camera, that page has an
  *Open in the Solar app* button (a `pvsc://connect?address=…` link): the app opens with the
  address filled in and asks before connecting. Its *Download the app* button links to the
  newest `solar.apk` on the [releases page](https://github.com/pedrofilipini/pvs-c/releases/latest),
  so it never offers an old version. If `web/solar.apk` exists too (a copy saved there, for a
  place without internet; the Linux and macOS READMEs show how), the page offers that copy as
  well, marked as possibly older. The QR code is
  drawn in the browser by `web/qr.js`; nothing is fetched from outside.
* **Typing it**, as shown on the same card.

Give the computer and the PVS fixed addresses in the router (DHCP reservation), or the phone
may lose the collector after a router restart.

Without pvsapp the app can read the PVS itself, for the live values only; it switches to pvsapp
once it finds one that collects from the same PVS. See
[Without pvsapp](../android/README.md#without-pvsapp).

## Remote access

The phone app can reach pvsapp away from home through WireGuard built into pvsapp
(design and decisions: [REMOTE.md](REMOTE.md)). Off by default.

It must be built in: the Windows download has it; a copy you build yourself has it only if
[Go](https://go.dev/dl/) 1.26 or newer was installed when you built it (how to install Go:
[Windows](../windows/README.md#build), [Linux](../linux/README.md#build-and-install-it-yourself),
[macOS](../macos/README.md#install-the-download-easiest)). Without it, the dashboard's *Away from home* card
says this copy was built without remote access. To turn it on:

1. Set `remote_access = 1` in `pvsapp.ini` (on Windows: Settings > *Away from home*) and
   restart pvsapp. It listens on UDP port `remote_port` (51820) and, with `remote_upnp = 1`,
   asks the router to forward that port. The router is asked both with the usual network-wide
   search and directly at the first address of each home network (192.168.1.1 and the like),
   because a firewall can drop the router's answer to the network-wide search (Windows does
   on a network it treats as Public). A router without UPnP is asked with PCP, then NAT-PMP
   (UDP 5351 on the router; Apple's and some providers' routers), for the same port outside;
   the dashboard says which one forwarded it. If none works, forward UDP 51820 to this
   computer by hand and set `remote_upnp = 0`.
   **IPv6:** the computer's own public IPv6 addresses (not the home-only `fd..` ones) are
   offered to phones too, after the IPv4 address. IPv6 needs no forward, and also works when
   the provider shares the IPv4 address (CGNAT), from phones whose mobile network has IPv6;
   pvsapp asks the router's IPv6 firewall to let the port in (UPnP `WANIPv6FirewallControl`).
   If the router can't be asked, allow UDP 51820 to this computer in its IPv6 firewall.
   Not yet tried over a real IPv6 connection, because the home it was written in has none:
   if you have IPv6, the card below lists the address under "Phones reach home at".
   On Windows, the firewall must also let pvsapp in (see *Windows Firewall* below).
2. On the dashboard, *System › Away from home* shows whether the router forwarded the port and
   the home's public address. If it warns that the address is not public, the internet provider
   uses CGNAT: over IPv4 remote access can't work; it can over IPv6 when the computer has a
   public IPv6 address (the warning says so).
3. *Add a phone* shows a QR code (with `admin_password` set, after asking for it: see
   [PASSWORD.md](PASSWORD.md)). Scan it with the phone on the home Wi‑Fi and confirm in the
   app. The phone appears in the list, with its last contact; *Remove* cuts it off. A phone
   not seen for 30 days (no tunnel connection and the app not opened at home, which it
   reports with `/api/mobile/endpoints?pub=`) is marked *Not seen for N days*, with a note
   suggesting *Remove* if it was lost or replaced. The last contact is kept in
   `remote_peers.last_seen`.

Only that UDP port is reachable from outside, and only paired phones get an answer. Through the
tunnel the dashboard is read-only and pairing is refused. The only changes a paired phone can make,
at home or through the tunnel, are Show everything and the electricity price
(`/api/mobile/setting`, signed with its key).

The key (`pvsapp-remote.key`, next to the database) and the paired phones (`remote_peers` in
the database) survive updates and reinstalls, so phones stay paired. **Several collectors:**
the app (0.6.0 on) keeps one place per collector, each with its own pairing, so a phone can be
paired with a second computer running pvsapp too. `/api/mobile/endpoints` carries this
collector's `server_public_key`: before the app uses a place's LAN address it checks that the
pvsapp answering there is that place's collector, and otherwise goes through the tunnel (at
another place the same private address can belong to another collector).

### Windows Firewall

Phones reach pvsapp from outside the computer, so Windows Firewall must allow pvsapp in: the
dashboard (TCP `http_port`) for phones on the home network, and WireGuard (UDP `remote_port`)
for Away from home. Windows asks once, when pvsapp first listens on the network; clicking
**Allow** is enough. Without that (the prompt was cancelled, or the rule doesn't cover the
network's type, often because Windows treats the home network as **Public**), Settings >
*Away from home* and the dashboard's *Away from home* card say so and offer **Allow through
Windows Firewall** (`windows/app/firewall.c`):

* The check reads the firewall rules and the type of the network that leads to the internet;
  it needs no admin rights.
* The button starts `pvsapp.exe --allow-firewall` as administrator, which shows one Windows
  prompt. That copy only changes the firewall and exits: it marks the home network as Private
  if Windows has it as Public, switches off (does not delete) any rule blocking pvsapp, and
  adds one rule, *pvsapp (dashboard and Away from home)*, allowing pvsapp.exe in on Private
  and domain networks only, never Public.
* The dashboard's button works only when the dashboard is opened on the computer running
  pvsapp (`http://localhost`), since the prompt appears on that computer's screen.

To undo: Windows Security > Firewall & network protection > Allow an app through firewall,
or `wf.msc`, and delete the rule.

## Database

SQLite, opened through Windows' built-in `winsqlite3.dll` (or `sqlite3.dll` if present). Any
SQLite tool can read it, for example [DB Browser for SQLite](https://sqlitebrowser.org/).
`received_at` columns hold UTC ISO-8601 times, as written by `pvs_collector.py`.

| Table | Written | Contents |
|---|---|---|
| `live_data` | every WebSocket update (about 1 per second) | `pvs_timestamp`, `pv_p`, `pv_en`, `net_p`, `net_en`, `site_load_p`, `site_load_en` (same as `pvs_collector.py`); `import_source`: the file a row was [added](#adding-history) from (NULL = measured) |
| `inverter_data` | each new 5-minute panel reading | same columns as `pvs_collector.py` (`serial_number`, `power_3ph_kw`, `lifetime_energy_kwh`, `measurement_time`, …); `import_source` as in `live_data` |
| `meter_data` | each new meter reading | every meter field |
| `gateway_data` | every 5 minutes | uptime, CPU, RAM, flash space used (%), firmware |
| `flash_wear` | read hourly, stored when the level changes | the PVS flash chip's own life estimate (`/sys/pvs/flashwear_type_b`): `raw_value` as sent (e.g. `0x03`) and `level`, in 10 % steps (1 = 0–10 % of rated life used … 10 = 90–100 %, 11 = past its rated life). Shown on the dashboard under System > PVS gateway |
| `device_raw` | each new ESS or transfer-switch reading | all variables as JSON |
| `panel_registry` | every poll | one row per serial ever seen: first and last seen, last index, lifetime kWh |
| `panel_indexes` | each new panel reading | every PVS index position each serial has appeared at |
| `energy_daily`, `energy_monthly`, `energy_yearly` | every 5 minutes, and when the dashboard asks | this app's own energy per local day, month and year: solar, home and net grid kWh, and the first and last reading used; see [Energy totals](#energy-totals) |
| `panel_daily` | every 5 minutes, and when the dashboard asks | each panel's energy per local day (`kwh`) and its lifetime counter at the day's last report; see [Energy totals](#energy-totals) |
| `monthly_history` | at start, from `history_dir`, and when a file is added (dashboard, Windows Settings) | Imported monthly totals: month (local `YYYY-MM`), solar, consumption and net grid kWh (NULL = no data), source file, time imported |
| `yearly_history` | the same | Imported yearly totals: year, solar, consumption and net grid kWh, `months` with data (if the file said), source file, time imported. Shown for years without any months |
| `app_meta` | by pvsapp's own maintenance | bookkeeping: `live_compacted_until` (the first UTC day whose live data is not yet compacted), `running` (1 while pvsapp runs, 0 after a clean stop), `alive_at` (Unix time of the last commit), `pvs_serial` (the serial number of the PVS pvsapp collects from), and while it uses an address it [found by itself](#when-the-pvss-address-changes): `pvs_host_found` (that address) and `pvs_host_ini` (the `host` in `pvsapp.ini` at that time; when you change `host` by hand, both are removed) |
| `pvs_device_list` | every 60 seconds | one row per device in the PVS device list: state, `has_data`, last data time, all fields as JSON |
| `device_state_log` | when a device's state or `has_data` changes | history of state changes (for example `error` → `working` at sunrise) |
| `datalogger_stats` | when the PVS refreshes its own counters | `dl_comm_err` (failed device polls), uptime, scan time, and the number of working and silent inverters at that time |

Unlike `pvs_collector.py`, which stored every inverter on every poll, pvsapp writes a panel or
meter row only when the PVS publishes a new measurement (`measurement_time` changes). This
stores the same information in about 1/30 of the space. On startup it checks the database
before writing each device's first reading, so restarts don't create duplicates.

### Energy totals

pvsapp stores its own energy per day, month and year in `energy_daily`, `energy_monthly`
and `energy_yearly` (keys: local `YYYY-MM-DD`, `YYYY-MM`, `YYYY`). Each total is the
production or consumption meter's lifetime counter at the last reading in the period minus
its value at the reading just before the period (when that reading is from the previous 36
hours; otherwise the first reading inside the period), so:

* energy produced or used while pvsapp wasn't running at a boundary is counted in the period
  that follows (a restart at 09:30 doesn't lose the morning), and the days of a month always
  add up to the month. After a stop longer than 36 hours the first period starts at its first
  reading, so a long gap never lands in one day as a spike. `first_ts` and `last_ts` are the
  readings used;
* periods start at local midnight, including on daylight-saving days;
* `grid_kwh` = home - solar (negative = more sent to the grid than taken).

At start pvsapp fills the tables from all stored readings, then refreshes yesterday and
today (with their months and years) every 5 minutes, and the current day, month and year
whenever the dashboard asks. The Overview's energy chart (**Days / Months / Years**) and the
History tab read these tables, with SunStrong's monthly export filling the time before
pvsapp ran.

Each panel's energy per local day is kept the same way in `panel_daily` (key: day and
serial number): the panel's lifetime counter at its last report of the day minus at its
first. The Panels tab's daily figures and health trend read it, which keeps them instant
(computing them from every stored panel report took about 3 seconds on a Raspberry Pi).
It is filled at start from the day before the newest stored day (all days the first time).

### Database size

`live_data` receives about one row per second from the live stream, roughly 86,000 rows
(about 20 MB) a day. To keep the database from growing without limit, pvsapp compacts rows
older than `compact_after_days` (default 30):

* Each **minute** (by the PVS's own clock, `pvs_timestamp`) is reduced to **two rows**: its
  first and its last reading. The lifetime energy counters (`pv_en`, `net_en`,
  `site_load_en`) keep their exact values at both ends of every minute, so energy over any
  day or hour is unchanged.
* Both rows carry the minute's **average power** (`pv_p`, `net_p`, `site_load_p`), so charts
  keep 1-minute detail.
* Partial readings without `pv_en` or `pvs_timestamp` are dropped.
* Rows [added from a file](#adding-history) are left as they are (one a minute already).

That is about 2,900 rows a day instead of 86,000, a 30-fold reduction. Compaction runs two
minutes after startup and then every 6 hours, one UTC day at a time (each day takes well
under a second, so live data keeps being saved). Its progress is stored in `app_meta`, so
each day is processed once; the log reports each run:

```
Compacted live data older than 30 days: 10 day(s), 737712 rows -> 24627 (first/last reading per minute kept)
```

Notes:

* The PVS's energy counters jitter by ±0.01 kWh. Energy computed as `max - min` over a span
  can therefore differ by up to 0.01–0.02 kWh after compaction, when the original span
  contained a momentary jitter value. Daily totals on the dashboard are unaffected.
* SQLite reuses the space freed by compaction, so the file stops growing rather than
  shrinking. To shrink it once, stop pvsapp and run `VACUUM` on the database (for example in
  DB Browser for SQLite: *Tools → Compact Database*).
* Panel (`inverter_data`) and meter rows are not compacted: pvsapp already stores those
  only when the PVS publishes a new 5-minute reading.

`inverter_index` is the PVS's position for a panel at that moment. The PVS reorders its list
over time, so use `serial_number` to follow a panel.

Example queries:

```sql
-- energy per panel on one day (UTC)
SELECT serial_number, max(lifetime_energy_kwh) - min(lifetime_energy_kwh) AS kwh
FROM inverter_data WHERE received_at LIKE '2026-06-21%' GROUP BY serial_number;

-- every serial the PVS has reported
SELECT * FROM panel_registry ORDER BY serial_number;

-- solar production per day (UTC) from the production meter
SELECT date(pvs_timestamp, 'unixepoch') AS day, max(pv_en) - min(pv_en) AS kwh
FROM live_data GROUP BY day;
```

### Crashes and unexpected stops

If pvsapp crashes, it writes the cause to the log before it ends:

```
ERROR | CRASH: exception 0xC0000005 at pvsapp.exe+0x1D52 (thread 22152). pvsapp stopped. Crash dump: …\pvsapp-crash-20261202-093417.dmp
```

and a small crash dump (`pvsapp-crash-<date>-<time>.dmp`, about 200 KB) next to the log
file, which a developer can open in Visual Studio or WinDbg. `0xC0000005` is an access
violation; the module and offset say where in the program it happened.

A process can also be ended from outside without any chance to log: Task Manager, Windows
shutting down abruptly, or the program that started it (a terminal or tool that runs its
programs in a Windows job, which ends them all when it closes). pvsapp notices this at the
next start and logs:

```
WARNING | The previous run did not stop cleanly; its last sign of life was at 2026-12-02 09:24:13. …
```

With no CRASH line before it, the stop came from outside. Start pvsapp from its shortcut or
by double-click so it runs on its own. `pvsapp.exe --test-crash` crashes on purpose after
5 seconds, to check that crash logging works.

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| Settings opens with *Welcome!* | No PVS address is set yet. Click **Find automatically**, then **Save and restart**. |
| `host is not set` (terminal mode) | Set `host` in `pvsapp.ini`, or start pvsapp by double-click and use Settings. |
| *Can't reach your PVS* / `Cannot reach PVS … Retrying in 60 s` | Wrong IP address (the router may have given the PVS a new one: pvsapp [looks for it](#when-the-pvss-address-changes) after 3 minutes, or use **Find automatically**), or the PC and the PVS are on different networks. **Test connection** shows the exact error. |
| *No PVS found* | The PVS is on a different network or subnet than this computer. Find its address in your router's list of connected devices and type it. |
| *the login failed* / `PVSAuthenticationError` | Wrong password. Leave it empty to derive it from the serial. |
| `pvsapp is already running with database …` | Only one pvsapp can use a database at a time, so a second copy exits. The running one keeps collecting; open the dashboard address in the message. |
| *The dashboard can't use port …* / `Cannot listen on …` | Another program uses the port. Pick another port in Settings (Dashboard tab). In terminal mode, change `http_port`. |
| `No PVS session yet, or it expired: logging in` in the log | Normal: pvsapp logs in at the start and again whenever the PVS session expires. (Older versions logged this as the warning `Unauthorized access. Retrying login...`.) |
| All panels show `error` | Normal at night. |
| pvsapp stopped with no "Stopping" line in the log | See [Crashes and unexpected stops](#crashes-and-unexpected-stops): a CRASH line names the cause; otherwise it was ended from outside. |
