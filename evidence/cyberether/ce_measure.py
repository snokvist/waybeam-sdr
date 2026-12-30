#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Measure a running CyberEther 2.1.0 through its own MCP server (Settings > Intelligence, 127.0.0.1:7373).
Reconfigures the block "sdr", waits, then reports from the output tensor's attributes and the scheduler: samples
received, samples CyberEther counts as lost by the radio, gaps, buffer overwrites, frames that reached the
display; CPU of the process and GPU load from /proc and sysfs.
CE_PORT, CE_PID: another port than 7373, one process of several.
  ce_measure.py SECS '{"sampleRate":40e6}' ['{...}' ...]
"""
import glob, json, os, subprocess, sys, time, urllib.request

def call(name, args):
    body = {"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": name, "arguments": args}}
    r = urllib.request.Request("http://127.0.0.1:%s/mcp" % os.environ.get("CE_PORT", "7373"), json.dumps(body).encode(),
                               {"Content-Type": "application/json", "Accept": "application/json", "MCP-Protocol-Version": "2025-06-18"})
    c = json.load(urllib.request.urlopen(r, timeout=60))["result"]["content"][0]["text"]
    try:
        return json.loads(c)
    except ValueError:
        return {"text": c}

def patch(cfg, name="sdr"):
    return call("apply_flowgraph_patch", {"operations": [{"op": "reconfigure_block", "name": name, "config": cfg}]})

def snap():
    b = call("inspect_block", {"name": "sdr", "include_config": False})
    rt = next((m["value"] for m in b.get("metrics", []) if m["name"] == "runtime:sdr"), {}) or {}
    a = (call("inspect_tensor", {"name": "sdr", "port": "signal", "slice": [0]}).get("tensor") or {})
    return {"t": time.monotonic(), "state": b.get("state"), "cycles": rt.get("cycles", 0), "cps": rt.get("cycles_per_second"), "at": a.get("attributes", {}),
            "elements": a.get("elements", 0)}

def pid():
    return int(os.environ.get("CE_PID") or subprocess.run(["pgrep", "-x", "cyberether"], capture_output=True, text=True).stdout.split()[0])

def cpu(p):
    f = open(f"/proc/{p}/stat").read().rsplit(")", 1)[1].split()
    return (int(f[11]) + int(f[12])) / os.sysconf("SC_CLK_TCK")

GPU = (glob.glob("/sys/class/drm/card*/device/gpu_busy_percent") or [None])[0]
def gpu():
    return int(open(GPU).read()) if GPU else -1

def measure(secs):
    a, p = snap(), pid()
    c0, g, t0 = cpu(p), [], time.monotonic()
    while time.monotonic() - t0 < secs:
        g.append(gpu())
        time.sleep(0.1)
    c1, t1 = cpu(p), time.monotonic()
    b = snap()
    dt = b["t"] - a["t"]
    d = lambda k: b["at"].get(k, 0) - a["at"].get(k, 0)
    fs = b["at"].get("sampleRate", 0)
    frames = (b["cycles"] - a["cycles"]) * b["elements"]
    return {"state": b["state"], "fs": fs, "secs": round(dt, 1), "received_MSps": round(d("receivedSamples") / dt / 1e6, 3),
            "radio_lost": d("radioLostSamples"), "radio_gaps": d("radioGaps"), "buffer_lost": d("bufferLostSamples"),
            "displayed_pct": round(100 * frames / (fs * dt), 1) if fs else None, "cpu_pct_core": round(100 * (c1 - c0) / (t1 - t0)),
            "gpu_pct": round(sum(g) / max(1, len(g)))}

if __name__ == "__main__":
    for x in sys.argv[2:]:
        cfg = json.loads(x)
        r = patch(cfg)
        time.sleep(2)
        m = measure(float(sys.argv[1]))
        print(json.dumps({"config": cfg, **m}), flush=True)
