#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""CyberEther's "Buffer Loss" (samples overwritten / received, both since the stream started) from the first moment after each
reconfiguration on: when the loss happens. ce_loss.py SECS '{config}' ..."""
import json, sys, time
from ce_measure import patch, snap
for x in sys.argv[2:]:
    patch(json.loads(x)); t0 = time.monotonic(); rows = []; stored = 0
    while time.monotonic() - t0 < float(sys.argv[1]):
        a = snap()["at"]; n, l = a.get("receivedSamples", 0), a.get("bufferLostSamples", 0)
        rows.append((round(time.monotonic() - t0, 1), n, l)); time.sleep(0.1)
    fs = a.get("sampleRate", 0)
    ev = [(t, l - pl) for (_, _, pl), (t, n, l) in zip([(0, 0, 0)] + rows, rows) if l > pl]
    print(x, "| %.1f MS/s: received %d, overwritten %d = %.2f %% since start; when (s after the change, samples): %s"
          % (fs / 1e6, n, l, 100 * l / max(1, n), ev[:8] + (["... %d in all" % len(ev)] if len(ev) > 8 else [])), flush=True)
