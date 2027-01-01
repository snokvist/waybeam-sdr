#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# On a PC with a second receiver: finds a burst of tone.py in a recording and says how like the intended one it is. numpy.
#   wsdr_rxtest --pid 0xb812 --freq 5805e6 --rate 2 --seconds 6 --gain 30 --dump x.cs16      (start it, then tone.py on the board)
#   hear.py x.cs16 chirp:3.5:4.5:0x100 [--period 240 | --turns N] [--fs 20e6]
# --period 0 and --turns N as given to tone.py: a word lasts 3 N + 9 cycles, and the program takes some more after each round, which is
# looked for.
# The recording: int16 I Q, its centre where the chip's is. Match: 1 is the same but for level, phase and a steady offset in
# frequency; beside it the match with the same words in another order, which is what chance gives.
import argparse, os, sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import waves


def reference(words, period, fs, gap=0, rounds=1, late=0.0):  # exact between the samples too; LATE: by that part of a sample
    f, a = np.array([waves.split(w) for w in words]).T
    last = np.full(len(words), period)
    last[-1] += gap  # the last word lasts through the gap
    if len(words) == 1:
        rounds *= 128
    edge = np.concatenate([[0], np.cumsum(np.tile(last, rounds))]) / 240e6
    turn = np.concatenate([[0], np.cumsum(np.tile(f * last, rounds))]) / 240  # the phase at each edge, in turns
    t = (np.arange(int(edge[-1] * fs)) + late) / fs
    k = np.searchsorted(edge, t, "right") - 1
    return np.tile(a, rounds)[np.minimum(k, len(edge) - 2)] * np.exp(2j * np.pi * np.interp(t, edge, turn)), f


def find(x, lo, hi, fs):  # where 0.5 ms have the most power between lo and hi (MHz), and how much over the usual
    n = int(fs / 2000)
    f = np.fft.fftfreq(n, 1e6 / fs)
    band = (f > lo - 0.1) & (f < hi + 0.1)
    p = np.array([(np.abs(np.fft.fft(piece(x, i * n, n))[band]) ** 2).sum() for i in range(len(x) // 2 // n)])
    return int(p.argmax()) * n, 10 * np.log10(p.max() / np.median(p))


def piece(x, at, n):
    v = np.asarray(x[2 * at : 2 * (at + n)], np.float32)
    return v[0::2] + 1j * v[1::2]


def match(y, ref, fs, offsets):  # (match, offset in Hz, place)
    size = 1 << int(np.ceil(np.log2(len(y) + len(ref))))
    Y = np.fft.fft(y, size)
    power = np.concatenate([[0], np.cumsum(np.abs(y) ** 2)])
    best = (0, 0, 0, 0)
    for o in offsets:
        r = ref * np.exp(2j * np.pi * o * np.arange(len(ref)) / fs)
        c = np.abs(np.fft.ifft(Y * np.conj(np.fft.fft(r, size))))[: len(y) - len(ref)]
        i = int(c.argmax())
        if c[i] > best[0]:
            best = (c[i], c[i] / np.sqrt((power[i + len(ref)] - power[i]) * (np.abs(ref) ** 2).sum()), o, i)
    return best[1:]


def fit(y, words, period, fs, gaps):  # the best over the offset, the gap and the part of a sample; two rounds if there is a gap to find
    rounds = 2 if len(gaps) > 1 else 1
    make = lambda g, late: reference(words, period, fs, g, rounds, late)[0]
    rough = []
    for g in gaps[::6]:
        m, o, i = match(y, make(g, 0), fs, np.arange(-60e3, 60.1e3, 2e3 if rounds > 1 else 1e3))
        rough.append((m, o, g, i))
    rough.sort(reverse=True)
    found = []
    for m, o, g, i in rough[:5]:  # the gap and the offset can stand in for each other in part: so from several places
        at = max(0, i - 200)
        v = y[at : at + len(make(g, 0)) + 600]
        best = (m, o, g)
        for step, wide in ((1e3, 15), (1e3, 15), (250, 4)):
            _, o0, g0 = best
            for near in [x for x in gaps if abs(x - g0) <= 4]:
                for late in (0, 0.25, 0.5, 0.75):
                    m, o, _ = match(v, make(near, late), fs, o0 + step * np.arange(-wide, wide + 1))
                    best = max(best, (m, o, near))
        found.append(best)
    return max(found)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("file")
    p.add_argument("wave")
    p.add_argument("--period", type=float, default=240)
    p.add_argument("--turns", type=int, default=0)
    p.add_argument("--fs", type=float, default=20e6)
    a = p.parse_args()
    x = np.memmap(a.file, "<i2", "r")
    words = waves.words(a.wave)
    fast = a.turns or a.period == 0
    if fast:
        a.period = 3 * a.turns + 9
    f = np.array([waves.split(w)[0] for w in words])
    at, over = find(x, f.min(), f.max(), a.fs)
    print("%.2f s: the most power at %.4f s, %.1f dB over the usual in its band" % (len(x) / 2 / a.fs, at / a.fs, over))
    ms = int(a.fs / 1000)
    y = piece(x, max(0, at - 3 * ms), 7 * ms)
    before = piece(x, max(0, at - 3 * ms), min(at, 3 * ms) - ms // 2) if at > ms else y[:0]
    if len(before):
        y = y - before.mean()  # the receiver's own line at its centre: at a low gain it is stronger than all else that is wrong
    gaps = range(0, 61) if fast and len(words) > 1 else [0]
    m, o, gap = fit(y, words, a.period, a.fs, gaps)
    if fast:
        print("%.2f M words/s, %d cycles more after a round" % (240 / a.period, gap))
    print("all that is not the intended waveform: %.1f dB below it" % (10 * np.log10(m * m / max(1e-9, 1 - m * m))))
    if len(words) > 1:
        other = [words[i] for i in np.random.default_rng(1).permutation(len(words))]
        c = fit(y, other, a.period, a.fs, [gap])[0]
        print("match %.3f, %+.0f kHz off; with the words in another order %.3f" % (m, o / 1e3, c))
    else:
        print("match %.3f, %+.0f kHz off" % (m, o / 1e3))
        n = ms
        s = np.abs(np.fft.fft(piece(x, at + int(0.25 * ms), n) * np.blackman(n))) ** 2
        q = np.abs(np.fft.fft(piece(x, max(0, at - 6 * ms), n) * np.blackman(n))) ** 2
        fr = np.fft.fftfreq(n, 1 / a.fs)
        level = lambda s, c: s[np.abs(fr - c) < 4e3].sum()
        t = f[0] * 1e6 + o
        for name, c in (("the mirror image", -t), ("the carrier", 0), ("twice the frequency", 2 * t)):
            if abs(c) < a.fs / 2:
                print("%-20s %6.1f dB below the tone (before the burst: %.1f)" % (name, *(10 * np.log10(level(s, t) / level(v, c)) for v in (s, q))))


if __name__ == "__main__":
    main()
