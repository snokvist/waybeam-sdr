# AIC8800D80: findings

One Radxa Zero 3W (in an Eachine ground), 2026-12-31: chip rev 7, SDIO at 148.5 MHz x 4 bits, kernel 6.1.84 (Radxa's), the driver of
radxa-pkg/aic8800 dd2afa18bc with the patch. Default clock governors.

- **Sample rate = carrier / 250** (`wsdr_aic8800 rate`: the recorder's place after 8 lengths of time): 22.64000 MS/s at 5660 MHz,
  22.98000 at 5745, 45.28000 with `--half`. No other rate from another source (`f00010`, `f10010`) or bandwidth word (0, 1, 2,
  10000002, 20000000). AVATAR-SBC-VRX has 20 MS/s on this chip over USB, with another firmware: why is not known.
- **Source `f10010` is over full scale**: 99.9 % of the 4-bit values at the ends. `f00010`: -7 to -10 dBFS, under 1 % clipped.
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
  takes no length of 0x8000 or more; 61 blocks would fit, not tried). Reading a packet that the chip said it had, without asking
  first: one read failed at a stop, the chip hung, and the kernel fell over. A read that fails must never happen.
- **A chip that hangs took the kernel with it, through the vendor's driver**: after "cmd timed-out" its `cmd_mgr_queue()` unlocks
  a lock it does not hold ("BUG: spinlock already unlocked", then "scheduling while atomic", once an oops). The patch mends that
  line: the next command fails with EPIPE, and `sdr-up.sh` brings the chip back. Seen twice before the fix; not provoked again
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
  worst** (330 in a `test`). The program is 3396 bytes, where it was 4036 of 4096.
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

Not tried: the gain; a tune while the host fetches packets (the driver keeps the bus for 2 ms after it asks: with that gone and
the chip waiting for the MAC while it goes on streaming, a hop would be faster and never refused).
