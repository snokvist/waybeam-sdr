# CyberEther with the `wsdr` SoapySDR driver

_Tested 2026-12-30: CyberEther 2.1.0 (AppImage, x86-64), one RTL8812BU on USB 3, Ubuntu 26.04, Ryzen 5 7640HS with its Radeon 760M
(Vulkan). Receive only. "Before" is our driver at 4d8996a, "after" is with the five fixes below._

## In short

- **It works with CyberEther's own settings.** Shown at 2.5 to 40 MS/s: 100 % at each rate (before: 0 to 20 %). SDR Sweep runs (before: it
  stopped with an error). A saved flowgraph finds the adapter at USB 2 and USB 3
  (`after-replug.txt`).
- **At 40 MS/s raise Buffer Multiplier to 32:** 52 ms of room instead of 6.5. It helps over short pauses only: on a PC that stays busy samples
  were lost with 32 too (below), and the two were not compared under the same load.
- **SDR Sweep on USB 2 (8812CU, 8812BU): start CyberEther with `WSDR_GAPPED=1`, and set Settling Time to 0.001 ms.** Without it part of what
  a sweep shows is another frequency (2475 to 2481 MHz, for one; how much: below). With the option CyberEther sweeps at 20 MS/s, on the 8812CU 2400 to 2490 MHz in 2.2 s instead of
  8.7 s; with Capture Rate at 40 MS/s in 0.9 s. The samples come in pieces of 8192, and CyberEther gives up when a hop needs more in one piece:

  | Settling Time | 20 MS/s (its own choice) | 40 MS/s |
  |---|---|---|
  | default | 10 kHz with Dwell 1 or 2, 20 kHz with 4, 5 kHz with 1: work; 10 kHz with 4: stops | Dwell 1: 20 kHz works, 10 kHz stops |
  | 0.001 ms | 10 kHz with Dwell 4: works | 10 kHz with Dwell 1: works |

  Finer or longer than that may still stop. (`cu-gapped-limits.txt`, `cu-gapped-cyberether.txt`; what it shows at 2478 MHz: `cu-where.txt`.) At 20 MS/s the lowest 2 MHz, 2400 to 2402, are still wrong
  (calculated); whether 40 MS/s has them right the measurement could not tell. Not for the SDR block: it would show gaps. An 8812BU at USB 2: as fast (below). An 8812EU: not tried.
- **Buffer Loss after a rate change is CyberEther's own:** its chain stops for a moment while our samples keep coming, and the figure counts from
  the start of the stream, so the burst stays in it and only fades (8.4 % at 20 MS/s and 10.7 % at
  40, 4 s after the change; the 10.7 % includes the burst at 20 MS/s before it; `after-live.txt`). Nothing more was lost in the seconds after that; in an earlier run on a
  busier PC (load 4.5) 40 MS/s with Multiplier 4 went on losing a little (no log kept). Changing Buffer Multiplier starts it again at 0.

## Install

1. Our module and the USB switch:
   ```sh
   git submodule update --init external/devourer
   cmake -S . -B build-soapy -DWSDR_SOAPY=ON
   cmake --build build-soapy -j --target wsdrSupport wsdr_usbmode
   ```
