# SPDX-License-Identifier: AGPL-3.0-or-later
"""Independent audit: is libpvs / pvsapp missing anything the PVS exposes?

Talks to the PVS with plain HTTPS from Python's standard library (no libpvs,
no pypvs), then compares with what pvsapp is serving on http://localhost:8080.

  1. Enumerates the whole varserver namespace visible to the owner login by
     running substring "match" queries for every letter, digit and symbol,
     and unions the results (a single match=/sys can't prove nothing else exists).
  2. Pulls the legacy device list (/cgi-bin/dl_cgi/devices/list).
  3. Groups every inverter-related value by serial number, from both sources.
  4. Compares with pvsapp's /api/vars, /api/state and /api/devices.
  5. Recomputes the energy cross-check from raw numbers only.

All requests are read-only GETs.

Usage:  python tests\\audit_raw.py <host> <password> [app_url]
"""
import base64
import collections
import http.cookiejar
import json
import ssl
import string
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

host, pw = sys.argv[1], sys.argv[2]
app = sys.argv[3] if len(sys.argv) > 3 else "http://localhost:8080"
base = f"https://{host}"
ctx = ssl.create_default_context()
ctx.check_hostname = False
ctx.verify_mode = ssl.CERT_NONE
jar = http.cookiejar.CookieJar()
opener = urllib.request.build_opener(urllib.request.HTTPSHandler(context=ctx), urllib.request.HTTPCookieProcessor(jar))


def get(path, auth=False):
    req = urllib.request.Request(base + path)
    if auth:
        req.add_header("Authorization", "basic " + base64.b64encode(f"ssm_owner:{pw}".encode()).decode())
    try:
        with opener.open(req, timeout=120) as r:
            return r.status, r.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode("utf-8", "replace")


def local(path):
    with urllib.request.urlopen(app + path, timeout=120) as r:
        return json.loads(r.read())


st, _ = get("/auth?login", auth=True)
print(f"login: HTTP {st}")

# ---- 1. enumerate the varserver namespace --------------------------------
names = {}
probes = list(string.ascii_lowercase + string.digits + "/_-.") + list(string.ascii_uppercase)
for ch in probes:
    st, body = get("/vars?" + urllib.parse.urlencode({"match": ch}))
    if st == 200:
        for v in json.loads(body).get("values", []):
            names[v["name"]] = v["value"]
    time.sleep(0.3)  # be gentle with the PVS CPU
st, body = get("/vars?" + urllib.parse.urlencode({"match": "/sys"}))
sys_count = len(json.loads(body)["values"]) if st == 200 else None
roots = collections.Counter("/".join(n.split("/")[:3]) for n in names)
print(f"\n[1] varserver: {len(names)} distinct variables visible to ssm_owner "
      f"(match=/sys alone returns {sys_count})")
for r, c in sorted(roots.items()):
    print(f"      {r:<28} {c}")
outside = sorted(n for n in names if not n.startswith("/sys"))
if outside:
    print("    variables outside /sys:")
    for n in outside:
        print(f"      {n} = {names[n][:80]}")

# serials mentioned anywhere in any variable value or name
inv_serials_vars = {v for n, v in names.items() if n.startswith("/sys/devices/inverter/") and n.endswith("/sn")}
print(f"    inverter serials in varserver: {len(inv_serials_vars)}")

# ---- 2. legacy device list -----------------------------------------------
st, body = get("/cgi-bin/dl_cgi/devices/list")
devs = json.loads(body)["devices"]
inv_list = {d["SERIAL"]: d for d in devs if d.get("DEVICE_TYPE") == "Inverter"}
pvs_entry = next((d for d in devs if d.get("DEVICE_TYPE") == "PVS"), {})
print(f"\n[2] device list: HTTP {st}, {len(devs)} devices, {len(inv_list)} inverters")
silent = sorted(s for s, d in inv_list.items() if "DATATIME" not in d)
print(f"    inverters without DATATIME (no measurement since PVS start): {silent}")
print(f"    PVS uptime {int(pvs_entry.get('dl_uptime', 0)) / 3600:.1f} h, "
      f"comm errors {pvs_entry.get('dl_comm_err')}, stats time {pvs_entry.get('DATATIME')}")
other_fields = sorted(set(k for d in inv_list.values() for k in d) - {"SERIAL"})
print(f"    inverter fields offered: {other_fields}")

# does anything at all mention the silent serials?
for s in silent:
    hits = [n for n, v in names.items() if s in n or s in str(v)]
    raw_hits = body.count(s)
    print(f"    {s}: in varserver {len(hits)} times, in device list {raw_hits} time(s)")

# ---- 3. cross-source agreement for each reporting inverter ------------------
print("\n[3] per-inverter agreement (varserver vs device list):")
by_idx = collections.defaultdict(dict)
for n, v in names.items():
    p = n.split("/")
    if len(p) >= 6 and p[3] == "inverter":
        by_idx[p[4]][p[5]] = v
vs = {d["sn"]: d for d in by_idx.values()}
mism = 0
for sn, d in sorted(vs.items()):
    l = inv_list.get(sn)
    if not l:
        print(f"    {sn}: in varserver but NOT in device list")
        mism += 1
        continue
    a, b = float(d["ltea3phsumKwh"]), float(l.get("ltea_3phsum_kwh", "nan"))
    if abs(a - b) > 0.01:
        print(f"    {sn}: lifetime differs varserver {a} vs list {b}")
        mism += 1
print(f"    {len(vs)} inverters in varserver, all present in device list with matching lifetime kWh: {mism == 0}")

# ---- 4. compare with what pvsapp collected --------------------------------
print("\n[4] pvsapp vs raw PVS:")
try:
    av = local("/api/vars")
    app_names = {n for n, _ in av["vars"]}
    sys_names = {n for n in names if n.startswith("/sys")}
    print(f"    /api/vars has {len(app_names)} vars; raw /sys namespace {len(sys_names)}; "
          f"missing from app: {sorted(sys_names - app_names)[:10]}")
    s = local("/api/state")
    app_inv = {i["serial_number"] for i in s["inverters"]}
    app_reg = {i["serial_number"] for i in s.get("registered_inverters", [])}
    print(f"    app telemetry inverters {len(app_inv)} == raw varserver {len(vs)}: {app_inv == set(vs)}")
    print(f"    app registered inverters {len(app_reg)} == raw device list {len(inv_list)}: {app_reg == set(inv_list)}")
    print(f"    app meters: {[m['serial_number'] for m in s['meters']]}")
except Exception as e:  # app not running
    print(f"    (pvsapp not reachable: {e})")

# ---- 5. energy cross-check from raw values only ----------------------------
pv_en = float(names.get("/sys/livedata/pv_en", "nan"))
inv_sum = sum(float(d["ltea3phsumKwh"]) for d in vs.values())
meters = collections.defaultdict(dict)
for n, v in names.items():
    p = n.split("/")
    if len(p) >= 6 and p[3] == "meter":
        meters[p[4]][p[5]] = v
print("\n[5] raw totals right now:")
for m in meters.values():
    print(f"    meter {m.get('sn')}: netLtea3phsumKwh={m.get('netLtea3phsumKwh')} ct={m.get('ctSclFctr')} "
          f"p={m.get('p3phsumKw')} kW")
print(f"    /sys/livedata/pv_en = {pv_en}")
print(f"    sum of {len(vs)} inverter lifetimes = {inv_sum:.3f} kWh")
