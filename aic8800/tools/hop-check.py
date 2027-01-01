#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Are the samples of a recording with tunes in it in order, and are their numbers right? By what is in the samples, not by what
# the chip says. For `wsdr_aic8800 rec ... FILE MHZ2 --every MS` (FILE and FILE.idx), on a PC (numpy).
#   hop-check.py FILE                     one recording: are old samples in it?
#   hop-check.py FILE FILE2 --radio       two with an ExpressLRS transmitter on (500 Hz, 2.4 GHz), few and many tunes a second:
#                                         that, and are the numbers right, and do its packets read as well in both?
#   hop-check.py --selftest               made-up recordings, whole and with each fault: does this find them?
# OLD SAMPLES. The fault this looks for: the chip's program takes a half of the recorder's ring before the recorder has filled
# it, so the half's end holds what the round before left there. Those samples were delivered once already, so they are in the
# file twice, to the bit: 32 or more in a row that equal the ones 32768 before them (less the parts of 256 that a tune left
# out between), ending where a part of 256 ends. Nothing on the air is needed. A steady strong line can make 35 in a row
# equal by chance at one such distance (seen: FINDINGS.md), but they end anywhere. It does not see samples that are missing.
# THE RADIO'S PACKETS are chosen by what does not know their beat: their width (0.65 MHz of 0.81) and their length (1.5 ms),
# and timed by their chirps (LoRa, 32 chips of 812.5 kHz a symbol, a preamble of 12), not by where their level rises: to 0.5
# us. A radio sends some of its packets later than the rest by a fixed time (seen: one in four by 7.8 us, a few by 51 and 99).
# - Numbers right: they begin on a beat of 2 ms. Numbers that are off by the same at every tune move the beat's rate (1 us a
#   tune at 125 tunes a second: 125 ppm): that is compared between the two recordings. Numbers off by more than 12 us from
#   some tune on put the packets after it off the beat. Numbers off by a microsecond or two here and there widen the place
#   on the beat where most packets lie.
# - In order, and nothing missing, within a packet: each symbol is a chirp that begins on the grid the preamble set. Six
#   samples missing, or old ones, and the symbols after them are off it.
# THE MARKS (--radio), put down before the recording with many tunes was looked at: no old samples; in each recording at
# least 80 % of the packets within 12 us of one beat, and 60 % within 3 us of its densest place, those 1 us rms or less (seen
# with 8 tunes in 0.5 s: 94 %, 72 %, 0.5 us); the beat's rate the same in both within 15 ppm; the share of packets that read well (a preamble of 12, 16 of 20 symbols on the grid) not more
# than 10 points lower with many tunes.
import sys
import numpy as np

FS = 20e6
BW, TS = 812500.0, 32 / 812500.0  # a LoRa symbol of ExpressLRS at 500 Hz: its width in Hz, its length in s
K = BW / TS
PERIOD = 2000.0  # us
SYM = int(TS * FS)  # whole samples of a symbol (787 of 787.7)
GRID, WELL, NEAR = 0.2, 16, 12.0  # a symbol is on the grid within so much of a 32nd; a packet reads well with so many of 20; us


def load(path):
    raw = np.fromfile(path, dtype=np.int8)
    try:
        idx = np.loadtxt(path + ".idx", dtype=np.int64, ndmin=2)
    except OSError:  # (no tunes in it, or not the tool's: one run; the old samples are looked for all the same)
        idx = np.zeros((1, 3), dtype=np.int64)
    return raw, idx


def runs(x, idx):  # each run of blocks that follow each other: its samples, the number of its first one, MHz
    ends = list(idx[1:, 0]) + [len(x)]
    return [(x[a:b], n, mhz) for (a, n, mhz), b in zip(idx, ends)]


