# The PVS local API, by hand

Everything libpvs and pypvs do comes down to a few HTTPS requests and one WebSocket.
This page shows each one so you can run it yourself from PowerShell with `curl.exe`
(included with Windows 10 and 11).

The examples use two PowerShell variables. Set them once per session:

```powershell
$pvs = "192.168.1.50"   # your PVS's IP address
```
```powershell
$pw = "A1B2C"           # last 5 characters of your PVS serial number
```

| What | Value |
|---|---|
| PVS address | `$pvs` |
| User | `ssm_owner` (on all current firmware) |
| Password | `$pw`: the last 5 characters of the PVS serial, for example `ZT1234567890123A1B2C` → `A1B2C` |

> **Use PowerShell or cmd, not Git Bash.** Git Bash silently rewrites arguments
> that start with `/` (for example `/sys/info`) into Windows paths, and the PVS then
> answers `400 Bad request`. If you must use Git Bash, run `export MSYS_NO_PATHCONV=1` first.

`-k` tells curl to accept the PVS's self-signed certificate (pypvs does the same with `ssl=False`).

## 1. Public variables (no login)

A few identity variables can be read without logging in. libpvs's `pvs_discover()`
(pypvs `PVS.discover()`) reads exactly these three:

```powershell
curl.exe -k "https://$pvs/vars?name=/sys/info/serialnum"
```
```powershell
curl.exe -k "https://$pvs/vars?name=/sys/info/ssid"
```
```powershell
curl.exe -k "https://$pvs/vars?name=/sys/info/lmac"
```

Reply: `{"values" : [ { "name": "/sys/info/serialnum", "value" : "ZT1234567890123A1B2C" }],"count": 1 }`

## 2. Log in

```
GET https://<host>/auth?login
Authorization: basic base64("ssm_owner:<password>")
```

The scheme word really is lowercase `basic`. The reply sets a cookie `session=<token>`
(the same token is in the JSON body). Save it to a cookie file:

```powershell
$auth = [Convert]::ToBase64String([Text.Encoding]::ASCII.GetBytes("ssm_owner:$pw"))
```
```powershell
curl.exe -k -c pvs-cookie.txt -H "Authorization: basic $auth" "https://$pvs/auth?login"
```

On tested firmware the session token stays the same across logins. Requests without a valid
session answer HTTP 400/401/500; pypvs and libpvs then log in again and retry once.
That's why you see `No PVS session yet, or it expired: logging in` in the pvsapp log (pypvs logs
the warning `Unauthorized access. Retrying login...`); it's normal.

## 3. Read variables

There are two ways to ask for variables. Both work with POST (what pypvs/libpvs send)
or GET with a query string (easier by hand):

| Ask for | POST body | GET equivalent |
|---|---|---|
| one variable | `name=/sys/info/uptime` | `/vars?name=/sys/info/uptime` |
| every variable under a prefix | `match=/sys/devices/inverter/` | `/vars?match=/sys/devices/inverter/` |

```powershell
curl.exe -k -b pvs-cookie.txt "https://$pvs/vars?name=/sys/info/uptime"
```
```powershell
curl.exe -k -b pvs-cookie.txt "https://$pvs/vars?match=/sys/devices/inverter/"
```
```powershell
curl.exe -k -b pvs-cookie.txt "https://$pvs/vars?match=/sys"
```

The last one dumps **everything** (about 200 variables on a PVS6 with microinverters). The POST form, exactly as libpvs sends it:

```powershell
curl.exe -k -b pvs-cookie.txt -H "Content-Type: text/plain; charset=utf-8" --data-binary "match=/sys/devices/meter/" "https://$pvs/vars"
```

The body is just `key=value`, not URL-encoded. pypvs builds it as `"".join(f"{k}={v}")`.
Every reply has the same shape: `{"values": [{"name": ..., "value": ...}, ...], "count": N}`.
All values are strings, including numbers.

