# AIC8800D80 as a transmitter

**It sends a waveform of one's own, up to 128 points that are repeated for 2 ms**: tones, chirps, random patterns and modulated signals up to 10 MHz wide, at up to 26.7 M points a second, were sent at 5805 MHz and
received with an RTL8812BU. [Analog video](video/README.md) goes out as a stream, and so do whole Wi-Fi packets at once (below). Nobody has measured its power. Experimental; 2027-01-01, one board, a Radxa Zero 3W.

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
fast as the words come. `tx/tone.c` writes them from the chip's own CPU, with interrupts off and the MAC at rest, and puts every register back but the recorder's control, which ends stopped.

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

**On the air**, antennas, 5805 MHz, output step 1 without bit 6, bursts of 2 ms, an RTL8812BU nearby at 40 MS/s. The receiver's gain matters: at 30 dB it clips from amplitude 0x100 on, and then shows a
false line at -3 times the signal's frequency, 14 dB below it. These are at 3 to 15 dB, its own line at the centre taken away. The receiver's own faults are still in them:

| Sent | Points a second | All that is not the intended waveform |
|---|---|---|
| Random amplitudes (0x60 to 0x100) and frequencies (1 to 7 MHz) | 1 M / 4.4 M / 8 M / 13.3 M / 26.7 M (`--turns` 77, 15, 7 and 3, `--period 0`) | 26 / 25 / 22 / 20 / 19 dB below it. 1 M by the clock, as without `--turns`, is much less even (below) |
| Noise, 2 MHz wide (I/Q of any kind: `noise:` of `waves.py`) | 4.4 M / 13.3 M / 26.7 M | 24 / 25 / 25 dB |
| 5 MHz wide | 13.3 M / 26.7 M | 20 / 22 dB |
| 10 MHz wide | 13.3 M | 15 dB |
| 1 MHz wide | 13.3 M | 18 dB, with an odd pause in the fit: not sure |

| | |
|---|---|
| A tone's mirror image | 47 dB below it |
| Other lines of the chip's within 20 MHz of the carrier, amplitudes 0x100 and 0x200 | 55 dB and more below it |
| The carrier | a fixed level: 33 to 36 dB below a tone of 0x100, 39 dB below one of 0x200 |
| Amplitude 0x40, 0x80, 0x100, 0x200 | 6 dB each, as it should be, and no less clean. **This sets the power** |
| Gain steps 1, 2, 3, 4 (bits 0 to 5 of the output stage) | **the same level, within 0.1 dB**: alone they do nothing here |
| Beside the channel | a tone or a chirp adds nothing. A modulated signal adds a floor over more than 40 MHz, for 5 MHz at 13.3 M points/s some 20 dB below it in each MHz. Part of it is there inside the chip already: 15 to 22 dB for 10 MHz |

That the amplitude and the frequency of a word act at the same moment: moving one against the other by 8 to 80 ns made no recording fit clearly better.

