#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# On the board, as root, after ../tools/sdr-up.sh and with no receiver running: one run of tone.c, at most 2 ms of a waveform (waves.py).
#   tone.py 5805 tone:4:0x100                       inside the chip only: the output stage stays off
#   tone.py 5805 chirp:3.5:4.5:0x100 --output 1     ON THE AIR, gain step 1 (the least that was tried) of 13
#     --period CYCLES   from word to word, of 240 MHz (default 240: 1 M words/s); 0: as fast as it goes
#     --turns N         instead: N turns of a delay loop between words, 3 N + 9 cycles, more even; 3 or more (TX.md)
#     --strong          with --output: bit 6, by wirenboard some 19 dB more. Not tried here
#     --fast            the recorder at 40 MS/s, not 20
#     --tap FILE        what the recorder heard inside the chip: 4096 samples, int16 I Q
#     --long            the wave is @FILE of wifi.py, 24576 words at most: sent once, 9 cycles a word (0.92 ms). With --tap, for up to 2000 words:
#                       what the recorder heard, 40 MS/s, from before its start to after its end
#     --place 1 or 2    with --long: on another place of the transmitter's clock, to try it (TX.md, "The jumps of the phase")
#     --repeat N        with --long: N times (600 at most), one every 102.4 ms, as an access point's beacons
# Prints a line of JSON. Exit 3, only without --output: the recorder missed it (TX.md: it happens; try again). Which rules apply to sending is for you to know.
import argparse, errno, fcntl, json, os, struct, subprocess, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import waves

CODE, RES, WORDS, PAR, MAGIC, RING_END, HEARD = 0x171000, 0x174000, 0x174600, 0x174800, 0x174FF0, 0x120000, 0x172000
VERSION, HOOK, ORIG, FILTER, SYNTH = 0x12001C, 0x152984, 0x152519, 0x40320060, 0x40342010
TAP = 0x110000  # the ring's second half: the firmware writes into the first soon after a run
CALL = 0xC0046101


class Chip:
    def __init__(self, path="/dev/aicsdr"):
        self.f = os.open(path, os.O_RDWR)

    def read(self, at, n):
        b = b""
        while len(b) < 4 * n:
            c = os.pread(self.f, min(4 * n - len(b), 1024), at + len(b))
            if not c:
                raise OSError("the chip does not answer")
            b += c
        return struct.unpack("<%dI" % n, b)

    def write(self, at, *w):
        if os.pwrite(self.f, struct.pack("<%dI" % len(w), *w), at) != 4 * len(w):
            raise OSError("the chip does not take data")

    def call(self):
        fcntl.ioctl(self.f, CALL, struct.pack("<I", MAGIC))


def mhz(chip):  # what the synthesizer is set to (FINDINGS.md): its reference is 280 or 320, and at 2.4 GHz it runs at twice the frequency
    w = chip.read(SYNTH, 1)[0] / 2**22 * 1.25
    return [w * 280, w * 320, w * 140, w * 160]


