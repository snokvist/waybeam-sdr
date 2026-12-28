#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Sends the packets that tx/build/packets made, from the board's own Wi-Fi chip. Root, after tools/sdr-up.sh.

  send.py NAME [--dry] [--stages N] [--hot C]

NAME      the job: NAME.json .lib .pick .pkt; tx.bin, seq.bin and hook.bin lie beside this script
--dry     everything but the transmitter
--stages  of the amplifier's eight: 1, 2 (default), 4 or 8; twice as many are about 6 dB more. The default is some -18 dBm, 8 some -6: estimated against the board's own Wi-Fi
--hot     the chip's temperature, by its own sensor, at which it stops: 85 degrees C if not said, 100 at most. Its own power control, which would turn it down, is off

It ends with the last packet or with Ctrl-C. When this program is gone, the chip sends the 1.2 s it has in store at most, and ends a second after that. Which rules apply to it where you are is for you to know."""
import argparse
import glob
import json
import os
import signal
import struct
import subprocess
import sys
import time

HOOK, MBOX, IOCTL_AT, IOCTL, MAGIC = 0x27000, 0x27800, 0x5CA24, 0x81A3C9, 0x57534452  # as src/cyw43.cpp
MAC_RESET = 0x18101800
PSM, CTL, CODE, LIB, PICK, PKT, FREQ = 0x22000, 0x25000, 0x26000, 0x28000, 0x30000, 0x32000, 0x37000
MHZ = 163.2
CARRIER, IQ = (-8, 70), (14, 6)  # what cancels the carrier's rest and the image best on the one board measured; the same all over the band


class Chip:
    def __init__(self):
        self.begun = False  # has the program been set going?
        self.find()

    def find(self, but=None):
        end = time.time() + 8
        while time.time() < end:
            for f in glob.glob("/sys/kernel/debug/ieee80211/phy*/wsdr_ops"):
                phy = f.split("/")[-2]
                net = os.listdir(f"/sys/class/ieee80211/{phy}/device/net") if os.path.isdir(f"/sys/class/ieee80211/{phy}/device/net") else []
                if net and phy != but:
                    self.dir, self.phy, self.dev = os.path.dirname(f), phy, net[0]
                    return
            time.sleep(0.1)
        sys.exit("no CYW43439 with the driver of cypress/ (tools/sdr-up.sh; this needs root)")

    def reset(self):
        with open(self.dir + "/reset", "w") as f:
            f.write("1")
        self.find(self.phy)
        time.sleep(0.3)
        subprocess.run(["ip", "link", "set", self.dev, "up"], timeout=8)
        subprocess.run(["iw", "dev", self.dev, "set", "power_save", "off"], timeout=8)

    def ops(self, o):  # (1 read32, addr, 1), (2 write16, addr, v), (3 write32, addr, v)
        fd = os.open(self.dir + "/wsdr_ops", os.O_RDWR)
        try:
            os.write(fd, b"".join(struct.pack("<III", *x) for x in o))
            n = sum(x[0] == 1 for x in o)
            return struct.unpack(f"<{n}I", os.pread(fd, 4 * n, 0)) if n else ()
        finally:
            os.close(fd)

    def get(self, *addr):
        return self.ops([(1, a, 1) for a in addr])

    def put(self, addr, data):
        data += b"\0" * (-len(data) % 4)
        w = struct.unpack(f"<{len(data) // 4}I", data)
        for i in range(0, len(w), 1024):
            self.ops([(3, addr + 4 * (i + k), v) for k, v in enumerate(w[i:i + 1024])])

    def poke(self):  # any request to the firmware runs the hook; it is not answered
        return subprocess.Popen(["iw", "dev", self.dev, "info"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def channel_table():
    b = open("/lib/firmware/brcm/brcmfmac43439-sdio.bin", "rb").read()
    at = -1
    while (at := b.find(struct.pack("<HH", 1, 2412), at + 1)) >= 0:
        if at + 13 * 66 <= len(b):
            t = [struct.unpack_from("<33H", b, at + 66 * k) for k in range(13)]
            if all(t[k][:2] == (k + 1, 2412 + 5 * k) for k in range(13)):
                return t
    sys.exit("no channel table in the firmware")


def tune_values(t, f):  # as src/cyw43.cpp's
    r = t[0 if f <= 2412 else min(12, (f - 2412 + 2) // 5)]
    div = ((r[0x14] << 16 | r[0x15]) + (f - r[1]) * 21028) & 0xFFFFFFFF
    v = [0] * 48
    v[:31] = r[2:33]
    v[15], v[18], v[19] = f, div >> 16, div & 0xFFFF
    d5, q, g = 1 if f % 5 else 5, ((245760 << 16) + f // 2) // f, 1
    while not f & g and g < 256:
        g <<= 1
    v[32:42] = [(f * 4 + 5) // 10, (2621440 + f // 2) // f, q >> 16, q & 0xFFFF, q >> 16, q & 0xFFFF,
                f // min(g, 128) // (1 if f % 3 else 3) // d5, 1280 // g // d5, 0x1800 | f // 5, (f % 5 * 65536 + 2) // 5]
    return struct.pack("<48H", *v)


NONE = struct.pack("<4I", 0, 99, 0, 0)  # a packet that the chip leaves out: more symbols than there are


class Ring:
    """The chip's 64 packets. count: how many it has been told of"""

    def __init__(self, c, count):
        self.c, self.count = c, count

    def put(self, k, words):
        """Packet number k, in order. Numbers left out are not sent: the count covers them too, and their places still hold the packets of 64 slots ago"""
        for i in range(max(self.count, k - 63), k):
            self.c.put(PKT + 256 * (i & 63), NONE)
        self.c.put(PKT + 256 * (k & 63), words)
        self.count = k + 1
        self.c.ops([(3, CTL + 4 * 29, self.count)])


