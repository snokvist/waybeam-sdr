# AIC8800D80: findings

One Radxa Zero 3W (in an Eachine ground), 2026-12-31: chip rev 7, SDIO at 148.5 MHz x 4 bits, kernel 6.1.84 (Radxa's), the driver of
radxa-pkg/aic8800 dd2afa18bc with the patch. Default clock governors.

- **20.0000 or 40.0000 MS/s at any frequency** (`wsdr_aic8800 rate 5658`, `--fast rate 2437`): the recorder on the receiver's own clock.
  Found last, so most of what follows was measured on the converter's clock: next section.
- **Packets have 61 blocks (30976 samples) now, had 46 (23040)**: measurements below that name 46 blocks, 8 places or 23040 samples are from
  before. At 40 MS/s beside four memory copiers that took the loss from 13 to 15 % to next to nothing: "Larger packets".
- **The stream** (`test`: numbers in place of samples, so the way from the chip to the program, not the recorder): 22.64 MS/s: 0 lost in
  10 s idle and in 18 s with four processes copying memory. 45.28 MS/s: 0 lost in 10 s idle; 206 of 815 million samples with those
  processes. "late 0" in all: the chip kept up with its ring. Without henkwiedig's kernel patch (SDIO work at high priority). 8 of 8
  restarts whole.
- **CPU** (`tools/cpu.sh 5 ./wsdr_aic8800 test 5660 8`: all the time the four cores were not idle, in % of one, clock held at 1.8 GHz,
  22.64 MS/s): **68 % at first, 15 % now.** At first the driver asked the chip for a packet every 10 to 20 us, 22 times a packet,
  each an interrupt and two thread switches: 24,000 interrupts and 42,000 switches a second, its thread at 46 %. Now a packet says
  how long one takes and whether the chip had more already, and the driver sleeps until the next is due: one question a packet,
  2950 interrupts and 5900 switches a second, its thread at 6 %. The program reads the packets where the driver received them
  (`mmap`): 5.3 % before, 3.5 % now; 4.1 % with `rec` to /dev/null, which unpacks to 8 bits (NEON). 20 s with the four processes
  copying memory: 0 lost. A stream right after another, 10 of 10 (1.6 s each): 0 lost, and none began with the last one's packets,
  which had happened: a packet carries its stream's number now. (Later the board ran more of its own programs: 3.7 % with
  `cpu.sh 5 sleep 8`, and 17.3 % with the stream, the driver's thread at 6.3 % and the program at 3.5 % as before.)
- **A stop takes about 20 ms, 0.6 s before.** The driver sends the chip one message past the commands' queue (a "write memory", which
  this firmware answers and does not do on SDIO: its handler at 0x15276c); the program sees bit 0x100 of the SDIO part's status
  (0x4024001c) and ends, and the firmware takes the message after. Which bit: by sending one and looking; 0x400, which the
  handler's code suggested first, is not it. The chip sent for 3.02 s in a `test` of 3 s (3.31 s before), `test 5660 1.6` ten times
  took 19.1 s, all whole. Nobody reading for 0.2 s still ends the program, and the driver falls back to that if packets go on
  100 ms after it asked (seen to work, with the wrong bit). The driver's receiving thread gives the bus away while it sleeps, and
  for 0.1 ms when another waits and there is no time to sleep: at the double rate the message never got the bus without that.
- **The double rate with busy cores is a matter of memory traffic, not of CPU** (`test 5660 20 --half`, 906 million samples; the
  old build and this one by turns in the same minutes):

  | four processes that | old build, lost | this one, lost |
  |---|---|---|
  | nothing (idle; 10 s) | 0 (but it began with two packets of the stream before) | 0 |
  | count in a loop (`spin.py`: no memory traffic) | 0 | 0 |
  | copy 8 MB to and fro between two buffers they keep | 224 million | 218 million |
  | copy 8 MB into new memory each time (the load used before) | 231 and 233 million | 223, 226, 228 and 229 million |

  So a quarter is lost whenever four cores fill the memory bus, with any transport: at that rate both builds read packet after
  packet without a pause, and the chip drops what the host does not take (`dropped`), the driver's ring nothing. Guessed: the
  SDIO host's own DMA waits for the bus. At 22.64 MS/s the same loads lose nothing.
- **Tried and left out.** Packets of 92 blocks (half the transfers): the chip never answered the start (guessed: its SDIO part
  takes no length of 0x8000 or more; 61 blocks, just under it, work: see "Larger packets"). Reading a packet that the chip said it had, without asking
  first: one read failed at a stop, the chip hung, and the kernel fell over. A read that fails must never happen.
- **A chip that hangs took the kernel with it, through the vendor's driver**: after "cmd timed-out" its `cmd_mgr_queue()` unlocks
  a lock it does not hold ("BUG: spinlock already unlocked", then "scheduling while atomic", once an oops). The patch mends that
  line: the next command fails (EIO), and `sdr-up.sh` brings the chip back. Seen twice before the fix; not provoked again
  after it.
- **90 s** (`test 5660 90`): 88434 packets, 0 lost.
- **Watchdogs: nothing to feed** (AVATAR-SBC-VRX had to feed two on the USB build). Read from the firmware: it has one timer
  module, for 0x40103000 here (the word at 0x1822d0 is 1; else 0x40104000), started at 0x134a98 with 16 s from the settings at
  0x16fb48. The main loop (0x1368a0) stops it for good unless byte 3 of those settings is set (0x134b24 clears bit 1 of its control
  word; the same call pauses it before every sleep) and feeds it only then; it sets that byte only for interface type 2 (byte
  0x16fb94). Read from the chip while it was Wi-Fi: byte 3 is 0 and the type 1; 0x40103000: load and value 0x80000, standing
  still, control 1. **0x40104000 does count down**, 32768 a second from about 1220 s at power-on, control 2, which nothing in the
  firmware touches; the reset switches of both (0x4050014c, set by the firmware only if byte 6 of the settings is 1) read 0, and
  its interrupt is not enabled. So it runs out 20 minutes after every power-on in normal Wi-Fi use too, and it counts on during a
  stream (seen over the 90 s). A stream of 21 minutes over that moment, past the 1220 s: 1288290 packets of real samples at
  5843 MHz, 0 lost, late 0.
- **Switch:** Wi-Fi and back 10 times of 10, some 10 s a round. udev loads the installed driver as the chip appears: a blacklist in
  /run, and `udevadm control --reload`, or it is not seen in time.
- **What is heard:** a 9 MHz wide digital signal at 5300 MHz, and one at 5760 MHz seen from three centres at its right place, with no
  mirror image: I, Q and their order are right. The noise falls by about 14 dB from the middle to 23 MHz off.

A picture: 1.6 s of an analog transmitter nearby (5843 MHz, PAL, 23.372 MS/s, resampled to 20 MS/s), decoded on a PC with
fpvDROID's decoder: 76 pictures, 98 % of the lines in sync. A long run: 21 minutes of real samples at 5843 MHz, 0 lost.

Not tried: weak signals and range, gain by hand, a decoder on the board itself.

## The clock the samples are taken with (2026-12-31, late evening)

The low nibble of 0x4034202c chooses the recorder's clock. The firmware's own test dump (0x124830) sets 2 for "adc in" (source
`f00010`) and 0 for the taps behind the rate converter (`f10010` and on). This program used 2 at first.

- **2, the converter's clock: the carrier / 250 at 5 GHz, / 235 at 2.4 GHz** (22.64000 MS/s at 5660 MHz, twice that with rate 0x40), samples in
  offset binary. The divider is a field of its own: 0x40344070 bits 13 to 21, 25 at 5 GHz and 47 at 2.4 (0x121848, 0x121580); the rate is
  the carrier / (10 x divider) at 5 GHz, / (5 x divider) with rate 0x40. Measured at 5658 MHz with the field changed as the firmware does it (one
  store, MAC idle), over 8 lengths of time: 47 and 0x40: 24.0766, 42 and 0x40: 26.9429, 24 and 0x60: 23.5750 MS/s, all as
  calculated. A stream with 42 (27.8 MS/s at 5843 MHz): whole, also with four processes copying memory. Not in the program: a way to 27 MS/s if
  40 is once too much for the host.
