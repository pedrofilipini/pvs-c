# SPDX-License-Identifier: AGPL-3.0-or-later
"""A stand-in for pvsapp that serves the dashboard (web/) with made-up data, for the
screenshots in the docs. Nothing here comes from a real system: the serials, addresses and
every reading are invented, from formulas and a fixed random seed, so the pictures are the
same each time.

    python docs/screenshots/demo_server.py [port]        (default 8790)

then open http://localhost:8790/. The page's clock is set to the demo's time, June 18, 2026,
3:40 PM local time, and keeps ticking from there. Add ?theme=light or ?theme=dark to the
address to pick the colours (stored like the header's button does).
make_screenshots.py starts this and takes the pictures."""
import datetime as dt, functools, http.server, json, math, os, random, sys, time, urllib.parse

WEB = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "web")
DEMO_NOW = dt.datetime(2026, 6, 18, 15, 40, 0).timestamp()
STARTED = time.time()
now = lambda: DEMO_NOW + (time.time() - STARTED)

# ---- the made-up system: 12 panels of 360 W on three rows, all reporting -----------------
PANELS = [f"10000000000{n:04d}" for n in range(101, 113)]            # 100000000000101 ...
LAYOUT = " / ".join(" ".join(sn[-2:] for sn in PANELS[r * 4:r * 4 + 4]) for r in range(3))
PANEL_FACTOR = {sn: f for sn, f in zip(PANELS, [1.0, .99, 1.01, .98, 1.0, .97, 1.02, 1.0, .96, .99, .93, .98])}
CAP_KW = len(PANELS) * 0.360
FIRST_OWN_DAY = dt.date(2024, 3, 1)          # pvsapp's own records start here
IMPORT_FROM = (2019, 6)                      # an "exported" monthly history before that


def panel_day_kwh(d, sn, pv):
    """a panel's share of a day's solar: a little day-to-day scatter, and panel ...0111 slowly
    losing output (what the Panel health chart is for)"""
    r = random.Random(d.toordinal() * 31 + int(sn[-3:]))
    f = PANEL_FACTOR[sn] * (1 + r.uniform(-.012, .012))
    if sn.endswith("111"): f *= 1 - .06 * max(0, (d - dt.date(2026, 2, 1)).days) / 137
    return round(pv / len(PANELS) * f * .97, 3)


def day_of(t): return dt.datetime.fromtimestamp(t).date()
def midnight(d): return dt.datetime(d.year, d.month, d.day).timestamp()


@functools.lru_cache(maxsize=4096)
def day_params(d):
    r = random.Random(d.toordinal() * 7919)
    clear = r.choice([1, 1, 1, .95, .9, .8, .6, .45])                  # mostly sunny
    waves = [(r.uniform(.3, 1.6), r.uniform(0, 6.3)) for _ in range(4)]
    return clear, waves, r.uniform(.85, 1.15)


def pv_kw(t):
    d = day_of(t)
    doy = d.timetuple().tm_yday
    season = math.cos(2 * math.pi * (doy - 172) / 365.25)               # 1 in June, -1 in December
    daylen, noon = 12 + 3 * season, 13.25
    h = (t - midnight(d)) / 3600
    x = (h - (noon - daylen / 2)) / daylen
    if x <= 0 or x >= 1: return 0.0
    clear, waves, _ = day_params(d)
    shape = math.sin(math.pi * x) ** 1.6
    clouds = 1.0
    if clear < 1:
        dip = sum(math.sin(a * h * 2.1 + p) for a, p in waves) / 4
        clouds = max(.15, min(1, clear + (1 - clear) * dip * 1.4))
    return round(CAP_KW * .86 * (.72 + .28 * season) * shape * clouds, 4)


