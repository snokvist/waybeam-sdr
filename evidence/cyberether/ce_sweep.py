#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Sweeps per second of a running CyberEther "SDR Sweep" block named sdr: ce_sweep.py SECS ['{config}' ...]"""
import json, sys, time
from ce_measure import patch, call
def st():
    b = call("inspect_block", {"name": "sdr", "include_config": False})
    m = {x["name"]: x["value"] for x in b.get("metrics", [])}
    return time.monotonic(), b.get("state"), (m.get("runtime:sdr") or {}).get("cycles", 0), m.get("sweepSpeed"), b.get("error") or b.get("diagnostic")
for x in sys.argv[2:]:
    patch(json.loads(x)); time.sleep(3)
    a = st(); time.sleep(float(sys.argv[1])); b = st()
    t = call("inspect_tensor", {"name": "sdr", "port": "signal", "slice": [0]}).get("tensor", {}).get("attributes", {})
    print(json.dumps({"config": json.loads(x), "state": b[1], "sweeps": b[2] - a[2], "sweeps_per_s": round((b[2] - a[2]) / (b[0] - a[0]), 3), "speed": b[3], "err": b[4], "attrs": t})[:700], flush=True)
