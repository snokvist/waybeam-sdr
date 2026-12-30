#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Records what CyberEther's block "sdr" says while a person unplugs the adapter and plugs it in again."""
import subprocess, sys, time
from ce_measure import call, patch
end, last, seen_gone, t0 = time.monotonic() + float(sys.argv[1]), None, False, time.monotonic()
patch({"sampleRate": 40000000, "automaticGain": False})
while time.monotonic() < end:
    usb = [l.split(":")[0] for l in subprocess.run(["lsusb", "-d", "0bda:b812"], capture_output=True, text=True).stdout.splitlines()]
    try:
        b = call("inspect_block", {"name": "sdr", "include_config": False})
        now = (tuple(usb), b.get("state"), str(b.get("error") or b.get("diagnostic")))
    except Exception as e:
        now = (tuple(usb), "NO ANSWER", type(e).__name__)
    if now != last:
        print(round(time.monotonic() - t0, 1), now, flush=True)
        last = now
    seen_gone = seen_gone or not usb
    if seen_gone and usb:
        time.sleep(5); print("back on", usb, "state", call("inspect_block", {"name": "sdr", "include_config": False}).get("state"), flush=True)
        break
    time.sleep(0.3)
