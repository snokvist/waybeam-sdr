# AIC8800D80: a Radxa Zero 3W's own Wi-Fi chip as a receiver

The Radxa Zero 3W (RK3566) has an AICSemi AIC8800D80 for its Wi-Fi, on SDIO. This makes it a 5 GHz receiver with no adapter:
**20 MS/s of 4+4-bit I/Q without a gap, or 40**, one antenna. Experimental. It can
also send bursts of 2 ms, up to 128 points of any waveform over and over: [TX.md](TX.md), and analog video as a stream: [video/](video/README.md). Analog video on 5843 MHz (PAL, a transmitter nearby) was
recorded with it and decoded on a PC: 76 pictures of 1.6 s, 98 % of the lines in sync. Built like
[../cypress](../cypress/README.md).

Measured on one board, an Eachine ground, 2026-12-31 ([FINDINGS.md](FINDINGS.md)):

| | |
|---|---|
| Rate | exactly 20 MS/s at any frequency, the standard, or 40 (`--fast`): the receiver's own clock |
| Gaps | none at 20 MS/s, also with all four cores busy. At 40: none on an idle board, where the chip packs a half of its ring in 335 us of the 410 it has; while four processes copy memory none in one run of 10 s, 6 packets of 12891 in another. Through `Receiver`, under such a load: 20 MS/s whole; 40, 10 and 5 with breaks (the last two are 20 halved by the program, which then wants more of a core than it gets); all whole on an idle board. A chip that does not keep up says so: a gap in the sample numbers, never a stream that only looks whole |
| CPU | about 14 % of one core (1.8 GHz; measured at 22.64 MS/s): the driver 6, the program 3.5, the rest interrupts |
| Band | about +-10 MHz before the converter's samples are thinned out |
| Tuning | any whole MHz of 2350 to 2850 and 4850 to 6150: all the synthesizer reaches, less some 30 MHz at each end (measured). Another one in a running stream, in either band: `hop_now()`, tuned in 0.15 ms, a hole of about 1 ms in the samples (with the begun packet and what the ring held; at 40 MS/s 1.5 ms more are lost), settled from the first sample, 6 to 7 ms from the asking to the first block ([FINDINGS.md](FINDINGS.md)). `hop_at()`: a tune by the chip itself at a sample it is given ahead of time, within 2.4 GHz, a hole of 0.63 ms, and with `in_place` of 0.17 ms (measured; [FINDINGS.md](FINDINGS.md), "Tunes at a sample"; `tools/hop-test.sh`) |
| Gain | the chip's own AGC, or one of its 16 steps fixed (`Aic8800Config::gain`, `set_gain()` in a running stream, `--gain`): 0 the least, 15 the most, about 6 dB a step. A block says which, and what the AGC last chose in dB ([FINDINGS.md](FINDINGS.md)) |

The board's HDMI output puts lines into both bands, at frequencies that depend on the screen mode: [HDMI.md](HDMI.md) has which
mode hits which channel.

While it receives there is no Wi-Fi. Nothing installed is changed, and a restart brings the Wi-Fi back in any case.

## Using it

On the board, as root, with `wsdr_aic8800`, the scripts of `tools/`, the two modules and `firmware/` in one directory:

```sh
./fetch-firmware.sh                      # once: the firmware build this knows, from Radxa's repository
./sdr-up.sh                              # Wi-Fi off, receiver on; about 7 s
./wsdr_aic8800 test 5660 10              # is the stream whole?
./wsdr_aic8800 rec 5660 2 x.cs8          # MHz, seconds, file
./cpu.sh 5 ./wsdr_aic8800 test 5660 8    # what does it cost the CPU?
./sdr-down.sh                            # Wi-Fi again
```

In a program: `wsdr::Receiver` with pid 0x0082, as any other adapter: 40, 20, 10, 5 or 2.5 MS/s, one path, automatic gain or 0 to 54 dB (`wsdr_rxtest --pid 0x0082`), and
the Soapy module on top of it. Or the packets as they come: `wsdr::Aic8800Rx` (`src/aic8800.h`, in `wsdrcore`). `next()` gives a packet where the
driver received it, 4+4 bits and no copy; `read()` the same as 8-bit I Q.

## How it works

- The Wi-Fi receiver can record what it hears into the chip's RAM, a ring of 128 KiB. The CPU reads the half that the recorder does
  not have.
- `firmware/stream.c` runs on the chip's Cortex-M4 in place of a debug command's answer: it takes the halves by turns, packs them
  and sends them over SDIO. The Wi-Fi firmware stands still meanwhile, and goes on when the host sends a message (the stop) or
  stops reading.
- `driver/aic8800-sdr.patch` for the vendor's driver: `/dev/aiciq` gives the packets, `/dev/aicsdr` the chip's memory. The driver
  sleeps until the next packet is due and receives it into a ring that the program maps.
- **One firmware build only** (SDK V4.0 of 2025-04-10; `tools/firmware.sha256`): the program's place in memory and its hook belong to it.
  The March 2026 build is larger and lies where the program goes. AICSemi's firmware is not in this repo; `sdr-up.sh` has the driver
  load it from beside itself.

The modules have to be built for exactly the kernel that runs: `driver/build.sh`.

## Credits

How the chip is made to do this was found by [henkwiedig](https://github.com/henkwiedig/sbc-groundstations/tree/runcam-analog-rx)
(`package/analog-rx`, `package/hdzero-rx`; MIT, `firmware/LICENSE.sbc-groundstations`), with the ring's handover from
[AVATAR-SBC-VRX](https://github.com/Fire18Parrot/AVATAR-SBC-VRX): `stream.c` and most of the driver patch are after that work. New here:
the chip's memory as a device, the settings, the count and the rate probe, and the switch with nothing installed changed.