### Without curl: pvs-cli

`windows\build\pvs-cli.exe` (on Linux, `linux/build/pvs-cli`) does the login for you:

```powershell
.\windows\build\pvs-cli.exe -h $pvs -p $pw vars /sys/devices/inverter/
```
```powershell
.\windows\build\pvs-cli.exe -h $pvs -p $pw var /sys/info/uptime
```
```powershell
.\windows\build\pvs-cli.exe -h $pvs -p $pw update
```

Add `-v` before the command for debug logging that shows every request.

## 4. What the variables mean

### Device list layout

```
/sys/devices/<class>/<index>/<field>
```

`<class>` is `inverter`, `meter`, `ess` or `transfer_switch`. `<index>` only groups the
fields of one device. **It is not stable**: the PVS reorders its inverters over time, so the
same panel can appear at different indexes. Identify devices by their `sn` field instead.

This tree lists **only devices that have sent a measurement** since the PVS started. A
microinverter that never reports, for example because it has failed, does not appear here at
all; see [section 5](#5-the-full-device-list-legacy-dl_cgi) for the list that includes it.

### Inverter fields (`/sys/devices/inverter/N/...`)

| Field | Meaning | Unit | libpvs / pypvs name |
|---|---|---|---|
| `sn` | microinverter serial | | `serial_number` |
| `prodMdlNm` | model (`AC_Module_Type_D`) | | `model` |
| `msmtEps` | time of this measurement (UTC, `YYYY-MM-DDTHH:MM:SSZ`); updates every 5 min | | `last_report_date` |
| `p3phsumKw` | AC output power | kW | `last_report_kw` |
| `vln3phavgV` | AC voltage | V | `last_report_voltage_v` |
| `i3phsumA` | AC current | A | `last_report_current_a` |
| `freqHz` | grid frequency | Hz | `last_report_frequency_hz` |
| `tHtsnkDegc` | heatsink temperature | °C | `last_report_temperature_c` |
| `ltea3phsumKwh` | lifetime energy | kWh | `lte_kwh` |
| `vMppt1V` | DC voltage from the panel | V | `last_mppt_voltage_v` |
| `iMppt1A` | DC current from the panel | A | `last_mppt_current_a` |
| `pMppt1Kw` | DC power from the panel | kW | `last_mppt_power_kw` |

### Meter fields (`/sys/devices/meter/N/...`)

The PVS6 has two built-in meters. The serial and model end in **`p`** for the
**production** meter (CT on the solar circuit) and **`c`** for the **consumption**
meter (CTs on the main feed).

| Field | Meaning | Unit |
|---|---|---|
| `p3phsumKw`, `p1Kw`, `p2Kw` | real power total / leg 1 / leg 2 | kW |
| `q3phsumKvar`, `s3phsumKva`, `totPfRto` | reactive, apparent power, power factor | kvar, kVA, ratio |
| `v12V`, `v1nV`, `v2nV` | voltage L1–L2, L1–N, L2–N | V |
| `i1A`, `i2A` | current per leg | A |
| `netLtea3phsumKwh` | net lifetime energy (production meter: total solar kWh) | kWh |
| `posLtea3phsumKwh`, `negLtea3phsumKwh` | lifetime imported / exported (consumption meter) | kWh |
| `ctSclFctr` | CT scale factor | |
| `freqHz`, `msmtEps`, `sn`, `prodMdlNm` | as for inverters | |

### Live data (`/sys/livedata/...`)

`pv_p`, `net_p`, `site_load_p` in kW (net positive = importing); `pv_en`, `net_en`,
`site_load_en` lifetime kWh; `ess_*`, `soc`, `backupTimeRemaining` for batteries
(`nan` without one); `midstate` for a transfer switch; `time` as Unix seconds.

### System (`/sys/info/...`, `/sys/pvs/...`)

`serialnum`, `model` (PVS6), `hwrev`, `sw_rev` (firmware), `uptime` (s), `lmac`,
`ram_usage`/`flash_usage`/`cpu_usage` (%), `sys_type` (PV-only), `ssid`/`wpa_key`
(the PVS's own Wi-Fi hotspot), `/sys/pvs/flashwear_type_b` (hex, ×10 = % flash wear).

## 5. The full device list (legacy dl_cgi)

**pypvs never reads this.** The varserver tree `/sys/devices/inverter/...` only lists an
inverter **after it has sent a measurement**. The legacy device list shows **every device
the PVS has commissioned**, including microinverters that never report:

```powershell
curl.exe -k -b pvs-cookie.txt "https://$pvs/cgi-bin/dl_cgi/devices/list"
```

(Without a valid session it answers `403 Unauthorized`; log in first as in step 2.)
Or let pvs-cli do it:

```powershell
.\windows\build\pvs-cli.exe -h $pvs -p $pw devices
```
```powershell
.\windows\build\pvs-cli.exe -h $pvs -p $pw devices-raw
```

A registered inverter that has sent no data since the PVS last started has no `DATATIME` and
no measurement fields (the list is rebuilt at boot). Important fields per inverter:

| Field | Meaning |
|---|---|
| `SERIAL`, `MODEL`, `PANEL` | microinverter serial, inverter model, panel model (`SPR-X21-345-D-AC`) |
| `STATE` / `STATEDESCR` | `working` or `error`. **Every** AC module reports `error` at night (no sun), so compare in daylight. |
| `DATATIME` | time of the last measurement, `YYYY,MM,DD,hh,mm,ss` UTC. **Missing = nothing since the PVS started.** |
| `ltea_3phsum_kwh`, `p_3phsum_kw`, `v_mppt1_v`, ... | the same measurements as the varserver fields, in snake_case |
| `SWVER`, `hw_version` | inverter firmware / hardware |

### Can a silent inverter be queried directly?

No, not from the local network. The microinverters have no IP address: the PVS talks to them over
the building's AC wiring (powerline, `interface: mime` in the list). The modules power their
electronics from the panel, so at night all of them are off. The owner login (`ssm_owner`)
only gets the endpoints listed here. Anything per-device (`/cgi-bin/dl_cgi/devices/<serial>`,
`/devices/detail`, ...) answers `403`, and `?serial=` on the list is ignored. Re-running device
discovery or re-polling a specific inverter is an installer function (SunStrong's installer
tools). The only owner-visible sign of the PVS trying is the data logger's own entry in the
list: `dl_comm_err` counts failed polls, and pvsapp records it in `datalogger_stats`.

Other legacy endpoints (all `GET`, under `/cgi-bin/dl_cgi`): `/supervisor/info` (PVS
firmware details), `/communication/interfaces` (Wi-Fi/cell/PLC status and signal),
`/network/interfaces`, `/network/powerProduction` (`"On"` = production enabled).
The old `?Command=DeviceList` form is disabled (403) on current firmware.

## 6. Live WebSocket (no login)

The PVS pushes live power about once a second on `ws://<host>:9002`. It must be enabled
first (pypvs and libpvs do this before every connection attempt):

```powershell
curl.exe -k -b pvs-cookie.txt -H "Content-Type: text/plain; charset=utf-8" --data-binary "set=/sys/telemetryws/enable=1" "https://$pvs/vars"
```

Messages look like:

```json
{"notification": "power", "params": {"time": 1750000000, "pv_p": 2.41, "pv_en": 18250.12,
 "net_p": -1.95, "net_en": -2104.55, "site_load_p": 0.46, "site_load_en": 16145.57, ...}}
```

Watch it without writing code:

```powershell
.\windows\build\pvs-cli.exe -h $pvs -p $pw ws 30
```

## 7. Log out

`GET /auth?logout` (documented by SunStrong; pypvs never calls it, and neither does libpvs).
