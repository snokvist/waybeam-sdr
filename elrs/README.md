# RTL8812BU on ExpressLRS by its own CPU: bench results, 2026-12-28

Two 8812BUs on one PC, at stock clocks. TX: USB 8-1 (2357:0138), RX: USB 2-1 (0bda:b812). `src/fw/seq8822b.S` runs a list "at this microsecond,
write this register" on the chip's CPU, and plays samples (one of 256 RF 0x58 words each 200 ns: the carrier's leak vector turned round a circle = FM).

| | Measured |
|---|---|
| A hop on 2.4 GHz | two register writes (RF 0x18 on both paths), 1 us; nothing else changes within the band |
| On frequency after it | median 11 us, p99 and worst 19 us (path B, 240 hops of 35 to 50 MHz, a carrier from the other adapter) |
| Sending to hearing, same carrier | about 2 us; with a hop of 30 MHz as well about 20 us (level of a carrier; its phase was not judged) |
| Transmitter on / off | 8 us / 9 us, a dozen writes |
| ExpressLRS packets at 2471.4 MHz | 500 Hz 14 of 14 and 91 of 91, 250 Hz 9 of 9, 150 Hz 6 of 6 at their known channel, no bit corrected; 34 to 40 dB over the noise |
| The same by fpvNOW's search of the whole span | fewer (75, 77, 97 of 100): the copies 5 MHz beside are taken for packets too |
| Copies of the signal, 5 MHz to each side | -17 to -21 dB at 0.6 MHz from the carrier. Calculated: -6 to -8 dB at 1.4 and 1.6 MHz, about 0 dB at 2.4 (one channel in five) |

Gap between packets at 500 Hz: 494 us.

**What the 2.4 GHz transmitter needs** (the 5 GHz video transmitter's recipe is some 45 dB weaker here):
- path A (LSSI 0xC90): its null is well inside the range, on this card I 22.9, Q 17.5 (radius 17 fits); path B's is at 50.2, 8.7 (radius 8);
- 0xCBC[9:8] = 2, the antenna switch to 2.4 GHz, and [1] = 0: +38.8 dB over 0x00B; gain index 18 or more: +6.7 dB over 12 (measured with the antenna switch wrong).

## Following a hopping link (receive), 2026-12-28. Removed on 2026-12-29

`src/hop_rx.*` gave 5 MS/s around one channel at a time out of the 40 MS/s stream; for a hop beyond its 40 MHz the chip moved its synthesizer by itself at the time it was told
(four orders in store, `stream8822b.S` with HOPS; `RxSettings::hops`). It worked, but the whole band folded into 5 MS/s (`RxSettings::folds`) needs no hops and is what fpvNOW uses.
The code is in the history: b677324 is the last commit with it. What was measured with it:

| | Measured |
|---|---|
| 50 s, 250 hops a second (`hops`, nothing sent) | 5429 retunes, none late but the first (told for "now"), 0 banks lost, 0 restarts, slowest bank 186.8 us of 200.8 |
| A 500 Hz link from the other adapter (an earlier sender, 6 s each), channels 10 to 74 | 97.1 % (gain 20), 97.1 % (gain 30), 95.4 % (antenna A) of 2424 packets |
| By place in the hop | no difference: the retune costs no packet |
| Where the misses are | see below |

**What the misses depend on** (4 runs of 9 s with `send`, 14488 packets, 421 missed): only on where in the band. 2425 to 2449 MHz: 9 of 4540 (0.2 %);
2410 to 2424 and 2450 to 2474: 412 of 9948 (4.1 %). In the quiet part neither the distance from the receiver's carrier (0.6 to 17 MHz) nor the sender's place beside
its own (-1.6 to 2.4 MHz) makes a difference. That is where Wi-Fi channels 1 and 11 are; whose it is was not looked at.

## A sender that makes its chirps itself, 2026-12-28/29

`src/fw/elrstx8822b.S` gets a packet's symbols (64 bytes a slot, 256 slots in store) and works the chirps out in the silence before it. `elrs/send` feeds it with
elrs-pocket's Packer: sticks that change with each packet, sync packets, slots left out for answers. `--dry 1` compares the chip's arithmetic with the PC's.

| | 500 Hz | 333 | 250 | 150 | 100 | 50 | 500, mirrored |
|---|---|---|---|---|---|---|---|
| Dry: pieces of a chirp that differ | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| Made in (of the silence) | 151 us (494) | 309 (630) | 166 (672) | 157 (798) | 236 (2399) | 135 (9209) | 151 |
| Read by the other adapter and `Follower`, byte for byte as sent | 97.4 % | 97.5 | 97.1 | 95.9 | 97.8 | 97.0 | 97.6 |
| Read wrong; on a wrong channel; answer slots mistaken | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

- Channels 10 to 74 only; no slot late. A packet lasts what it should to 1 us; 7 to 14 us more when the PC writes into the chip's memory meanwhile (it was late for the silence).
- This CPU stops at `zeb`, `div` or `mult` (one of them: not told apart); `divu`, `multu`, `jal` work.
- What keeps it quiet is in the head of `elrstx8822b.S`. Missing against elrs-pocket: a watchdog outside the program, a look at the oscillator's lock and at the temperature, arming rules.
  Not tried: the PC's program killed, or USB pulled out, while it sends.
- Calculated by a reviewer: the copies go on each 5 MHz, so some lie outside the band (sending on 2414.4 MHz: one at 2399.4; on 2474.4: one at 2484.4, both about -14 dB).

**The synthesizer's steps on 2.4 GHz** (byte 0 of RF 0x18), MEASURED with a carrier from the other adapter, 2026-12-29: 2407 + 5 n MHz for n = 1 to 13 and 15, 16, 17
(2482, 2487, 2492: beyond Wi-Fi's channels, locked in every run); 14 is Wi-Fi's channel 14, 2484 MHz. 0 and 253 to 255 (-1 to -3) do not lock steadily, 18 and 19 were not
heard where they should be. So the lowest carrier is 2412 MHz. A receiver of 40 MHz hears the whole band all the same, one of 20 MHz lacks the three lowest channels of ExpressLRS. The sender, which
reaches 2.5 MHz to each side, lacks channels 0 to 9 and 75 to 78. Its first run (8 s) used 0 and 14 by mistake: some 6 % of its packets went out about 2482 to 2486 MHz and
6 % where nobody knows.

In fpvNOW (branch elrs-window, `tests/elrs_live`): elrs::Scanner with its window moved along (Receiver, RxSettings::hops, both gone since), 500 Hz, counted on the channels where the sender's
copies are weak: 57 % of the packets with a window of 40 MHz that stays, 94 % with one that moves, 94 to 95 % with one of 20 MHz (41 % of a core in place of 79 %, half the USB data).

**Not tried:** a real ExpressLRS receiver or radio; receiving a real answer; channels 0 to 9 and 75 to 79; range; power in dBm; a second card's null; temperature.

Measuring on 2.4 GHz: other devices hop through. Repeat each setting, put a baseline between, and take times from the clocks (probe's log and rx's .t), never by guess:
labels one slot off made up results that looked real.
