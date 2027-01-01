#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Are the samples of a recording with tunes in it in order, and are their numbers right? By what is on the air, not by what the
# chip says. For `wsdr_aic8800 rec ... FILE MHZ2 --every MS` (FILE and FILE.idx), on a PC (numpy).
#   hop-check.py FILE [--line MHZ]                   one recording, nothing else sending: are its samples in order?
#   hop-check.py FILE FILE2 --period US              two with a transmitter on, few and many tunes a second: are the numbers right?
#   hop-check.py --selftest                          made-up recordings, whole and with each fault: does this find them?
# In order: a steady narrow line on the air (--line, 2429.93 MHz on the board of FINDINGS.md) has a phase that runs on evenly
# through every run of blocks between two tunes. Samples too many or too few, or a stretch of old ones (32 or more: 1.6 us),
# are a step in it. Over a tune the phase says nothing: the synthesizer starts anew. For this nothing else may send near the
# line: record it with the transmitter off. The first 512 samples of a run (26 us) are not judged, as the synthesizer may
# still settle there: how far the line's phase is off in them is said, and no more.
# Numbers right: something that sends at fixed times (--period: an ExpressLRS transmitter's packets, 2000 us at 500 Hz) begins
# its bursts on a beat. Numbers that are off by the same at every tune move the beat's rate (1 us a tune at 125 tunes a second:
# 125 ppm), so the rate is to be compared between two recordings with few and with many tunes a second, made one after the
# other; numbers that are off here and there show as bursts away from the beat.
import sys
import numpy as np

FS = 20e6


def load(path):
    x = np.fromfile(path, dtype=np.int8).astype(np.float32).view(np.complex64)
    idx = np.loadtxt(path + ".idx", dtype=np.int64, ndmin=2)
    return x, idx


def runs(x, idx):  # each run of blocks that follow each other: its samples, the number of its first one, MHz
    ends = list(idx[1:, 0]) + [len(x)]
    return [(x[a:b], n, mhz) for (a, n, mhz), b in zip(idx, ends)]


def order(x, idx, line, every=32, skip=16):
    """The line's phase against a straight one, in each run: (runs looked at, runs without the line, runs with a step, the
    largest step in rad, the furthest the phase is from the line's in the first skip * every samples of a run)."""
    seen = none = steps = 0
    worst = head = 0.0
    for s, _, mhz in runs(x, idx):
        f = (line - mhz) * 1e6
        if abs(f) > 0.45 * FS or len(s) < 64 * every:
            continue
        n = len(s) // every * every
        z = (s[:n] * np.exp(-2j * np.pi * f / FS * np.arange(n), dtype=np.complex64)).reshape(-1, every).mean(axis=1)
        z, z0 = z[skip:], z[:skip]
        if abs(z.mean()) < 4 * np.abs(z - z.mean()).std() / np.sqrt(len(z)) and np.abs(z).mean() < 3 * z.std():  # (no line: noise only)
            none += 1
            continue
        ph = np.unwrap(np.angle(z))
        k = np.arange(len(ph))
        fit = np.polyfit(k, ph, 1)
        r = ph - np.polyval(fit, k)
        d = np.abs(np.diff(ph) - np.median(np.diff(ph))).max()  # the largest step from one stretch of `every` samples to the next
        seen += 1
        steps += d > 0.5 or np.abs(r).max() > 1.0
        worst = max(worst, d)
        head = max(head, np.abs(np.angle(z0 * np.exp(-1j * np.polyval(fit, np.arange(-skip, 0))))).max())
    return seen, none, steps, worst, head