def twice(raw, least=32, near=2):
    """Old samples: (where in the file, how many, how far back their first delivery is)."""
    k = raw[: len(raw) // 2 * 2].view(np.int16)
    out = []
    for j in range(17):
        lag = 32768 - 256 * j
        d = np.diff(np.concatenate(([0], (k[lag:] == k[:-lag]).view(np.int8), [0])))
        a, b = np.flatnonzero(d == 1), np.flatnonzero(d == -1)
        for s, n in zip(a[b - a >= least] + lag, (b - a)[b - a >= least]):
            if (s + n) % 256 <= near or (s + n) % 256 >= 256 - near:
                out.append((int(s), int(n), lag))
    return out


def bursts(x, idx, every=20, quiet=150e-6, long=150e-6):
    """Every burst that begins after 150 us of quiet: (run, its place in the run, length us, width MHz, centre MHz)."""
    out = []
    for r, (s, _, mhz) in enumerate(runs(x, idx)):
        n = len(s) // every * every
        p = (np.abs(s[:n]) ** 2).reshape(-1, every).mean(axis=1)
        if len(p) < 1000:
            continue
        up = p > 2.5 * np.percentile(p, 25)
        c = np.concatenate(([0], np.cumsum(up)))
        q, l = int(quiet * FS / every), int(long * FS / every)
        k = np.arange(q, len(p) - l)
        last = -(10**9)
        for e in k[up[k] & ~up[k - 1] & (c[k] - c[k - q] < q // 20) & (c[k + l] - c[k] > l * 0.8)]:
            if e - last < 200e-6 * FS / every:  # (the same one again: its level wavered at the start)
                continue
            last = e
            j = e
            while j + 100 < len(p) and c[j + 100] - c[j] > 20:  # its end: 100 us of which under a fifth is up
                j += 25
            y = s[e * every + 200 : e * every + 200 + 4096]
            if len(y) < 4096:
                continue
            f = np.fft.fftshift(np.abs(np.fft.fft(y * np.hanning(4096))) ** 2)
            f = np.maximum(f - np.median(f), 0)
            lo, hi = np.searchsorted(np.cumsum(f) / f.sum(), (0.1, 0.9))
            out.append((r, int(e * every), (j - e) * every / FS * 1e6, (hi - lo) * FS / 4096 / 1e6, mhz + ((lo + hi) / 2 - 2048) * FS / 4096 / 1e6))
    return out


def chirp(t):  # an up-chirp that begins anew every TS, at the time t (s) from its start
    u = np.mod(t, TS)
    return np.exp(2j * np.pi * (-BW / 2 * u + K * u * u / 2))


def read(s, i, mhz, centre):
    """A packet whose level rises at the sample i of the run s: where its first symbol begins by its chirps (a sample of the
    run, with a fraction), the preamble symbols from there on, and how many of 20 symbols of what it carries sit on the grid."""
    n0 = i - 6 * SYM
    if n0 < 0 or i + 42 * SYM > len(s):
        return None
    y = s[n0 : i + 42 * SYM]
    t = np.arange(len(y)) / FS
    y = y * np.exp(-2j * np.pi * (centre - mhz) * 1e6 * t)
    a = i - n0 + SYM  # from one symbol after the edge, eight symbols: all preamble
    f = np.fft.fftfreq(1 << 17, 1 / FS)
    m = np.flatnonzero(np.abs(f) < BW)
    g = np.abs(np.fft.fft((y * np.conj(chirp(t)))[a : a + 8 * SYM] * np.hanning(8 * SYM), 1 << 17))[m]
    fp = f[m][np.argmax(g)]
    tau = (-fp / K if fp <= 0 else (BW - fp) / K) % TS  # the signal's symbols begin tau after the template's
    edge = tau + np.round(((i - n0) / FS - tau) / TS) * TS  # the symbol boundary nearest the edge

    def symbol(b0):  # the samples of the symbol that begins at b0 s, and the chirp begun there
        k0 = int(np.ceil(b0 * FS))
        return y[k0 : k0 + SYM], chirp(np.arange(k0, k0 + SYM) / FS - b0)

    c = []
    for n in range(-5, 19):
        seg, ref = symbol(edge + n * TS)
        c.append(abs(np.vdot(ref, seg)) / np.sqrt((np.abs(seg) ** 2).sum() * SYM + 1e-9))
    c = np.array(c)
    good = c > 0.5 * np.sort(c)[-8:].mean()
    if not good[6]:
        return None
    lo = hi = 6
    while lo > 0 and good[lo - 1]:
        lo -= 1
    while hi + 1 < len(good) and good[hi + 1]:
        hi += 1
    first = edge + (lo - 5) * TS
    fq = np.fft.fftfreq(1 << 14, 1 / FS)
    m2 = np.flatnonzero(np.abs(fq) < BW)

    def tone(b0):  # that symbol against its chirp: where the tone is, in 32nds of the width, and how much of the symbol it is
        seg, ref = symbol(b0)
        g = np.abs(np.fft.fft(seg * np.conj(ref), 1 << 14))[m2]
        return fq[m2][np.argmax(g)] / (BW / 32), g.max() / np.sqrt((np.abs(seg) ** 2).sum() * SYM + 1e-9), g

    # the eight symbols' peak says the start to a 32nd of a symbol only (their sum is a comb): one symbol alone says the rest
    g = sum(tone(first + n * TS)[2] ** 2 for n in range(2, 10))
    first -= fq[m2][np.argmax(g)] / K
    # what it carries, after the preamble, two symbols that name the network and 2.25 down-chirps: each symbol is the chirp
    # begun somewhere else in its sweep, a whole number of 32nds on. Samples missing before it: not a whole number. (Where
    # its symbols begin is taken both ways, on the preamble's grid and a quarter symbol on: the better one counts.)
    on = 0
    for n in range(16, 36):
        part, q = max((tone(first + (n + o) * TS)[:2] for o in (0, 0.25)), key=lambda v: v[1])
        on += bool(abs((part + 0.5) % 1 - 0.5) < GRID and q > 0.35)
    return n0 + first * FS, hi - lo + 1, on


def packets(x, idx):
    """The radio's packets, chosen by width and length alone: (run, the number of the sample at which its first symbol
    begins, preamble symbols, symbols of 20 on the grid); and how many bursts there were in all."""
    rs = runs(x, idx)
    out, b = [], bursts(x, idx)
    for r, i, length, width, centre in b:
        if not (0.55 <= width <= 0.8 and 1400 <= length <= 1700):
            continue
        s, first, mhz = rs[r]
        p = read(s, i, mhz, 2400.4 + np.round(centre - 2400.4))  # (its channels: 2400.4 MHz and every MHz on)
        if p:
            out.append((r, first + p[0], p[1], p[2]))
    return np.array(out, dtype=np.float64).reshape(-1, 4), len(b)


def line(t):
    """A beat through most of the times t (us): its period, and each one's distance from it."""
    best = (0,)
    for ppm in np.arange(-150, 150, 0.5):
        h, _ = np.histogram((t * (1 + ppm * 1e-6)) % PERIOD, bins=500, range=(0, PERIOD))
        h = h + np.roll(h, 1)
        if h.max() > best[0]:
            best = (h.max(), ppm, h.argmax() * 4.0)
    b, a0 = PERIOD / (1 + best[1] * 1e-6), best[2] / (1 + best[1] * 1e-6)
    for tol in (20, 8, 8, 8):
        n = np.round((t - a0) / b)
        k = np.abs(t - a0 - b * n) < tol
        if k.sum() < 8 or np.ptp(n[k]) == 0:
            break
        b, a0 = np.polyfit(n[k], t[k], 1)
    return b, t - a0 - b * np.round((t - a0) / b)


def radio(x, idx):
    """(share within NEAR us of the beat, the rms of those at its densest place (99: they are under 60 %), its rate in ppm and
    that figure's error, share that read well)."""
    p, n = packets(x, idx)
    if len(p) < 16:
        print(f"  {n} bursts, {len(p)} of them the radio's packets by width and length: too few")
        return None
    b, d = line(p[:, 1] / FS * 1e6)
    k = np.abs(d) < NEAR
    slots = np.round(p[k, 1] / FS * 1e6 / b)
    err = d[k].std() / (b * slots.std() * np.sqrt(k.sum())) * 1e6
    main = np.abs(d - np.median(d[k])) < 3
    med = np.array([np.median(d[main & (p[:, 0] == r)]) for r in np.unique(p[main, 0])])
    well = (p[:, 2] == 12) & (p[:, 3] >= WELL)
    rest = np.sort(np.round(d[~main] - np.median(d[main])).astype(int)).tolist()
    print(f"  {n} bursts, {len(p)} of them the radio's packets by width and length. {k.sum()} ({100 * k.mean():.0f} %) within {NEAR:.0f} us of a beat of"
          f" {PERIOD:.0f} us {(b / PERIOD - 1) * 1e6:+.2f} ppm (+- {err:.2f})")
    print(f"  {main.sum()} of them at one place on it, {d[main].std():.2f} us rms; the runs between tunes ({len(med)} with such): their middles"
          f" {med.std():.2f} us rms, {med.min() - np.median(d[main]):+.1f} to {med.max() - np.median(d[main]):+.1f}; the other packets later by {rest} us")
    print(f"  {well.sum()} ({100 * well.mean():.0f} %) read well: a preamble of 12 and {WELL} or more of 20 symbols on the chirps' grid")
    return k.mean(), d[main].std() if main.mean() >= 0.6 else 99.0, (b / PERIOD - 1) * 1e6, err, well.mean()


def report(paths, with_radio):
    ok, res, tunes = True, [], []
    for path in paths:
        raw, idx = load(path)
        old = twice(raw)
        print(f"{path}: {len(idx)} runs of blocks, {len(raw) // 2} samples")
        print(f"  old samples (32 or more in a row, delivered before): {len(old)} places" + "".join(f"; {n} at {s}, {lag} back" for s, n, lag in old[:4]))
        ok &= not old
        if with_radio:
            res.append(radio(raw.astype(np.float32).view(np.complex64), idx))
            tunes.append(len(idx))
            ok &= res[-1] is not None and res[-1][0] >= 0.8 and res[-1][1] <= 1.0
    if with_radio:
        if None in res:
            return False
        few, many = (res[0], res[1]) if tunes[0] <= tunes[1] else (res[1], res[0])
        apart, down = abs(few[2] - many[2]), 100 * (few[4] - many[4])
        print(f"the beat's rate in the two: {apart:.2f} ppm apart (+- {np.hypot(few[3], many[3]):.2f}){'' if apart <= 15 else ': NOT THE SAME, the numbers move with the tunes'}")
        print(f"packets that read well: {down:+.0f} points fewer with many tunes{'' if down <= 10 else ': THE SAMPLES WITHIN PACKETS ARE NOT IN ORDER as often'}")
        ok &= apart <= 15 and down <= 10
    return bool(ok)


def made(path, tunes=40, slip=0, old=0, cut=0, jump=0, wobble=0, rng=None):
    """A recording as the tool writes it, with a radio in it: packets of 12 + 2 + 2.25 + 22 symbols every 2000 us (+30 ppm), on a
    channel of its own each, a tune every 8 ms with a hole of 160 us. slip: samples by which the numbers fall behind at
    every tune. jump: samples by which they are behind from the 20th tune on. old: samples at the end of every half of the
    ring (16384) that are those of one round before. cut: samples left out in the middle of every packet, unnumbered.
    wobble: samples by which the numbers are off at most, another way after every tune."""
    rng = rng or np.random.default_rng(1)
    step, hole, out, idx, pos, lag = 160000, 3200, [], [], 0, 0
    ns = int(38.25 * TS * FS)
    for i in range(tunes):
        n = step - hole
        mhz = (2427, 2433)[i & 1]
        s = (rng.normal(0, 3, n) + 1j * rng.normal(0, 3, n)).astype(np.complex64)
        first = int(np.ceil((pos / FS * 1e6 * (1 + 30e-6)) / 2000))
        for slot in range(first, first + 5):
            t0 = slot * 2000 / (1 + 30e-6) * 1e-6 - pos / FS  # s into this run
            a = int(np.ceil(t0 * FS))
            if a < 0 or a + ns + cut > n:
                continue
            t = (a + np.arange(ns)) / FS - t0
            sym = np.floor(t / TS).astype(int)  # (what it carries begins a quarter symbol on: after 2.25 down-chirps)
            car = np.floor(t / TS - 16.25).astype(int)
            shift = np.where(car >= 0, rng.integers(0, 32, 64)[np.clip(car, 0, 63)], np.where(sym < 12, 0, 8 * (sym - 11))) / 32 * TS
            p = np.where((sym >= 14) & (car < 0), np.conj(chirp(t)), chirp(np.where(car >= 0, t - 16.25 * TS, t) + shift))
            p = p * np.exp(2j * np.pi * ((2420.4 + rng.integers(0, 18)) - mhz) * 1e6 * t)
            if cut:
                p = np.concatenate((p[: ns // 2], p[ns // 2 + cut :], np.zeros(cut)))
            s[a : a + ns] += 8 * p.astype(np.complex64)
        if old:
            for h in range(49152, n, 16384):
                s[h - old : h] = s[h - old - 32768 : h - 32768]
        idx.append((sum(len(o) for o in out), pos - lag - (jump if i >= 20 else 0) + (int(rng.integers(-wobble, wobble + 1)) if wobble else 0), mhz))
        out.append(s)
        pos += step
        lag += slip
    x = np.concatenate(out)
    iq = np.empty(2 * len(x), dtype=np.int8)
    iq[0::2], iq[1::2] = np.clip(np.round(x.real), -127, 127), np.clip(np.round(x.imag), -127, 127)
    iq.tofile(path)
    np.savetxt(path + ".idx", np.array(idx), fmt="%d")


def selftest():
    import os, tempfile
    d = tempfile.mkdtemp()
    p, q = os.path.join(d, "r.cs8"), os.path.join(d, "s.cs8")
    ok = True
    made(q, tunes=8)  # (few tunes, by being short: the whole one)
    for name, good, fault in (("whole", True, {}), ("32 old samples at the end of every half of the ring", False, dict(old=32)),
                              ("numbers 1 us behind at every tune, 125 tunes a second", False, dict(slip=20)),
                              ("numbers 30 us behind from the 20th tune on", False, dict(jump=600)),
                              ("8 samples missing in the middle of every packet", False, dict(cut=8)),
                              ("numbers off by up to 2 us, another way at every tune", False, dict(wobble=40))):
        made(p, **fault)
        print(f"--- {name}")
        passed = report([q, p], True)
        print(f"{'ok  ' if passed == good else 'FAIL'} {name}: {'passed' if passed else 'not passed'}, as it {'should' if passed == good else 'SHOULD NOT'}")
        ok &= passed == good
    for f in (p, q, p + ".idx", q + ".idx"):
        os.remove(f)
    os.rmdir(d)
    return ok


if __name__ == "__main__":
    a = sys.argv[1:]
    if a == ["--selftest"]:
        sys.exit(0 if selftest() else 1)
    files = [f for f in a if not f.startswith("--")]
    if not files or ("--radio" in a and len(files) != 2):
        print("hop-check.py FILE | FILE FILE2 --radio | --selftest")
        sys.exit(2)
    sys.exit(0 if report(files, "--radio" in a) else 1)
