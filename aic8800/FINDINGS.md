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
  which had happened: a packet carries its stream's number now.
- **A stop takes about 20 ms, 0.6 s before.** The driver sends the chip one message past the commands' queue (a "write memory", which
  this firmware answers and does not do on SDIO: its handler at 0x15276c); the program sees bit 0x100 of the SDIO part's status
  (0x4024001c) and ends, and the firmware takes the message after. Which bit: by sending one and looking; 0x400, which the
  handler's code suggested first, is not it. The chip sent for 3.02 s in a `test` of 3 s (3.31 s before), `test 5660 1.6` ten times
  took 19.2 s, all whole. Nobody reading for 0.2 s still ends the program, and the driver falls back to that if packets go on
  100 ms after it asked (seen to work, with the wrong bit).
- **90 s** (`test 5660 90`): 88434 packets, 0 lost.
- **Watchdogs: nothing to feed** (AVATAR-SBC-VRX had to feed two on the USB build). Read from the firmware: it has one timer
  module, for 0x40103000 here (the word at 0x1822d0 is 1; else 0x40104000), started at 0x134a98 with 16 s from the settings at
  0x16fb48. The main loop (0x1368a0) stops it for good unless byte 3 of those settings is set (0x134b24 clears bit 1 of its control
  word; the same call pauses it before every sleep) and feeds it only then; it sets that byte only for interface type 2 (byte
  0x16fb94). Read from the chip while it was Wi-Fi: byte 3 is 0 and the type 1; 0x40103000: load and value 0x80000, standing
  still, control 1. **0x40104000 does count down**, 32768 a second from about 1220 s at power-on, control 2, which nothing in the
  firmware touches; the reset switches of both (0x4050014c, set by the firmware only if byte 6 of the settings is 1) read 0, and
  its interrupt is not enabled. So it runs out 20 minutes after every power-on in normal Wi-Fi use too, and it counts on during a
  stream (seen over the 90 s). Not tried: a stream over that moment.
- **Switch:** Wi-Fi and back 10 times of 10, some 10 s a round. udev loads the installed driver as the chip appears: a blacklist in
  /run, and `udevadm control --reload`, or it is not seen in time.
- **What is heard:** a 9 MHz wide digital signal at 5300 MHz, and one at 5760 MHz seen from three centres at its right place, with no
  mirror image: I, Q and their order are right. The noise falls by about 14 dB from the middle to 23 MHz off.

Not tried: a picture, weak signals, gain by hand, long runs.

## Tuning past the driver's channel list (2026-12-31, not finished: two of four ways brought the chip or the board down)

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

Written from that, built, UNTESTED (no board at the time): `tune()` in `stream.c` makes the MAC idle by the same register, calls
`phy_set_channel`, puts the state back; only within the part of the band the firmware is in (`iw` goes to a listed channel of that
part first), so no tables change. `Aic8800Rx` uses it for every frequency that is not a listed channel, and `hop_now()` in a running
stream: the host writes the SDIO function's register 2 ("interrupt to device"), whose bits the firmware reads at `0x40240120` (its
handler at `0x134054`, status bit 13); five bytes of three bits and one that says "tune". Whether that register keeps bits 0, 2, 3
and 4 between the write and the read is not known: the driver writes 0x11, 0x02 and 0x08 there. A packet's header says its MHz.
A message would be the wider way (a word of chip memory each), and messages do arrive while the program runs (status bit 0x400, the
buffer's place at `0x40240188`); but taking one away from the firmware needs its receive queue handed back by hand (`0x40240148`,
`0x40240160`, a free list at `0x40240150`), which I could not make sure of by reading. So a message stays "the stream ends".

Not tried: any of this; the gain.
