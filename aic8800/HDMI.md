# HDMI interference on the Radxa Zero 3W: 2.4 and 5 GHz

Measured 2027-01-01, with the receiver of this directory ([README.md](README.md)).

The Radxa's HDMI output puts narrow lines on the air at whole multiples of the screen mode's pixel clock, in both the 2.4 and the 5 GHz band. 1080p at 60 or 100 Hz puts none in the ExpressLRS band; 720p puts a strong one at 2450.2 MHz.

## What to use

- **ExpressLRS at 2.4 GHz:** use 1080p at 50, 60 or 100 Hz. Avoid 720p (2450.2), 1280x800 (2413.9), 1080p at 75 Hz (2442.9) and 1024x768 (2404.9 and 2469.9).
- **Analog R6 (5843):** clean in every measured mode except 1024x768, whose line at 5849.8 is a weak one.
- **Digital on Wi-Fi channel 149 (5745):** only 1280x800 puts a line in it, at 5750.8.
- **Analog A5, B4 and F4:** avoid them with 1080p at 60 Hz. Its line at 5791.3 is the strongest one on a common video channel.
- **Analog E4 and E8:** best avoided altogether. The Radxa puts lines at 5642.8 and 5939.8 even with HDMI off.

1440x900 at 60 Hz was the cleanest mode measured: none of its own lines stood more than 11 dB over the floor. The board's own lines, further down, remain.

## Measured points

Each entry is the frequency in MHz, with the line's height over the noise floor in dB in brackets. About 40 dB here means that the line alone is as strong as all the noise in a 20 MHz channel. The two columns with channels name what lies within 9 MHz (analog) or 10 MHz (Wi-Fi) of a line; weaker lines than 12 dB are left out. The table has only the multiples of each mode's own clock; the board's own lines, further down, come on top.

| Screen mode | Pixel clock, MHz | 2.4 GHz lines | 5 GHz lines | Analog channels hit | Wi-Fi channels hit |
| --- | --- | --- | --- | --- | --- |
| 1920x1080, 100 Hz | 297.0 | none | 5345.9 (38), 5642.8 (47), 5939.8 (45) | E4, E8 | 128 |
| 1920x1080, 60 Hz | 148.5 | none | 5197.4 (41), 5345.9 (27), 5494.4 (42), 5642.8 (39), 5791.3 (44), 5939.8 (36) | A5, B4, F4, E4, E8 | 40, 100, 128, 157 |
| 1920x1080, 75 Hz | 174.5 | 2442.9 (43) | 5234.9 (32), 5409.4 (38), 5583.9 (31), 5758.3 (30), 5932.8 (22) | A6, B2, F2, E7, L7 | 6 to 9; 48, 116, 153 |
| 1280x720, 60 Hz | 74.25 | 2450.2 (49) | 5197.4 (25), 5271.6 (28), 5345.9 (21), 5420.1 (35), 5568.6 (34), 5642.8 (26), 5717.1 (27), 5791.3 (30), 5865.6 (38), 5939.8 (35) | A1, A5, A8, B4, B8, F4, F7, E4, E8 | 7 to 10; 40, 56, 112, 128, 144, 157, 173 |
| 1280x800, 60 Hz | 71.0 | 2413.9 (41) | 5182.9 (35), 5253.9 (26), 5324.9 (27), 5395.9 (19), 5466.9 (27), 5537.9 (27), 5608.9 (32), 5679.8 (20), 5750.8 (32), 5821.8 (23), 5892.8 (27) | A3, A7, B2, B6, F5, E2, E5, L2, L4 | 1 to 3; 36, 52, 64, 108, 120, 136, 149, 165, 177 |
| 1280x1024, 60 Hz | 108.0 | none | 5399.9 (36), 5939.8 (42) | L2, E8 | none |
| 1440x900, 60 Hz | 88.75 | none | none over 11 dB; 5946.1 not measured | none | none |
| 1024x768, 60 Hz | 65.0 | 2404.9 (42), 2469.9 (36) | 5199.9 (23), 5264.9 (23), 5329.9 (18), 5394.9 (28), 5459.9 (15), 5524.9 (24), 5589.9 (23), 5654.8 (30), 5719.8 (27), 5784.8 (30), 5849.8 (19), 5914.8 (25) | A2, A5, A8, B4, B7, F3, R1, R6, R8, L2, L7 | 1, 11 to 13; 40, 52, 64, 104, 116, 132, 144, 157, 169 |

## By analog channel

These channels had no line over 12 dB within 9 MHz in any measured mode: A4, B1, B3, B5, E1, E3, E6, F1, F8, R2, R3, R4, R5, R7, L1, L3, L6 and L8. The others, with the modes that hit them:

