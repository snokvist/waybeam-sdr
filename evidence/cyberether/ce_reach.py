#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Calculated, no radio: how much of a CyberEther 2.1.0 SDR Sweep (20 kHz, its hop plan and weights) on a Realtek adapter comes from another
frequency than the one it is shown at. The adapter tunes to channel centres (Receiver::channel_for) and captures the rate around them;
a hop's band beyond that is another frequency, wrapped round."""
import math
def centre(f):
    m = f / 1e6
    if m < 3700:
        g = min(13, max(1, round((m - 2407) / 5)))
        return (2484 if abs(m - 2484) < abs(m - 2407 - 5 * g) else 2407 + 5 * g) * 1e6
    return (5000 + 5 * min(233, max(16, round((m - 5000) / 5)))) * 1e6
for fs in (2.5e6, 5e6, 20e6, 40e6):
    for lo, hi in ((2400e6, 2490e6), (5150e6, 5350e6)):
        n = round(fs / 20e3); half = int(0.4 * n); bw = fs / n; bins = int((hi - lo) / bw); bad = [0.0] * bins; all_ = [0.0] * bins
        dc = math.ceil(20e3 / bw) + 3; g = dc  # the bins around a capture's centre are not used (sweep_plan.cc)
        while not all(all_):
            g += half - dc
            c = centre(lo + (g + 0.5) * bw)
            for o in range(-half, half):
                if 0 <= g + o < bins and not -dc <= o < dc:
                    w = math.cos(math.pi * (o + 0.5) / (2 * half)) ** 2; all_[g + o] += w
                    bad[g + o] += w * (abs(lo + (g + o + 0.5) * bw - c) > fs / 2)
        s = [b / a for b, a in zip(bad, all_)]
        print("%4.1f MS/s, %d-%d MHz: mostly another frequency at %4.1f %% of the band, partly at %4.1f %% more" %
              (fs / 1e6, lo / 1e6, hi / 1e6, 100 * sum(x > 0.5 for x in s) / bins, 100 * sum(0 < x <= 0.5 for x in s) / bins))
