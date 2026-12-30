#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""CyberEther at one setting for a long time: a line every 15 s with the load of the host, then the totals.
  ce_soak.py SECS LABEL"""
import json, os, sys, time
from ce_measure import measure
secs, label, t0, rows = float(sys.argv[1]), sys.argv[2], time.monotonic(), []
while time.monotonic() - t0 < secs:
    m = measure(15)
    m.update(t=round(time.monotonic() - t0), load1=os.getloadavg()[0])
    rows.append(m)
    print(json.dumps(m), flush=True)
tot = lambda k: sum(r[k] for r in rows)
bad = [r["t"] for r in rows if r["buffer_lost"] or r["radio_gaps"] or r["radio_lost"]]
print("TOTAL", label, json.dumps({"secs": round(time.monotonic() - t0), "radio_lost": tot("radio_lost"), "radio_gaps": tot("radio_gaps"), "buffer_lost": tot("buffer_lost"),
      "received_MSps_min": min(r["received_MSps"] for r in rows), "cpu_pct_core_mean": round(tot("cpu_pct_core") / len(rows)), "gpu_pct_mean": round(tot("gpu_pct") / len(rows)),
      "load1_max": max(r["load1"] for r in rows), "bins_with_loss": bad, "bins": len(rows)}))
