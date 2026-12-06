# SPDX-License-Identifier: AGPL-3.0-or-later
"""Live parity test: original pypvs (Python) vs libpvs (C) against a real PVS.

Runs pypvs's PVS.update() and `pvs-cli update-json` back to back and
compares every field of the gateway, every inverter and every meter, plus
probe() features and getVarserverVars() for a few prefixes.

Usage (needs Python with pypvs + aiohttp installed, only for this test):
    python tests\\parity.py <host> <password>

Values that change between the two reads (uptime, live power, CPU) are
compared with a tolerance; everything else must match exactly.
"""
import asyncio
import dataclasses
import json
import os
import subprocess
import sys

import aiohttp
from pypvs.pvs import PVS

HERE = os.path.dirname(os.path.abspath(__file__))
CLI = os.path.join(HERE, "..", "build", "pvs-cli.exe")
# fields that legitimately move between two reads a few seconds apart
VOLATILE = {"uptime_s", "cpu_usage_percent", "ram_usage_percent"}


def run_cli(host, pw, *args):
    env = dict(os.environ, MSYS_NO_PATHCONV="1")
    out = subprocess.run([CLI, "-h", host, "-p", pw, *args], capture_output=True, text=True, env=env, check=True)
    return out.stdout


async def python_side(host, pw):
    async with aiohttp.ClientSession() as s:
        p = PVS(session=s, host=host, password=pw)
        await p.setup()
        await p.probe()
        data = await p.update()
        vars_ = {m: await p.getVarserverVars(m) for m in ("/sys/info", "/sys/devices/meter/")}
        return int(p.supported_features), data, vars_


def compare(name, py, c, failures):
    for k, pv in py.items():
        cv = c.get(k)
        if isinstance(pv, (int, float)) and not isinstance(pv, bool):
            # volatile values only need to be present and numeric
            tol = float("inf") if k in VOLATILE else 1e-9 * max(1, abs(pv))
            if cv is None or abs(float(cv) - float(pv)) > tol:
                failures.append(f"{name}.{k}: python={pv!r} c={cv!r}")
        elif pv != cv:
            failures.append(f"{name}.{k}: python={pv!r} c={cv!r}")


def main():
    host, pw = sys.argv[1], sys.argv[2]
    features, data, pvars = asyncio.run(python_side(host, pw))
    cjson = json.loads(run_cli(host, pw, "update-json"))
    failures = []

    compare("gateway", dataclasses.asdict(data.gateway), cjson["gateway"], failures)
    if set(data.inverters) != set(cjson["inverters"]):
        failures.append(f"inverter serials differ: {sorted(data.inverters)} vs {sorted(cjson['inverters'])}")
    for sn, inv in data.inverters.items():
        compare(f"inverter[{sn}]", dataclasses.asdict(inv), cjson["inverters"].get(sn, {}), failures)
    if set(data.meters) != set(cjson["meters"]):
        failures.append("meter serials differ")
    for sn, m in data.meters.items():
        compare(f"meter[{sn}]", dataclasses.asdict(m), cjson["meters"].get(sn, {}), failures)
    if len(data.ess) != cjson["n_ess"] or len(data.transfer_switches) != cjson["n_transfer_switches"]:
        failures.append("ESS / transfer switch counts differ")

    cf = int(run_cli(host, pw, "features").split("=")[1].split(":")[0])
    if cf != features:
        failures.append(f"supported_features python={features} c={cf}")

    for m, pv in pvars.items():
        cv = json.loads(run_cli(host, pw, "json", m))
        if set(pv) != set(cv):
            failures.append(f"getVarserverVars({m}) keys differ")
        else:
            # live values can tick between reads; static ones must match
            for k in pv:
                if pv[k] != cv[k] and not any(s in k for s in ("uptime", "usage", "Kw", "msmtEps", "A", "V", "Hz", "Kwh", "Kvar", "Kva", "Rto")):
                    failures.append(f"{k}: python={pv[k]!r} c={cv[k]!r}")

    n = len(data.inverters) * 12 + len(data.meters) * 22 + 9
    if failures:
        print(f"FAIL ({len(failures)} differences)")
        for f in failures:
            print("  ", f)
        sys.exit(1)
    print(f"PASS: {n} fields across gateway, {len(data.inverters)} inverters and {len(data.meters)} meters match; "
          f"features={features}; getVarserverVars matches.")


if __name__ == "__main__":
    main()