- **0, the receiver's own clock: 80 MS/s, every fourth or second taken: 20.0000 and 40.0000 MS/s**, the same at 5658, 5843 and 2437 MHz, from
  all five taps (`f10010`, `11f10010`, `22f10010`, `33f10010`, `44f10010`). In use now. The samples are in **two's complement**: taken for offset
  binary they are at both ends of the scale, which looked like "over full scale" here for a day.
- **As good as the converter's**: a PAL transmitter nearby (5843 MHz), 0.3 s each, 4 bits: noise floor -56.6 dB against -56.8, envelope
  0.11 to 0.15 of its mean in both. 1.6 s at each rate, decoded on a PC by fpvDROID's decoder with no conversion of the rate: 76
  pictures each, 98 and 97 % of the lines in sync. AVATAR-SBC-VRX saw full-scale spikes from one of three moments of the start: none in 24 starts at 20
  and 12 at 40 MS/s. Its samples 6.25 ns late were not looked for.
- `pack()` turns the sign bit for it: 361 us a half in place of 327. A half lasts 819 us at 20 MS/s, 410 at 40.
- 20 MS/s with four processes copying memory: 0 lost in 6 s. 40: 0 lost in 6 s idle, 43 million of 280 million samples lost with them (7 s): the memory traffic, as below.

## Tuning past the driver's channel list (2026-12-31: any MHz of 2350 to 2850 and 4850 to 6150, and hops in a stream; two earlier ways brought the chip or the board down)

Read from the firmware (`fmacfw_8800d80_u02.bin`, loaded at 0x120000; how sure in brackets):

- `0x12321c` is `phy_set_channel(struct mac_chan_op *, index)`, `0x1226e0` the `phy_hw_set_channel` under it, which takes the frequency in MHz
  as a number, no channel list (sure: its name is in the image, and the handler of MM_SET_CHANNEL_REQ, message 0x10, calls it).
- The synthesizer: `0x40342010` = MHz / (1.25 x ref) x 2^22, ref = 280 or 320 (a clock of 40 MHz x 7 or x 8, chosen by the frequency: x 8 at
  5270..5320 and 5550..5650 MHz); `0x4034201c` bits 13..29 = MHz / 2.5; `0x40342184` bit 0 starts it (likely: the values read back fit).
  The step is 83 or 95 Hz, so finer than 1 MHz is there for direct writes.
- The firmware changes a channel only with the MAC idle (`0x40320038`, next state in bits 4..7, current in 0..3; `0x14d874` asks for idle).
- Receive gain tables: `0x1237dc(0, start, count, words)` copies 5 words an entry to `0x40346000 + 32 x start`, `(1, ...)` 3 words to
  `0x40346c00 + 16 x start`; 5 GHz loads start 32, 48, 64 from the pointers at `0x16e6d8` (likely; nothing of it tried).

Measured, by a call of `0x12321c` from a program on the chip, MAC active, after `iw ... set freq 5660`:

- **5645, 5658, 5843 and 5945 MHz: tuned in 0.15 ms**, and the measured rate follows: 22.58000, 22.63200, 23.37200, 23.78000 MS/s, the carrier / 250
  each. (5658 and 5843 are refused by `iw`.)
- **2.4 GHz: the rate is the carrier / 235**: 10.3702 MS/s at 2437 MHz, where the firmware stands after `sdr-up.sh`.
- **5180 MHz from 5945 that way: the call took 66 ms and the chip no longer answered on SDIO.** The driver's command timeout then tripped
  two kernel warnings of its own ("spinlock already unlocked", "scheduling while atomic"); `sdr-up.sh` brought the chip back. Why is not
  known: the firmware does this with the MAC idle, and below 5604 MHz other gain tables are loaded.
- **MM_SET_CHANNEL_REQ sent to the firmware from the chip program (2437 to 5843 MHz, straight after `sdr-up.sh`): the board vanished from
  the network** 0.2 ms after the call's answer and did not come back by itself (6 minutes). Why is not known.

What the firmware's own change of channel does, read from its code after the two failures (`iw ... set freq` on a monitor
interface: ME_CONFIG_MONITOR_REQ at `0x155980` sends the MM task message 0x3b, handled at `0x149758` under the wrapper `0x14497c`):

- The wrapper takes such a message only with the MAC idle: active, it notes the MAC's state, asks for idle (`0x14d874`), and the message
  waits for the "idle" interrupt (bit 2 at `0x4032806c`, acknowledged at `0x40328070`). After the handler it writes the old state back.
  My direct calls left this out. The message of the second failure went through it.
- The handler empties the receive queue, calls `phy_set_channel`, sets the transmit power. Nothing else.
- Inside `phy_set_channel`, by the frequency: at 5 GHz three parts, to 5334, to 5604 and above; on entering another one `0x123870` loads
  three other receive gain tables, and for that switches the tables' memory over (`0x40344094`). 5180 from 5945 did this with the
  receiver running, the four that worked stayed in one part. Likely the cause of the first failure: AVATAR-SBC-VRX reports the same
  of a gain table written while the recorder runs. Not shown.
- The second failure is not explained by the firmware's code: by the reading above the message was handled as any other. Its change went
  from 2.4 to 5 GHz, with clocks switched over (`0x40509000`), and the host was writing to the chip at that moment, which after `iw` it
  does not do for some ms. Whether the chip disturbed the bus and the host's controller then hung, or which driver build was loaded,
  is not known.
- The firmware's "interrupts off" (`0x14fce8`; the same lines in over a hundred places) counts its depth at `0x1822d8` and turns them ON at depth 0, also where
  they were off before: a program that has them off must raise that count around any call into the firmware.

Built from that, and measured on the board the same evening (an analog VTX on 5843 MHz, PAL): `tune()` in `stream.c` makes the
MAC idle by the same register, calls `phy_set_channel`, puts the state back (at first only within the part of the band the firmware was in; since the measurements further down, anywhere).
`Aic8800Rx` does it at every start, after `iw` has gone to a listed channel of the band, and `hop_now()` in a running stream. A packet's header says its MHz and how many tunes came before it.

- Right place: the VTX's peak is at -1.35 MHz from 5843, at +6.64 from 5835 and at -8.35 from 5850 (`wsdr_aic8800 rec MHZ 1 FILE`,
  4096-point spectra of each); the rate is carrier/250 at each (`wsdr_aic8800 rate 5658`, `5843`, `5945`: 22.63200, 23.37200,
  23.78000 MS/s).
- In a stream (`wsdr_aic8800 hop 5745 5843 3`): 14 hops asked, 14 seen, no packet wrong, nothing lost elsewhere. The chip: MAC idle
  in 0 to 1 us, tuned after 0.14 to 0.15 ms, a hole of 17335 samples (0.75 ms: the recorder's stop and start, the tune, the
  arithmetic) between the last sample of the old frequency and the first of the new one. From the asking to the first block of
  the new frequency in the host: 8.3 ms on average, 9.3 at worst. Most of that is the host's: six bytes, each a write of its own
  and 0.1 ms, then 2 ms in which the driver keeps the bus (nothing over SDIO while the chip's clocks change: a caution, not a
  measured need), then a block of 1 ms to fill and fetch.
- Settled at once: in a recording with a hop onto the VTX (`wsdr_aic8800 rec 5745 1 FILE 5843`) the first sample of the first
  block after it has the level and the frequency of those a block later (level 57 of 127 from sample 0, frequency within the
  video's own 1 MHz of swing), with 10 us of wait after `phy_set_channel` as with 1000. So what the synthesizer needs is inside
  the 0.15 ms of that call.
- The host's words: the SDIO function's register 2 ("interrupt to device"), whose bits the program reads at `0x40240120` (the
  firmware's handler at `0x134054`, status bit 13). Bits 0, 2 and 3 stay there until the program takes them, bit 4 does NOT
  arrive (measured: a first build with bit 4 as "a digit" saw 3, 7, 7, 6, 7, 3 and refused), bit 1 is the driver's own (its sleep
  thread writes it). So five digits of base 6 as 1..6 and a 7 for "tune", a byte each.
- After a hop the driver still thinks the chip is on the channel it set: `iw set freq` to that one does nothing, and a new stream
  there would be on the hop's frequency with the wrong one in its headers (measured: the tune took 2 us, the signal stood where it
  was). Hence the tune at every start.
