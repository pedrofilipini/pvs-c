# libpvs: C API reference

libpvs is a C port of **pypvs 0.2.9**, SunStrong's Python library for the PVS5/PVS6 local
API. Every public class and function has a C counterpart with the same behaviour, verified
field by field against pypvs on a live PVS6 with `tests\parity.py`.

Firmware: the same minimums as pypvs, **PVS6 2025.06, build 61839** and **PVS5 2025.11, build
5412**; older firmware isn't supported. Tested on a PVS6 with 2025.10.20, build 61846.

* Header: `include\pvs.h` (everything public is in there, with comments)
* Library: `build\libpvs.a`. Link with `-lwinhttp`.
* Dependencies: none beyond Windows (WinHTTP does HTTPS and WebSocket).

```c
#include "pvs.h"
// gcc -Iinclude my.c build\libpvs.a -lwinhttp -o my.exe
```

## How Python concepts map to C

| Python | C |
|---|---|
| `async def f()` | ordinary blocking function |
| raising an exception | returning a `pvs_err` code; message from `pvs_last_error()` |
| `None` for a number | `NAN` (test with `PVS_IS_NONE(x)`) |
| `None` for a string | `NULL` |
| `dict[str, str]` of varserver vars | `pvs_vars` (ordered list of name/value) |
| `dict[serial, PVSInverter]` | array `pvs_inverter_t *inverters` + `n_inverters` (insertion order kept) |
| asyncio background task (WebSocket) | a Windows thread; callbacks run on it |
| a function returning a "remover" callable | add function returns an id; call the matching remove function |
| `logging` | `pvs_set_log_handler()` / `pvs_set_log_level()`; logger names match pypvs (`pypvs.pvs_fcgi`, ...) |

## Errors (`exceptions.py`)

| Code | Python exception | When |
|---|---|---|
| `PVS_OK` | | success |
| `PVS_ERR` | `PVSError` | network failure, bad JSON ("General error") |
| `PVS_ERR_FIRMWARE_CHECK` | `PVSFirmwareCheckError` | `discover()` could not read serial/ssid/lmac |
| `PVS_ERR_AUTHENTICATION` | `PVSAuthenticationError` | login failed (even after retry) |
| `PVS_ERR_PROBE_FAILED` | `PVSProbeFailed` | no gateway updater succeeded |
| `PVS_ERR_COMMUNICATION` | `PVSCommunicationError` | HTTP status other than 200/400/401/500 |
| `PVS_ERR_DATA_FORMAT` | `PVSDataFormatError` | reply had no `values` / `value` |
| `PVS_ERR_FCGI_LOGIN`, `PVS_ERR_FCGI_POST` | `PVSFCGIClientLoginError`, `...PostError` | from the low-level client only |
| `PVS_ERR_KEY`, `_INDEX`, `_TYPE`, `_VALUE`, `_ATTRIBUTE` | `KeyError`, `IndexError`, ... | same situations where pypvs would raise these |

* `pvs_err_name(e)`: the Python class name, e.g. `"PVSAuthenticationError"`
* `pvs_err_is_endpoint_probe(e)`: membership of `ENDPOINT_PROBE_EXCEPTIONS`
* `pvs_err_is_pvs_error(e)`: would `except PVSError` catch it?
* `pvs_last_error()`: message of the last error on this thread

## The PVS object (`pvs.py`)

