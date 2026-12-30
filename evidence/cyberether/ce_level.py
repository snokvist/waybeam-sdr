#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Noise level (dB, 25 % and 50 % points over time) and the depth of the centre notch at 40 MS/s, per channel, retuned while running ("live") and
with a stop and a start ("stop"): ce_level.py LABEL. For comparing two builds of the driver. Receive only."""
import sys
import numpy as np
import SoapySDR
from SoapySDR import *
d=SoapySDR.Device("driver=wsdr"); d.setSampleRate(SOAPY_SDR_RX,0,40e6); d.setGainMode(SOAPY_SDR_RX,0,False)
for g in (30,):
  d.setGain(SOAPY_SDR_RX,0,g)
  s=d.setupStream(SOAPY_SDR_RX,SOAPY_SDR_CF32); on=False; out=[]
  def run(f,live):
    if live: d.setFrequency(SOAPY_SDR_RX,0,f)
    else:
      d.deactivateStream(s); d.setFrequency(SOAPY_SDR_RX,0,f); d.activateStream(s)
    n=0; b=np.empty(16384,np.complex64); P=[]
    while n<int(40e6*0.4):
      r=d.readStream(s,[b],16384);
      if r.ret>0:
        n+=r.ret
        if n>40e6*0.2 and r.ret>=4096 and len(P)<300: P.append(np.abs(np.fft.fftshift(np.fft.fft(b[:4096]*np.hanning(4096))))**2/4096/1500)
    P=np.array(P); q=10*np.log10(np.percentile(P,25,axis=0)+1e-20); m=10*np.log10(np.median(P,axis=0)+1e-20)
    return "%6.1f/%6.1f notch %5.1f"%(np.median(q),np.median(m),np.median(q[2040:2057])-np.median(q))
  d.activateStream(s)
  for live in (True,False):
    print(sys.argv[1],"live " if live else "stop ",[ (int(f/1e6),run(f,live)) for f in (5510e6,2437e6,5190e6,2437e6)],flush=True)
  d.deactivateStream(s); d.closeStream(s)
