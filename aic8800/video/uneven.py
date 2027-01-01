#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Makes uneven.h: eight points of a line last 18 18 18 18 18 18 18 30 cycles (../tx/place.h), and values taken at their middles would make the colour's
# carrier beat with that. For each of the eight a filter over its neighbours' values, by least squares: what comes out up to EDGE Hz is what went in, and its
# mirror images at multiples of 240 MHz / 156 are not there. numpy
import numpy as np

W = np.array([18] * 7 + [30]) / 240e6
T, TAPS, EDGE = W.sum(), 8, 5.3e6
mid = np.cumsum(W) - W / 2
at = lambda p: mid[p % 8] + p // 8 * T
rows, want = [], []
for f in np.linspace(0, EDGE, 90):
    for m in range(-8, 9):
        g = f + m / T
        weight = 1 if abs(g) <= EDGE else 0.25 if abs(g) < 7e6 else 0.03
        a = np.array([W[i] / T * np.sinc(g * W[i]) * np.exp(2j * np.pi * (f * at(i + k) - g * mid[i])) for i in range(8) for k in range(-TAPS, TAPS + 1)])
        rows += [weight * a.real, weight * a.imag]
        want += [weight * (m == 0), 0]
A, b = np.array(rows), np.array(want)
n = A.shape[1]
h = np.linalg.solve(A.T @ A + 1e-4 * np.eye(n), A.T @ b).reshape(8, -1)
e = (A @ h.ravel() - b).reshape(90, 17, 2)
inside = np.array([[abs(f + m / T) <= EDGE for m in range(-8, 9)] for f in np.linspace(0, EDGE, 90)])
r = np.hypot(e[..., 0], e[..., 1])
print("largest error up to %.1f MHz: %.1f dB, at 4.43 MHz %.1f dB; the values grow by %.2f at most" % (EDGE / 1e6, 20 * np.log10(r[inside].max()), 20 * np.log10(r[int(4.43e6 / EDGE * 89)][inside[int(4.43e6 / EDGE * 89)]].max()), abs(h).sum(1).max()))
with open("uneven.h", "w") as o:
    o.write("// By uneven.py: do not edit\nconstexpr int kTaps = %d;\nalignas(64) constexpr float kUneven[8][2 * kTaps + 1] = {\n" % TAPS)
    o.write("".join("    {" + ", ".join("%.5ff" % v for v in x) + "},\n" for x in h) + "};\n")
