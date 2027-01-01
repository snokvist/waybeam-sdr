# AIC8800D80 as a transmitter

**It sends a waveform of one's own, 2 ms at a time**: a tone, a chirp and a random pattern of amplitudes and frequencies were sent at 5805 MHz at the weakest setting and
received with an RTL8812BU. No stream yet, and nobody has measured its power. Experimental; 2027-01-01, one board, a Radxa Zero 3W.

```sh
tx/build.sh                                            # on the PC: tx/build/tone.bin. tx/ then goes to the board
./sdr-up.sh                                            # on the board, as root, as for receiving; no receiver may run
tx/tone.py 5805 chirp:3.5:4.5:0x100                    # inside the chip only: the output stage stays off
tx/tone.py 5805 chirp:3.5:4.5:0x100 --output 1         # ON THE AIR, the least gain step
tx/hear.py x.cs16 chirp:3.5:4.5:0x100                  # on the PC: how like the intended one is what a second receiver recorded?
```

Which rules apply to sending is for you to know.

## How

The transmitter has a test tone. One register, `0x4034206c`, holds its amplitude (bits 0 to 11), its frequency beside the carrier (bits 12 to 25, signed, 4.88 kHz a step, +-40 MHz) and its
switch (bit 28). The phase goes on without a step when the word changes, so word after word it is a polar modulator: an amplitude and a frequency at a time make any I/Q, as
fast as the words come. `tx/tone.c` writes them from the chip's own CPU, with interrupts off and the MAC at rest, and puts every register back.

That this works was found by [wirenboard](https://github.com/wirenboard/aic8800-zigbee-rcp) (MIT), who send Zigbee with it at 2 M words/s, by frequency alone; the switching of the output stage is after
theirs. New here: with the firmware build of this receiver, amplitude and frequency together, faster, and checked inside the chip and on the air.

The firmware's player for I/Q from memory, if there is one, was not found: nothing in it starts the recorder's engine the other way round (a search of its code, no proof).

## Measured

**Inside the chip**, by its own recorder on the tap behind the transmitter's digital side (source `f70010`), output stage off. 128 random words, amplitudes of 64 to 511 and +-5 MHz, over and over,
at 40 MS/s. Two rounds in one piece against the intended waveform, its phase included; only the level, the moment and the pause after each round (28 to 30 cycles) are fitted:

| Words a second | All that is not the intended waveform |
|---|---|
| 4.4 M, 8 M and 13.3 M (`--turns` 15, 7 and 3) | 44 dB below it |
| 26.7 M (`--period 0`, 9 cycles a word: as fast as the CPU writes) | 32 dB below it |
| 1 M, by the clock | 100 of 100 words looked at in their order; their times are uneven by up to 0.4 us |
| some 21 M (`--turns 1`) | does not fit: this loop is uneven, not explained. Take 3 or more |

With the same words in another order the match is 0.19 to 0.26, in place of over 0.999. A tone alone: a line 50 dB over all else in 20 MHz.

**On the air**, antennas, 5805 MHz, output step 1 without bit 6, tone amplitude 0x100, bursts of 2 ms. An RTL8812BU nearby, 20 MS/s, gain 30 dB (`tx/hear.py`):

| | |
|---|---|
| Output stage off, the tone on inside | nothing heard |
| Tone at +4 MHz | 83 dB over the noise in 1 kHz; 12 kHz off, both clocks together; phase 0.6 degrees rms in 100 kHz |
| Its mirror image, and twice its frequency | 42.5 and 46 dB below it |
| A line 34 dB below it, at the place of a third harmonic folded into the recording | the chip's or the receiver's: not told apart |
| The carrier | hidden under the receiver's own line, 38 dB below the tone |
| Chirp, 1 MHz in 128 us, 1 M words/s | match 0.999 with the intended one over a round |
| 128 random words, amplitudes of 64 to 256 and 2.5 to 5.5 MHz, 1 M words/s | match 0.91; in another order 0.20. Word by word the level follows with a correlation of 0.98, the frequency with 0.997. What is missing is likely the time of the words, up to 0.4 us late by the clock's slow reads (`--turns` is more even) |

## What had to be found out

- **The recorder's tap `f30010`, which the firmware calls "dac_150m", stays at zero** or gets no clock, whatever is sent. `f70010` ("dpd tx rx") shows the signal, its frequencies mirrored against the air.
- **The firmware's whole set of a dozen settings is used** (its `0x124d3c`, for its own calibration; the table in `tone.c`). With only the switch `0x4034202c` bit 16 nothing was seen, but on the wrong tap: fewer may do.
- **Some runs do not start**: the same words and settings, and the tap shows a constant. About half of 25 runs, up to four in a row; none of the last four. Why is not known. `tone.py` says so (exit 3).
- **After a run the firmware writes into the first 16 KiB of the ring**: the tap is read from its second half.
- **The output stage's bits (`0x40344088`, 20 to 22) are a switch by hand.** They are off while the chip receives as usual, so they do not say whether the amplifier is off: the listening with the stage off does.
- **`0x40342278` is no second way**, as far as seen: the firmware's calibration of the carrier's rest sets an I and a Q there (12 bits each), which would be plain I/Q. Changed every 10 us while a tone ran, it left nothing on
  the taps `f70010` and `44f20010`. It may act behind them.

## What keeps it off the air

- Without `--output` the output stage is not touched.
- The chip's program refuses more than 2 ms, a gain step over 13 (wirenboard found 14 and 15 broken), and settings with which it would look at the time too seldom.
- The amplitude is 0 when the stage goes on, and the stage goes off before anything else is put back. `tx/tone_test.py` checks that in an emulator.
- **If the chip hangs in a burst, the carrier stays** until its power goes: `sdr-down.sh` takes it away, a restart should. It did not happen in some 60 runs, 3 of them on the air.

## Open

- The power in dBm, what is sent beyond the 20 MHz looked at, and both at more than the least step.
- More than 1 M words/s on the air, and 2.4 GHz.
- More than 2 ms: first a longer waveform in the chip's memory, then one that comes over SDIO. The driver has no way for that yet.
- The start that fails.
- These scripts were put in order after the measurements. In the emulator `tone.c` writes the same registers with the same values in the same order as the program that was measured; it has not run on the board yet.
