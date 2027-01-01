#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# A whole 802.11a packet, 20 MHz wide, as words for tone.c: an amplitude and a frequency every 9 cycles of 240 MHz, 26.7 M a second. numpy and scipy.
#   wifi.py beacon:NAME:CHANNEL OUT.bin [--rate 6] [--beside W]      a beacon: a network NAME that phones and PCs show in their lists (nobody can join it)
#   wifi.py data:BYTES OUT.bin --rate 54                              a packet of random bytes to nobody
# --rate: 6 9 12 18 24 36 48 54 Mbit/s. --beside: how much what is sent beside the channel counts against what is wrong inside it: 0.3 by default,
# 1 is cleaner beside it and worse inside. OUT.bin goes to the board: tone.py 5805 @OUT.bin --long
# How: amplitude and frequency stand still for a word, which at 20 MHz is 15 dB at best when each word simply goes to where the signal is next. So the words are
# chosen together instead, by least squares (Gauss-Newton), for the least error inside the channel. ../TX.md has the figures.
import argparse, binascii, struct, sys
import numpy as np

CYC = 9
T = CYC / 240e6
STEP = 160e6 / 32768
RATES = {6: (0b1101, 1, 24, 0), 9: (0b1111, 1, 36, 1), 12: (0b0101, 2, 48, 0), 18: (0b0111, 2, 72, 1), 24: (0b1001, 4, 96, 0), 36: (0b1011, 4, 144, 1), 48: (0b0001, 6, 192, 2), 54: (0b0011, 6, 216, 1)}  # RATE, bits a carrier, data bits a symbol, which bits go out
KEEP = [(0, 1), (0, 1, 2, 5), (0, 1, 2)]  # of the coded bits: all; of 6; of 4
SHORT = np.zeros(53, complex)
SHORT[np.array([-24, -20, -16, -12, -8, -4, 4, 8, 12, 16, 20, 24]) + 26] = np.array([1, -1, 1, -1, -1, 1, -1, -1, 1, 1, 1, 1]) * (1 + 1j) * np.sqrt(13 / 6)
LONG = np.array([1, 1, -1, -1, 1, 1, -1, 1, -1, 1, 1, 1, 1, 1, 1, -1, -1, 1, 1, -1, 1, -1, 1, 1, 1, 1, 0, 1, -1, -1, 1, 1, -1, 1, -1, 1, -1, -1, -1, -1, -1, 1, 1, -1, -1, 1, -1, 1, -1, 1, 1, 1, 1], complex)
K = np.arange(-26, 27)
DATA = np.array([k + 26 for k in K if k not in (-21, -7, 0, 7, 21)])


def scrambler(seed, n):
    s, o = seed, np.zeros(n, int)
    for i in range(n):
        o[i] = b = (s >> 6 ^ s >> 3) & 1
        s = (s << 1 | b) & 127
    return o


POL = 1 - 2 * scrambler(127, 127)


def coded(bits):
    x = np.r_[np.zeros(6, int), bits]
    f = lambda taps: sum(x[6 - t : len(x) - t] for t in taps) & 1
    return np.stack([f((0, 2, 3, 5, 6)), f((0, 1, 2, 3, 6))], 1).ravel()