def load_kw(t):
    d = day_of(t)
    h = (t - midnight(d)) / 3600
    _, _, busy = day_params(d)
    season = math.cos(2 * math.pi * (d.timetuple().tm_yday - 172) / 365.25)
    v = .32 + .06 * math.sin(t / 900)                                   # fridge and stand-by
    v += 1.1 * math.exp(-((h - 7.4) / .7) ** 2)                         # breakfast
    v += 1.6 * math.exp(-((h - 19) / 1.4) ** 2)                         # dinner and evening
    v += max(0, season) * 1.1 * math.exp(-((h - 16) / 2.2) ** 2)       # summer air conditioning
    if (int(t // 600) * 2654435761) % 97 < 6: v += .9                  # a kettle or the dryer now and then
    return round(v * busy, 4)


@functools.lru_cache(maxsize=4096)
def day_energy(d):
    """solar and home kWh of a day (5-minute steps)"""
    t0 = midnight(d)
    pv = sum(pv_kw(t0 + i * 300) for i in range(288)) / 12
    ld = sum(load_kw(t0 + i * 300) for i in range(288)) / 12
    return round(pv, 3), round(ld, 3)


def energy_until(t):
    """lifetime counters (solar, home) at time t"""
    d = day_of(t)
    key = d.toordinal()
    base = _lifetime_before(key)
    t0 = midnight(d)
    n = int((t - t0) // 300)
    pv = base[0] + sum(pv_kw(t0 + i * 300) for i in range(n)) / 12
    ld = base[1] + sum(load_kw(t0 + i * 300) for i in range(n)) / 12
    return pv, ld


@functools.lru_cache(maxsize=None)
def _lifetime_before(ordinal):
    if ordinal <= dt.date(2019, 6, 1).toordinal(): return (0.0, 0.0)
    prev = _lifetime_before(ordinal - 1) if ordinal - 1 > dt.date(2019, 6, 1).toordinal() else (0.0, 0.0)
    e = day_energy(dt.date.fromordinal(ordinal - 1))
    return prev[0] + e[0], prev[1] + e[1]


def warm_lifetime():
    o = dt.date(2019, 6, 2).toordinal()
    while o <= day_of(now()).toordinal(): _lifetime_before(o); o += 1


def iso(t): return dt.datetime.fromtimestamp(t, dt.timezone.utc).isoformat()


# ---- the API ----------------------------------------------------------------------------
def api_state(q):
    t = now()
    pv, ld = pv_kw(t), load_kw(t)
    pv_en, ld_en = energy_until(t)
    invs = []
    for i, sn in enumerate(PANELS):
        p = pv / len(PANELS) * PANEL_FACTOR[sn]
        invs.append({"serial_number": sn, "model": "AC_Module_Type_H", "index": i + 1, "last_report_date": int(t - 120 - i * 7),
                     "last_report_kw": round(p, 4), "last_report_voltage_v": 241.2, "last_report_current_a": round(p * 1000 / 241.2, 3),
                     "last_report_frequency_hz": 60.0, "last_report_temperature_c": int(24 + 30 * p / .36),
                     "lte_kwh": round(pv_en / len(PANELS) * PANEL_FACTOR[sn], 2), "last_mppt_voltage_v": 55.8,
                     "last_mppt_current_a": round(p * 1000 / 55.8 / .965, 3), "last_mppt_power_kw": round(p / .965, 4)})
    regs = [{"serial_number": sn, "state": "working", "panel": "SPR-X22-360-E-AC", "sw_version": "4.40.1", "has_data": True,
             "data_time": int(t - 120), "lifetime_kwh": v["lte_kwh"]} for sn, v in zip(PANELS, invs)]
    meter = lambda sn, model, kw, lte: {"serial_number": sn, "model": model, "last_report_date": int(t - 30), "power_3ph_kw": round(kw, 4),
        "voltage_3ph_v": 241, "current_3ph_a": round(abs(kw) * 1000 / 241, 2), "freq_hz": 60.0, "lte_3ph_kwh": round(lte, 2), "ct_scale_factor": 50 if model.endswith("p") else 100,
        "i1_a": round(abs(kw) * 500 / 120.5, 2), "i2_a": round(abs(kw) * 500 / 120.5, 2), "neg_lte_kwh": round(max(0, pv_en - ld_en) * 1.4, 2), "net_lte_kwh": round(ld_en - pv_en, 2),
        "pos_lte_kwh": round(max(0, pv_en - ld_en) * 1.4 + ld_en - pv_en, 2), "p1_kw": round(kw / 2, 4), "p2_kw": round(kw / 2, 4), "q3phsum_kvar": 0.12,
        "s3phsum_kva": round(abs(kw) + .05, 3), "tot_pf_ratio": 0.99, "v12_v": 241.3, "v1n_v": 120.6, "v2n_v": 120.7}
    return {"now": int(t), "config": {"host": "192.168.1.50", "panel_layout": LAYOUT, "expected_panels": len(PANELS), "poll_interval": 300},
            "pvs": {"serial": "ZT000000000000DEMO", "ssid": "SunPower00000", "lmac": "00:00:5e:00:53:02", "features": 7},
            "collector": {"websocket": "connected", "updated_at": iso(t - 95), "last_error": None, "last_error_at": None, "polls": 8721,
                          "poll_errors": 3, "live_rows": 1843302, "inverter_rows": 1007424, "meter_rows": 167891, "library": "libpvs 0.2.9-c1"},
            "live": {"time": int(t), "pv_p": pv, "pv_en": round(pv_en, 2), "net_p": round(ld - pv, 4), "net_en": round(ld_en - pv_en, 2),
                     "site_load_p": ld, "site_load_en": round(ld_en, 2), "ess_en": None, "ess_p": None, "soc": None, "backup_time_remaining": None, "midstate": None},
            "gateway": {"model": "PV Supervisor PVS6", "pvs_type": "PVS6", "hardware_version": "6.02", "software_version": "2025.11, Build 61839",
                        "uptime_s": 1234567.0, "mac": "00:00:5e:00:53:01", "ram_usage_percent": 34, "flash_usage_percent": 41, "cpu_usage_percent": 7,
                        "flash_wear": {"level": 2, "raw": "0x02", "since": "2026-01-12T08:00:00+00:00", "checked_at": iso(t - 3600)}},
            "inverters": invs, "registered_inverters": regs, "registered_updated_at": iso(t - 600), "registered_error": None,
            "meters": [meter("PVS6M00000000p", "PVS6M0400p", pv, pv_en), meter("PVS6M00000000c", "PVS6M0400c", ld - pv, ld_en - pv_en)],
            "ess": [], "transfer_switches": []}


def window(q):
    end = float(q.get("end", [now()])[0]); hours = float(q.get("hours", [24])[0])
    return int(end - hours * 3600), int(min(end, now()))


def api_live(q):
    s, e = window(q)
    if q.get("per_minute"):
        rows = []
        for t in range((s // 60) * 60, e, 60):
            pe, le = energy_until(t + 59)
            rows.append([t, pv_kw(t + 30), round(load_kw(t + 30) - pv_kw(t + 30), 4), load_kw(t + 30), round(pe, 2), round(le - pe, 2), round(le, 2)])
        return {"start": s, "end": e, "columns": ["t", "pv_kw", "net_kw", "load_kw", "pv_kwh", "net_kwh", "load_kwh"], "rows": rows}
    b = max(10, (e - s) // 720)
    rows = []
    for t in range((s // b) * b, e, b):
        ts = [t + b * k / 4 for k in range(4)]
        pv = sum(pv_kw(x) for x in ts) / 4; ld = sum(load_kw(x) for x in ts) / 4
        rows.append([t, round(pv, 4), round(ld - pv, 4), round(ld, 4)])
    first = midnight(FIRST_OWN_DAY)
    return {"start": s, "end": e, "bucket": b, "latest": int(now()), "earliest": int(first), "prev_latest": int(s - 1) if s > first else None,
            "columns": ["t", "pv_kw", "net_kw", "load_kw"], "rows": rows}


def api_panels(q):
    s, e = window(q)
    one = q.get("serial", [None])[0]; full = q.get("full")
    rows = []
    for t in range((s // 300) * 300 + 300, e, 300):
        pv = pv_kw(t)
        if pv <= 0: continue
        pe, _ = energy_until(t)
        for sn in PANELS if not one else [one]:
            ac = pv / len(PANELS) * PANEL_FACTOR.get(sn, 1)
            dc = ac / .965
            row = [sn, t, round(ac, 4)]
            row += [55.8, round(dc * 1000 / 55.8, 3), int(24 + 30 * ac / .36), round(pe / len(PANELS) * PANEL_FACTOR.get(sn, 1), 2)] if (one or full) else [None] * 4
            if full: row += [round(dc, 4), 241.2, round(ac * 1000 / 241.2, 3), 60.0]
            rows.append(row)
    cols = ["serial", "t", "ac_kw", "dc_v", "dc_a", "temp_c", "lte_kwh"] + (["dc_kw", "ac_v", "ac_a", "freq_hz"] if full else [])
    return {"prev_latest": iso(s - 300) if s > midnight(FIRST_OWN_DAY) else None, "start": s, "end": e, "columns": cols, "rows": rows}


def own_days():
    d, today = FIRST_OWN_DAY, day_of(now())
    while d <= today:
        yield d
        d += dt.timedelta(days=1)


def day_row(d):
    if d == day_of(now()):
        pe, le = energy_until(now()); p0, l0 = _lifetime_before(d.toordinal())
        pv, ld, last = pe - p0, le - l0, now()
    else:
        (pv, ld), last = day_energy(d), midnight(d) + 86399
    return [d.isoformat(), round(pv, 3), round(ld, 3), int(midnight(d)), int(last)]


def api_daily(q):
    days = int(q.get("days", [120])[0]); today = day_of(now())
    ds = [d for d in own_days() if (today - d).days < days]
    meter = [day_row(d) for d in ds]
    panels = [[r[0], sn, panel_day_kwh(d, sn, r[1])] for d, r in zip(ds, meter) for sn in PANELS]
    return {"meter_columns": ["day", "pv_kwh", "load_kwh", "first", "last"], "meter": meter, "panel_columns": ["day", "serial", "kwh"], "panels": panels}


def api_monthly(q):
    days = [day_row(d) for d in own_days()]
    months, years = {}, {}
    for r in days:
        for key, acc in ((r[0][:7], months), (r[0][:4], years)):
            a = acc.setdefault(key, [key, 0, 0, r[3], r[4]]); a[1] += r[1]; a[2] += r[2]; a[4] = r[4]
    rnd = lambda rows: [[k, round(a, 2), round(b, 2), f, l] for k, a, b, f, l in rows]
    hist, (y, m) = [], IMPORT_FROM
    while (y, m) < (FIRST_OWN_DAY.year, FIRST_OWN_DAY.month):
        d, pv, ld = dt.date(y, m, 1), 0, 0
        while d.month == m: e = day_energy(d); pv += e[0]; ld += e[1]; d += dt.timedelta(days=1)
        hist.append([f"{y}-{m:02d}", round(pv * (.97 + .03 * (y - 2019) / 5), 1), round(ld, 1), round(ld - pv, 1), "sunstrong-export.csv"])
        y, m = (y + 1, 1) if m == 12 else (y, m + 1)
    return {"history_columns": ["month", "solar_kwh", "home_kwh", "grid_kwh", "source"], "history": hist,
            "own_columns": ["month", "solar_kwh", "home_kwh", "first", "last"], "own": rnd(months.values()),
            "own_days_columns": ["day", "solar_kwh", "home_kwh", "first", "last"], "own_days": days,
            "own_years_columns": ["year", "solar_kwh", "home_kwh", "first", "last"], "own_years": rnd(years.values())}


def api_health(q):
    rows = []
    for d in [d for d in own_days() if (day_of(now()) - d).days < 120]:
        pv = day_row(d)[1]; base = _lifetime_before(d.toordinal())[0]
        for sn in PANELS:
            rows.append([d.isoformat(), sn, panel_day_kwh(d, sn, pv), round(base / len(PANELS) * PANEL_FACTOR[sn], 2)])
    return {"columns": ["day", "serial", "kwh", "lifetime_kwh"], "rows": rows}


def api_diag(q):
    t = now(); pe, _ = energy_until(t); p0 = _lifetime_before(FIRST_OWN_DAY.toordinal())[0]
    return {"expected_panels": len(PANELS), "reporting_now": len(PANELS), "distinct_serials_ever": len(PANELS),
            "registry_columns": ["serial", "model", "first_seen", "last_seen", "last_index", "lifetime_kwh", "distinct_indexes"],
            "registry": [[sn, "AC_Module_Type_H", iso(midnight(FIRST_OWN_DAY) + 30000), iso(t - 120), i + 1,
                          round(pe / len(PANELS) * PANEL_FACTOR[sn], 1), 1] for i, sn in enumerate(PANELS)],
            "history_start": iso(midnight(FIRST_OWN_DAY)), "history_end": iso(t), "inverters_kwh_start": round(p0 * .97, 1),
            "inverters_kwh_now": round(pe * .97, 1), "meter_kwh_start": round(p0, 1), "meter_kwh_now": round(pe, 1), "live_values": True}


def api_devices(q):
    t = now()
    rows = [[sn, "Inverter", "AC_Module_Type_H", "SPR-X22-360-E-AC", "working", 1, dt.datetime.fromtimestamp(t - 120).strftime("%Y-%m-%dT%H:%M:%SZ"),
             0.0, iso(midnight(FIRST_OWN_DAY)), iso(t - 600), "{}"] for sn in PANELS]
    return {"columns": ["serial", "device_type", "model", "panel", "state", "has_data", "last_data_time", "lifetime_kwh", "first_listed", "last_listed", "fields_json"],
            "rows": rows, "datalogger_columns": [], "datalogger": [], "state_log": []}


API = {
    "/api/state": api_state, "/api/history/live": api_live, "/api/history/panels": api_panels,
    "/api/energy/daily": api_daily, "/api/energy/monthly": api_monthly, "/api/panels/health": api_health,
    "/api/diagnostics": api_diag, "/api/devices": api_devices,
    "/api/vars": lambda q: {"fetched_at": int(now()), "count": 4, "vars": [["/sys/info/sw_rev", "2025.11, Build 61839"], ["/sys/info/model", "PVS6"],
                                                                            ["/sys/pvs/uptime", "1234567"], ["/sys/livedata/pv_p", str(pv_kw(now()))]]},
    "/api/history/imports": lambda q: {"token": "demo", "folder": None, "columns": ["source", "months", "first", "last", "imported_at"],
                                       "sources": [["sunstrong-export.csv", 57, "2019-06", "2024-02", "2024-03-02T10:15:00+00:00"]]},
    "/api/remote/status": lambda q: {"built": True, "enabled": False, "running": False, "port": 51820, "upnp_setting": True, "address_setting": None,
                                     "error": None, "public_key": "", "token": "demo", "endpoints": [], "not_public": False, "tunnel": None,
                                     "phone_columns": ["public_key", "tunnel_ip", "name", "paired_at", "last_seen"], "phones": []},
    "/api/mobile/pair": lambda q: {"addresses": ["192.168.1.20"], "port": 8080, "local_only": False},
}

# the page's clock starts at the demo's time; ?theme= picks the colours
SHIM = """<script>(() => {
  const off = %d - Date.now(), D = Date;
  class FD extends D { constructor(...a) { super(...(a.length ? a : [D.now() + off])); } static now() { return D.now() + off; } }
  window.Date = FD;
  const q = new URLSearchParams(location.search), th = q.get("theme"); if (th) localStorage.setItem("theme", th);
  /* History, Each panel: two panels picked, the fading one and a good one */
  if (!localStorage.getItem("dcPanels")) localStorage.setItem("dcPanels", JSON.stringify(
    { sel: ["100000000000111", "100000000000107"], slot: { "100000000000111": 1, "100000000000107": 0 } }));
  /* ?crop=First card|Last card (card titles; "top" = from the page's top, with the header): only
     those cards and the ones between them are shown, for make_screenshots.py */
  const crop = q.get("crop"); if (!crop) return;
  const [first, last] = crop.split("|");
  const trim = () => {
    const cards = [...document.querySelectorAll(".view.on section.card, .view.on .hkpis, .view.on .kpis")].filter(c => !c.parentElement.closest(".card"));
    const at = t => cards.findIndex(c => (c.querySelector("h2")?.textContent || "").startsWith(t));
    const i0 = first === "top" ? 0 : at(first), i1 = at(last);
    if (i1 < 0 || i0 < 0) { document.title = "CROP not found"; return; }
    cards.forEach((c, i) => c.style.display = i < i0 || i > i1 ? "none" : "");
    if (first !== "top") document.querySelector("header").style.display = "none";
    document.title = "CROP ok";
  };
  addEventListener("load", () => { trim(); setInterval(trim, 500); });
})();</script>"""


class H(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *a, **k): super().__init__(*a, directory=WEB, **k)
    def log_message(self, *a): pass
    def end_headers(self): self.send_header("Cache-Control", "no-store"); super().end_headers()
    def send_body(self, code, body, ctype):
        self.send_response(code); self.send_header("Content-Type", ctype); self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
    def do_GET(self):
        u = urllib.parse.urlparse(self.path)
        if u.path in ("/", "/index.html"):
            html = open(os.path.join(WEB, "index.html"), encoding="utf-8").read()
            html = html.replace("<head>", "<head>" + SHIM % int(now() * 1000), 1)
            return self.send_body(200, html.encode(), "text/html; charset=utf-8")
        f = API.get(u.path)
        if f: return self.send_body(200, json.dumps(f(urllib.parse.parse_qs(u.query))).encode(), "application/json")
        if u.path.startswith("/api/"): return self.send_body(404, b'{"error":"not in the demo"}', "application/json")
        return super().do_GET()
    def do_POST(self): self.send_body(403, b'{"error":"The demo doesn\'t change anything."}', "application/json")


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8790
    warm_lifetime()
    print(f"demo dashboard on http://localhost:{port}/", flush=True)
    http.server.ThreadingHTTPServer(("127.0.0.1", port), H).serve_forever()