- A message would be the wider way (a word of chip memory each), and messages do arrive while the program runs (status bit 0x100,
  what came at `0x402401a4` and `0x402401ac`); but taking one away from the firmware needs its receive queue handed back by hand
  (`0x40240148`, a free list at `0x40240150`), which I could not make sure of by reading. So a message stays "the stream ends".

## The double rate, and a chip that is late (2026-12-31, late evening)

With real samples `--half` had never been whole, in any build: `wsdr_aic8800 --half rec 5843 2 FILE` gave 45.68 of 46.74 MS/s with
"lost 0 samples in 0 gaps" while the chip counted itself late in nearly every half (5766 times in 2 s) and up to 47 ms behind,
where its ring holds 0.7 ms. Count streams (`--half test`) looked whole: they did not pack, and `pack()` with the looks at the
host around it needed 356 to 368 us for a half, which lasts 351 us at that rate.

- **Late shows now, at either rate.** The recorder gets its half of the ring back when the other one is packed. If that is after
  the recorder came to it, what the ring holds is not known: the program starts the recorder anew, as for a hop, drops the packet
  it had begun and puts the next one's sample number where the recorder would be by the clock. So `Block::sample` has a gap, the
  tool's "lost ... in ... gaps" and its exit status say it, and `Stats::late` counts them. Seen with a build that was late in
  every half: no packet at all, late 282 times in 0.2 s.
- **Such a stream could not be stopped** (the command timed out, 21:15): with no packet ever sent the driver sent no stop, and the
  chip's "nobody reads" counted dropped packets, of which there were none. Now the chip ends when the host has taken no packet for
  0.2 s, whether there were any: that stream ends by itself, the tool is back in 2.4 s.
- **`test` packs too**: a count stream is a real one with a number in place of the first four of every 256 samples, so its time
  on the chip is a real stream's (336 us a half against 333) and what it proves holds for samples. (All words numbered took half
  as long again.)
