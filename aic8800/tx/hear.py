#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# On a PC with a second receiver: finds a burst of tone.py in a recording and says how like the intended one it is. numpy.
#   wsdr_rxtest --pid 0xb812 --freq 5805e6 --rate 2 --seconds 6 --gain 30 --dump x.cs16      (start it, then tone.py on the board)
#   hear.py x.cs16 chirp:3.5:4.5:0x100 [--period 240] [--fs 20e6]
# The recording: int16 I Q, its centre where the chip's is. Match: 1 is the same but for level, phase and a steady offset in
# frequency; beside it the match with the same words in another order, which is what chance gives.
import argparse, os, sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import waves


def reference(words, period, fs):  # one round of the waveform, or 128 us of a single word
    n = int((len(words) if len(words) > 1 else 128) * period / 240e6 * fs)
    f, a = np.array([waves.split(w) for w in words]).T
    k = (np.arange(n) / fs * 240e6 / period).astype(int) % len(words)
    return a[k] * np.exp(2j * np.pi * np.cumsum(f[k]) * 1e6 / fs), f


def find(x, lo, hi, fs):  # where 0.5 ms have the most power between lo and hi (MHz), and how much over the usual
    n = int(fs / 2000)
    f = np.fft.fftfreq(n, 1e6 / fs)
    band = (f > lo - 0.1) & (f < hi + 0.1)
    p = np.array([(np.abs(np.fft.fft(piece(x, i * n, n))[band]) ** 2).sum() for i in range(len(x) // 2 // n)])
    return int(p.argmax()) * n, 10 * np.log10(p.max() / np.median(p))


def piece(x, at, n):
    v = np.asarray(x[2 * at : 2 * (at + n)], np.float32)
    return v[0::2] + 1j * v[1::2]


def match(y, ref, fs, offsets):
    size = 1 << int(np.ceil(np.log2(len(y) + len(ref))))
    Y = np.fft.fft(y, size)
    power = np.concatenate([[0], np.cumsum(np.abs(y) ** 2)])
    best = (0, 0, 0)
    for o in offsets:
        r = ref * np.exp(2j * np.pi * o * np.arange(len(ref)) / fs)
        c = np.abs(np.fft.ifft(Y * np.conj(np.fft.fft(r, size))))[: len(y) - len(ref)]
        i = int(c.argmax())
        m = c[i] / np.sqrt((power[i + len(ref)] - power[i]) * (np.abs(ref) ** 2).sum())
        if c[i] > best[0]:
            best = (c[i], m, o)
    return best[1], best[2]


def main():
    p = argparse.ArgumentParser()
    p.add_argument("file")
    p.add_argument("wave")
    p.add_argument("--period", type=float, default=240)
    p.add_argument("--fs", type=float, default=20e6)
    a = p.parse_args()
    x = np.memmap(a.file, "<i2", "r")
    words = waves.words(a.wave)
    ref, f = reference(words, a.period, a.fs)
    at, over = find(x, f.min(), f.max(), a.fs)
    print("%.2f s: the most power at %.4f s, %.1f dB over the usual in its band" % (len(x) / 2 / a.fs, at / a.fs, over))
    ms = int(a.fs / 1000)
    y = piece(x, max(0, at - 3 * ms), 7 * ms)
    m, o = match(y, ref, a.fs, np.arange(-60e3, 60.1e3, 1e3))
    if len(words) > 1:
        other = [words[i] for i in np.random.default_rng(1).permutation(len(words))]
        c, _ = match(y, reference(other, a.period, a.fs)[0], a.fs, np.arange(-60e3, 60.1e3, 1e3))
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
