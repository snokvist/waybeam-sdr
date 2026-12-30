#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Live changes in a running CyberEther through its MCP server: ce_live.py changes | restarts N DEVICE_STRING
CE_RATES=2.5e6,5e6,5e6: the rates for "changes" in place of 20, 5 and 40 MS/s"""
import json, os, sys, time
from ce_measure import patch, snap, call
def step(cfg, wait=0.8):
    t = time.monotonic(); r = patch(cfg); dt = time.monotonic() - t
    time.sleep(wait)
    a = snap(); time.sleep(0.5); b = snap()
    at = b["at"]
    got = (at.get("receivedSamples", 0) - a["at"].get("receivedSamples", 0)) / (b["t"] - a["t"]) / 1e6
    return {"cfg": cfg, "call_ms": round(dt * 1e3), "state": b["state"], "MHz": at.get("frequency", 0) / 1e6, "fs": at.get("sampleRate", 0) / 1e6,
            "MSps": round(got, 1), "err": None if b["state"] == "created" else str(r)[:200]}
if sys.argv[1] == "changes":
    for c in ({"frequency": 5200e6}, {"frequency": 5201.3e6}, {"frequency": 5745e6}, {"frequency": 2437e6}, {"frequency": 5180e6},
              {"manualGain": 10}, {"manualGain": 45}, {"manualGain": 30}, {"automaticGain": True}, {"automaticGain": False},
              *({"sampleRate": float(x)} for x in (os.environ.get("CE_RATES") or "20e6,5e6,40e6,8e6,40e6").split(",")),
              {"frequency": 5075e6}, {"frequency": 5180e6}):
        print(json.dumps(step(c)), flush=True)
else:
    n, dev, ok, ms = int(sys.argv[2]), sys.argv[3], 0, []
    for k in range(n):
        patch({"deviceString": ""})
        t = time.monotonic(); patch({"deviceString": dev}); ms.append(round((time.monotonic() - t) * 1e3))
        time.sleep(0.3)
        ok += snap()["state"] == "created"
    print(json.dumps({"restarts": n, "ok": ok, "open_ms_min": min(ms), "open_ms_max": max(ms)}))