def degrees(x):  # (999 is what a dead sensor says)
    if not 0 <= int(x) <= 100:
        raise argparse.ArgumentTypeError("0 to 100")
    return int(x)


def options(a):
    a.add_argument("--dry", action="store_true")
    a.add_argument("--stages", type=int, choices=(1, 2, 4, 8), default=2)
    a.add_argument("--hot", type=degrees, default=85)


def start(c, job, lib, pick, first, a):
    """The program into the chip, and begun. first: its first packets. Returns the ring for the others"""
    here = os.path.dirname(os.path.abspath(__file__))
    prog = {n: open(os.path.join(here, n + ".bin"), "rb").read() for n in ("tx", "seq", "hook")}
    if len(lib) != 32768 or len(job["los"]) > 80 or not all(2398 <= f <= 2480 for f in job["los"]):
        sys.exit("not a job of packets")
    freq = b"".join(tune_values(channel_table(), f) for f in job["los"])
    # Something has run since the firmware was loaded, or the firmware, some seconds without work, has put the MAC to sleep (in reset):
    # the program would not start
    for n_try in range(4):
        ioctl, asleep = c.get(IOCTL_AT, MAC_RESET)
        if ioctl == IOCTL and not asleep & 1:
            break
        if n_try == 3:
            sys.exit("the chip's MAC stays asleep: tools/sdr-down.sh and tools/sdr-up.sh" if ioctl == IOCTL else "another firmware than 7.95.75 is loaded")
        c.reset()
        end = time.time() + 1.5
        while c.get(MAC_RESET)[0] & 1 and time.time() < end:
            time.sleep(0.05)
    for at, d in ((MBOX, bytes(32)), (HOOK, prog["hook"]), (CODE, prog["tx"]), (PSM, prog["seq"]), (FREQ, freq), (LIB, lib), (PICK, pick)):
        c.put(at, d)
    ctl = [0] * 40
    ctl[1], ctl[2], ctl[3], ctl[4], ctl[15] = len(prog["seq"]), 62, round(job["slot_us"] * MHZ), 22, a.dry
    ctl[6] = (((1 << a.stages) - 1) << 8 | 0x0F) << 16 | 0x7F18
    ctl[16] = a.hot & 0xFFFFFFFF
    ctl[25] = 1 << 31 | (CARRIER[0] & 255) << 8 | CARRIER[1] & 255
    ctl[26] = 1 << 31 | IQ[0] & 1023 | (IQ[1] & 1023) << 16
    ctl[29] = len(first) // 256
    c.put(PKT, first + b"".join(NONE + bytes(240) for _ in range(64 - len(first) // 256)))
    c.put(CTL, struct.pack("<40I", *ctl))
    c.begun = True
    c.ops([(3, IOCTL_AT, HOOK | 1), (3, MBOX + 4, CODE | 1), (3, MBOX, MAGIC)])
    c.poke()
    return Ring(c, len(first) // 256)


def finish(c):
    """The end of it, whatever it is doing. Returns the control words"""
    c.ops([(3, CTL + 4 * 31, 1)])
    end = time.time() + 1.5
    while not c.get(MBOX + 28)[0]:
        if time.time() > end:
            slots = c.get(CTL + 4 * 33)[0]
            c.ops([(2, 0x18001492, 0), (3, MBOX, 0)])  # the player off by hand; the chip's own watchdog does the rest. And no start any more
            if not slots:
                sys.exit("the program on the chip did not start: tools/sdr-down.sh and tools/sdr-up.sh")
            sys.exit("the program on the chip does not end: tools/sdr-down.sh, or switch the board off")
        time.sleep(0.02)
    s = list(c.get(*(CTL + 4 * i for i in range(40))))
    s[17:20] = map(signed, s[17:20])
    return s


def signed(v):  # (degrees C)
    return v - (v >> 31 << 32)


def report(s, a, why):
    if s[7] == 0x500:
        why += "NO TEMPERATURE: its sensor does not answer; " if s[17] == 999 else f"TOO HOT at {s[17]} C; "
    print(f"{why}{s[8]} packets {'made, none sent (--dry)' if a.dry else 'sent'} in {s[33]} slots; late {s[30]}, empty {s[32]}, left out after that or not in tune {s[28]}; {f'at least {s[34] / MHZ / 1000:.2f} ms to spare; ' if s[8] else ''}"
          f"status {s[7]:#x}, bus fault {s[9]}, wrong in the PSM {s[11]}, in the library {s[21]}; the chip {s[19]} C before, {s[18]} C at most")


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument("name")
    options(a)
    a = a.parse_args()
    job = json.load(open(a.name + ".json"))
    lib, pick, pkt = (open(f"{a.name}.{e}", "rb").read() for e in ("lib", "pick", "pkt"))
    n = job["packets"]
    if not n or len(pkt) != 256 * n:
        sys.exit(a.name + ": not a job of packets")
    c = Chip()
    queued = min(64, n)

    def stop(*_):
        raise KeyboardInterrupt

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGHUP, stop)
    told, why = 0, ""
    try:
        ring = start(c, job, lib, pick, pkt[:256 * queued], a)
        t0 = asked = time.time()
        while True:
            time.sleep(0.05)
            slot, ended, warm = c.get(CTL + 4 * 33, MBOX + 28, CTL + 4 * 17)
            if ended:
                break
            if not slot:
                if time.time() - t0 > 2:
                    break  # (finish() says it)
                if time.time() - asked > 0.5:
                    c.poke()
                    asked = time.time()
            if slot >= n:
                break
            if slot >= told + 250:
                told = slot
                print(f"{slot * job['slot_us'] / 1e6:4.0f} s: the chip is at {signed(warm)} C", flush=True)
            queued = max(queued, slot + 2)  # (slots that went by empty are gone)
            while queued < min(n, slot + 60):
                ring.put(queued, pkt[256 * queued:256 * queued + 256])
                queued += 1
    except KeyboardInterrupt:
        why = "stopped; "
    finally:
        for x in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
            signal.signal(x, signal.SIG_IGN)
        s = finish(c) if c.begun else None
    if not s:
        sys.exit("stopped: nothing was sent")
    bad = s[9] or s[11] or s[21] or s[28] or s[30] or s[8] != n or s[7] != 4
    report(s, a, why)
    return 1 if s[7] == 0x500 or bad and not why else 0


if __name__ == "__main__":
    sys.exit(main())