| Channel | MHz | Hit by, with the line in MHz and its height in dB |
| --- | --- | --- |
| A1, B8, F7 | 5865, 5866, 5860 | 720p 60 Hz: 5865.6 (38) |
| A2, B7, R6 | 5845, 5847, 5843 | 1024x768: 5849.8 (19) |
| A3, B6, F5 | 5825, 5828, 5820 | 1280x800: 5821.8 (23) |
| A5, B4 | 5785, 5790 | 1080p 60 Hz: 5791.3 (44); 720p: 5791.3 (30); 1024x768: 5784.8 (30) |
| F4 | 5800 | 1080p 60 Hz: 5791.3 (44); 720p: 5791.3 (30) |
| F3 | 5780 | 1024x768: 5784.8 (30) |
| A6, F2 | 5765, 5760 | 1080p 75 Hz: 5758.3 (30) |
| A7 | 5745 | 1280x800: 5750.8 (32) |
| B2 | 5752 | 1280x800: 5750.8 (32); 1080p 75 Hz: 5758.3 (30) |
| A8 | 5725 | 720p: 5717.1 (27); 1024x768: 5719.8 (27) |
| E2 | 5685 | 1280x800: 5679.8 (20) |
| E4 | 5645 | 1080p 100 Hz: 5642.8 (47); 1080p 60 Hz: 5642.8 (39); 720p: 5642.8 (26); also with HDMI off |
| E5 | 5885 | 1280x800: 5892.8 (27) |
| E7 | 5925 | 1080p 75 Hz: 5932.8 (22) |
| E8 | 5945 | 5939.8 in 1080p 100 Hz (45), 1280x1024 (42), 1080p 60 Hz (36), 720p (35); also with HDMI off |
| R1 | 5658 | 1024x768: 5654.8 (30) |
| R8 | 5917 | 1024x768: 5914.8 (25) |
| L2 | 5399 | 1280x1024: 5399.9 (36); 1024x768: 5394.9 (28); 1280x800: 5395.9 (19) |
| L4 | 5473 | 1280x800: 5466.9 (27) |
| L7 | 5584 | 1080p 75 Hz: 5583.9 (31); 1024x768: 5589.9 (23) |

The board's own lines come on top of these:

- **A3, B6 and F6:** 5831.8 (33 to 35) at 720p, 1280x800 and 1024x768, and with HDMI off.
- **L5:** 5507.9 (24 to 25) at 720p, 1280x800 and 1024x768, and 20 with HDMI off.
- **E4 and E8:** 5642.8 and 5939.8 (26 to 47) in every mode, and with HDMI off.
- **A5, B4 and F4:** 5791.3 (15 to 17) in most other modes, and with HDMI off.

## Other resolutions, calculated

These modes were not measured. The points are the multiples of each mode's standard pixel clock; how strong they are is open. Modes that share a clock share their points, so the rows with 74.25, 148.5, 297 and 108 MHz have measured counterparts above.

| Mode | Pixel clock, MHz | 2.4 GHz points | Points between 5640 and 5950 MHz |
| --- | --- | --- | --- |
| 1080p 24, 25, 30 Hz; 720p 50 Hz; 1080i | 74.25 | 2450.2 | 5643, 5717, 5792, 5866, 5940 |
| 1080p 50 Hz; 720p 100, 120 Hz | 148.5 | none | 5643, 5792, 5940 |
| 1080p 120 Hz; 4K 24, 25, 30 Hz | 297.0 | none | 5643, 5940 |
| 4K 50, 60 Hz | 594.0 | none | 5940 |
| 1440p 60 Hz, reduced blanking | 241.5 | 2415.0 | 5796 |
| 1920x1200 60 Hz, reduced blanking | 154.0 | 2464.0 | 5698, 5852 |
| 1600x900 60 Hz | 108.0 | none | 5724, 5832, 5940 |
| 1366x768 60 Hz | 85.5 | 2479.5 | 5643, 5729, 5814, 5900 |
| 480p 60 Hz, 576p 50 Hz | 27.0 | 2403, 2430, 2457 | every 27 MHz from 5643 |
| 640x480 60 Hz | 25.175 | 2416.8, 2442.0, 2467.2 | every 25.2 MHz from 5664 |

For any other mode, multiply its exact pixel clock by whole numbers. Small panels such as 800x480 and 1024x600 use clocks that differ from model to model, so read the clock from the board: `cat /sys/kernel/debug/dw-hdmi/status` shows it as "Pixel Clk".

## Lines that stay with HDMI off

Some lines remain when the HDMI output is switched off. They carry the same clock error as the HDMI lines, so they most likely come from the board's own clocks.

| Line, MHz | Height with HDMI off, dB | Near |
| --- | --- | --- |
| 5642.8 | 35 | E4, Wi-Fi 128 |
| 5939.8 | 35 | E8 |
| 5831.8 | 32 | A3, B6, F6, Wi-Fi 165; 11 MHz below R6 |
| 5183.9 | 18 to 33 | Wi-Fi 36 |
| 5197.4 | 20 | Wi-Fi 40 |
| 5507.9 | 20 | L5, Wi-Fi 100 |
| 5345.9, 5494.4, 5791.3 | 13 to 17 | Wi-Fi 100 and 157; A5, B4, F4 |

The lines at 5831.8 and 5507.9 were there with HDMI off, at 720p, 1280x800 and 1024x768. They were gone at 1080p (60, 75 and 100 Hz), 1280x1024 and 1440x900.

## How it was measured

The Radxa's built-in AIC8800D80 Wi-Fi chip worked as the receiver, at a fixed gain, and nothing was transmitted. Each screen mode showed a black picture while 2400 to 2484 and 5150 to 5960 MHz were recorded in 49 steps of 0.05 s. The same sweep with the output off, before and after, served as the comparison.

**Proof that it is HDMI:** at 720p the line at 2450.2 MHz stood about 45 dB over the floor. With the cable pulled it fell to about 2 dB, and it came back when the cable was plugged in again. The driver switches the output off when the cable is out, so this does not show whether the board or the cable radiates it.

**What this does not show:**

- One board, one screen, one cable and one place. The frequencies hold for any device with the same pixel clock; the heights do not.
- The receiver sits next to the HDMI output. A receiver further away will see much less.
- Each mode was measured once, with a black picture. A moving picture can look different.
- No effect on real video was tested. Near the limit of the signal, ExpressLRS was harder to find at 720p; with a stronger signal it was received at 720p as well.
