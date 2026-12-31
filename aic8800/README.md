# AIC8800D80: a Radxa Zero 3W's own Wi-Fi chip as a receiver

The Radxa Zero 3W (RK3566) has an AICSemi AIC8800D80 for its Wi-Fi, on SDIO. This makes it a 5 GHz receiver with no adapter:
**22.64 MS/s of 4+4-bit I/Q without a gap**, one antenna. Receive only. Experimental. Analog video on 5843 MHz (PAL, a transmitter nearby) was
recorded with it and decoded on a PC: 76 pictures of 1.6 s, 98 % of the lines in sync. Built like
[../cypress](../cypress/README.md).

Measured on one board, an Eachine ground, 2026-12-31 ([FINDINGS.md](FINDINGS.md)):

| | |
|---|---|
| Rate | the carrier / 250: 22.64 MS/s at 5660 MHz, the standard. Twice that (`--half`) is an option with little room: see Gaps |
| Gaps | none at 22.64 MS/s, also with all four cores busy (20 s; 21 minutes idle). At the double rate: whole on an idle board with 6 % of margin, the chip packs a half of its ring in 330 us at worst of the 351 it has; about a quarter lost while four processes copy memory. A chip that does not keep up says so: a gap in the sample numbers, never a stream that only looks whole |
| CPU | 14 % of one core at 22.64 MS/s (1.8 GHz): the driver 6, the program 3.5, the rest interrupts |
| Band | about +-10 MHz before the converter's samples are thinned out |
| Tuning | any whole MHz of 5180 to 5945 (measured at 14 places; 5000 to 5950 is taken; 2400 to 2500 is written the same way, tried only on Wi-Fi channels, and its rate is the carrier / 235). Another one in a running stream, within the same part of the band (to 5334, to 5604, above): `hop_now()`, tuned in 0.15 ms, a hole of about 0.9 ms in the samples (21175 on average, with the begun packet and what the ring held), settled from the first sample, 6 to 7 ms from the asking to the first block ([FINDINGS.md](FINDINGS.md)) |
| Gain | the chip's own |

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

In a program: `wsdr::Aic8800Rx` (`src/aic8800.h`, in `wsdrcore`), not behind `wsdr::Receiver` yet. `next()` gives a packet where the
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