| C | Python | What it does |
|---|---|---|
| `pvs_t *pvs_new(host, user, password)` | `PVS(session, host, user="ssm_owner", password)` | Create. `user` NULL → `ssm_owner`. No network yet. |
| `pvs_free(p)` | | Free everything. |
| `pvs_set_host(p, host)` / `pvs_host(p)` | `pvs.host = ...` | Changing the host updates the client URL (`https://<host>`). |
| `pvs_update_clients(p)` | `update_clients()` | Re-apply the URL to the HTTP client. |
| `pvs_discover(p)` | `discover()` | Reads `/sys/info/serialnum`, `ssid`, `lmac` (no login needed) and stores the serial for login. |
| `pvs_setup(p, password)` | `setup(auth_password)` | `discover()` if needed, set password, then read `/sys/info/uptime` to prove the login works. |
| `pvs_validate(p)` | `validate()` | Re-reads firmware info; `PVS_OK` means True. |
| `pvs_probe(p)` | `probe()` | Runs every registered updater's probe and remembers which devices exist. |
| `pvs_update(p, &data)` | `update()` | Probes if needed, then runs each updater and returns a fresh `pvs_data_t` (owned by `p`, valid until the next update). |
| `pvs_data(p)` | `pvs.data` | Last result. |
| `pvs_get_varserver(p, endpoint, params, &json)` | `getVarserver()` | Raw POST; converts low-level errors to PVS errors exactly as pypvs. |
| `pvs_get_varserver_var(p, name, &value)` | `getVarserverVar(name)` | One variable as a string (caller `free()`s). |
| `pvs_get_varserver_vars(p, match, &vars)` | `getVarserverVars(match)` | All variables under a prefix (`pvs_vars_free()` afterwards). |
| `pvs_enable_telemetry_websocket(p)` | `enable_telemetry_websocket()` | Sends `set=/sys/telemetryws/enable=1`. |
| `pvs_get_websocket(p, port)` | `get_websocket(port=9002)` | WebSocket client pre-wired to call the enable function before each connect. |
| `pvs_serial_number(p)` | `serial_number` | |
| `pvs_supported_features(p)` | `supported_features` | Bitmask of `PVS_FEATURE_*`; `-1` if never probed (pypvs asserts). |
| `pvs_generate_client_reference_id(p, &out)` | `generate_client_reference_id()` | See *Differences* below. |
| `pvs_get_firmware(p)`, `pvs_get_fcgi_client(p)` | `_firmware`, `fcgi_client` | Access to the inner objects. |

Feature bits (`SupportedFeatures`): `PVS_FEATURE_GATEWAY 1`, `INVERTERS 2`, `METERING 4`,
`ESS 8`, `TRANSFER_SWITCH 16`. A typical PV-only PVS6 reports `7` (gateway + inverters + metering).

### Minimal program

```c
#include <stdio.h>
#include "pvs.h"

int main(void) {
    pvs_t *p = pvs_new("192.168.1.50", NULL, NULL);   /* NULL password: derived from the serial */
    const pvs_data_t *d;
    if (pvs_setup(p, NULL) || pvs_update(p, &d)) {
        printf("error: %s\n", pvs_last_error());
        return 1;
    }
    for (size_t i = 0; i < d->n_inverters; i++)
        printf("%s  %.0f W  %.1f kWh\n", d->inverters[i].serial_number,
               d->inverters[i].last_report_kw * 1000, d->inverters[i].lte_kwh);
    pvs_free(p);
    return 0;
}
```

`examples\pvs_cli.c` is a complete, commented example that uses almost every function.

## Data models (`models/*.py`)

All are plain structs filled by a `*_from_varserver(const pvs_vars *data, T *out)` function
with pypvs's defaults: a missing or unparsable number becomes `0.0` (`ctSclFctr` → `1.0`),
a missing string becomes `""`, and an unparsable `msmtEps` becomes `0`.

| Struct | Python | Fields (see `pvs.h` for all) |
|---|---|---|
| `pvs_gateway_t` | `PVSGateway` | model, pvs_type, hardware_version, software_version, uptime_s, mac, ram/flash/cpu_usage_percent |
| `pvs_inverter_t` | `PVSInverter` | serial_number, model, last_report_date, last_report_kw/voltage_v/current_a/frequency_hz/temperature_c, lte_kwh, last_mppt_voltage_v/current_a/power_kw |
| `pvs_meter_t` | `PVSMeter` | power_3ph_kw, voltage_3ph_v, current_3ph_a, freq_hz, lte_3ph_kwh, ct_scale_factor, i1_a, i2_a, neg/net/pos_lte_kwh, p1_kw, p2_kw, q3phsum_kvar, s3phsum_kva, tot_pf_ratio, v12_v, v1n_v, v2n_v |
| `pvs_ess_t` | `PVSESS` | op_mode, soc_val/customer_soc_val/soh_val (×100 → %), battery temps/voltages/limits |
| `pvs_transfer_switch_t` | `PVSTransferSwitch` | mid_state, pvd1_state, temperature_c, grid/load voltages, v_supply_v |
| `pvs_data_t` | `PVSData` | gateway, inverters[], meters[], ess[], transfer_switches[], raw[] |
| `pvs_live_data_t` | `PVSLiveData` | time, pv_p, pv_en, net_p, net_en, site_load_p, site_load_en, ess_en, ess_p, soc, backup_time_remaining, midstate |
| `pvs_common_properties` | `CommonProperties` | production_fallback_list |

