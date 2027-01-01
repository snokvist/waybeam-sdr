# Analog video from the AIC8800D80

**It works on the air, for the up to 1 s at a time that was tried** (2027-01-01, one board). The built-in Wi-Fi chip of a Radxa Zero 3W as an analog FPV video transmitter: PAL in colour, FM, from any pictures that ffmpeg can give. A use for it: a ground station or camera with digital
video shows its picture on anybody's analog 5.8 GHz goggles, with no other part than the chip that is on the board. Experimental; which rules apply to sending is for you to know.

```sh
CXX_BOARD=aarch64-linux-gnu-g++ ./build.sh          # build/video.bin and build/vtx go to the board, into one folder; the driver of ../driver too
ffmpeg -re -i clip.mp4 -vf "scale=720:576,setsar=1,fps=25" -pix_fmt rgb0 -f rawvideo - | ./vtx 5805 --offset 4 --seconds 2     # inside the chip only
ffmpeg ... | ./vtx 5805 --seconds 2 --output 1                                                                               # ON THE AIR
./vtx 5805 --bars --seconds 1 --tap tap.cs16        # colour bars; what the recorder heard inside the chip, 0.4 ms of it
```

## How

- **FM is what this chip does best:** one register sets the transmitter's frequency (../TX.md), so a point of the picture is one write, 2 bytes from the host, and the amplitude never changes. 13.3 M points/s carry the whole of PAL with its colour at 4.43 MHz.
- **A packet is a line:** `pal.h` makes each picture line's 764 frequencies, the colour burst and the picture, with the line's number. 22 MB/s over SDIO, which took 48.
- **The chip makes the sync** (`video.c`), and takes the host's packets in meanwhile, since for 4.7 us of each line the frequency stands still. So a line that is late or lost is black, and the picture stands.
- **About 125 lines wait in the chip, 8 ms.** That, and a picture's own 40 ms, is the delay that this part adds.
- **It ends by itself, the output stage off:** after the time asked for, 10 s at most; when the host's lines stay away for 100 ms; when a message comes. Gain steps over 4 and amplitudes over 0x200 are refused. If the chip itself hung, the carrier would stay until its power goes.
- `AICSDR_FEED` in the driver brings the packets. At the end the chip keeps its buffers until the host has given up, so that no line reaches the firmware, which would take it for a Wi-Fi packet.

## Measured (2027-01-01, one Radxa Zero 3W, 5805 MHz, gain step 1, amplitude 0x100, an RTL8812BU as the receiver, fpvNOW's decoder)

- **On the air, colour bars for 0.2 to 1 s:** PAL is found at once, all bars in their colours (within some 25 of 255), 82 to 83 % of the lines in sync by the decoder's count, which begins before the picture does. No line missing, late or uneven.
- **Coloured speckles** where the signal changes fast: about one in 250 large changes makes the transmitter's phase jump by a quarter or a half of a turn. It is there inside the chip already, and with the even rhythm of `tone.c` as well: as if the transmitter read the
  register while it changes. Changes under 0.6 MHz (128 units) do it 3 to 10 times less. So **black and white (`--mono`) is nearly free of them**, and strong colours are not. Not solved.
- **`--offset 4`** (the picture 4 MHz over the chip's frequency, in the same 20 MHz) makes the greys cleaner: then no value changes its sign.
- **A video as it comes:** `ffmpeg -re -i clip.mp4 -r 25 -f rawvideo - | ./vtx 5805 --yuv 1280x720`, H.264 720p50 decoded by the Radxa's processor, output stage off, 5 s: 78125 lines, none missing, 25 pictures a second. ffmpeg and `vtx` take about 1.2 of the four cores each. (The board's ffmpeg has no scaler: `vtx` does it.)
- SysTick, which the firmware leaves off, is the clock: a line begins within 0.2 us of its time, a point is at most 13 cycles late (the SDIO part writes into the same memory meanwhile). Counted delays, tried first, made every fourth line up to 2.4 us too long.
- When the host was too slow (an earlier `vtx`) the chip ended the run by itself after 100 ms, as meant.

## Checked without the chip

- `video_test.py`, the chip's program in an emulator: a frame and a half against what PAL says, the sender's own packets bit by bit, lines lost, a host that is late, one that stops, one that goes on after the end, every buffer given back, every register put back. An earlier form failed for each of eight faults put in on purpose.
- The bit by bit is there for a reason: the first picture on the air was dark and grey, since the points of negative frequencies had two bits set above their 14, which weaken the transmitter, and the test had looked at the 14 alone.

## Open

- The speckles. Real goggles. More than 1 s on the air. NTSC. Sound.