**From the host**, output stage off, with a test program (the driver's `AICSDR_FEED` came after it): blocks of 20 packets of 1536 bytes, each written when the chip says that it has room, and a program in the chip
that looks at each packet's number and gives its buffer back. 40000 packets, 61 MB, in 1.27 s: **48 MB/s, none lost, none wrong**, and the chip never had the host wait. 4 packets a block: 27 MB/s, so a
larger block should give more, some 60 MB/s by that. With data coming in at 45 MB/s the chip wrote exactly as many points in 2 ms as without, and inside the chip they looked the same. So a stream of some
12 M points/s (4 bytes each) is within reach of the bus. [video/](video/README.md) plays what comes, 2 bytes a point.

**The first round**, 20 MS/s, gain 30 dB, tone amplitude 0x100:

| | |
|---|---|
| Output stage off, the tone on inside | nothing heard |
| Tone at +4 MHz | 83 dB over the noise in 1 kHz; 12 kHz off, both clocks together; phase 0.6 degrees rms in 100 kHz |
| Its mirror image, and twice its frequency | 42.5 and 46 dB below it |
| A line 34 dB below it, at the place of a third harmonic folded into the recording | the receiver's: it was clipping (above) |
| The carrier | hidden under the receiver's own line, 38 dB below the tone |
| Chirp, 1 MHz in 128 us, 1 M words/s | match 0.999 with the intended one over a round |
| 128 random words, amplitudes of 64 to 256 and 2.5 to 5.5 MHz, 1 M words/s | match 0.91; in another order 0.20. Word by word the level follows with a correlation of 0.98, the frequency with 0.997. What is missing is likely the time of the words, up to 0.4 us late by the clock's slow reads (`--turns` is more even) |

## The jumps of the phase (2027-01-01)

At some changes of the frequency the phase jumped by up to half a turn, which made dots in video. **The cause is where a write falls against the transmitter's clock:** the processor has 240 MHz and the tone's part 160, so a write has one of three places, and one of them is bad. Most
likely the adder of the phase is caught before its carries are through; that part is a guess.

- **A rhythm that is a multiple of 3 cycles keeps its place:** at 18 and 21 cycles a run was all clean or bad throughout (9 and 5 runs), at 19 and 22 every run was bad (16). The size of the change does not matter: 1023 to 1024 and back is enough.
- **The program can find the place:** `0x40342238`, the recorder's sample of the moment, reads `0x10001` at one of the three, in every run that was looked at. Counted from there, two places gave no jump in 85 runs, and the third gave them in 51 of 57.
  The place is another one each time the transmitter's side is switched on, and neither SysTick nor the counter at `0x4032011c` tells it.
- **Exact cycles are hard to have:** a gap of 18 instructions lasts 18 cycles only if it is a multiple of 8 bytes long, and after a write no read begins for some 9 cycles. `tx/place.h` does both, and corrects itself once in eight writes.
- **A jump can cost a cycle that shows only later.** Timed inside the chip with SysTick, each of a group's writes for each place the jump into the NOPs can go to, without any scatter: a jump to 2 or 4 bytes after a multiple of 8 leaves the first
  write in its time and makes all later ones a cycle late. Why is not known, likely the fetching of the code. So when the SDIO part had held a group of video points up by 1, 2, 5 or 6 cycles, seven of its eight points fell on the bad place, and when by more
  than 7, all eight on any place. **Now** no jump goes to such an address, and a group that is late is late by a multiple of 3. Recorded inside the chip, the output stage off, six recordings of each: 28 groups of 1713 off the rhythm and 8 jumps of the phase before; none of 1713 and
  none after, with 14 groups late by 3, 6 or 9 cycles, 12 to 38 ns. **On the air** (two runs of 10 s, gain step 1, no line missing; 2.5 s looked at): 0.5 jumps a picture in the test pattern and 0.3 in a photo, where the form before had 56 in the pattern (0.5 s). Shortening the gaps of a late group instead, so that it catches up, was tried: the emulator passed it, and the chip did not keep its time.
- **What holds the points up is the host's packets coming in.** Counted inside the chip with the output stage off, four runs of 2 s, some 300000 groups each, one in eight of a line's: in the 7 or 8 lines before a burst of packets is through some 10 % of the groups are held up, and in the lines between the bursts at most 0.1 %, 3.5 % in all; evenly along
  the line, so it is not the program's own work in the sync. By 16 cycles at the most but for one in 200, and about half of them by more than the 6 that the long gap makes up for. (The counting itself made one line in twenty begin late; those are in it.)
- **Video: weak colour in every second picture, and dots at the left edge.** In a recording from the air the points of each line began some 50 cycles late in one field and 58 in the other, and made up 8 in each group of eight: too much
  was done between the sync's end and the first point, and reads of the host's packets seem to take some 20 cycles each. The colour burst fell into that time, and the places changed with it. The same delay in a simulation makes the
  colour alternate in the same way. The emulator's test had taken reads as free. **Corrected, and measured inside the chip with the output stage off** (eight runs, 345622 lines,
  none missing): the first point is never late. In the 27 lines that were recorded, of both fields, the burst begins within 3 cycles of its place by the sender's own points; in two of them one group of eight came some 8 cycles late near the
  burst's end, as the SDIO part can cause. **On the air** (a 3 s recording of the test pattern before and after,
  one second of each decoded): the saturation is 213 to 215 of 255 in every picture, where it was about 65 and 195 by turns (223 in the simulation without a fault); the burst is the same in both fields; 41 disturbed pixels a picture in the
  first 40 columns, where there were 287 (30 in the simulation). So the dots at the edge were the same fault. Over the whole picture there are 522, 561 before: the pattern's own sharp edges are counted too, and how many is not known.
- Wirenboard saw lost packets at 240 MHz and none with the processor at 160, and did not know why: with that there is one place only. Not tried here.

## Wi-Fi packets, and how wide a signal can be (2027-01-01)

Amplitude and frequency stand still for a word, and that alone sets how good a wide signal can be. A model of it gives 15.8 dB for a signal 10 MHz wide at 13.3 M points/s, where 15 dB was measured on the air (above): so the floor
beside a modulated signal is the waveform's own, not a fault. By the model, with every word going to where the signal is next, or all words chosen together for the least error inside the channel (`tx/wifi.py`):

| OFDM as 802.11a's | 13.3 M points/s | 26.7 M points/s (the most) | 26.7 M, words chosen together |
|---|---|---|---|
| 10 MHz wide | 16 dB | 28 dB | 38 to 50 dB |
| 20 MHz | 4 dB | 16 dB | 18 to 31 dB |
| 40 MHz | no | 0 dB | 7 dB: **no** |