`pvs_data_t.raw` holds the grouped raw variables per prefix (`PVSData.raw`), and
`pvs_data_raw_equal(a, b)` compares two updates so you can skip work when nothing changed.
For device lists, `raw[i].indexes[k]` is the PVS index of item `k`.

Live-data helpers: `pvs_live_data_from_varserver()`, `pvs_live_data_get(ld, "/sys/livedata/pv_p", &v)`,
`pvs_live_data_parse_numeric()`, `pvs_live_data_parse_timestamp()` (seconds or milliseconds
auto-detected, like pypvs), and the field table `PVS_LIVEDATA_FIELD_DEFINITIONS`.

Coercion helpers (`varserver_coerce.py`): `pvs_float_var`, `pvs_int_var`, `pvs_str_var`.
They follow Python's `float()`/`int()` rules exactly: whitespace allowed, `1_000` allowed,
hex rejected, `int("7.9")` fails.

## Updaters (`updaters/*.py`)

Five built-in updaters run in this order: `PVS_GATEWAY_UPDATER`, `PVS_PRODUCTION_INVERTERS_UPDATER`,
`PVS_PRODUCTION_METERS_UPDATER`, `PVS_ESS_UPDATER`, `PVS_TRANSFER_SWITCH_UPDATER`.

* The gateway updater is always present and reads 9 `/sys/info/*` variables one by one.
* Each device updater probes with `match=/sys/devices/<class>/`. Any error in
  `ENDPOINT_PROBE_EXCEPTIONS` means "not installed". On a system without a battery or transfer
  switch those probes get HTTP 400, which triggers one login retry (visible in the log). This matches pypvs.
* On update, a device updater groups `/sys/devices/<class>/<idx>/<field>` by `idx`, sorts by index,
  stores `raw[prefix]`, and builds the models keyed by `sn`. Failures to fetch or group are logged and
  skipped, like pypvs; a device without `sn` returns `PVS_ERR_KEY`, like pypvs's `KeyError`.

Add your own (`register_updater`):

```c
static pvs_err my_probe(pvs_updater *self, unsigned discovered, unsigned *out) {
    *out = PVS_FEATURE_GATEWAY;          /* non-zero = "present" (0 = None) */
    return PVS_OK;
}
static pvs_err my_update(pvs_updater *self, pvs_data_t *data) {
    char *v;
    pvs_err e = self->request_var(self->request_ctx, "/sys/pvs/flashwear_type_b", &v);
    if (!e) { printf("flash wear %s\n", v); free(v); }
    return PVS_OK;
}
static const pvs_updater_class MY = { "MyUpdater", my_probe, my_update, NULL };

pvs_register_updater(&MY);      /* before pvs_probe() */
pvs_unregister_updater(&MY);    /* the "remover" */
```

`pvs_group_device_vars()` is the shared grouping helper if you write a device updater.

## WebSocket (`pvs_websocket.py`)

```c
static void on_live(const char *const *changed, size_t n, void *user) {
    pvs_live_data_t ld;
    if (pvs_ws_live_data((pvs_websocket *)user, &ld))
        printf("solar %.3f kW, grid %.3f kW\n", ld.pv_p, ld.net_p);
}
...
pvs_websocket *ws = pvs_get_websocket(p, 9002);
pvs_ws_add_listener(ws, on_live, ws);   /* runs on the websocket thread */
pvs_ws_connect(ws);                     /* returns immediately */
...
pvs_ws_free(ws);                        /* disconnects and joins the thread */
```

