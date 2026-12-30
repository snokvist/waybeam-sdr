# CyberEther with the `wsdr` SoapySDR driver

_Tested 2026-12-30: CyberEther 2.1.0 (AppImage, x86-64), our driver at 4d8996a, one RTL8812BU on USB 3, Ubuntu 26.04, Ryzen 5 7640HS
with its Radeon 760M (Vulkan). Receive only. No driver change has been made yet: this is the report before the fixes._

## In short

- **It runs, but with the driver as it is the display gets 0 to 20 % of the samples, and SDR Sweep stops with an error.** The driver
  delivers everything. Its timestamps wobble by a few samples, and CyberEther takes each forward step of half a sample as lost data.
- **Without the timestamps** (a throwaway copy of the driver) 2.5 to 20 MS/s show 100 %, and 40 MS/s ran its last 6 minutes of 10 without a loss.
- **Until that is fixed:** SDR block with **Batches 1, Buffer Multiplier 64, Automatic Gain off**. On a quiet PC that shows 100 % at 40 MS/s;
  over 10 minutes on a busy one 99.4 %. Sweeps have no workaround.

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
3. The 8812BU to USB 3, once after each plugging in (bus and port as `lsusb -t` shows them):
   ```sh
   build-soapy/wsdr_usbmode --bus 1 --port 1 --to 3
   ```
4. Start it, add an **SDR** block, pick the adapter under Device, and connect a **Spectrum Analyzer**. Or open
   [`wsdr-viewer.yml`](../evidence/cyberether/wsdr-viewer.yml), which has the settings above, and pick the adapter there.
   ```sh
   SOAPY_SDR_PLUGIN_PATH=$PWD/build-soapy ./CyberEther-linux-x64.AppImage
   ```

One program at a time can hold the adapter. For the source at the same version: `git clone --branch v2.1.0 https://github.com/luigifcruz/CyberEther`.

## Results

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

| Test | Driver as it is | Copy without timestamps |
|---|---|---|
| Listed, opens | yes, 3.8 s to open | yes |
| 2.5 / 5 / 10 / 20 / 40 MS/s, default Batches 8: shown | **0 / 0.3 / 0.5 / 4.8 / 19.9 %** | 100 / 100 / 100 / 100 % and, on a busy PC, 91 % |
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

## Your leads

| Lead | Finding |
|---|---|
| No `serial` in the find results | **True.** Going from USB 3 to USB 2 on the same port changes the id, and the saved flowgraph no longer finds the adapter. The USB serial number is no help: this adapter's is `123456`, which looks like a chip default. |
| No settings | True, but CyberEther only looks for a setting called `biastee`; it would show none of ours. Of use to other programs only. |
| Never switches to USB 3 itself | True. CyberEther passes back only what `find` returned, so an opt-in has to be an environment variable (or a `usb3=1` argument for other programs). |
| DC removal costs CPU | **Hardly:** about 1 % of a core for one channel at 40 MS/s, 2 % for two. Leave it. |
| Path B leads A by ~146 ns | Known, uncorrected, not measured again here. |
| Stale banks not reported | True. CyberEther never asks for sensors, so it would not show them; it would act on an overflow. |
| Sweeps at 20 MS/s, slow retune | **True:** 94 ms a hop at 20 MS/s for 0.05 ms of wanted samples, so about 1.9 M samples pass per hop. |

## CyberEther's calls against our driver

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

## Gaps, by benefit against effort

| # | Gap | Whose | Benefit | Effort |
|---|---|---|---|---|
| 1 | **Timestamps wobble.** Two causes: `BankMeta::t_utc` is seconds in a double (238 ns steps: 5 samples at 20 MS/s), and `CaptureClock` moves its anchor within a run | ours | very high: the display and sweeps | small |
| 2 | **AGC at 20 MS/s freezes the capture:** 39 to 368 times a second with CyberEther's `setBandwidth(20e6)`, 0 without it (4 of 4 pairs). CyberEther turns AGC on by default | ours | high | small |
| 3 | **No stable `serial`** | ours | high | small |
| 4 | **94 ms a hop.** 19 ms stop, 74 ms to the first sample. 30 ms of that is the Receiver waiting for more setter calls, 30 ms its bulk-IN drain | ours | high for sweeps | medium |
| 5 | USB 3 switch, opt-in | ours | medium | small |
| 6 | 2.4 GHz range claims more than it can tune | ours, and maybe the chip | medium | small to say so; tuning between channels not tested |
| 7 | Bandwidth list depends on the rate at open | ours | low | small |
| 8 | No gain per path | ours; whether the chip can: not tested | low | medium |
| 9 | Stale banks not reported | ours | low (0 in 293k banks in earlier runs here) | small |
| 10 | **Discarded samples are not shown:** Buffer Loss 0 % and no GAP while up to all of them are thrown away | CyberEther's | high for anyone with this problem | - |
| 11 | Frequencies are carried as 32-bit floats: 5180 MHz becomes 5180.000256 | CyberEther's | low | - |
| 12 | Spectrum Analyzer refuses two channels: put a Slice block before it | CyberEther's, documented | low | - |
| 13 | 40 MS/s leaves its one-thread chain little room on a busy PC | CyberEther's | medium | - |

### For CyberEther (10): a repro without hardware

[`repro/jitter_device.cpp`](../evidence/cyberether/repro/jitter_device.cpp) is a SoapySDR device of 45 lines. Its samples never stop; its
timestamps move by `JITTER_NS` on every other read. At 10 MS/s with Batches 8 (`repro/result.txt`):

| `JITTER_NS` | Shown | GAP | Buffer Loss |
|---|---|---|---|
| 0 | 100 % | 0 | 0 |
| 500 | **0 %** | 0 | 0 |

`StreamBuffer::push` marks a break wherever a timestamp is not the expected one, and `pop` discards what is left of a frame before it
(`src/domains/io/sdr/tools/stream_buffer.cc`). The block's Buffer Loss counts only `overwrittenSamples`; the discarded and skipped ones appear
only in the tensor attribute `radioLostSamples`. Our wobble is our fault; that nothing on the screen says so is theirs. Not reported to them yet.

## Proposed fixes

1. **Steady timestamps in the Soapy module.** Count in whole nanoseconds from the run's first sample, and follow the clock by less than half a
   sample a read, so a real gap still shows. *Expected:* 100 % shown at CyberEther's defaults, and sweeps work.
2. **Keep the 40 MHz channel for `setBandwidth(20e6)` at 20 MS/s with AGC**, as without that call. The cost: with AGC, signals 10 to 20 MHz away fold in.
3. **A stable `serial`:** by model when one of a kind is plugged in, by physical port when there are more. Saved flowgraphs then survive USB 2 to 3.
4. **Faster start after a stop:** no 30 ms wait, the 2 ms drain after a clean stop, and `FastRetune`. `Receiver::sweep` does the last two and
   needs 21 ms a step at 40 MS/s (FINDINGS "Sweep steps in milliseconds"). *Expected:* roughly 30 ms a hop instead of 94, not measured.
5. **`WSDR_USB3=1`:** the module switches an 8812BU to USB 3 before it opens it. Off by default.