2. CyberEther: [cyberether.org](https://cyberether.org) links the release's AppImage. It finds the system's SoapySDR (0.8) by itself.
   ```sh
   curl -LO https://github.com/luigifcruz/CyberEther/releases/download/v2.1.0/CyberEther-linux-x64.AppImage
   sha256sum CyberEther-linux-x64.AppImage   # 9b409c15d0d42492452fd7eeed10979fbed5589e10afab3dbd8175fc2e5d40e4
   chmod +x CyberEther-linux-x64.AppImage
   ```
3. Start it. `WSDR_USB3=1` switches an 8812BU to USB 3 as it is opened (it comes up at USB 2 after every plug-in; by hand:
   `build-soapy/wsdr_usbmode --bus 1 --port 1 --to 3`, bus and port as `lsusb -t` shows them).
   ```sh
   WSDR_USB3=1 SOAPY_SDR_PLUGIN_PATH=$PWD/build-soapy ./CyberEther-linux-x64.AppImage
   ```
4. Add an **SDR** block, pick the adapter under Device, and connect a **Spectrum Analyzer**. Or open
   [`wsdr-viewer.yml`](../evidence/cyberether/wsdr-viewer.yml): 40 MS/s, Buffer Multiplier 32, the only 8812BU plugged in.

Two demos to start from, Wi-Fi at 40 MS/s and ExpressLRS at 80 MS/s: [`examples/cyberether`](../examples/cyberether/README.md).

One program at a time can hold the adapter. For the source at the same version: `git clone --branch v2.1.0 https://github.com/luigifcruz/CyberEther`.

## The five fixes

One commit each on this branch, each with an adversarial review and its corrections in it. One 8812BU, USB 3.

| # | Fix | Before | After | Evidence |
|---|---|---|---|---|
| 1 | **Steady timestamps** (`run_clock.h`): counted from the samples, drawn towards the clock by at most 0.2 samples a bank (faster only backwards, after a first bank read late) | 1203 false jumps a second at 40 MS/s (`probe.txt`); 0 to 20 % shown | 0 jumps; 100 % shown; a real hole keeps its length (732 banks) | `after-probe.txt`, `after-rates.txt`, `after-gap.txt` |
| 2 | **AGC never on the 20 MHz channel**, whatever `setBandwidth` asks | with a 20 MHz bandwidth, frozen runs a second: 52 to 63 at 20 MS/s, 59 to 62 at 40, 58 to 82 at 10 (three rounds; 56 to 530 at 20 in four earlier ones) | 0 in all nine, and in the four earlier ones; in another earlier 6 s at 10 MS/s there was 1 (no log kept) | `after-agc.txt` |
| 3 | **A stable `serial`:** `8812BU`, or `8812BU-0000:65:00.3-1` with several | saved flowgraph "not connected" after USB 3 to 2 | the same serial opens at both | `after-open.txt`, `after-rates.txt` |
| 4 | **Faster start after a stop:** no 30 ms wait, 2 ms drain | 94 ms a hop | 34 to 35 ms a hop; 1500 random restarts without a fault | `after-probe.txt`, `after-churn.txt` |
| 5 | **`WSDR_USB3=1`:** opening switches an 8812BU to USB 3 | 2.5 MS/s at most after a plug-in, until `wsdr_usbmode` | opens at USB 3 in 2.2 s | `after-open.txt` |

| In CyberEther, with all five | Result | Evidence |
|---|---|---|
| 2.5 / 5 / 10 / 20 / 40 MS/s at its defaults (Batches 8, Multiplier 4, Automatic Gain on) | from 2 s after each change: 100 % shown, 0 lost; CPU 16 / 28 / 42 / 65 / 109 % of a core | `after-rates.txt` |
| 40 MS/s for 10 minutes, Multiplier 32 | 100.0 % shown in all 40 windows, 0 lost, 0 gaps; 114 % CPU, 13 % GPU, load 1.4 to 3.1 | `soak-after.txt` |
| Both channels at 40 MS/s | 2 x 40 MS/s, 0 lost, 71 % CPU (no display) | `after-rates.txt` |
| 16 changes of frequency, gain, AGC and rate while running | all streaming; 5075 MHz refused | `after-live.txt` |
| Stop / start 20 times | 20 of 20, 3.8 to 4.0 s to open | `after-restarts.txt` |
| SDR Sweep 2400-2490 MHz, 20 MS/s | 0.42 s a sweep (0.99 without timestamps, before fix 4) | `after-sweep.txt` |
| SDR Sweep 5150-5350 MHz, 20 / 40 MS/s | 0.82 / 0.35 s (2.24 / 1.01) | `after-sweep.txt` |
| SDR Sweep 5150-5850 MHz, 40 MS/s | 1.4 s | `after-sweep.txt` |

Other programs: `tools/soapy_check.py` at the five rates, full rate with 0 overflows, timeouts and errors (`after-soapy-check.txt`). gqrx 2.17.7 at 40 MS/s through its
remote control: starts, five retunes (two of them between 5 and 2.4 GHz), stop and start again; the waterfall was seen running (`after-gqrx.txt`). SDR++ is not installed here: not
tested (its call order only with a made-up USB list). `wsdr_rxtest` sweeps 5190 to 5790 MHz (120 ms slots, and
a `set()` every 50 ms), 10 s each: 0 restarts, 0 drops (`after-rxtest-sweep.txt`). Noise level per channel (5510, 2437, 5190 MHz), old and new driver, three rounds each: medians within 0.2 dB, single
runs up to 2.8 dB apart (`after-level.txt`; "old" there and in `after-churn.txt` is the driver before fix 4).

What the fixes do not do:
- **1:** a card whose crystal is over 24 ppm slower than the PC's clock still gets a false jump now and then. This one: about 6 ppm (from 20 s of time stamps; no log kept).
- **2:** at 20 MS/s signals 10 to 20 MHz away fold in while the AGC is on. The ends of 5 GHz (channels 16, 17, 232, 233) have only the 20 MHz channel.
- **3:** CyberEther compares the serial itself, so with a second 8812BU plugged in the adapter has to be picked again. Two of a kind: only tried with a made-up USB list.
- **4:** `FastRetune` would save 5 ms more, but leaves the channel without its calibration; not used. In an earlier build of this fix the known RX-DMA stall
  came once in 1500 restarts and cleared itself; 0 in 1500 with the old driver and 0 in 1500 with the final one. Too few to tell apart (`after-churn.txt`).
- **5:** a port or cable without USB 3 is not tested on hardware.

## Results before the fixes

"Shown" is the share of the samples that reached the display. CPU is in percent of one core (this PC has 12 threads).
Evidence is in [`evidence/cyberether/`](../evidence/cyberether/).

### Without CyberEther

| Test | Result | Evidence |
|---|---|---|
| `SoapySDRUtil --find` | found, USB 3 | `usb-switch.txt` |
| `soapy_check.py`, 2.5 / 5 / 10 / 20 / 40 MS/s, 10 s each | full rate, 0 overflows, 0 timeouts, 0 errors; retune, gain and re-open too | `baseline-soapy-check.txt` |
| 40 MS/s, 20 s, CyberEther's calls and read size | 40.000 MS/s, 0 overflows | `probe.txt` |
| The same: timestamps that step forward by half a sample or more | 1203 a second, up to 61 samples; none is a real loss | `probe.txt` |

### In CyberEther

Seen, no log kept: the 15 live changes, the two refused settings, the 8 stop / starts of the copy, the exact words of the sweep's error, and the
1.1 ms of chain time below.

| Test | Driver as it is | Copy without timestamps |
|---|---|---|
| Listed, opens | yes, 3.8 s to open | yes |
| 2.5 / 5 / 10 / 20 / 40 MS/s, default Batches 8 (Multiplier 4; the copy at 40 MS/s with 32): shown | **0 / 0.3 / 0.5 / 4.8 / 19.9 %** | 100 / 100 / 100 / 100 % and, on a busy PC, 91 % |
| 40 MS/s, Batches 1, Multiplier 64, 15 s | 100 %, 0 overwritten, 0 gaps | not tested |
| 40 MS/s for 10 minutes | Batches 1, Multiplier 64: 0 gaps, 0.6 % overwritten in CyberEther's buffer, below | below |
| CPU / GPU at 40 MS/s, one channel | 119 % / 13 % (Batches 1) | 112 % / 13 % on a quiet PC |
| Both channels at 40 MS/s | 2 x 40 MS/s, 0 overwritten, 66 % CPU | 2 x 40 MS/s, 0 lost, 72 % CPU |
| Retune (also 2.4 to 5 GHz), gain, AGC, rate while running | 15 changes, all streaming again within 0.8 s | not tested |
| 5075 MHz (out of range), 8 MS/s (not a rate) | refused with a message; 10 MS/s used, with a message | not tested |
| Stop / start 20 times (device off and on) | 20 of 20 | 8 of 8 |
| Flowgraph saved at USB 3, adapter now at USB 2 | **"Selected device ... is not connected"** | same code |
| SDR Sweep, 2400-2490 and 5150-5350 MHz | **stops: "Could not capture 1000 contiguous samples"** | works, times below |
| Unplug and replug | the block stops with an error, CyberEther goes on; the adapter returns at USB 2. After `wsdr_usbmode` it streams again once picked again under Device, in the same window (`unplug.txt`) | not tested |
| Two adapters together | not tested: the 8812CU was locked by another session | not tested |

**40 MS/s for 10 minutes** (no timestamps, Batches 8, Multiplier 32; `soak-notime.txt`): received 39.95 to 40.01 MS/s throughout.
Another session loaded the PC for the first four minutes (load 7 to 15): 19.1 M samples (up to 0.9 % of a 15 s window) were overwritten in
CyberEther's buffer in 7 of those windows, and 1 gap came from our side. The remaining six minutes, with the load below 9 and falling: 100 % shown, nothing lost.
**So the losses at 40 MS/s are on CyberEther's side, when the PC is busy:** its chain needs about 1.1 ms of every 1.64 ms on one thread.
The driver as it is, for 10 minutes with Batches 1 and Multiplier 64 (`soak-shipped.txt`, load 1.4 to 6.9 from other work): 40.0 MS/s received, 0 gaps from our side;
147 M samples of 24 G overwritten in CyberEther's buffer, nearly all in 8 of the 40 windows (95 to 99.4 % shown there, 99.8 to 100 % in the others),
and 0.03 % counted as lost by the radio, which is the timestamps again.

Its default buffer (Multiplier 4) holds 6.5 ms at 40 MS/s, and 0.8 ms with Batches 1.

**Sweep speed** (no timestamps, 20 kHz resolution, dwell 1; `sweep-notime.txt`):

| Band | Capture rate | Time per sweep |
|---|---|---|
| 2400-2490 MHz | 20 MS/s (CyberEther's choice) | 0.99 s |
| 5150-5350 MHz | 20 MS/s | 2.24 s |
| 5150-5350 MHz | 40 MS/s | 1.01 s |

## Leads checked (as found before the fixes)

| Lead | Finding |
|---|---|
| No `serial` in the find results | **True.** Going from USB 3 to USB 2 on the same port changes the id, and the saved flowgraph no longer finds the adapter. The USB serial number is no help: this adapter's is `123456`, which looks like a chip default. |
| No settings | True, but CyberEther only looks for a setting called `biastee`; it would show none of ours. Of use to other programs only. |
| Never switches to USB 3 itself | True. CyberEther passes back only what `find` returned, so an opt-in has to be an environment variable (or a `usb3=1` argument for other programs). |
| DC removal costs CPU | **Hardly:** about 1 % of a core for one channel at 40 MS/s, 2 % for two. Leave it. |
| Path B leads A by ~146 ns | Known, uncorrected, not measured again here. |
| Stale banks not reported | True. CyberEther never asks for sensors, so it would not show them; it would act on an overflow. |
| Sweeps at 20 MS/s, slow retune | **True:** 94 ms a hop at 20 MS/s for 0.05 ms of wanted samples, so about 1.9 M samples pass per hop. |

## CyberEther's calls against our driver (before the fixes)

| Call | Ours | Gap |
|---|---|---|
| `enumerate`, `make` | yes | no `serial` (3) |
| `getFrequencyRange` | 2400-2500, 5080-6165 MHz | on 2.4 GHz it tunes only to the channel centres 2412 to 2484: near the band's ends a hop is up to 4.7 MHz off and its edge aliased; at 2500 MHz and 20 MS/s it is out of reach (6) |
| `getSampleRateRange`, `setSampleRate` | the fixed rates | none |
| `getBandwidthRange` | what fits the rate at that moment | CyberEther asks once, at 2.5 MS/s, and then offers only "2.5 MHz" at every rate (7) |
| `setBandwidth(rate)`, after every rate change | below 25 MHz: the 20 MHz channel | **with AGC at 20 MS/s the capture freezes** (2) |
| `setGainMode`, `setGain` for each channel | one gain for both | "Manual Gains" for two channels: the last one wins, without a message (8) |
| `getNativeStreamFormat`, `getStreamFormats` | CS16, CF32 | none |
| `activateStream`, `deactivateStream` around every retune | a full stop and start | slow (4) |
| `readStream` with `SOAPY_SDR_HAS_TIME` | yes | **not steady to half a sample** (1) |
| `hasHardwareTime`, `getHardwareTime` | the system clock | none seen |
| Overflow | `SOAPY_SDR_OVERFLOW` | shown as GAP; the stale banks are not reported (9) |
| No samples for 2 s | an in-place re-open takes longer | CyberEther would stop with "stopped delivering samples". Read in the code, not seen |

## The 8812CU and the MT7922

Measured on 2026-12-30 with the merged driver (1f014ae); "before" is 4d8996a. CyberEther 2.1.0 ran without a window (`ce_headless.sh`), Batches 8,
Multiplier 4 unless said otherwise. The MT7922 was in SDR mode under the kernel module.

| Test | RTL8812CU, USB 2 | MT7922, PCIe | Evidence (`evidence/cyberether/`) |
|---|---|---|---|
| Listed, opened by its serial | `8812CU` | `MT7922` | `cu-soapy.txt`, `mt7922-soapy-check.txt` |
| `soapy_check.py` | 2.5 and 5 MS/s: full rate, 0 overflows, timeouts, errors | the same at 2.5, 5, 10, 20, 40 and 80 MS/s | the same |
| False time jumps a second, before / now | 217 to 319 / **0** | 234 to 2625 / **0** | `cu-soapy.txt`, `mt7922-soapy.txt` |
| One retune, before / now | 253 / **223 ms**, 0 failed | 51 or 65 ms with both, 0 failed: the change does not reach it | the same |
| CyberEther: shown | 100 % at both rates, 0 lost | 100 % at all six; at 80 MS/s up to 0.05 % lost in its buffer in 5 s, none with Multiplier 32 | `cu-cyberether.txt`, `mt7922-cyberether.txt` |
| 80 MS/s for a minute, Multiplier 32 | - | 100 %, 0 lost; in another minute 0.9 % was lost in CyberEther's buffer, with another program on 4 cores shortly before | `mt7922-cyberether-80.txt` |
| Changes while streaming (16 / 17) | all streaming again; 5075 MHz refused, 8 MS/s became 5 | the same; 8 MS/s became 10 | `cu-cyberether.txt`, `mt7922-live-sweep.txt` |
| 20 stop / starts | 20 of 20, 8.3 to 9.3 s each | 20 of 20, 2.2 to 2.4 s each | the same |
| SDR Sweep 2400-2490 / 5150-5350 / 5150-5850 MHz | 8.7 s / 20 s / not tested | 0.39 / 1.2 / 4.4 s | the same |
| Random restarts | 1000, 0 faults | not tested | `cu-churn.txt` |

**An 8812BU (40 MS/s) and the 8812CU (5 MS/s) at once**, in two SDR blocks (`wsdr-two.yml`): 100 % shown on both, 0 lost, 2 x 10 s (`two-adapters.txt`).

**Two CyberEthers at once** are too much at the high rates: with a second one on the 8812CU, the MT7922's showed 87 % at 20 MS/s and 86 to 91 % at 80,
all of it lost in CyberEther's buffer (`mt7922-cyberether-busy.txt`).

What they showed that is not good yet:
- **Sweeps at USB 2 without `WSDR_GAPPED=1` show wrong frequencies.** The Realtek adapters tune to channel centres only (2412 to 2472 in steps of 5, and
  2484 MHz; every 5 MHz on 5 GHz) and capture 5 MHz around them at 5 MS/s, 2.5 at 2.5 MS/s. What a hop needs beyond that is another frequency. Calculated for
  CyberEther's hops (`ce_reach.py`, `ce_reach.txt`), the share of the band that shows mostly another frequency:

  | Sweep | 2.5 MS/s (8812BU, where USB 2 allows no more) | 5 MS/s (8812CU) | 20 MS/s, with the option | 40 MS/s, with it |
  |---|---|---|---|---|
  | 2400-2490 MHz | 61 % | 30 %, and partly at 20 % more | 2 % (2400 to 2402), partly at 3 % more | under 1 % |
  | 5150-5350 MHz | 50 % | 13 %, and partly at 29 % more | under 1 % | 0 |

  At 2.5 MS/s the 8812BU also folds its 5 MHz channel twice (FINDINGS): two frequencies lie on top of each other everywhere there.
  The driver only warns in the log. On the 8812CU, 9 of the frequencies the sweep asks for on 2.4 GHz (2402 to 2408, 2475 to 2481 and 2488 MHz) are out of reach
  altogether; measured at 2478 MHz (`cu-where.txt`). Besides, its low rates let signals from all of the 20 MHz channel fall on each other (FINDINGS, "lower LA
  rates are sample selection"); against an 8812BU at the same moments, around 2437 and 5190 MHz, that did not show (no log kept).
- **Fixed (#134). MT7922, two channels at 80 MS/s:** were accepted, with channel 1 all zeros (`mt7922-two-channels.txt`). The card streams one antenna there; now the
  driver refuses, and CyberEther logs why (`mt7922-two-channels-after.txt`).

**An 8812BU at USB 2, and both Realtek adapters once more** with the driver as merged (7a66af6), after a replug: no sample lost, and no false time jump at each one's
highest rate (`after-replug.txt`):

| Test | 8812BU, USB 2 | 8812BU, USB 3 | 8812CU |
|---|---|---|---|
| Rates, 100 % shown (at USB 3 with Multiplier 32) | 2.5 MS/s, the only one offered on this port | 10, 20, 40 MS/s | 2.5, 5 MS/s |
| SDR Sweep 2400-2490 MHz | 7.7 s, but 61 % of it wrong (calculated, above) | 0.42 s | 8.8 s, 30 % of it wrong |
| The same with `WSDR_GAPPED=1`, Settling Time 0.001 ms: 20 / 40 MS/s | 2.0 / 1.1 s | - | 2.2 / 0.9 s |
| SDR Sweep 5150-5350 MHz, with the option: 20 / 40 MS/s | 3.6 s / not tested | 0.82 s without it | 5.3 / 2.4 s |
| Random restarts | not tested | 300, 0 faults | 200, 0 faults |
| Both at once, in two SDR blocks, 2 x 10 s | not tested | 40 MS/s, 100 % shown | 5 MS/s, 99.9 and 100 % shown |

At USB 2 the link measured a little too slow for 5 MS/s with the driver's margin (README, note 3); why is not known. The driver before #131 offered 2.5 MS/s there too.

**The MT7922 without the kernel module** (`mediatek/tools/vfio.sh up`, real-time rights given; `mt7922-vfio-soapy.txt`, `mt7922-vfio-cyberether.txt`)
passed the same tests, in about 7 minutes of receiving, and the card went back to Wi-Fi afterwards:

| Test | Result |
|---|---|
| False time jumps, 2.5 to 80 MS/s | 0 |
| CyberEther, all six rates | 100 % shown; at 80 MS/s with Multiplier 4 up to 0.07 % lost in its buffer in 5 s, none with 32 |
| 80 MS/s for a minute, Multiplier 32 | 100 %, 0 lost |
| One retune | 40 ms, old driver and new (51 or 65 ms with the module) |
| SDR Sweep 2400-2490 / 5150-5350 / 5150-5850 MHz | 0.32 / 0.96 / 3.5 s |
| 17 changes while streaming, 20 stop / starts | all; 2.7 to 3.9 s a start |
| `soapy_check.py` at 20 and 80 MS/s | full rate, 0 overflows, timeouts, errors |

**Not tested:** the 8812EU, MT7921 and MT7921AU; two adapters of one kind.

## Gaps, by benefit against effort

| # | Gap | Whose | Benefit | Effort |
|---|---|---|---|---|
| 1 | **Fixed. Timestamps wobble.** Two causes: `BankMeta::t_utc` is seconds in a double (238 ns steps: 5 samples at 20 MS/s), and `CaptureClock` moves its anchor within a run | ours | very high: the display and sweeps | small |
| 2 | **Fixed. AGC at 20 MS/s freezes the capture:** 39 to 368 times a second with CyberEther's `setBandwidth(20e6)`, 0 without it (3 of 3 pairs, `probe.txt`). CyberEther turns AGC on by default | ours | high | small |
| 3 | **Fixed. No stable `serial`** | ours | high | small |
| 4 | **Fixed. 94 ms a hop.** 19 ms stop, 74 ms to the first sample. 30 ms of that is the Receiver waiting for more setter calls, 30 ms its bulk-IN drain | ours | high for sweeps | medium |
| 5 | **Fixed.** USB 3 switch, opt-in | ours | medium | small |
| 6 | 2.4 GHz range claims more than it can tune | ours, and maybe the chip | medium | small to say so; tuning between channels not tested |
| 7 | Bandwidth list depends on the rate at open | ours | low | small |
| 8 | No gain per path | ours; whether the chip can: not tested | low | medium |
| 9 | Stale banks not reported | ours | low (0 in 293k banks in earlier runs here) | small |
| 10 | **Discarded samples are not shown as loss:** Buffer Loss 0 % and no GAP while up to all of them are thrown away; only Throughput falls | CyberEther's | reporting only: it saves the search for the cause | - |
| 11 | Frequencies are carried as 32-bit floats: 5180 MHz becomes 5180.000256 | CyberEther's | low | - |
| 12 | Spectrum Analyzer refuses two channels: put a Slice block before it | CyberEther's, documented | low | - |
| 13 | 40 MS/s leaves its one-thread chain little room on a busy PC | CyberEther's | medium | - |

### For CyberEther (10): a repro without hardware

[`repro/jitter_device.cpp`](../evidence/cyberether/repro/jitter_device.cpp) is a SoapySDR device of 47 lines. Its samples never stop; its
timestamps move by `JITTER_NS` on every other read. At 10 MS/s with Batches 8 (`repro/result.txt`):

| `JITTER_NS` | Shown | GAP | Buffer Loss |
|---|---|---|---|
| 0 | 100 % | 0 | 0 |
| 500 | **0 %** | 0 | 0 |

`StreamBuffer::push` marks a break wherever a timestamp is not the expected one, and `pop` discards what is left of a frame before it
(`src/domains/io/sdr/tools/stream_buffer.cc`). The block's Buffer Loss counts only `overwrittenSamples`; the discarded and skipped ones appear
only in the tensor attribute `radioLostSamples`. Our wobble was our fault, and is fixed here (1). Theirs is small: Throughput falls, but Buffer
Loss and GAP, where one looks for lost samples, stay at 0. Not reported to them: with steady time stamps it does not affect us.
