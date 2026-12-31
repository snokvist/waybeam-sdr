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
- **Watchdog: none runs, read from the firmware** (not yet confirmed by reading the chip's registers; AVATAR-SBC-VRX had to feed
  two on the USB build). There is one timer, at 0x40104000 (or 0x40103000 if the word at 0x1822d0 is set), started at 0x134a98 with
  16 s from the settings at 0x16fb48. The main loop (0x1368a0) then stops it for good unless byte 3 of those settings is set
  (0x134b24 clears bit 1 of its control word; the same call pauses it before every sleep), and feeds it only if that byte is
  set. The file has 0 there, and the loop sets it only for interface type 2 (byte 0x16fb94; the file has 1, SDIO). Its interrupt
  (0x134c38) would end in the fault handler, so a firmware in which it ran unfed could not work as Wi-Fi either. Streams of 20 s
  have run.
- **Switch:** Wi-Fi and back 10 times of 10, some 10 s a round. udev loads the installed driver as the chip appears: a blacklist in
  /run, and `udevadm control --reload`, or it is not seen in time.
- **What is heard:** a 9 MHz wide digital signal at 5300 MHz, and one at 5760 MHz seen from three centres at its right place, with no
  mirror image: I, Q and their order are right. The noise falls by about 14 dB from the middle to 23 MHz off.

Not tried: a picture, weak signals, gain by hand, tuning between the Wi-Fi channels (5658 MHz: refused by the driver), long runs.