def run(chip, code, want_mhz, words, period=240, turns=0, cycles=480000, rate=0x60, output=0, once=0, repeat=1, place=0):
    if chip.read(VERSION, 1)[0] != 0x06090101 or chip.read(HOOK - 4, 1)[0] != 0x400:
        sys.exit("another firmware than the one this knows: sdr-up.sh")
    if chip.read(HOOK, 1)[0] != ORIG:
        sys.exit("a receiver has the chip, or was killed: sdr-up.sh again")
    if not any(abs(m - want_mhz) < 0.5 for m in mhz(chip)):
        sys.exit("the chip is not on %g MHz" % want_mhz)
    code = struct.unpack("<%dI" % (len(code) // 4), code)
    chip.write(CODE, *code)
    if chip.read(CODE, len(code)) != code:
        sys.exit("the program did not arrive whole in the chip")
    keep = chip.read(FILTER, 1)[0]
    chip.write(FILTER, 0)  # no Wi-Fi frames, which would land in the ring
    try:
        at = HEARD if once == 2 else RING_END - 4 * len(words) if once else WORDS
        chip.write(at, *words)
        if chip.read(at, len(words)) != tuple(words):
            sys.exit("the waveform did not arrive whole in the chip")
        par = (len(words), period, turns, cycles, rate, output, once, sum(words) & 0xFFFFFFFF, place)
        chip.write(PAR, *par)
        if chip.read(PAR, len(par)) != par:  # (among them whether it goes on the air)
            sys.exit("the settings did not arrive whole in the chip")
        due = time.monotonic()
        for i in range(repeat):
            chip.write(RES, 0)
            chip.write(HOOK, CODE | 1)
            try:
                chip.call()
            finally:
                chip.write(HOOK, ORIG)
            r = chip.read(RES, 9)
            if r[0] != 0x600D or r[6] != r[7] or r[8] != r[1]:
                break
            due += 0.1024
            if i < repeat - 1:
                time.sleep(max(0, due - time.monotonic()))
        tap = () if once == 1 else chip.read(0x104000, 800 + len(words) * 3 // 2) if once else chip.read(TAP, 4096)
    finally:
        chip.write(FILTER, keep)
    return r, tap


def main():
    p = argparse.ArgumentParser(description="one run of a waveform on the AIC8800D80, at most 2 ms")
    p.add_argument("mhz", type=int)
    p.add_argument("wave")
    p.add_argument("--period", type=int, default=240)
    p.add_argument("--turns", type=int, default=0)
    p.add_argument("--output", type=int, default=0)
    p.add_argument("--strong", action="store_true")
    p.add_argument("--fast", action="store_true")
    p.add_argument("--tap")
    p.add_argument("--long", action="store_true")
    p.add_argument("--repeat", type=int, default=1)
    p.add_argument("--place", type=int, default=0, choices=(0, 1, 2))
    a = p.parse_args()
    if a.long:
        b = open(a.wave[1:], "rb").read() if a.wave.startswith("@") else sys.exit("--long: @FILE")
        words = struct.unpack("<%dI" % (len(b) // 4), b[: len(b) // 4 * 4])
        if a.period != 240 or a.turns or not 1 <= a.repeat <= 600 or len(words) < 2:
            sys.exit("--long goes with --output, --tap, --place and --repeat (1 to 600) only")
        if a.tap and len(words) > 2000:
            sys.exit("--tap: 2000 words at most")
    else:
        words = waves.words(a.wave)
    if not 1 <= len(words) <= (24576 if a.long else 128) or a.repeat != 1 and not a.long:
        sys.exit("1 to 128 words, with --long 24576")
    if not 0 <= a.output <= 13:
        sys.exit("--output 1 to 13")
    if a.strong and not a.output:
        sys.exit("--strong goes with --output")
    dev = [n for n in os.listdir("/sys/class/net") if os.path.realpath("/sys/class/net/%s/device/driver" % n).endswith("/aicwf_sdio")]
    if not dev or not os.path.exists("/dev/aicsdr"):
        sys.exit("no AIC8800D80 with the driver of aic8800/: sdr-up.sh")
    try:
        alone = os.open("/dev/aiciq", os.O_RDWR)  # a receiver has it open, and so does another run of this: without it this would wait for their end and send then
    except OSError as e:
        sys.exit("a receiver or another run has the chip" if e.errno == errno.EBUSY else "/dev/aiciq: %s" % e.strerror)
    subprocess.run(["iw", "dev", dev[0], "set", "freq", str(a.mhz), "HT20"], check=True)
    time.sleep(0.5)
    output = 0x80 | a.strong << 6 | a.output if a.output else 0
    code = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "build", "tone.bin"), "rb").read()
    try:
        r, tap = run(Chip(), code + b"\0" * (-len(code) % 4), a.mhz, words, 0 if a.long else a.period, a.turns, 480000, 0x40 if a.fast or a.long else 0x60, output, (2 if a.tap else 1) if a.long else 0, a.repeat, a.place)
    except OSError as e:
        if output:
            sys.exit("the chip does not answer (%s): THE CARRIER MAY BE ON. sdr-down.sh now; if that fails, take the board's power away" % (e.strerror or e))
        sys.exit("the chip does not answer (%s): sdr-down.sh" % (e.strerror or e))
    os.close(alone)
    if a.tap:
        open(a.tap, "wb").write(struct.pack("<%dI" % len(tap), *tap))
    if r[0] != 0x600D:
        sys.exit("not run: " + {0x1D1E: "the MAC did not come to rest", 0x1D1F: "the transmitter's clock was not found", 0x1D20: "the output stage is on already: sdr-down.sh"}.get(r[0], "the program refused the settings"))
    recorded = a.long and not a.tap or len(set(tap)) > 1  # the recorder at times hears nothing; the waveform goes out all the same
    print(json.dumps({"recorded": recorded, "on_air": bool(output), "us": round(r[2] / 240, 1), "words": r[4], "late_max_ns": round(r[5] / 0.24),
                      "output_before": "%08x" % r[6], "output_after": "%08x" % r[7], "mac_back": r[8] == r[1]}))
    if r[6] != r[7] or r[8] != r[1]:
        sys.exit("the chip is not as it was before: sdr-down.sh")
    if not recorded and not output:
        sys.exit(3)


if __name__ == "__main__":
    main()
