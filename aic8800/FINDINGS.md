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
  stream (seen over the 90 s). Not tried: a stream over that moment.
- **Switch:** Wi-Fi and back 10 times of 10, some 10 s a round. udev loads the installed driver as the chip appears: a blacklist in
  /run, and `udevadm control --reload`, or it is not seen in time.
- **What is heard:** a 9 MHz wide digital signal at 5300 MHz, and one at 5760 MHz seen from three centres at its right place, with no
  mirror image: I, Q and their order are right. The noise falls by about 14 dB from the middle to 23 MHz off.

Not tried: a picture, weak signals, gain by hand, tuning between the Wi-Fi channels (5658 MHz: refused by the driver), long runs.
