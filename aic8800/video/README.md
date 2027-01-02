# Analog video from the AIC8800D80

**It works on the air, for the up to 10 s at a time that it allows** (2027-01-01, one board). The built-in Wi-Fi chip of a Radxa Zero 3W as an analog FPV video transmitter: PAL in colour, FM, from any pictures that ffmpeg can give. A use for it: a ground station or camera with digital
video shows its picture on anybody's analog 5.8 GHz goggles, with no other part than the chip that is on the board. Experimental; which rules apply to sending is for you to know.

```sh
CXX_BOARD=aarch64-linux-gnu-g++ ./build.sh          # build/video.bin and build/vtx go to the board, into one folder; the driver of ../driver too
ffmpeg -re -i clip.mp4 -vf "scale=720:576,setsar=1,fps=25" -pix_fmt rgb0 -f rawvideo - | ./vtx 5805 --offset 4 --seconds 2     # inside the chip only
ffmpeg ... | ./vtx 5805 --seconds 2 --output 1                                                                               # ON THE AIR
./vtx 5805 --bars --seconds 1 --tap tap.cs16        # colour bars; what the recorder heard inside the chip, 0.4 ms of it
```

**The processor at full speed first**, or the picture may begin with up to some 100 black lines: under the governor `ondemand` the Radxa clocks up too late and the sender ran dry, 160 to 200 lines in, at 20 of 35 starts; under `performance` at 0 of 8. fpvNOW sets it while it
runs, and so will images built after 2027-01-02. By hand, until the next restart: `echo performance > /sys/devices/system/cpu/cpufreq/policy0/scaling_governor`.

## How

- **FM is what this chip does best:** one register sets the transmitter's frequency (../TX.md), so a point of the picture is one write, 2 bytes from the host, and the amplitude never changes. 12.3 M points/s carry PAL with its colour at 4.43 MHz.
- **A packet is a line:** `pal.h` makes each picture line's 704 frequencies, the colour burst and the picture, with the line's number. 22 MB/s over SDIO, which took 48.
- **Every write is on its cycle** (`../tx/place.h`; why: ../TX.md, "The jumps of the phase"). Seven points last 18 cycles and the eighth 30, in which the program reads the next eight and the time. Eight that the SDIO part holds up for too long are late by a multiple of 3 cycles, which keeps them on a good place. `uneven.py` makes the filter with which the sender allows for the uneven points.
- **The chip makes the sync** (`video.c`), and takes the host's packets in meanwhile, since for 4.7 us of each line the frequency stands still. So a line that is late or lost is black, and the picture stands.
- **About 125 lines wait in the chip, 8 ms.** That, and a picture's own 40 ms, is the delay that this part adds.
- **It ends by itself, the output stage off:** after the time asked for, 10 s at most; when the host's lines stay away for 100 ms; when a message comes. Gain steps over 4 and amplitudes over 0x200 are refused. If the chip itself hung, the carrier would stay until its power goes.
- `AICSDR_FEED` in the driver brings the packets. At the end the chip keeps its buffers until the host has given up, so that no line reaches the firmware, which would take it for a Wi-Fi packet.

## Measured (2027-01-01, one Radxa Zero 3W, 5805 MHz, gain step 1, amplitude 0x100, an RTL8812BU as the receiver)

- **Live in fpvNOW, H.264 720p50 decoded by the Radxa and sent as it came:** ten runs of 10 s, 97 to 98 % of the lines locked, nine in colour and one in black and white. No line missing in nine of them, 7 of 144000 in the first. ffmpeg and `vtx` took about 1.2 of the four cores each, before the filter of `uneven.py`.
- **The white and coloured dots of the first version are gone** but for a few. Inside the chip, colour bars, 0.4 ms each: 71 and 37 jumps of the phase before, 0 and 2 since every write has its place.
- **The cause of those few is found and mended, inside the chip** (../TX.md, "The jumps of the phase"): in six recordings of a film 8 jumps before and none after. On the air too: 56 a picture before, 0.5 in the test pattern and 0.3 in a photo now.
- A sync begins within a cycle of its time. The points were at most 9 cycles late at a line's end (the SDIO part writes into the same memory meanwhile); up to 6 cycles are made up in each eight points. If eight were ever more than 23 late, the rest of their line would stay 32 late, 1.4 points; some 10 is the most that was seen. A line's first point is in time in every line since nothing is worked out between the sync and it; before, it was 50 to 58 cycles late,
  which made the colour weak in every second picture (../TX.md, "The jumps of the phase"). Measured inside the chip and on the air: the colour is even from picture to picture, and the dots at the left edge are gone.
- **`--offset 4`** (the picture 4 MHz over the chip's frequency, in the same 20 MHz) makes the greys cleaner: then no value changes its sign.
- When the host was too slow (an earlier `vtx`) the chip ended the run by itself after 100 ms, as meant.
- **The filter of `uneven.py` brought the red back on the air** (five runs of 10 s, no line missing). Without it the picture on the air had blurred colour edges and a red that was too weak; a model of the transmitter with fpvNOW's decoder shows the false red too, and not with the filter. Full colours keep a faint pattern there.

## Checked without the chip

- `video_test.py`, the chip's program in an emulator that counts the cycles of its points as they were measured: a frame and a half against what PAL says, every write on one place of the transmitter's clock wherever that clock is, the sender's own packets bit by bit, lines lost, a host that is late, one that stops, one that goes on after the end, every buffer given back, every register put back. The reads are held up at random, as the SDIO part does, and a jump costs what it was measured to cost: with that it fails for the form before this one. An earlier form of it failed for each of eleven faults put in on purpose.
- The bit by bit is there for a reason: the first picture on the air was dark and grey, since the points of negative frequencies had two bits set above their 14, which weaken the transmitter, and the test had looked at the 14 alone.

## Open

- Small coloured specks in full colours, which are no jumps of the phase. They come in a rhythm of 19.8 lines on the air, and the host's packets in bursts of 20: so most likely the points that are late by 3 to 9 cycles, 20 to 60 degrees of the colour's carrier, while packets come in (../TX.md, "The jumps of the phase"). A long gap of 39 cycles, with three of 15, would make up for 15; by `uneven.py`'s own figures the picture would fit worse everywhere, -21 dB for -26. Not tried.
- One of some 40 runs got none of the host's lines at the start and ended by itself, with nothing sent. Likely `vtx` was ahead of its own call to the chip, which the driver took for the end: that is mended, but whether it was this is not known.
- Real goggles. NTSC. Sound.