| C | Python |
|---|---|
| `pvs_ws_new(host, port, enable_cb, user)` | `PVSWebSocket(host, port, enable_callback)` |
| `pvs_ws_connect` / `pvs_ws_disconnect` | `connect()` / `disconnect()` |
| `pvs_ws_live_data(ws, &out)` | `live_data` (returns 0 for None; copies under a lock) |
| `pvs_ws_is_connected`, `pvs_ws_state` | `is_connected`, `state` |
| `pvs_ws_add_listener` / `pvs_ws_remove_listener` | `add_listener` → remover |
| `pvs_ws_add_state_listener` / `..._remove_...` | `add_state_listener` → remover |
| `pvs_ws_set_host(ws, host)` | not in pypvs: connect to `host` from the next (re)connection on, for when the PVS's address changed (thread-safe) |

The reconnect behaviour is the same as pypvs: up to 3 quick retries 2 s apart, then backoff of
5 s × 2ⁿ (capped at 300 s) with ±20 % jitter. A connection silent for 90 s is closed and
reopened. Listeners only fire when a value actually changed, with the set of changed paths.

## Low-level HTTP client (`pvs_fcgi.py`)

`pvs_fcgi_client_new/free`, `_set_pvs_url`, `_set_pvs_details(serial)`, `_login(headers)`,
`_login_basic()`, `_execute_post_request(endpoint, params, &json)`, `_cookies()`.
Same rules as pypvs: TLS certificate not checked; POST body is `key=value` joined without
separators; on 400/401/500 it logs in once and retries. The client is protected by a lock
because the WebSocket thread uses it too.

`pvs_json_parse/free/get/at` and `pvs_json_to_pystr` (prints a value the way Python's
`str()` would) are exposed for working with raw replies.

## Extension: the full device list (not in pypvs)

pypvs builds its inverter list from `/sys/devices/inverter/<idx>/<field>`. The PVS only
creates those variables after an inverter has sent a measurement, so **a commissioned
microinverter that never reports is invisible to pypvs**. libpvs adds a reader for the
PVS's legacy device list, which includes them. This is an addition; everything that mirrors pypvs is unchanged.

| C | What it does |
|---|---|
| `pvs_get_device_list(p, &list)` | `GET /cgi-bin/dl_cgi/devices/list` with the same login/retry rules; fills `pvs_device_list` |
| `pvs_device_list_free(&list)` | free it |
| `pvs_get_dl_cgi(p, endpoint, &json)` | any other legacy endpoint, e.g. `"/cgi-bin/dl_cgi/supervisor/info"` |
| `pvs_fcgi_client_execute_get_request(c, endpoint, &json)` | the low-level authenticated GET (a 403 also triggers re-login) |

Each `pvs_device_t` has `serial`, `device_type` (`"PVS"`, `"Power Meter"`, `"Inverter"`),
`type`, `model`, `panel`, `state`, `state_descr`, `sw_version`, `hw_version`,
**`has_data`** (0 = never reported), `data_time`, `lifetime_kwh`, `power_kw`, and
`fields`, which holds every field exactly as the PVS sent it.

```c
pvs_device_list l;
if (pvs_get_device_list(p, &l) == PVS_OK) {
    for (size_t i = 0; i < l.count; i++)
        if (!strcmp(l.items[i].device_type, "Inverter") && !l.items[i].has_data)
            printf("silent inverter: %s\n", l.items[i].serial);
    pvs_device_list_free(&l);
}
```

## Extension: finding the PVS on the network (not in pypvs)

`src/pvs_find.c` looks for PVSs on the computer's local networks, for a setup screen's *Find
automatically* button or to follow a PVS whose address changed. pvsapp uses it for both.

```c
pvs_found f[8];
int devices = 0;
int n = pvs_find_on_network(f, 8, &devices);   /* takes a few seconds */
for (int i = 0; i < n; i++)
    printf("PVS %s at %s\n", f[i].serial, f[i].host);
```