def interleave(c, bpsc):
    n, s, k = 48 * bpsc, max(bpsc // 2, 1), np.arange(48 * bpsc)
    i = n // 16 * (k % 16) + k // 16
    o = np.empty((len(c) // n, n), int)
    o[:, s * (i // s) + (i + n - 16 * i // n) % s] = c.reshape(-1, n)
    return o


def points(c, bpsc):
    b = c.reshape(len(c), 48, bpsc)
    if bpsc == 1:
        return 2.0 * b[..., 0] - 1
    h = bpsc // 2
    gray = {1: [-1, 1], 2: [-3, -1, 3, 1], 3: [-7, -5, -1, -3, 7, 5, 1, 3]}[h]
    g = lambda v: np.array(gray, float)[sum(v[..., i] << h - 1 - i for i in range(h))]
    return (g(b[..., :h]) + 1j * g(b[..., h:])) / np.sqrt({1: 2, 2: 10, 3: 42}[h])


def packet(psdu, rate):  # the carriers of each part: (start in us, useful part's start, carriers)
    r, bpsc, nd, keep = RATES[rate]
    n = len(psdu)
    sig = np.array([r >> 3 - i & 1 for i in range(4)] + [0] + [n >> i & 1 for i in range(12)])
    sig = np.r_[sig, sig.sum() % 2, np.zeros(6, int)]
    nb = -(-(16 + 8 * n + 6) // nd) * nd
    b = np.zeros(nb, int)
    b[16 : 16 + 8 * n] = np.unpackbits(np.frombuffer(psdu, np.uint8), bitorder="little")
    b ^= np.resize(scrambler(93, 127), nb)
    b[16 + 8 * n : 22 + 8 * n] = 0
    c = coded(b)
    if keep:
        c = c.reshape(-1, (0, 6, 4)[keep])[:, KEEP[keep]].ravel()
    d = np.concatenate([points(interleave(coded(sig), 1), 1), points(interleave(c, bpsc), bpsc)])
    X = np.zeros((len(d), 53), complex)
    X[:, DATA] = d
    X[:, [5, 19, 33, 47]] = np.array([1, 1, 1, -1]) * POL[np.arange(len(d)) % 127][:, None]
    return [(0, 8, 0, SHORT), (8, 16, 9.6, LONG)] + [(16 + 4 * i, 20 + 4 * i, 16.8 + 4 * i, X[i]) for i in range(len(d))]


def signal(parts, t):  # at the times t (us), rms 1; each part's ends rounded over 0.1 us
    z = np.zeros(len(t), complex)
    for a, e, u, X in parts:
        i = np.flatnonzero((t > a - 0.05) & (t < e + 0.05))
        w = np.clip((t[i] - a + 0.05) / 0.1, 0, 1) * np.clip((e + 0.05 - t[i]) / 0.1, 0, 1)
        z[i] += np.sin(np.pi / 2 * w) ** 2 * (np.exp(2j * np.pi * 0.3125 * np.outer(t[i] - u, K)) @ X) / np.sqrt(52)
    return z


def choose(parts, beside=0.3, rounds=12, over=6, shift=0.0):  # amplitudes (of the top), frequencies (MHz)
    import scipy.sparse as sp
    from scipy.signal import firwin
    from scipy.sparse.linalg import splu

    end = parts[-1][1] + 0.3
    n = int(np.ceil((end + 0.3) / (T * 1e6)))
    N, t0 = n * over, -0.3
    u = (np.arange(over) + 0.5) / over
    want = signal(parts, t0 + (np.arange(N) + 0.5) * T * 1e6 / over)
    a = np.abs(signal(parts, t0 + (np.arange(n) + 0.5) * T * 1e6))
    ph = np.unwrap(np.angle(signal(parts, t0 + np.arange(n + 1) * T * 1e6) + 1e-9))
    taps = firwin(16 * over + 1, 8.75e6, fs=over / T, window=("kaiser", 5))
    h = len(taps) // 2
    F = sp.diags([np.full(N, c) for c in taps], range(-h, h + 1), shape=(N, N), format="csr")
    W = sp.vstack([F, beside * (sp.identity(N) - F)]).tocsr()
    row, seg, U = np.arange(N), np.arange(N) // over, np.tile(u, n)
    turn = lambda ph: np.exp(1j * (ph[seg] * (1 - U) + ph[seg + 1] * U))
    cost = lambda a, ph: (np.abs(W @ (a[seg] * turn(ph) - want)) ** 2).sum()
    c, lam = cost(a, ph), 1e-2
    for _ in range(rounds):
        E = turn(ph)
        v = a[seg] * E
        J = sp.hstack([sp.csr_matrix((E, (row, seg)), (N, n)), sp.csr_matrix((np.r_[1j * v * (1 - U), 1j * v * U], (np.r_[row, row], np.r_[seg, seg + 1])), (N, n + 1))]).tocsr()
        Z, r = W @ J, W @ (v - want)
        A = sp.vstack([Z.real, Z.imag]).tocsc()
        # the unknowns in the order of time: then the matrix is a narrow band
        order = np.argsort(np.r_[np.arange(n) + 0.5, np.arange(n + 1)], kind="stable")
        M, g = (A.T @ A).tocsc()[order][:, order], (A.T @ np.r_[r.real, r.imag])[order]
        for _ in range(7):
            d = np.empty(2 * n + 1)
            d[order] = -splu((M + lam * sp.identity(2 * n + 1)).tocsc(), permc_spec="NATURAL").solve(g)
            a2, p2 = np.maximum(a + d[:n], 0), ph + d[n:]
            c2 = cost(a2, p2)
            if c2 < c:
                better = 1 - c2 / c
                a, ph, c, lam = a2, p2, c2, max(lam / 4, 1e-6)
                break
            lam *= 6
        else:
            break
        if better < 0.003:
            break
    return a, np.diff(ph) / 2 / np.pi / T / 1e6 + shift


def words(a, f, peak):  # the frequency's rounding carried on
    out, at, want = [], 0.0, 0.0
    for x, m in zip(np.round(a / a.max() * peak).astype(int), f):
        want += m
        q = int(np.clip(round((want - at) * 1e6 / STEP), -8192, 8191))
        at += q * STEP / 1e6
        out.append(1 << 28 | (q & 0x3FFF) << 12 | int(x))
    return out


def beacon(name, channel):
    mac = bytes([0x02, 0x41, 0x49, 0x43, 0x88, 0x00])  # made up, "locally administered"
    b = bytes([0x80, 0, 0, 0]) + b"\xff" * 6 + mac + mac + bytes(2)
    b += struct.pack("<QHH", 0, 100, 0x0001) + bytes([0, len(name)]) + name + bytes([1, 8, 0x8C, 0x12, 0x98, 0x24, 0xB0, 0x48, 0x60, 0x6C]) + bytes([3, 1, channel])
    return b + struct.pack("<I", binascii.crc32(b))


def main():
    p = argparse.ArgumentParser()
    p.add_argument("what")
    p.add_argument("out")
    p.add_argument("--rate", type=int, default=6, choices=sorted(RATES))
    p.add_argument("--beside", type=float, default=0.3)
    p.add_argument("--peak", type=lambda v: int(v, 0), default=0x200, help="the largest amplitude")
    a = p.parse_args()
    kind, *v = a.what.split(":")
    if kind == "beacon" and len(v) == 2 and 1 <= len(v[0].encode()) <= 32:
        psdu = beacon(v[0].encode(), int(v[1]))
    elif kind == "data" and len(v) == 1:
        psdu = b"\x08\0\0\0" + b"\x42" * 6 + b"\x02AIC\x88\0" * 2 + bytes(2) + np.random.default_rng(1).bytes(int(v[0]))
        psdu += struct.pack("<I", binascii.crc32(psdu))
    else:
        sys.exit("beacon:NAME:CHANNEL or data:BYTES")
    if not 1 <= a.peak <= 0xFFF:
        sys.exit("--peak 1 to 4095")
    parts = packet(psdu, a.rate)
    w = words(*choose(parts, a.beside), a.peak)
    open(a.out, "wb").write(struct.pack("<%dI" % len(w), *w))
    print("%d bytes at %d Mbit/s: %.0f us, %d words" % (len(psdu), a.rate, len(w) * T * 1e6, len(w)))


if __name__ == "__main__":
    main()
