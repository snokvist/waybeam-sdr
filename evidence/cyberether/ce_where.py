#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Told to tune to a frequency, does an adapter show that frequency? Its power in the 2 MHz around it, in 1 ms steps for 2 s, against the
power a second adapter (8812BU, 40 MS/s) has at the same moments, 2 MHz at a time: Wi-Fi comes in bursts, so the right place follows best.
Receive only.  ce_where.py "driver=wsdr,serial=8812CU" 5e6 2402e6 2407e6 2478e6 ..."""
import sys, threading, time
import numpy as np
import SoapySDR
from SoapySDR import SOAPY_SDR_CF32, SOAPY_SDR_RX
SoapySDR.setLogLevel(SoapySDR.SOAPY_SDR_ERROR)
D, fs = SoapySDR.Device(sys.argv[1]), float(sys.argv[2])
R = SoapySDR.Device("driver=wsdr,serial=8812BU")
def start(d, rate, f):
    d.setSampleRate(SOAPY_SDR_RX, 0, rate); d.setBandwidth(SOAPY_SDR_RX, 0, rate); d.setGain(SOAPY_SDR_RX, 0, 35); d.setFrequency(SOAPY_SDR_RX, 0, f)
    assert abs(d.getSampleRate(SOAPY_SDR_RX, 0) - rate) < 1
    s = d.setupStream(SOAPY_SDR_RX, SOAPY_SDR_CF32); d.activateStream(s); return s
def grab(d, s, o):
    t = time.monotonic()
    while time.monotonic() - t < 2:
        b = np.empty(8192, np.complex64); r = d.readStream(s, [b], 8192, timeoutUs=200000)
        if r.ret > 0: o.append((r.timeNs, b[:r.ret]))
def power(o, rate, t0, offs, n):
    p, m = np.zeros((n, len(offs))), np.zeros(n)
    for t, x in o:
        i = (t - t0) // 1000000; k = len(x) // 1024 * 1024
        if 0 <= i < n and k:
            X = np.sum(np.abs(np.fft.fft(x[:k].reshape(-1, 1024), axis=1)) ** 2, 0); f = np.fft.fftfreq(1024, 1 / rate)
            p[i] += [X[np.abs(f - c) <= 1e6].sum() for c in offs]; m[i] += k
    return p, m
for f in map(float, sys.argv[3:]):
    c = 2412e6 if f < 2432e6 else 2472e6
    offs = np.arange(-16e6, 17e6, 2e6); offs = np.append(offs, f - c)
    r, s = start(R, 40e6, c), start(D, fs, f); time.sleep(0.4); A, B = [], []
    th = threading.Thread(target=grab, args=(R, r, A)); th.start(); grab(D, s, B); th.join()
    for d, x in ((R, r), (D, s)): d.deactivateStream(x); d.closeStream(x)
    t0 = max(A[0][0], B[0][0]) + 5000000
    pa, na = power(A, 40e6, t0, offs, 1900); pb, nb = power(B, fs, t0, [0.0], 1900); ok = (na > 0) & (nb > 0)
    y = np.log(pb[ok, 0] / nb[ok] + 1e-12); cc = [np.corrcoef(y, np.log(pa[ok, k] / na[ok] + 1e-12))[0, 1] for k in range(len(offs))]
    k = int(np.argmax(cc[:-1]))
    print("%4.1f MS/s, told %.0f MHz: follows the reference at that frequency %.2f; best at %.0f MHz, %.2f" % (fs / 1e6, f / 1e6, cc[-1], (c + offs[k]) / 1e6, cc[k]), flush=True)