| C | What it does |
|---|---|
| `pvs_find_on_network(out, max, &devices)` | Tries HTTPS (port 443) on every address of each private /24 network this computer is on (at most 4 networks), plus `172.27.153.1` (the PVS's installer port, for a computer cabled to it); asks each device that answers for its serial number the way `pvs_discover` does (no login needed). Fills up to `max` entries of `out` (`host`, `serial`) and returns how many PVSs it found; `*devices` (may be `NULL`) is how many devices answered on 443. |

Call it from a background thread. On Windows, Winsock must be started (`WSAStartup`) by the
caller. To switch an existing connection to a found address, call `pvs_set_host(p, host)`
and, if you use the WebSocket, `pvs_ws_set_host(ws, host)`; check the serial first, so that
you never switch to a different PVS.

## Differences from pypvs

All differences are deliberate and small:

1. **`generate_client_reference_id`**: pypvs references `self._token_secret`, which is never
   defined, so it always raises `AttributeError`. libpvs returns `PVS_ERR_ATTRIBUTE` the same
   way unless you call `pvs_set_token_secret()`, in which case it computes the id as the
   Python code intended: `base64("<serial>:<secret>")` with `=` replaced by `-`.
2. **`setup()`** in pypvs tries to turn `PVSFCGIClientPostError` into `PVSAuthenticationError`,
   but the error has already been converted, so that branch never runs. libpvs reproduces the
   effective behaviour and just returns the error as-is.
3. **Thread safety**: the HTTP client has a lock (asyncio was single-threaded; C needs it).
4. **`disconnect()`** waits up to 15 s for the WebSocket thread to stop (pypvs gives the task 2 s)
   so the thread never outlives the object.
5. **Keep-alive**: aiohttp sends WebSocket pings every 30 s; WinHTTP sends its own keep-alive
   frames on the same 30 s default. The 90 s stale-connection check is identical.
6. **Stale HTTP connections**: the PVS's web server drops idle keep-alive connections. When
   that races with the next request, WinHTTP fails with "invalid server response" (or
   "connection error") before any reply arrives. libpvs resends such a request once on a fresh
   connection (logged at DEBUG level). aiohttp does the same silently.
7. Not ported: the Python-only `StrEnum` shim. `PhaseNames`/`PHASENAMES` become `PVS_PHASE_*`/`PVS_PHASENAMES`.

## Building

The library is the same on Windows, Linux and macOS: `src/` plus one network transport per platform
(`windows/http_win.c` with WinHTTP, `linux/http_curl.c` and `macos/http_curl.c` with libcurl), and `src/compat.c` for
locks, threads and time.

Windows, from the project folder (requires MinGW-w64 `gcc` on `PATH`, for example from
[WinLibs](https://winlibs.com/) or MSYS2):

```powershell
.\windows\build.bat
```

Produces `windows\build\libpvs.a`, `pvs-cli.exe`, `test_unit.exe` and `pvsapp.exe`. Link your
own program with `windows\build\libpvs.a -lwinhttp -static`, and add `-lws2_32 -liphlpapi` if
it calls `pvs_find_on_network`.

Linux (requires `gcc`, `make`, and the libcurl and SQLite development files):

```bash
cd linux && make
```

Produces `linux/build/libpvs.a`, `pvs-cli`, `test_unit` and `pvsapp`. Link your own program with
`linux/build/libpvs.a -lcurl -lm -pthread`.

macOS (requires Apple's Command Line Tools: `xcode-select --install`; written but not yet tested):

```bash
cd macos && make
```

Produces the same files in `macos/build/`. Link with `macos/build/libpvs.a -lcurl -lm -pthread`.

## Tests

```powershell
.\windows\build\test_unit.exe
```

53 offline checks of the Python-compatibility details (coercion, grouping, timestamps, JSON).

```powershell
python tests\parity.py <pvs-ip> <password>
```

Live comparison against the original pypvs (requires `pip install pypvs` for this test only).

```powershell
python tests\audit_raw.py <pvs-ip> <password>
```

Independent audit that uses neither libpvs nor pypvs, only Python's standard library.
It enumerates every variable the owner login can see (substring searches for every
letter, digit and symbol), pulls the device list, and checks that pvsapp shows the same
inverters, meters and variables. Use it whenever you suspect the software is missing data.
