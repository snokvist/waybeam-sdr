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
- **Switch:** Wi-Fi and back 10 times of 10, some 10 s a round. udev loads the installed driver as the chip appears: a blacklist in
  /run, and `udevadm control --reload`, or it is not seen in time.
- **What is heard:** a 9 MHz wide digital signal at 5300 MHz, and one at 5760 MHz seen from three centres at its right place, with no
  mirror image: I, Q and their order are right. The noise falls by about 14 dB from the middle to 23 MHz off.

Not tried: a picture, weak signals, gain by hand, tuning between the Wi-Fi channels (5658 MHz: refused by the driver), long runs.
