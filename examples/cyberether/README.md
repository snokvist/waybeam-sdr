# CyberEther demos

Two flowgraphs for [CyberEther](https://cyberether.org) 2.1.0 with this repo's SoapySDR driver. Both only receive.

| | Needs | Shows |
|---|---|---|
| `run.sh wifi` | RTL8812BU on USB 3 | 40 MHz of 5 GHz at 40 MS/s: spectrum, waterfall, a 3D view, and **two Wi-Fi channels decoded at once** (36 and 40): network names, airtime, the packets' symbols |
| `run.sh elrs` | MT7922 (PCIe) | the whole of 2.4 GHz at 80 MS/s: spectrum, a **map of the hops** on ExpressLRS's 80 channels, and each **ExpressLRS radio** heard: packet rate, level, sticks, armed or not |

## Start

```sh
# besides what the main README's build needs; NumPy for CyberEther's Python blocks (it uses the system's Python); fftw3 for the ExpressLRS demo only
sudo apt install libsoapysdr-dev python3-numpy libfftw3-dev
git submodule update --init external/devourer
cmake -S . -B build-soapy -DWSDR_SOAPY=ON && cmake --build build-soapy -j --target wsdrSupport elrs_view
export CYBERETHER=$PWD/CyberEther-linux-x64.AppImage   # where to get it: docs/cyberether.md
examples/cyberether/run.sh wifi
```

Without fftw3 there is no target `elrs_view`; the Wi-Fi demo needs only `wsdrSupport`.

The MT7922 has to leave Wi-Fi first; Wi-Fi and Bluetooth are off until it is given back:

```sh
nmcli device disconnect wlp2s0                         # your card's name
sudo mediatek/tools/vfio.sh up                         # says which /dev/vfio/N it is
sudo chown $USER /dev/vfio/N
examples/cyberether/run.sh elrs                        # (sudo inside: more locked memory, for this process only)
sudo mediatek/tools/vfio.sh down && nmcli device connect wlp2s0
```

Or with the kernel module: `mediatek/tools/sdr-up.sh` and `sdr-down.sh` (not tried with this demo).

## ExpressLRS

- **Read:** the LoRa rates, 50, 100, 150, 250, 333 and 500 Hz. The F and D rates are not LoRa: such a radio is only noticed.
- **The hop map** shows about 0.8 s, 0.35 s late. A packet with the right checksum has a strong colour, one for each radio (three colours in turn);
  everything else is blue. "Heard" is the share of the packets due in the last 2 s that were read.
- **Radio** is the number its checksums start from. It comes from the binding phrase, so leave it out of what you publish.
- Each packet's sticks are sent in the clear: this shows the sticks of any radio in reach.
- The scanner has a thread of its own. If the PC is too slow samples are left out ("Left out"), and the display goes on; the map is dark there.

## Wi-Fi

Decoding is slower than the signal, so it takes 39 ms at a time and skips what comes meanwhile: the table is a sample, and weak networks take longer to
turn up. Only the old formats are decoded (beacons use them); traffic shows as airtime.

## What was tried (2026-12-30, Ryzen 5 7640HS)

| | Result |
|---|---|
| Wi-Fi, 8812BU, 24 s | 40 MS/s, nothing lost by the radio or in the buffer, 2.1 to 2.5 cores; 4 networks (no log kept) |
| ExpressLRS, MT7922 through `vfio-pci` | 99.7 to 100 % of 80 MS/s shown, 2.2 to 2.5 cores in four runs of 8 or 10 s (only the last is in the log) |
| A real radio at 500 Hz, nearby | 94 % of its packets read, 47 dB over the noise (`evidence/cyberether/demo-elrs-live.txt`) |
| No radio on, 20 s at two gains, the library without CyberEther | none reported (no log kept) |
| Made packets, 250 and 50 Hz at once, with Wi-Fi-like bursts (`elrs_view_test`) | both found, sticks right, 356 of 372 packets at their place in the map and no mark elsewhere; also with a hole in the samples, and with more of them than it can scan (`demo-elrs-offline.txt`) |
| The same made packets shown in CyberEther | both radios in the table, the map and the sticks (no log kept) |
| A real radio again, after the last changes, its rate switched | 333 Hz: 94 % read; 50 Hz: 93 %; 500 and 100 Hz: found, share not logged; at an F or D rate: seen, as it should be (`demo-elrs-rates.txt`). 99.4 to 100 % of 80 MS/s shown |

Not tried: 150 and 250 Hz over the air, ExpressLRS 4, a receiver that answers, two real radios, an MT7921.

## Whose code

- `elrs/`: the decoder of [fpvNOW](https://github.com/snokvist/fpvNOW) (`third_party/wsdr-studio/` there, commit `8a939a1`), first made for
  [wsdr-studio](https://github.com/snokvist/wsdr-studio); GPL-2.0-only. An unchanged copy: fixes belong there first.
- `wifi_decoder.py`: from CyberEther's example "Wi-Fi SSID Receiver", MIT ([LICENSE-CyberEther](LICENSE-CyberEther)).
- The rest: GPL-2.0-only, as this repo.