- **`pack()`**, the same bytes (`firmware/pack_test.py`: its machine code in an emulator against the plain meaning, every value of
  a sample's top byte; and old against new on 51200 random samples): the loop unrolled 8 times in place of 16, with the end in a
  register and one mask in place of two; the looks at the host (`service()`, `word()`) every 8 parts in place of every one, and
  the status read once. A half was packed in 333 us on average, 340 at worst, where it was 356 to 368. Then the two words of 8
  samples stored each by a single `str` as soon as it is made, in place of one `stmia` of both: **324 us on average, 328 at
  worst** (330 in a `test`). The program was 3396 bytes then, where it had been 4036 of 4096 (3728 with what came later).
- **Where the time goes** (cycles of 0x4032011c): `pack()` alone on a half with the recorder stopped: 77873 = 324.5 us = 38.0 for 8
  samples, against 34.5 by count (9 for the load of 8 words, 22 to merge, clip and pack them, 3 for the store of 2 words, the
  loop). With the recorder running: 326.5 us at the normal rate, 327.4 at the double one, so it does not wait for the recorder.
  All the rest of a half is 8 us: a read of the SDIO part's status costs about 5 cycles more than one of RAM, the clocks
  about 12, `service()` 39, `word()` 21. The same 64 words into other RAM, 256 times: again some 4 cycles more for 8 samples
  than counted.
- **Three ways to pack, and what that counter counts** (each twice, the same to the tick; a half, recorder stopped): as above
  77874 ticks, 324.5 us; with the samples in r0 to r7 and 16-bit shifts, 48 bytes less: 78901, 328.8 us, slower; that with
  the two single stores: **75827, 315.9 us**, 2.6 % less, and in a stream 3.5 % less at worst, which is what decides at the
  double rate: taken. A loop with 16 more instructions takes 0.938 ticks more for each, 16-bit `adds` and 32-bit `uqadd8`
  alike: the CPU's clock is 16/15 of that counter's (256 MHz if the counter's is 240, which the sample rates say). So in the
  CPU's own cycles the loop takes 39.5 for 8 samples against 33.8 by count: the 6 too many are not the clock's, and not found.
- **250 us a half is out of reach with these bytes**: to clip exactly takes 22 instructions for 8 samples, plus the transfers
  (a search by hand through the saturating and packing instructions of this CPU, not a proof), which is 288 us by count and
  316 on the chip. Less would mean other bytes: not tried, the normal rate is the standard and has half its time to spare.
- **The double rate with real samples** (`--half rec 5843 30 /dev/null`, 46.74 MS/s), with the one store: idle 60853 packets,
  0 lost, late 0, a half packed in 334 us, 340 at worst, of 351; `--half test`: 3 x 10 s whole, and 20 s with four processes
  counting. With the two stores, 10 s each of `rec` and `test`: **0 lost, late 0, 325 us, 328 and 330 at worst, of 351: 6 % of
  margin.** With four processes copying memory: late 0, but a quarter lost (249 of 934 million samples in 20 s, 10807 packets
  that the host did not take in time: the memory traffic above; 122 of 467 million in 10 s with the two stores). The normal
  rate with the same copiers: whole. Hops in a stream as before (`hop 5843 5700 3`: 14 of 14, 6.5 ms each, nothing lost elsewhere).
- **The start at the double rate lost a packet, by the driver** (found by `test`: one gap, one packet wrong, in every run): the
  first packets of a stream went through the driver's receive thread, and two that waited there were copied into the ring while
  the interrupt work received the next one into the same slot. Now only the interrupt work writes the ring, from the first
  packet on. 10 starts of 10 whole at each rate.

Later the same evening, with sample numbers that also count what the recorder had taken and nobody got: `hop 5745 5843 3`, 14 of 14 hops,
a hole of 21175 samples on average (0.9 ms), 6.5 ms from the asking to the first block, 7.5 at worst. The shorter holes above are most likely
the same ones, counted without that.

The two lower parts of 5 GHz (5000 to 5334, 5335 to 5604) behave the same, measured with the merged build:

- `wsdr_aic8800 rate` at 5180, 5250, 5300, 5310, 5334, 5335, 5400, 5500, 5560 and 5604: MHz / 250 at each (20.72000 to 22.41600
  MS/s).
- `wsdr_aic8800 hop 5180 5320 2`, `hop 5340 5600 2`, and over the places where the synthesizer's reference changes, `hop 5260 5280 2`
  and `hop 5640 5660 2`: 9 of 9 hops seen in each, no packet wrong, nothing lost elsewhere, tuned in 0.14 to 0.15 ms.
- Right place: a Wi-Fi camera on channel 60 (5300 MHz, 20 MHz wide, on all the time) fills -8.86 to +8.88 MHz from 5300; from
  5308 its upper edge is at +0.89 MHz, from 5292 its lower edge at -1 (`wsdr_aic8800 rec MHZ 0.4 FILE`, average spectra). After a
  hop onto it (`rec 5200 0.8 FILE 5300`) the first 100 blocks show the same -8.86 to +8.88.
- With that camera's traffic on the channel the MAC still came to rest in 1 us.

Across the parts of 5 GHz the program tunes as well as within one, with the MAC idle as the firmware has it then; so the first
hang (above) was the swap of the gain tables under a running MAC, or interrupts let in by the firmware's "on again":

- Tune only, each frequency first reached by `iw` and then by the program from another part (5745 to 5500, 5500 to 5300, 5300 to
  5843, 5945 to 5180, 5180 to 5600, 5600 to 5745): answered in 0.17 to 0.20 ms each; the RF block's registers the firmware's code
  names (32 at `0x40344000`, the synthesizer's, the resampler's) are the same in both ways, the level of 0.3 s of samples as well
  (41 and 40 of 127 at 5500, 33 and 31 at 5600, 29 and 29 at 5745), the rate is MHz / 250, a count stream after it is whole.
- In a stream: `wsdr_aic8800 hop 5745 5500 2`, `hop 5500 5300 2`, `hop 5180 5945 2`, `hop 5250 5945 2`: 9 of 9 seen in each, tuned
  in 0.18 ms. A hop from 5843 onto the camera on 5300 shows it from the first block, at -8.86 to +8.88 MHz.
- On channel 36 with other people's Wi-Fi the MAC needed 6 and 106 us to come to rest, and once more than the 1 ms a stream
  waits: that hop was refused (`Stats::refused`, error 2) and the stream went on where it was. A frame on the air can last 5 ms.

2.4 GHz, within the band:

- `wsdr_aic8800 rate` at 2400, 2412, 2425, 2437, 2450, 2462 and 2500: MHz / 235 at each (10.21275 MS/s at 2400, 10.63831 at
  2500), to the fifth digit after some seconds; the single seconds scatter more there than at 5 GHz (10.618 to 10.649).
- `hop 2412 2472 2` and `hop 2400 2500 2`: 9 of 9 seen, tuned in 0.13 ms.
- Right place: a steady narrow line on the air shows at 2429.931, 2429.936 and 2429.933 MHz from 2437, 2422 and 2425
  (`wsdr_aic8800 --half rec MHZ 0.3 FILE`, average spectra of 4096 points).
- `iw` refuses 2484 (channel 14) here: the program goes there from 2437 like to any other frequency.

From one band into the other, by the program as well:

- Tune only (5745 to 2437, 2437 to 5300, 5300 to 2462, 2462 to 5843): answered in 0.13 ms towards 2.4 GHz and 0.18 to 0.20 towards
  5 GHz; the same registers as by `iw` again, the rate is that of the new band (MHz / 235 or / 250), a count stream after is whole.
- In a stream: `wsdr_aic8800 hop 5745 2437 2`, `hop 2462 5300 2`, `hop 2350 6150 2`: 9 of 9 seen in each. After a hop from 2437 the
  camera on 5300 stands at -8.88 to +8.88 MHz, and from 5308 its upper edge at +0.89; after one from 5745 to 2433 the line of
  2429.93 MHz is at 2429.934. The blocks after such a hop come at the other band's rate: `Block::mhz` says which.

How far the synthesizer goes (one chip, at room temperature): the rate follows the carrier exactly while it locks, and says where
the carrier stands when it does not. Tuned by a test build without limits, 20 MHz apart at the ends:

| | locked from | to | beyond |
|---|---|---|---|
| 2.4 GHz band's path | 2320 | 2900 | at 2300 the carrier stays at 2313, at 3000 at 2906 |
| 5 GHz band's path | 4820 | 6200 | at 4800 it stays at 4812, at 6220 at 6199 |

`tune()` and `Aic8800Rx` take 2350 to 2850 and 4850 to 6150 MHz: some 30 MHz inside that at each end. The firmware's code has no
table indexed by the frequency on this path (read: it chooses by thresholds, 2427 and 2442 or 2452 at 2.4 GHz, 5254, 5334, 5489,
5574, 5604, 5654 and 5734 at 5 GHz, and the outermost choice holds beyond). No signal was there to look at outside the Wi-Fi
bands: how well the board's front end receives there is not known, only that the receiver is tuned there.

## Gain (2026-12-31)

Read, with nothing written (30 reads 5 ms apart at each place): `0x4033b200` is what the AGC last chose, in dB: 50 with the
camera on 5300 MHz, 90 on empty channels. `0x4033b20c` is a level in dBm as a signed byte: -47 there, -95 on the empty ones. Five
RF registers move with it (`0x40344018`, `20`, `24`, `28`, `58`).

Read from the firmware: its receive gain table has five groups of 16 entries, five words of RF settings each: two groups for
2.4 GHz (`0x16e458`, `0x16e598`) and three for the three parts of 5 GHz (pointers at `0x16e6d8`, the last first). Its loader
`0x1237dc(0, first entry, count, words)` puts them into the chip (at `0x40346000`, 32 bytes an entry; it takes a hardware lock at
`0x40035248` and switches the table between the AGC and the CPU by `0x40344094`). A second table of three words an entry
(`0x40346c00`) is made anew for each frequency: left alone.

A fixed gain is entry N of each group in all 16 places of that group, by that loader, in `tune()` with the MAC idle and the
recorder stopped: whatever the AGC picks is then the same gain. Automatic is the firmware's table again. Measured:

- No hang in some 80 changes: at a start (`wsdr_aic8800 --gain N rec 5300 0.1 FILE`, N = 0..15 and back), in a stream
  (`rec 5300 0.6 FILE 8`: a number under 256 in the place of MHZ2 is a gain), on 5300, 5600, 5745 and 2484 MHz.
- The camera's bursts on 5300, median of the strongest tenth of stretches of 256 samples, in dB of full scale: -21.8 at 6, -13.6
  at 7, -7.6 at 8, -3.6 at 9 (12 % of the samples clip there), flat on top from 11; under 6 nothing but the least code (-24.0).
  The noise of an empty channel: -23.3, -16.1 and -10.9 at 13, 14 and 15 on 5600; -23.6, -20.5, -12.0 on 5745; at 2484 it comes
  up from 11. So 4 to 8 dB a step where a step can be seen, not even. The AGC's own scale is 90 dB for the 16, 6 dB a step.
- Automatic for comparison: bursts at -5.9 and the quiet between them at -13.6 (the AGC goes up between bursts); at 8 fixed the
  bursts are at -7.6 and the quiet at the least code.
- A fixed gain stays over hops, also into another part or band, where the firmware loads its table again (`tune()` puts it
  back): `--gain 8 rec 5745 0.4 FILE 5300` and `--gain 8 rec 2437 0.4 FILE 5300` show bursts at -7.7 and the quiet at -24.0 after.
- With a fixed gain the AGC still chooses, to no effect, and its dB (`Block::agc`) says nothing then.

The samples have 4 + 4 bits, 24 dB from the least code to full scale: one signal shows three or four steps, no more. The steps
0 to 5 and 10 to 12 are not measured: that takes a steady signal at several known levels.

Not tried: a tune while the host fetches packets (the driver keeps the bus for 2 ms after it asks: with that gone and
the chip waiting for the MAC while it goes on streaming, a hop would be faster and never refused).

## pack() for two's complement samples, and what the chip's instructions cost (2026-12-31, night)

On the receiver's own clock the samples are two's complement. The first `pack()` for that turned them into the old form (one
`eor` for two samples) and clipped as before: 26 instructions for 8 samples, a half of the ring packed in 358 us in a stream.
Now 24, and **333 us (335 at worst)**, the same bytes (`firmware/pack_test.py`; old against new in the emulator on 327680
random samples). After it `test 5843 10` and `rec`, at 20 and at 40 MS/s: 0 lost, late 0; `hop 5843 5700 3`: 14 of 14.

- A ring word is two signed 16-bit halves, so `ssat16 #14` clips I and Q of a sample at once, with one instruction where the
  bytes of two samples took three; the level is then in two's complement, and one `eor` after the merge of 4 samples sets
  that right. Doubling twice with `qadd8` after the merge of two samples clips as well, to the same count and the same time.
- No two byte-wise instructions clip a signed byte to this level exactly, wherever in the byte and with whatever constants
  (searched: saturating, halving and plain adds and subtractions both ways round, and the logic ones; operands the byte,
  itself, a constant, the first result). So the turn to offset binary costs an instruction somewhere; here 2 for 8 samples.
- What the instructions cost, each variant on a half of the ring with the recorder stopped, twice and the same to the tick
  (ticks of 0x4032011c for 8 samples): the 26 instructions 41.0; the 24 with 2-byte `lsrs` and `str` among them 39.0;
  **all of them 4 bytes long 38.0** (`lsr.w`, `str.w`, `ldmia.w`); the loads and stores alone 14.0, with two loads of 4 words
  16.0; the 24 alone 27.9 (with `lsrs`). So: an instruction 1, a load of n words n + 2, a single store 2, and a cycle more
  for 8 samples where 2-byte instructions are among the others. Both words stored by one `strd` or `stmia` at the end: 40.0;
  two `str` one after the other: 39.0; the first store moved away from the load: no change. That accounts for all of the 38;
  the "6 cycles too many" of the earlier version were the load and the stores, counted too low.

## 40 MS/s while memory is being copied: where the host's time goes (2026-12-31, night)

`--fast rec 5843 8 /dev/null` beside four processes that copy 8 MB to and fro loses 13 to 15 % (2037 gaps in 8 s): the chip
drops packets that the host did not take, its 8 places full ("6" and "7" waiting in nearly every header). The chip is not late.

- **A packet has 576 us at 40 MS/s, and a round of the driver takes 678 us then.** Counted in the driver (a patch with
  counters, not kept): the read of the 46 blocks 538 us where it is 433 on an idle board, the status poll before it 73 where
  it is 26, the rest of a round 67. The thread never sleeps then. On the wire the 23552 bytes are 317 us (148.5 MHz, 4 bits).
- **It is not the transfer, it is every step around it.** The kernel's events of a quarter of a second (`tools/sdio-trace.sh
  FILE` beside the stream, then `tools/sdio-steps.py FILE`; medians in us, the events cost about a tenth themselves):

  | | idle | four copying |
  |---|---|---|
  | poll: start to done | 23 | 63 |
  | poll done to the read's start | 18 | 44 |
  | read: start to its last interrupt (the transfer) | 355 | 375 |
  | last interrupt to the request's end | 15 | 49 |
  | request's end to the thread running again | 25 | 103 |
  | thread running to the next poll's start | 127, with its sleep | 143, no sleep |
  | a round | 610 | 781 |

  The function tracer on the same thread: of the last step, waking the program that reads (`pollwake`) is the largest piece.
- **Not the memory's clock:** `/sys/class/devfreq/dmc` goes from 780 to 1056 MHz by itself under this load; held at 1056
  ("performance"): 2045 gaps in 8 s, as before.
- **Not the core:** the interrupt and the thread are on CPU 0. The four copiers kept off it (CPUs 1 to 3): 1731 gaps in 8 s;
  three copiers there: 1792. One copier on CPU 0 itself: none lost, the read at 425 us. So it is three or four of them at once,
  wherever: what the kernel's path needs is no longer in the caches, and comes late from a memory that is busy (guessed from
  that; the steps above are what is measured).
- **What helps:** fewer, larger packets. A round costs about 360 us beside the transfer under this load, and a block gains 5.6 us
  at 40 MS/s (12.5 of samples, 6.9 on the wire): from 64 blocks on a round would keep up by that count. The poll alone, left out
  where a header says that more wait, would bring 73 us, not enough, and a read with nothing ready has hung the chip before.

## Larger packets (2026-12-31, night)

61 blocks of 512 bytes, the most under 0x8000, six places for them (three in each of two pieces of the firmware's pool) where eight
of 46 were; and the driver wakes the reading program for every fourth packet only while the chip says that more wait. Both at once: which
of the two brings how much was not measured. One run each, four processes copying 8 MB to and fro:

| | lost before | lost now |
|---|---|---|
| `--fast rec 5843 10 /dev/null` | 13 to 15 % | 0 (12884 packets; 4 of 6 places used at most) |
| `--fast test 5843 10` | | 6 of 12891 packets (all 6 places used) |
| `test 5843 5` (20 MS/s) | 0 | 0 |

Idle: 0 lost at 20 and at 40 MS/s. The chip packs a half in 335 us as before. The price: a packet lasts 1.55 ms at 20 MS/s where it
was 1.15, 0.77 at 40 where it was 0.58. **Not solved:** at 40 MS/s a hop (`--fast hop 5745 5843 2`) loses 1.5 ms of samples beside its own hole
(526592 samples in 9 hops); at 20 MS/s it loses none (measured with the packets of 46 blocks).

## The command that was lost after a stop (2026-12-31, night)

Some three times in 1500 stops the first command after a stream had no answer, and the driver gave the chip up ("cmd timed-out").
**The chip was alive all the time: it had lost that one command.** Seen by having the driver look at the bus after 6 s without an answer and
ask again: the command had been sent, nothing was waiting, and the second one was answered within 3 ms, 8 times of 8.

- **It is a matter of when it arrives.** The three lost ones whose times were in the kernel's log came 388, 447 and 449 us after the
  stream's answer. A wait put between the two (`rec 5745 0.1`, CPU at 1.8 GHz, 14 s each):

  | wait added, us | lost | time between the two, us, first to last |
  |---|---|---|
  | 0, 50, 100 | 0 of 92 | 124 to 477 |
  | 150 | 2 of 5 | up to 672 |
  | 200 | 2 of 2 | up to 498 |
  | 300 | 2 of 5 | up to 605 |
  | 600 | 0 of 30 | 826 to 920 |

  With 5 ms: 0 of 45. Why the chip loses it then is not known.
- **What was done:** the driver rests for 5 ms after a stream (`AICSDR_REST`), and a read that has no answer is asked for once more
  (`aicsdr_again()`, which also says in the kernel's log what it saw). **1317 stops after that, 0 lost, not one asked again**: 1059 of
  `rec` of 0.1 s, at 20 and 40 MS/s, gain automatic and fixed, and 258 by turns of it and of `wsdr_rxtest`, on five channels in both bands.
- It was not: the CPU's clock, long streams, a fixed gain, a hop into the other band, Wi-Fi frames on their way at the start, or
  the driver's "sleep" of 30 ms after the start (kept back since, for its own sake: one command was lost all the same).

## The final build of the night (2026-12-31)

- **21 minutes at 5843 MHz** (`rec 5843 1260 /dev/null`, 20 MS/s, real samples, after a fresh `sdr-up.sh`): 813526 packets, 0 lost, dropped 0,
  late 0, 4 of 6 places used at most; a stream right after it whole.
- `Receiver` (`wsdr_rxtest --pid 0x0082`), one run each, no restart, no drop: 40 MS/s for 4 s and with a retune from 5745 to 2437 MHz; 20 MS/s
  with a fixed gain, with one that changes twice a second, and in both sweeps over 5645 to 5945 MHz (dwell of 100 ms: 77 changes; grid
  of 150 ms: 41, about 7 ms without samples at each).
- **Gain and the analog picture**, `--dump` at 5843 MHz with the transmitter in the same room, decoded on a PC: at 30 dB fixed, the tool's
  default, 42 % of the samples are at the two outermost codes, and the picture has fine upright stripes. With `--agc` none is clipped and the
  stripes are gone. At 12 dB none either, but the colour is speckled: too few codes are used.

## After the review (2027-01-01)

- **A receiving program that was killed left the stream running until a restart of the board**: its files are closed only when its call
  into the driver returns, and that returned only at the stream's end, while the driver went on fetching packets. The driver now ends the
  stream when the caller has a fatal signal, and the next program puts back the firmware's hook that the killed one left. Measured: KILL,
  TERM and SEGV, each 1.5, 0.3, 0.1 and 0.05 s after the program's start: no packet came 0.4 s later, and the next stream was whole, 12 of 12.
- **Another fixed gain through `Receiver::set()` never reached the chip** (only in a sweep, or with the next retune). Mended:
  `--gain 12 --gain-hop 48:500` at 20 MS/s gives 5811 banks at the one and 6944 at the other. So the run "with one that changes twice a
  second" of the night before had one gain all the time.
- A second program is told at once that the chip is in use. It waited inside the driver for the first one's stream to end.
- 120 stops after these changes: none lost.
- **`Receiver` under load** (`--freq 5745e6`, 3 s each; load: four processes copying memory; breaks of one packet or more, two runs). Idle: none
  at any rate. The breaks at 10 MS/s are the same with the driver and the program from before the changes. Why at 10 and 5: a guess is that the
  halving, in the program's own thread, gets too little of a core; not looked into.

  | `--rate` | samples to the program | breaks, loaded |
  |---|---|---|
  | 1 | 40 MS/s | 254, 306 |
  | 2 | 20 MS/s | 0, 0 |
  | 3 | 10 MS/s | 159, 200 |
  | 4 | 5 MS/s | 9, 5 (some 15 % of the samples came) |

## Tunes at a sample, and sample numbers that stay right (2027-01-01)

Written before it was on the board; what the chip itself did is further down, from the steps of `tools/hop-test.sh` on. What is marked "emulator" is `firmware/hop_test.py`: the program's machine code with a
model of the clock, the recorder, the SDIO part, a host and the MAC, in which the firmware's `phy_set_channel` only takes its
time. It shows what the program does and when. It cannot show what the chip does: that is the list at the end, and
`tools/hop-test.sh` is the order to try it in. A second reader went through the first build and found the two faults of the MAC's
state below.

What limited a hop before this (ExpressLRS at 2.4 GHz leaves 0.49 ms between two packets at 500 Hz, 0.67 at 250):

| | | from |
|---|---|---|
| the host's part | `hop_now()` returns after 2.9 to 3.5 ms: six bytes, 0.1 ms apart, then 2 ms with the bus kept | measured (fpvNOW's ExpressLRS runs, 2.4 GHz) |
| when the tune ends, against what was asked | -0.08 ms in the middle, -0.33 to +0.44 ms for 5 to 95 % | measured, the same runs |
| the hole | 1.09 ms in the middle, 2.09 at 95 % | measured, the same runs |
| of it: the packet begun, not sent | 0 to 1.54 ms | read (`told:`) |
| of it: what the ring held, not sent | 0.33 to 1.15 ms: the half being recorded, and what is not packed of the one before | read |
| of it: the recorder stopped, the MAC at rest, the tune, 10 us | up to 0.2 ms (a bound in the code; what a stop takes was never timed), 0 to 1 us, 0.13 ms, 10 us | measured above, but for the stop |
| refused | 4 of 465: the MAC was in a Wi-Fi frame for more than the 1 ms the program waits | measured, the same runs |
| the number of the first sample after | short by 4.4 to 4.8 us a tune, adding up: the beat of a link against `Block::sample` was off by -70 ppm at 16 tunes a second and -480 ppm at 500 Hz | measured, the same runs; the two divisions by 256 samples in `lost:` cut off 5.2 us on average, by count |
| from the air to the program (not changed by this) | 0.85 to 2.84 ms, 1.85 on average: the ring's half (0 to 0.82 ms), its packing (0.33), the packet's other parts (up to 1.55), the fetch (0.48 taken) | emulator; the host's steps are measured above ("where the host's time goes") |

Read from the firmware for this (likely, unless it says otherwise):

- `phy_hw_set_channel` (`0x1226e0`) works in software double precision (some 40 calls of `0x169528` to `0x169f00`), writes about a
  hundred registers, and at its start `0x120a64` holds `0x40340018` at 17 for ten ticks of `0x40501010` and at 0 for ten more. At
  2.4 GHz `0x121580` then loads the second gain table (`0x1237dc(1, ...)`, twice 16 entries) at every call, not the first one,
  which a fixed gain is in. Which of all this a hop within one part of a band could do without is not known, so a shorter tune
  than the firmware's own was not built: its 0.13 ms fit into the 0.49.
- **Within 2.4 GHz no clock is switched.** `0x1213c0` writes the clock's multiplier (`0x4050900c` bits 5 to 9) and switches the
  source over (`0x40509000` bits 6 and 7, sixteen `nop` between) only when the multiplier becomes another; `0x121580` always asks
  for the same (14). At 5 GHz `0x121848` asks for one of two, by the frequency. So the silence on the bus that `aicsdr_tell()`
  keeps is for a change of band or into 5270 to 5320 and 5550 to 5650 MHz; within 2.4 GHz there is nothing to keep it for.
  That is the reason `hop_at()` takes 2350 to 2850 MHz only.
- The vendor's driver reads register 2 back after it has written bit 0, until the chip has taken it (`aicwf_sdio_wakeup()`). An
  answer for each digit could be had that way. Not used.
- henkwiedig's notes: "Free chip RAM is only 0x170000-0x175800", with the same firmware build (his program checks the same
  version word), and his first program kept its settings, its results and the saved pool headers at 0x170000 to 0x171000. The
  program lies at 0x170800 now: with the tunes it has 5360 bytes where 4096 were the limit.

What was built:

- **Sample numbers.** A new start of the recorder is placed in the stream to the cycle: the cycles since the end of the ring's
  half that the last start was in, with the rest under 256 samples carried on and never rounded (`again:`). A packet says that
  rest (`H_SUB`), and `Block::sample` has it. What the recorder needs from the program's write to its first sample is not
  known; it is in every start alike, the first one too, so it moves all numbers of a stream and not one against another, if it
  is the same each time. Emulator: the numbers are right to one sample over 24 starts.
- **`hop_at(by, mhz)`**: the chip tunes by itself when its recorder is 0.2 ms before the sample `by` (to 256 samples, 12.8 us).
  The host sends it ahead: a check digit, six digits for the sample / 256 (its low 15 bits: 0.31 s at 20 MS/s), five for the
  MHz, a 7; 250 us apart with the bus free between them (`AICSDR_SEND`), about 4 ms a tune, from a thread of `Aic8800Rx`. Six
  can wait in the chip. The packet that was begun is sent, short (`H_PARTS`, `Block::samples`).
- **Two ways to do it.** By a new start of the recorder, as a tune at once: what the ring held is lost, the hole is 0.5 to
  0.9 ms in the emulator (with 20 us for the stop; up to 1.3 by count). Or with `Aic8800Config::in_place`: the recorder runs on, the program asks
  the MAC to rest, tunes, and leaves out of the packets the parts of 256 samples that were recorded meanwhile. Emulator:
  **the MAC is asked within 0.7 us of the sample, the tune begins 1.3 to 2.0 us after it, the hole is 154 us** (0.13 ms of
  tune, 10 us, whole parts), a half of the ring is packed 0.52 ms after its end at worst (it has 0.82). A MAC in a Wi-Fi frame
  makes the tune late by the rest of the frame, and nothing is refused. 20 MS/s only: at 40 the packing leaves no 0.15 ms.
- A stream's end says where the recorder stopped against where the clock puts it (`Stats::ring`): the same few samples every
  time, unless something stopped or reset the recorder. In the emulator a recorder that stands still for each tune ends
  10401 samples away.
- **The MAC's state is read after the 2 ms in which the recorder's source settles**, not at the program's first line: a MAC
  still on its way from rest to active there (after the tune that precedes every stream) was taken for one at rest, and every
  tune of the stream, also one at once, left it at rest, for good. And a stream that ends, or is told to tune at once, while
  the MAC is asked to rest for a tune at a sample, puts it back as `tune()` does: waits for it and clears its "idle" interrupt
  (`back()`). Emulator: both faults show in a build without the mends, and not with them.
- The emulator also has the cycle counter go through 0 in a stream, and with `LONG=1` a stream of 0.9 s, in which the 15 bits
  of a tune's sample go round twice.

Not tried, each a step of `tools/hop-test.sh`, the ones that can hang the chip marked there:

1. The program at 0x170800.
2. The host fetching packets and writing digits while the chip tunes, within 2.4 GHz.
3. A tune with the recorder running. AVATAR-SBC-VRX saw the recorder pause while the chip sent; whether it runs on with the MAC
   at rest and through the firmware's tune is the question. `Stats::ring` and the samples say.
4. A half of the ring taken over late, by up to 0.15 ms: when a tune lies over the half's end.
5. A fixed gain put back with the recorder running (`gain()` after such a tune).

**On the board, 2027-01-01, by the session that has it** (`tools/hop-test.sh`, steps 0 to 3; none hung; nothing ran beside
them, 45 to 47 C, the processor's clock on "ondemand"):

- The place 0x170800 to 0x171000 did not change over streams of the old build (also over 80 s), and the program runs from there:
  the old tests as before.
- **A stop of the recorder takes 8 us**: it ended 162 samples from the clock at 20 MS/s, 322 at 40, 161 in the steps with tunes.
- A tune at a sample by a new start, the host fetching meanwhile, one every 100 ms: 30 of 30, the MAC at rest after 0 us, tuned
  after 128 us, the block before a tune ends 0.72 to 0.75 ms before its sample (the ring's content), the hole is 0.88 ms, and
  the new frequency is there 47 us before it was asked for at worst. So from the tune's start to the first sample after it
  0.15 ms pass.
- One every 8 ms for 10 s, the digits 0.25 ms apart: 1244 of 1250 done, 1 left out (refused by the chip: its digits ran into
  each other; one tune of the run took 0.3 ms longer, the MAC in a Wi-Fi frame), the other five still waiting at the end; the
  hole 0.63 ms on average, 0.93 at most; nothing wrong, nothing lost elsewhere.
- **The digits 0.6 ms apart are too slow for a tune every 8 ms, and that run said nothing about the chip.** A command is 13
  bytes and took 11 ms then (909 in 10 s). They piled up in the host (341 not taken: 8 waited), reached the chip after
  their sample and were done at once, up to tens of ms late; the tool compared each with a later one of those it had asked for
  ("394 elsewhere": an artifact, as the two frequencies no longer came by turns). Emulator, 0.75 ms a byte: each tune 1.7 ms
  later than the one before, 25 ms after 16, all at the frequency asked. The "64592 samples lost elsewhere" are two tunes that
  the chip refused because the MAC did not come to rest within 1 ms: the recorder was stopped for them, and started again
  without a tune, a hole of 1.6 ms each (emulator: 1664 us). A stop needs no more than the 0.25 ms anyway (8 us, above).
- A command that comes after its sample is done at once if it is up to 0.1 s late (at 20 MS/s). Later than that it would be
  taken for one 0.42 s further on: with the driver's 0.25 ms, 8 that wait in the host are 34 ms, far from it. A command with a
  digit missing or two run together is not done: its count or its check digit is wrong.

**A tune in place on the board, and steps 0 and 3 again** (the same day and session; none hung):

- **In place, one every 100 ms: 30 of 30, the hole is 149 us (166 at most)**, the MAC at rest after 0 us, tuned after 124 us, the
  block before a tune ends 5 us after the tune's sample on average (-11 to 366: one waited for a Wi-Fi frame), nothing wrong,
  nothing lost elsewhere. The host fetched meanwhile. (The build of that morning: `in_place` was not to be used with it.)
- **But the recorder stands still while the MAC rests, and that build did not know it.** It ended 13623 samples behind the
  clock, where it ends 162 ahead of it in every other run. Step 4b (nine runs, one to ten tunes, three places in the ring,
  1 and 80 MHz apart, none hung) says what it is: **2595 to 2759 samples behind for each tune, 20 times that tune's "tuned
  after" in microseconds (126 to 138) within -2 to +15 samples**, which is as near as a time in whole microseconds can say.
  No jump (the three places give the same), nothing from the distance, nothing fixed: the tune takes 126 to 138 us from one
  time to the next. Step 4's 30 tunes were 2644 each, twice round the ring. The recorder's place cannot be read while it runs
  (`0x40342228` reads 0 then).
- What that did to the samples (read from the code; the emulator shows the same): the program took a half of the ring when
  its clock said it was full. The recorder was not there yet, so the end of every half after a tune was what the round before
  had left there, and more of it with every tune; what lay before that end was numbered too early by as much. That has the
  sign of the old way's loss (numbers short by 4.4 to 4.8 us a tune) and 28 times its size: 16.5 ms a second at 125 tunes a
  second. The host taking a number off for each tune would set the numbers right and leave the halves as they are.
- **The program now counts the standstill in** (`look()`): it times the MAC's rest by the cycle counter, from the look that
  finds it at rest until the firmware's tune has put it back, and takes the recorder to stand still for that long and
  `Aic8800Config::still` cycles more (a fixed number, for what the two ends of that time are off; 0 until step 5 has found
  it). By that much the ring's halves end later, and what is recorded from then on is numbered higher. The sample numbers
  themselves are the program's clock; what a tune can put wrong is only where the program has the recorder, and so which
  samples get which numbers. That is off by what the timing is off, and it adds up from tune to tune, until a tune by a new
  start of the recorder, which is exact: nothing is carried over it. So:
  - after `Aic8800Config::renew` tunes in place (256) the next one is done by a new start (its 0.6 ms of hole once in 2 s at
    125 tunes a second);
  - the part of 256 samples before the one the recorder stood in is left out too (the hole is 154 to 179 us in the emulator,
    141 to 166 before), so with the recorder up to 200 samples ahead of the count or 256 behind it the blocks on both
    sides of a tune are still what they say;
  - a half of the ring is taken 512 samples (25.6 us) after its end by the count, so with the recorder up to 512 behind it
    is whole. Beyond that its end is old samples again. Ahead does no harm there;
  - (what lies between these, and what it does: "Where the limits are", below);
  - a tune that had to wait for a Wi-Fi frame is timed to some 3 us only (the program looks every 5.7 us while it packs
    then, and takes the middle: 19 samples off rms, 57 at worst, by the second reader's runs; with fpvNOW on the board 36
  rms, up to 62, as every look is 6.2 us from the last while the program packs): it counts as 16 towards the
    next new start.
  Where the recorder really was is read at every new start after tunes in place and at the stream's end, when it is
  stopped (`off()`), and the program keeps how far that was from its count: how often, the sum, the squares, the least and
  the most, with the tunes in place and those that waited (`Stats::stretches` and on; the tool's "in place:" line). So a
  run is judged at the end of every stretch, not only by its last one, and a run with a new start after every 16 tunes
  says what one tune is off by (step 5).
  Not separated by any run so far: the recorder standing still while the MAC rests from its standing still while the
  firmware's tune runs. They are the same time unless a fixed gain is set: its table is loaded after the tune with the MAC
  still at rest, some 30 us, which the program counts. If the recorder ran then, it would be some 600 samples ahead of the
  count for each tune: step 6's first run (10 tunes, judged within 120 samples) tells.
  What a tune is off by, read from the code: the steps in which the program sees the MAC's state, at both ends, a sample or
  two (emulator: 1 to 3 samples over 12 tunes, 27 over three that waited for frames), and the number's half cycle, 1/24
  sample. Not known before step 5: whether the chip's recorder follows the MAC's state that closely.
- Emulator (its recorder stands still while the MAC rests, as the chip's; `P_STILL` found as step 5 finds it): all scenarios
  pass, the numbers right to a sample where the standstill is what is timed. Off by up to 1 us each, 16 tunes: 22 samples,
  nothing wrong. 0.5 us longer than counted each: 158 samples (8 us) after 16, nothing wrong. 3 us longer each: old samples in
  a half after 48 us, which the check sees; with a new start after every 3, none. 125 tunes a second for 60 s is hours in the
  emulator, so by count, 200 streams of 7500 tunes: off by up to 1 us each (more than is expected: the timing is in cycles)
  157 us at worst without a new start, 40 with one after every 256, 10 with one after every 16; off by up to 0.1 us each, 16
  us without, 3.6 with one after every 256. So if the chip were off by a microsecond a tune, in place would need a new start
  every 16 tunes and be worth little; step 5's first run says which it is (the rms of the count's error over stretches of 16).
- `tools/hop-check.py` looks at a recording with tunes by what is on the air (steps 7 and 7b): a steady line's phase has no
  step within a run of blocks (samples in order; it sees 32 old samples or more, and does not judge the first 512 after a
  tune), and a transmitter's bursts begin on a beat whose rate is the same, within 15 ppm, with few and with many tunes a
  second (numbers right; 0.1 us a tune is 12 ppm at 125 tunes a second). `--selftest`: made-up recordings, whole and with
  each fault.
- What the tool's "0 wrong" and "lost elsewhere" do not show: they go by the numbers the chip gives its packets and by a
  counter the program writes over the samples, so old samples in a packet pass both. The recorder's place at the end of
  each stretch, and steps 7 and 7b, are what says that the samples are the right ones.
- Step 3 again: 1228 of 1250 done, 17 left out (1 the first time), the hole 642 us on average and 1325 at most, the recorder's
  end 162. The 17 are commands that did not come whole (the chip's count; no error of a tune). They are not tunes refused for
  a frame: each of those leaves some 32000 samples lost elsewhere, and there were none. Nor too many at a time: five wait, six
  fit. A command comes apart when the chip does not look for longer than two digits are apart (0.33 to 0.5 ms), and by a new
  start it does not look while it waits for the MAC: for a Wi-Fi frame that has 0.2 to 0.85 ms left when a tune is due, with a
  command on its way, which is most of the time. So it is frames, and they cost a command through its digits. That run had
  the longer waits (a tune 642 us late at worst, 254 the first time); how many tunes waited the program does not count, so
  this is a reading and not a count. In place the program goes on looking while the MAC is in a frame (emulator: nothing
  refused), so the same air should cost nothing at those tunes. The ones done by a new start among them (1 in 257 by
  default, more where tunes wait for frames) wait as before, and can lose a command or be refused as before (the second
  reader: 1 of 14 in a run with frames).

**That build on the board** (fb48e5b, the same day; `tools/hop-test.sh` 0 to 7b, none hung):

- The fixed number: **`still` is -138** (the recorder stands still 11.5 samples, 0.58 us, less than the program times), found
  at 2520 and 2560 MHz from 30 stretches of 16 tunes; it is the default now. With it, 32 such stretches: the count's error
  at their ends 12 samples rms (5 of the 467 tunes had waited for a frame, also there).
- 1243 tunes at 2520 and 2560 MHz, a new start after every 256: at the ends of six stretches the recorder was 27 to 79
  samples ahead of the count. 7465 tunes at 2400 and 2480 MHz, 46 of them waited for a frame: 32 stretches, 111 behind to 78
  ahead; 2 left out, 1 refused; the hole 171 us on average. All within the 200 (10 us) that the program allows for.
- **The recorder stands still for the whole of the MAC's rest, also while a gain's table is loaded**: with a fixed gain
  (the hole 272 us) 10 tunes ended 3 samples from the count; 621 tunes, three stretches, 16 to 65 behind.
- What is left for a tune differs from one kind of run to another, and the cause is not known: +0.25 samples a tune (2520
  and 2560, 256 to a stretch), -0.05 (2400 and 2480), -0.19 (2420 and 2460, fixed gain), +0.54 (2427 and 2433, 61 tunes,
  a recording), -0.13 and +0.75 (the same with a radio on, 61 and 8 tunes). Within one run the stretches agree (16 to 20
  samples rms), so these are not chance. At 256 tunes to a stretch the largest is 138 samples, 6.9 us of the 10: it holds,
  with less to spare than reckoned. Not separated: the frequency, the gain, how far apart the tunes are, recording or not.
- **By the samples themselves** (`tools/hop-check.py`, written anew for it):
  - Old samples, the fault of the build before: none in a recording with 61 tunes and no radio, none in the two with a
    radio, none in one with no tune at all. The test: 32 or more samples in a row that equal, to the bit, those one round
    of the ring before (less the parts a tune leaves out), ending where a part ends. Put into the recording with no tune
    by hand, 32, 128 and 1000 at the end of five halves: found each time (24 too; at 16 one place by chance). The first
    check, the phase of a steady line, was of no use: the line at 2429.93 MHz was not there, and a stronger one at
    2430.18 with side lines every 45 kHz failed it with no tune at all. That line also makes up to 35
    samples equal one round before by chance, at one distance (29440), ending anywhere: hence "where a part ends".
  - An ExpressLRS radio at 500 Hz, its packets chosen by width and length and timed by their chirps (to 0.5 us), a tune
    every 8 ms against one every 64 ms, 0.5 s each: 54 and 87 packets whole between tunes; within 12 us of one beat 100
    and 97 %; the packets at its densest place 0.44 and 0.49 us rms; the middles of the runs between tunes 0.37 us rms
    (25 runs, -0.9 to +0.6); the beat's rate 2.6 ppm apart, +- 4.5 (0.1 us a tune would be 12); a preamble of 12 and 16
    of 20 symbols on the chirps' grid in 96 and 97 %. The marks were put down before the recording with many tunes was
    looked at. What it would see: the same step at every tune from 0.12 us; steps that go both ways from some 2 us; six
    samples or more missing in a packet; not: fewer than 32 old samples outside a packet.
  - The radio itself sends one packet in four 7.8 us later than the rest, and a few 51 and 99 us later: by their chirps,
    with a whole preamble, and alike in both recordings. Where a packet's level rises says its start to some 10 us only,
    and twice for some: the first check took every rise of every sender, and failed for that.
- **Packets read to their checksum across the tunes** (fpvNOW's reader, which has the chip follow an ExpressLRS 3 transmitter's hops; 30 s a
  run in turns, the same sending for each pair, HDMI output off). Share read of the packets sent, two runs each, `hop_at()` by a new
  start one run:

  | Hz | `hop_now()` | `hop_at()` | `hop_at()` in place |
  |---|---|---|---|
  | 150 | 90.8, 91.1 % | 96.0 % | 98.9, 97.7 % |
  | 250 | 85.6, 86.5 % | 97.3 % | 96.2, 97.9 % |
  | 500 | 80.2, 77.3 % | 80.2 % | 96.3, 94.5 % |

  In place: hole 0.17 ms in the middle, 2 to 10 of 700 to 2400 tunes a run not done, none of some 44000 packet counters out of
  time. But at the ends of the stretches the recorder was up to 124 samples from the count at 150 Hz, 160 at 250 and 210 at 500, mostly
  ahead of it, at the most 45 behind (162 taken off): more than the 200 up to which the parts left out at a tune are surely the right ones. fpvNOW asks
  for `renew` 128 (three runs at 500 Hz: 57 behind to 217 ahead), which is the default since.
- **Where the limits are** (`firmware/hop_test.py`, the program as it ran on the board: two tunes in place, the first sets the
  recorder off the count, the second is looked at; and read from `look()` and `run()`). The numbers of all samples are
  off by as much as the recorder is off, whatever else:

  | the recorder | what the packets about the tune hold | emulator |
  |---|---|---|
  | up to 200 ahead of the count | what they say: 3400 samples (170 us) missing between the two frequencies, 2633 of them the standstill | 0, 150: so |
  | 200 to 456 ahead | the same, or the block after the hole begins with samples of the old frequency (numbered 131 us late), by where in a part of 256 the recorder stopped: from 200 on in the worst place, from 456 on in every one; as many as it is beyond | 201, 300: none (this tune's place gives 304); 456: 152; 600: 296 |
  | up to 256 behind | what they say | 100, 256: so |
  | 256 to 512 behind | the same, or the block before the hole ends with samples of the new frequency (numbered 131 us early), likewise | 300: none (473 here); 500: 27 |
  | more than 512 behind | that, and **old samples**: the end of every half of the ring from then on is what the round before left there, as many as it is beyond 512 | 520: 47 of the new frequency before the hole, 8 old ones at each half's end; 700: 227, and 188 at each (4152 in 45 ms) |

  Nothing is out of order and nothing is there twice until the recorder is 512 behind; before that it is some samples of the
  one frequency on the other's side of the hole, in what is the radio's silence for ExpressLRS. So 200 is where the blocks
  begin to differ from what they say, not where samples go wrong; the line that matters is 512 behind, and everything measured
  lies far from it (57 behind at the most; read at the ends of the stretches only, not at each tune).
- How likely the lines are, by count (not measured): an hour at 500 Hz, 125 tunes a second, each tune +0.4 samples and a
  sample or two either way, one that waited for a frame +20 and up to 62 either way, `renew` 128, 2000 such hours. With the
  waits seen (3.7 % of the tunes): never more than 188 behind; more than 200 ahead at 0.8 % of the tunes (3700 an hour),
  more than 304 at 42 an hour, more than 456 in 1 hour of 500. With three times the waits (11 %): never more than 233
  behind; more than 200 ahead at 3.9 % of the tunes, more than 456 in one hour of three (one tune in two hours). With
  `renew` 256 and the waits seen: more than 456 ahead at 92 tunes an hour, 249 behind at the most. 512 behind was in none.
  The +20 for a wait and the +0.4 for a tune are two readings of the same numbers and are both put in, which is the worse
  case for "ahead" and the better one for "behind". With neither, the spread of the waits alone: 322 behind at the most
  in 2000 hours with the waits seen, 388 with three times as many; 512 in none.
  For `renew` 128 there is a bound too: a wait counts as 16, so 8 of them end a stretch, and 8 x 62 is 496. It rests on no wait being
  off by more than 62 (57 was the worst of 320 more in the emulator): with looks half as often, 124, it would be passed. With
  256 the bound does not hold: a second count, 40 hours, 11 % waiting and neither +20 nor +0.4, came to 484 behind.
- With the recorder ahead, the first samples after the hole are from less than the usual 10 us after the tune. Whether the synthesizer
  has settled by then was not measured.
- The mend, should more room be needed: to look at the MAC's state every quarter part (1.3 us) while a tune waits for a
  frame, where the program now looks every 6.2 us: some 8 lines in the packing loop, a wait then timed to 15 samples where it
  is 62, and a new round on the board. Not done: it wins no packet today.
- **The line at 2450.183 MHz is the board's own HDMI output**: 33 x 74.25 MHz, the pixel clock of 1280x720 at 60 Hz, with side lines at
  the line rate, 45 kHz. 45 dB over the floor; 1 to 2 dB with the output off or the cable out. At 1920x1080 and 100 Hz none was seen.

Left out: packets of one half of the ring (64 parts, 33 blocks; built at first and taken out again: a sample would be with the
program after 1.0 ms on average where it is 1.85, for 1221 packets a second where 646 are; nothing needs it yet, and it was a
second length in the driver's receive path). A tune lighter than the firmware's (above). The MAC held at rest for a whole stream, which would take the Wi-Fi
frames out of it: whether the receiver records then is not known. What the ring held, packed before a new start. `in_place`
at 5 GHz and at 40 MS/s. A tune's start finer than 256 samples. An answer for each digit.
