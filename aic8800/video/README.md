# Analog video from the AIC8800D80

**Made, not yet run on the chip.** The built-in Wi-Fi chip of a Radxa Zero 3W as an analog FPV video transmitter: PAL in colour, FM, from any pictures that ffmpeg can give. A use for it: a ground station or camera with digital
video shows its picture on anybody's analog 5.8 GHz goggles, with no other part than the chip that is on the board. Experimental; which rules apply to sending is for you to know.

```sh
CXX_BOARD=aarch64-linux-gnu-g++ ./build.sh          # build/video.bin and build/vtx go to the board, into one folder; the driver of ../driver too
ffmpeg -re -i clip.mp4 -vf "scale=720:576,setsar=1,fps=25" -pix_fmt rgb0 -f rawvideo - | ./vtx 5805 --seconds 2                # inside the chip only
ffmpeg ... | ./vtx 5805 --seconds 2 --output 1                                                                               # ON THE AIR
./vtx 5805 --bars --seconds 1 --tap tap.cs16        # colour bars; what the recorder heard inside the chip, 0.4 ms of it
```

## How

- **FM is what this chip does best:** one register sets the transmitter's frequency (../TX.md), so a point of the picture is one write, 2 bytes from the host, and the amplitude never changes. 13.3 M points/s carry the whole of PAL with its colour at 4.43 MHz.
- **A packet is a line:** `pal.h` makes each picture line's 764 frequencies, the colour burst and the picture, with the line's number. 22 MB/s over SDIO, which took 48.
- **The chip makes the sync** (`video.c`), and takes the host's packets in meanwhile, for 4.7 us of each line the frequency stands still. So a line that is late or lost is black, and the picture stands.
- **About 125 lines wait in the chip, 8 ms.** That, and a picture's own 40 ms, is the delay that this part adds.
- **It ends by itself, the output stage off:** after the time asked for, 10 s at most; when the host's lines stay away for 100 ms; when a message comes. Gain steps over 4 and amplitudes over 0x200 are refused. If the chip itself hung, the carrier would stay until its power goes.
- `AICSDR_FEED` in the driver brings the packets. At the end the chip keeps its buffers until the host has given up, so that no line reaches the firmware, which would take it for a Wi-Fi packet.

## Checked so far, all of it without the chip

- `video_test.py`, the chip's program in an emulator: a frame and a half against what PAL says, lines lost, a host that is late, one that stops, one that goes on after the end, every buffer given back, every register put back. It fails for each of eight faults put in on purpose.
- The whole way: 13 frames from `vtx --dump` through `video.c` in the emulator, its register writes through a model of the FM, into fpvNOW's decoder, which real transmitters are watched with: PAL, colour, 98 % of the lines locked, each of eight colour bars within 8 of 255.
- The same with the lines' start 25 ns uneven (rms): the picture stands, the colours come out up to 35 % too strong. With every twentieth line lost: it stands.
- `vtx` takes 8 % of one core of a desktop PC (Ryzen 5 7640HS).

## To be seen on the board

- How long a point lasts (`vtx` tries the delays and takes the one next to 18 cycles), and how evenly the lines begin: the clock is slow to read.
- Whether the Radxa keeps up, above all with a decoder beside it.
- That the driver builds is known, not that `AICSDR_FEED` works. A test call like it brought 48 MB/s without a fault.
- The picture on real goggles, and for longer than 2 ms on the air at all.
