# CYW43439: what was measured

One M5Stack Cardputer Zero, 2026-12-27: CYW43439 rev 5 on SDIO, firmware 7.95.75 (0a0104c), kernel 6.18.39+rpt-rpi-v8. The board was on
Ethernet; an access point on channel 1 and an ExpressLRS radio were the signals.

## The stream

| | Result |
|---|---|
| SDIO, 32 KB reads of the chip's RAM | 16.6 MB/s |
| The chip's CPU alone, every 18th of 40 MS/s, no filter, at 82 MHz | 2.22 MS/s without a gap, 2.35 is too much |
| With the PSM's filter, 164 MHz | 5.0 MS/s, 10 MB/s |
| Longest run with a counter in the samples | 70 s, 350 million samples, 17468 hops: no break |
| The PSM behind the capture ring | at most 70 of 4096 samples |
| The filter against the raw samples in the same memory | 256 of 256 output words equal |

A sample costs the chip's CPU 36 cycles with its address and 17 when it reads on in order: the port goes to the next word by itself. At
40 MS/s of raw samples nothing on the chip keeps up; the PSM needs its copy engine for 20 MS/s and works on one block while it copies the next.

## Hops

Each of the 80 channels gets the same calibration code (+-16) each time, falling evenly over the band. With the timers in radio registers
0x53 and 0x63 shortened to 10 and 9, the oscillator's calibration takes 7 to 12 us instead of 21, and the frequency is within what could be
measured (some 0.5 MHz) after 14 to 90 us. Shortening 0x57 breaks it: off by 88 MHz and more. Without the calibration it stays near where it was.
**Not measured:** how fast the last kHz settle.

## The clock

At 82 MHz the PSM's filter manages 2.3 MS/s. The divider (PLL word 4) is taken only while the PLL is stopped. Stopped at run time, the CPU
comes back at 109 or 164 MHz, but the capture does not, not even with the old divider. Changed in the firmware's own table, so that it is there from the start, all of
it works, the Wi-Fi too. PLL and radio keep their state over a new load of the driver: after some of these trials the
Wi-Fi heard nothing until the chip had been off. The Pi beside it stood at 49 °C after 70 s. **Not measured:** the chip's own temperature, and runs of more than 70 s.

## Starting and stopping

The chip has to be off once on the way to the changed firmware and back (GPIO 41, `WL_ON`), and it matters what the driver sees of it:

- Reset by its own watchdog (PMU 0x634) under a loaded driver, the chip mostly came back, but one start in three failed, and once brcmfmac looped over
  the dead bus for good: only a restart of the board helped.
- Switched off with no driver, but back on before ours was loaded: udev loads the system's as the chip appears, and to unload that while it still starts
  the chip crashed the kernel.
- So: unload, off, load the right one, on (`tools/chip.sh`). Eight times there and back: up in 3.7 to 5.3 s, down in 2.6 to 4.5 s, the Wi-Fi connected again each time.

## What ends a program that stays

A program that kept the CPU stopped after 26.317 s, whatever it did: 2^32 cycles at 163.2 MHz. Register 0x18003094, in the Cortex-M3 core's own block, counts down at the CPU's
clock; the firmware sets it to the top before each thing it does, and at 0 the CPU is gone, with interrupts off too. Set again in the program's loop, it is quiet.

The driver lets the bus sleep 20 ms after the last access, once its own request to the still firmware has timed out, and then nothing on the chip wakes it. A stream that is read all the
time does not get there, something that looks in every 80 ms does. The patch turns that off from the first use of `wsdr_ops` until the chip is started anew.

## The sample clock

It is the carrier's frequency times what ten PHY registers say. With those of 2437 MHz still in, an ExpressLRS radio's packets came
-840 ppm off at 2435 MHz, -420 at 2436 and -670 at 2435.4: f / 2437 - 1 to within 20 ppm. With the right ones -15 ppm at 2435 MHz, the difference of the two crystals.

## How well it hears

From step 22 to 32 the noise rises 3 dB a step. The access point's beacons (-56 dBm by the chip's own Wi-Fi driver) stood about 34 dB over the noise of 5 MHz,
which makes a noise figure of some 13 dB; good to perhaps 5 dB, since the beacon is wider than the 5 MHz. Range was not tried.

Near signals from outside the 5 MHz come through weakly, 5, 10 or 15 MHz away from where they are (the mean of four is a plain filter): all 80 packets of a strong hopping
radio that were read on four channels belonged there or a multiple of 5 MHz beside.

## An ExpressLRS link

50 Hz (LoRa, SF8, 812.5 kHz), read with fpvNOW's decoder and followed over all 80 channels: 710 of 710 packets in 19 s, the radio in the same room. Later, through `Cyw43Rx` and
wsdr-pocket's page, 208 of 209.