def beat(x, idx, period, every=20, quiet=150e-6, long=150e-6):
    """Where bursts begin, by their numbers, against a beat of `period` us: (bursts, ppm of the beat, rms and worst distance from it in us)."""
    t = []
    for s, first, _ in runs(x, idx):
        n = len(s) // every * every
        p = (np.abs(s[:n]) ** 2).reshape(-1, every).mean(axis=1)
        if len(p) < 1000:
            continue
        up = p > 2.5 * np.percentile(p, 25)
        c = np.concatenate(([0], np.cumsum(up)))
        q, l = int(quiet * FS / every), int(long * FS / every)
        k = np.arange(q, len(p) - l)
        edge = k[up[k] & ~up[k - 1] & (c[k] - c[k - q] < q // 20) & (c[k + l] - c[k] > l * 0.8)]
        t += [first + e * every for e in edge]
    t = np.array(t, dtype=np.float64) / FS * 1e6  # us
    if len(t) < 8:
        return len(t), 0.0, 0.0, 0.0
    best = None
    for span, stepv in ((300.0, 1.0), (2.0, 0.02)):  # the transmitter's clock against the chip's: the ppm at which the bursts agree best
        mid = best[1] if best else 0.0
        for ppm in np.arange(mid - span, mid + span, stepv):
            a = np.exp(2j * np.pi * t * (1 + ppm * 1e-6) / period)
            r = abs(a.mean())
            if not best or r > best[0]:
                best = (r, ppm, a)
    a = best[2]
    d = np.angle(a * np.conj(a.mean())) / (2 * np.pi) * period
    return len(t), best[1], float(np.sqrt((d**2).mean())), float(np.abs(d).max())


def report(paths, line, period):
    ok, ppms = True, []
    for path in paths:
        x, idx = load(path)
        print(f"{path}: {len(idx)} runs of blocks, {len(x)} samples")
        if period:  # (with a transmitter on, its bursts may pass for steps in the line's phase: judged by the beat alone)
            n, ppm, rms, far = beat(x, idx, period)
            print(f"  numbers: {n} bursts on a beat of {period} us at {ppm:+.2f} ppm, {rms:.1f} us from it rms, {far:.1f} at worst")
            ok &= n >= 8 and far < 10
            ppms.append(ppm)
        else:
            seen, none, steps, worst, head = order(x, idx, line)
            print(f"  in order: the line at {line} MHz in {seen} runs ({none} without it), {steps} with a step in its phase; the largest step {worst:.2f} rad"
                  f" (not judged: the first 512 samples of a run, up to {head:.2f} rad from the line's phase)")
            ok &= seen > 0 and steps == 0
    if period:
        same = len(ppms) == 2 and abs(ppms[0] - ppms[1]) <= 15
        print(f"  the beat's rate in the two: {'%.2f ppm apart' % abs(ppms[0] - ppms[1]) if len(ppms) == 2 else 'two recordings are needed to compare'}"
              f"{'' if same else ': NOT THE SAME, the numbers move with the tunes'}")
        ok &= same
    return ok


def made(path, tunes=40, slip=0, old=0, bursts=True, rng=None):
    """A recording as the tool writes it: a line 3 MHz off, bursts every 2000 us (+30 ppm), a tune every 8 ms with a hole of
    150 us. slip: samples by which the numbers fall behind at every tune. old: samples at the end of every half of the ring
    (16384) that are those of one round before."""
    rng = rng or np.random.default_rng(1)
    step, hole, out, idx, pos, lag = 160000, 3000, [], [], 0, 0
    for i in range(tunes):
        n = step - hole
        t = (pos + np.arange(n)) / FS  # true time of each sample
        mhz = (2427, 2433)[i & 1]
        s = 20 * np.exp(2j * np.pi * (2429.93 - mhz) * 1e6 * t + 1j * rng.uniform(0, 6.28))
        on = ((t * 1e6 * (1 + 30e-6)) % 2000) < 900
        s = s + bursts * on * 40 * np.exp(2j * np.pi * rng.uniform(0, 1, n))
        s = s + rng.normal(0, 3, n) + 1j * rng.normal(0, 3, n)
        if old:
            for h in range(49152, n, 16384):
                s[h - old:h] = s[h - old - 32768:h - 32768]
        idx.append((sum(len(o) for o in out), pos - lag, mhz))
        out.append(s)
        pos += step
        lag += slip
    x = np.concatenate(out)
    iq = np.empty(2 * len(x), dtype=np.int8)
    iq[0::2], iq[1::2] = np.clip(x.real, -127, 127), np.clip(x.imag, -127, 127)
    iq.tofile(path)
    np.savetxt(path + ".idx", np.array(idx), fmt="%d")


def selftest():
    import os, tempfile
    d = tempfile.mkdtemp()
    p = os.path.join(d, "r.cs8")
    ok = True
    made(p, bursts=False)
    o = order(*load(p), 2429.93)
    good = o[0] == 40 and o[1] == 0 and o[2] == 0
    print(f"{'ok  ' if good else 'FAIL'} whole, the line alone: {o[0]} runs, {o[2]} with a step (the largest {o[3]:.2f} rad)")
    ok &= good
    made(p, bursts=False, old=40)
    o = order(*load(p), 2429.93)
    good = o[2] >= o[0] // 2
    print(f"{'ok  ' if good else 'FAIL'} 40 old samples at the end of every half of the ring: {o[2]} of {o[0]} runs with a step ({o[3]:.2f} rad)")
    ok &= good
    made(p)
    b = beat(*load(p), 2000)
    good = b[0] > 100 and abs(b[1] - 30) < 1 and b[3] < 3
    print(f"{'ok  ' if good else 'FAIL'} whole, bursts every 2000 us at +30 ppm: {b[0]} bursts at {b[1]:+.2f} ppm, {b[3]:.1f} us from the beat at worst")
    ok &= good
    made(p, slip=20)
    b = beat(*load(p), 2000)
    good = abs(b[1] - 155) < 2
    print(f"{'ok  ' if good else 'FAIL'} numbers 1 us behind at every tune, 125 tunes a second: the beat at {b[1]:+.2f} ppm, 125 from the whole one's")
    ok &= good
    q = os.path.join(d, "s.cs8")
    made(q, tunes=5, slip=20)  # (fewer tunes a second is not made here: fewer of them, the same slip, will do for the figure)
    made(p)
    good = not report([p, q], 2429.93, 2000)
    print(f"{'ok  ' if good else 'FAIL'} a pair whose beats differ by 125 ppm is not passed")
    ok &= good
    for f in (q, q + ".idx"):
        os.remove(f)
    rng = np.random.default_rng(2)
    made(p, rng=rng)
    x, idx = load(p)
    idx[20:, 1] -= 600  # (numbers 30 us behind from the 20th tune on)
    np.savetxt(p + ".idx", idx, fmt="%d")
    b = beat(*load(p), 2000)
    good = b[3] > 10
    print(f"{'ok  ' if good else 'FAIL'} numbers 30 us behind from one tune on: bursts {b[3]:.1f} us from the beat at worst")
    ok &= good
    for f in (p, p + ".idx"):
        os.remove(f)
    os.rmdir(d)
    return ok


if __name__ == "__main__":
    a = sys.argv[1:]
    if a == ["--selftest"]:
        sys.exit(0 if selftest() else 1)
    if not a:
        print("hop-check.py FILE [--line MHZ] | FILE FILE2 --period US | --selftest")
        sys.exit(2)
    line = float(a[a.index("--line") + 1]) if "--line" in a else 2429.93
    period = float(a[a.index("--period") + 1]) if "--period" in a else 0.0
    sys.exit(0 if report([f for i, f in enumerate(a) if not f.startswith("--") and not a[i - 1].startswith("--")], line, period) else 1)