**So 20 MHz is the widest Wi-Fi signal there is to be had.** `tx/wifi.py` makes whole packets, a beacon among them, which fit in the chip's memory (0.92 ms) and are sent once at full speed (`tone.py 5805 @OUT.bin --long`).
In the model two receivers of this repository, written apart from it, take them with the right checksum: 6, 12, 24 and 36 Mbit/s with `evidence/shaped-tx/rx11a.py`, 6, 24, 48 and 54 with `examples/cyberether/wifi_decoder.py`. 

**On the air** (5805 MHz, gain step 1, peak amplitude 0x200, at close range, received by an RTL8812BU and this repository's decoder; one session each):

| Packets that arrived right | 6 Mbit/s | 24 | 36 | 48 | 54 |
|---|---|---|---|---|---|
| the words wherever they fell | 23 of 30 | 4 of 10 | 8 of 10 | 8 of 10 | 5 of 10 |
| the words on a good place (`tx/place.h`) | 30 of 30 | 30 of 30 | 30 of 30 | 30 of 30 | 30 of 30 |

The jumps of the phase above were what was lost: a packet's words are 9 cycles apart, a multiple of 3, so a whole packet has one place, and one place of three is bad. Recorded inside the chip, 9 of 9 usable recordings at 24 to 54 Mbit/s
match the intended packet at 40 to 42 dB (3 more heard nothing); on the bad place they are ruined. **An ordinary Wi-Fi card (an MT7922 under Linux) lists the network**, at 6 Mbit/s and at 54, at -48 and -49 dBm.
What is beside the channel is too strong for the standard's mask (11 to 13 dB below at 11 MHz where it asks for 20, 24 to 25 at 30 MHz where it asks for 40): a thing for a bench, weak and short.

Analog video has no such limit: it is frequency alone. [video/](video/README.md) sends it, as a stream from the host.

## What had to be found out

- **The recorder's tap `f30010`, which the firmware calls "dac_150m", stays at zero** or gets no clock, whatever is sent. `f70010` ("dpd tx rx") shows the signal, its frequencies mirrored against the air.
- **The firmware's whole set of a dozen settings is used** (its `0x124d3c`, for its own calibration; the table in `tone.c`). With only the switch `0x4034202c` bit 16 nothing was seen, but on the wrong tap: fewer may do.
- **The recorder misses some runs**: the tap shows a constant, in 5 of 20 runs in a row, and in about half of an earlier 25. The waveform is sent all the same: an RTL8812BU heard it. Why is not known. `tone.py` says `recorded`
  false, and without `--output` ends with 3.
- **After a run the firmware writes into the first 16 KiB of the ring**: the tap is read from its second half.
- **While the recorder runs, a read of its ring gives no data of one's own**: a packet that is to be recorded lies at `0x172000` (2000 words at most), not in the ring.
- **The output stage's bits (`0x40344088`, 20 to 22) are a switch by hand.** They are off while the chip receives as usual, so they do not say whether the amplifier is off: the listening with the stage off does.
- **`0x40342278` is no second way**, as far as seen: the firmware's calibration of the carrier's rest sets an I and a Q there (12 bits each), which would be plain I/Q. Changed every 10 us while a tone ran, it left nothing on
  the taps `f70010` and `44f20010`. It may act behind them.

## What keeps it off the air

- Without `--output` the output stage is not touched.
- This is for `tone.py`; what the video keeps to is in [video/](video/README.md). The chip's program refuses more than 2 ms (it looks at the time once a word or round, so the stage can be on for up to 2.2), a gain step over 13 (wirenboard found 14 and 15 broken), settings with which it would look at the time too
  seldom, words with bits whose meaning is not known, and to begin while the output stage is on already. The amplitude is not limited: over 0x200 nothing was tried.
  A long waveform (`--long`) is sent once, 0.92 ms at most; `--repeat` sends it up to 600 times in a minute.
- `tone.py` takes `/dev/aiciq`, as a receiver does, so the two cannot run at once. If the chip does not answer after a run with `--output`, it says that the carrier may be on.
- The amplitude is 0 when the stage goes on, and the stage goes off before anything else is put back. `tx/tone_test.py` checks that in an emulator.
- **If the chip hangs in a burst, the carrier stays** until its power goes: `sdr-down.sh` takes it away, a restart should. It did not happen in more than 150 runs, over 70 of them on the air.

## Open

- The power in dBm, harmonics, and what is sent more than some 50 MHz away.
- Amplitudes over 0x200, bit 6 of the output stage (`--strong`), and 2.4 GHz.
- A stream of both amplitude and frequency: [video/](video/README.md) streams frequency alone.
- The floor beside a modulated signal, and the pause after each round.
