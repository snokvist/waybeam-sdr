# CYW43439: the Cardputer Zero's own Wi-Fi chip as a receiver

The M5Stack Cardputer Zero (Raspberry Pi CM0) has an Infineon CYW43439 for its Wi-Fi, on SDIO. This makes it a 2.4 GHz receiver, with
no adapter: **5 MS/s of 8-bit I/Q without a gap, and hops that begin at a given sample**. It can also send ExpressLRS packets, experimentally: [TX.md](TX.md).

Measured on one board, 2026-12-27 (details: [FINDINGS.md](FINDINGS.md)):

| | |
|---|---|
| Band | 2400 to 2480 MHz, in whole MHz |
| Rate | 5 MS/s continuous, 8-bit I/Q; filtered from the chip's 20 MS/s |
| Gaps | none in 200 million samples with 9900 hops among them |
| Hops | at the sample asked for; 7 to 12 us to retune, the level steady after about 18 us |
| Gain | 33 steps of 3 dB |
| Host CPU | about 10 % of the board's four cores |

While it receives there is no Wi-Fi. Nothing that is installed gets changed, and a restart brings the Wi-Fi back in any case.

## Using it

On the board, as root, with `wsdr_cyw43` (this repo's CMake builds it), the scripts of `tools/` and the two modules in one directory:

```sh
./sdr-up.sh                            # Wi-Fi off, receiver on; about 5 s
./wsdr_cyw43 test 10 4                 # is the stream whole? with a hop every 4 ms
./wsdr_cyw43 rec 2440 26 2 x.cs8       # MHz, gain step, seconds, file
./sdr-down.sh                          # Wi-Fi again
```

In a program: `wsdr::Cyw43Rx` (`src/cyw43.h`, in `wsdrcore`). It is not behind `wsdr::Receiver` or the Soapy module yet: its samples have
8 bits and one path, and `Receiver` has no hops at a given sample. [wsdr-pocket](https://github.com/snokvist/wsdr-pocket)'s ELRS page uses it.

- **Gain:** from step 22 on the receiver's own noise is what is heard; 26 for weak signals. A signal over full scale **wraps**, it does not
  clip: less gain for a strong one. (An ExpressLRS radio a few metres away wanted step 10 to 14.)
- **Whole MHz:** the chip makes its sample clock from the carrier and is told the ratio in whole numbers. Told a wrong one, the clock was
  0.04 to 0.08 % off, which is enough to lose every LoRa packet.

## How it works

```
radio -> capture ring, 20 MS/s -> PSM -> output ring, 5 MS/s -> Cortex-M3 -> 256 KiB ring -> SDIO -> brcmfmac -> Cyw43Rx
```

- The chip's MAC can write what the receiver hears into its sample memory, round and round.
- The **PSM**, the MAC's small processor, runs `firmware/ddc.py` in place of the Wi-Fi microcode: it moves the band by 5 MHz (away from the
  receiver's own spike) and sums four samples to one.
- The chip's **CPU** runs `firmware/stream.c`: tuning, gain, hops, and the way of the samples into RAM. The Wi-Fi firmware stands still.
- The **driver** is Linux's brcmfmac with `driver/brcmfmac-sdr.patch`: access to the chip's memory, and that ring as a stream (debugfs).
- All this needs the chip at **164 MHz** in place of 82. `tools/patch_fw.py` makes a copy of the installed firmware with one word changed,
  in `/run`, until `sdr-down.sh`: each start of the receiver loads it anew. Infineon's firmware is not in this repo.

`src/cyw43_fw.h` holds the built on-chip programs; `firmware/build.sh` makes it anew.

## The driver

It has to be built for exactly the kernel that runs, and again after each kernel update; `sdr-up.sh` refuses another one's.

```sh
ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- driver/build.sh KDIR linux/drivers/net/wireless/broadcom/brcm80211
```

`KDIR` was made from the board's own `linux-headers-6.18.39+rpt-rpi-v8` and `-common-rpi` packages, with the programs in `scripts/`
replaced by ones built for the PC from the same kernel's source. Not on the board itself with three jobs: 352 MB of memory were not enough.

## Credits

What the registers do, how the chip is tuned, how the capture is started and how the PSM is programmed comes from
[cyw43-fun](https://github.com/MakerClassCZ/cyw43-fun) by Vladimír Smitka (MIT, `firmware/LICENSE.cyw43-fun`); `firmware/psm.py` is its
assembler, but for the codes of `jand` and `jnand`, which were the wrong way round. Found here: that it can be done beside the Wi-Fi firmware on Linux, the shorter hops, the higher clock with that
firmware, and the filter. The driver patch is under brcmfmac's ISC licence, the rest GPL-2.0-only.
