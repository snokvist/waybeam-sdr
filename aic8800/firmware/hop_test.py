#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Offline check of stream.c as a whole: its machine code in an emulator (Python's unicorn: pip install unicorn) with a model of
# what it talks to: the clock, the recorder and its ring, the SDIO part with a host that fetches packets and writes digits, the
# MAC's state and the firmware's phy_set_channel (which here only takes its time). The recorder writes each sample's own number
# into the ring, and whether it was taken while the chip tuned, so that a packet shows which samples it has.
# It checks what the program does and when, in the model's time. It cannot check the chip: what a tune does to a recorder that
# runs is the board's to show (FINDINGS.md, "Tunes at a sample"): its recorder stands still while the MAC rests, as measured there.
#   hop_test.py [stream.elf]      (without: builds stream.c with build.sh, which then also writes src/aic8800_fw.h anew)
# Some five minutes. LONG=1 in the environment: one stream of 0.9 s more, six minutes. PART=0/4 to 3/4: a quarter of the
# scenarios each, to run side by side.
import bisect, os, random, struct, subprocess, sys, tempfile

try:
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_BLOCK, UC_HOOK_CODE, UC_HOOK_MEM_READ
    from unicorn.arm_const import UC_CPU_ARM_CORTEX_M4, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP, UC_ARM_REG_LR
except ImportError:
    print("hop_test: no unicorn here (pip install unicorn): not checked")
    sys.exit(77)

here = os.path.dirname(os.path.abspath(__file__))
C = os.environ.get("CROSS", "arm-linux-gnueabihf-")
tmp = tempfile.mkdtemp()
elf = sys.argv[1] if len(sys.argv) > 1 else os.path.join(tmp, "stream.elf")
if len(sys.argv) < 2:
    subprocess.run([os.path.join(here, "build.sh")], check=True, env=dict(os.environ, KEEP=elf), stdout=subprocess.DEVNULL)
subprocess.run([C + "objcopy", "-O", "binary", elf, os.path.join(tmp, "bin")], check=True)
code = open(os.path.join(tmp, "bin"), "rb").read()
sym = {l.split()[2]: int(l.split()[0], 16) for l in subprocess.run([C + "nm", elf], check=True, capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 3}

US = 240  # cycles of the chip's counter in a microsecond
RES, PAR, ID, ARG, MAGIC, BACK = 0x174000, 0x174800, 0x1748fc, 0x174f00, 0x174ff0, 0x300000
PHY, GAIN, ORIG = 0x12321c, 0x1237dc, 0x152518
H = dict(number=1, chunk=2, id=3, whole=4, cycles=5, mhz=6, tuned=7, gain=8, parts=9, sub=10)
LEVEL = [((0x60 + 4 * v) ^ 0x80) << 4 for v in range(16)]  # a 12-bit sample that pack() turns into the 4 bits v (pack_test.py)


PART = [int(v) for v in os.environ.get("PART", "0/1").split("/")]


class Chip:
    count = 0

    """One stream. fast: 40 MS/s; place: PAR's; tunes: what the host asks for, (ms after the first packet, MHz, how: 'at' its
    sample `ahead` ms later, or 'now'); gap: us between two digits; rest: us the MAC takes to come to rest, per tune; pause: the
    recorder stands still while the MAC rests, as on the chip, and for pause() us more each time (None: it runs on, as it does
    not); still, renew: PAR's (still None: STILL, what this model's recorder needs);
    clock: what the cycle counter shows at the start; rising: us after the start at which the MAC, at rest then, is active."""

    def __init__(self, fast=False, place=1, tunes=(), ahead=20, gap=300, rest=(), pause=lambda: 0, ms=60, fetch=480, clock=0, rising=0, still=None, renew=0):
        self.tps = 6 if fast else 12  # cycles a sample
        self.fp = clock << 8  # time, in 1/256 cycle
        self.mu = mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        mu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M4)
        for at, size in ((0x100000, 0x100000), (0x20000000, 0x10000), (BACK, 0x1000)):
            mu.mem_map(at, size)
        mu.mmio_map(0x40000000, 0x600000, self.rd, None, self.wr, None)
        mu.mem_write(sym["entry"] & ~1, code)
        for a in (PHY, GAIN, ORIG):
            mu.mem_write(a, b"\x70\x47")  # bx lr
        mu.hook_add(UC_HOOK_BLOCK, self.block)
        mu.hook_add(UC_HOOK_CODE, self.phy, begin=PHY, end=PHY)
        mu.hook_add(UC_HOOK_CODE, lambda *a: self.spend(5 * US), begin=GAIN, end=GAIN)
        mu.hook_add(UC_HOOK_MEM_READ, self.ring_read, begin=0x100000, end=0x11ffff)
        par = [0xffffffff, 0xffffffff, 0xf10010, 0x40 if fast else 0x60, 16384 * self.tps, 0, 0, 2440, 255, place, (STILL if still is None else still) & 0xffffffff, renew]
        mu.mem_write(PAR, struct.pack("<12I", *par))
        mu.mem_write(ID, struct.pack("<I", 0x1d))
        mu.mem_write(ARG, struct.pack("<I", MAGIC))
        self.reg = {0x40320038: 3}
        # the recorder
        self.on, self.own, self.t0, self.n0, self.made, self.busy, self.last, self.stolen, self.denied = False, 0, 0, 0, 0, 0, 0, 0, 0
        self.tuning = []  # (from, to) in cycles; a sample in one of them is marked
        self.epoch = [(0, 0)]  # (from cycle, tunes done)
        self.mhz = [2440]  # after each tune
        self.pause, self.paused, self.still, self.starts = pause, 0, None, 0
        # the MAC
        self.mac, self.mac_to, self.mac_at, self.rest, self.rests = 3, 3, 0, list(rest), []
        if rising:
            self.mac, self.mac_at = 0, clock + rising * US
        self.idle = False  # its "idle" interrupt may be waiting: from when it is asked to rest until the program clears it
        # the host
        self.offer, self.taken, self.fetch, self.packets, self.message = None, False, fetch, [], False
        self.bits, self.digits, self.gap, self.ahead = 0, [], gap, ahead
        self.plan, self.asked, self.end = sorted(tunes), [], ms * 1000 * US
        self.first = None

    # --- time
    def now(self):
        return self.fp >> 8

    def block(self, mu, address, size, _):
        self.fp += size * 90  # 0.352 cycles a byte: pack()'s loop then takes the 38 cycles for 8 samples that it takes on the chip

    def spend(self, cycles):
        self.fp += cycles << 8

    # --- the recorder: what it has written so far goes into the ring when somebody could look
    def word(self, n, t):
        k = n >> 2
        i = bisect.bisect_right(self.tuning, (t, 1 << 62)) - 1
        flag = (bisect.bisect_right(self.epoch, (t, 1 << 30)) - 1) & 0x7f | (0x80 if i >= 0 and t < self.tuning[i][1] else 0)
        v = (k & 0xff, k >> 8 & 0xff, k >> 16 & 0xff, flag)[n & 3]
        return LEVEL[v >> 4] << 20 | LEVEL[v & 15] << 4

    def record(self, at=None):
        if not self.on:
            return
        if at is None:
            self.state(self.now())
        now = self.now() if at is None else at
        upto = ((now if self.still is None else min(now, self.still)) - self.t0 - self.paused) // self.tps
        while self.made < upto:
            at = self.made % 32768
            n = min(upto - self.made, 16384 - at % 16384)
            if self.own >> (at >> 14) & 1:
                words = [self.word(self.n0 + self.made + j + -(-self.paused // self.tps), self.t0 + self.paused + (self.made + j) * self.tps) for j in range(n)]
                self.mu.mem_write(0x100000 + 4 * at, struct.pack(f"<{n}I", *words))
            else:
                self.denied += n
            self.made += n
        self.last = (self.made - 1) % 32768

    def ctl(self, v):
        self.record()
        if v & 8 or not v & 1:
            if self.on and v & 8:
                self.busy = self.now() + 20 * US
            self.on = False
        elif not self.on:  # from the ring's start; its samples are numbered by the time since the very first start
            self.on, self.t0, self.made, self.paused = True, self.now(), 0, 0
            self.starts += 1
            if self.first is None:
                self.first = self.t0
            self.n0 = -(-(self.t0 - self.first) // self.tps)
            self.t0 = self.first + self.n0 * self.tps
        self.own = v >> 8 & 3

    def ring_read(self, mu, access, address, size, value, _):
        if self.on and self.own >> (address - 0x100000 >> 16) & 1:
            self.stolen += 1

    # --- the firmware's phy_set_channel: 0.13 ms at 2.4 GHz, 0.15 at 5 (measured on the chip: FINDINGS)
    def phy(self, mu, address, size, _):
        mhz = struct.unpack("<H", mu.mem_read(mu.reg_read(UC_ARM_REG_R0) + 2, 2))[0]
        if self.mac:
            self.errors.append("phy_set_channel with the MAC not at rest")
        self.record()
        t = self.now()
        self.spend((130 if mhz < 4000 else 150) * US)
        self.tuning.append((t, self.now()))
        self.epoch.append((self.now(), len(self.mhz)))
        self.mhz.append(mhz)

    # --- registers
    def rd(self, mu, off, size, _):
        a, t = 0x40000000 + off, self.now()
        if a == 0x4032011c:
            return t & 0xffffffff
        if a == 0x40320120:
            return t // US & 0xffffffff
        if a == 0x40320038:
            return self.state(t) | self.mac_to << 4
        if a == 0x40342228:
            return self.last | (t < self.busy) << 31
        if a == 0x4024001c:
            return self.host(t)
        if a == 0x40240120:
            while self.digits and self.digits[0][0] <= t:
                self.bits |= self.digits.pop(0)[1]
            return self.bits
        if a == 0x4033b200:
            return 50
        return self.reg.get(a, 0)

    def state(self, t):
        if self.mac != self.mac_to and t >= self.mac_at:
            if self.pause is not None and self.on:  # the recorder stands still while the MAC rests, and pause() us more
                if not self.mac_to:
                    self.record(self.mac_at)
                    self.still = self.mac_at
                elif self.still is not None:
                    self.paused += self.mac_at - self.still + int(self.pause() * US)
                    self.still = None
            self.mac = self.mac_to
            self.idle |= not self.mac
        return self.mac

    def wr(self, mu, off, size, v, _):
        a, t = 0x40000000 + off, self.now()
        if a == 0x40342004:
            self.ctl(v)
        elif a == 0x40328070:
            if self.state(t) != self.mac_to:
                self.errors.append("the MAC's idle interrupt cleared before it was back")
            self.idle = False
        elif a == 0x40320038:
            self.state(t)
            self.mac_to = v >> 4 & 15
            if self.mac_to != self.mac:
                us = 1
                if not self.mac_to:
                    us = self.rest.pop(0) if self.rest else 1
                    self.rests.append(t)
                    self.idle = True
                self.mac_at = t + us * US
        elif a == 0x40240120:
            self.bits &= ~v
        elif a == 0x40240018:
            if v & 0x800:
                self.taken = False
        elif a == 0x4024016c:  # a packet for the host: it has it `fetch` us later (asked for, read, 61 blocks in 355 us)
            d = struct.unpack("<3I", mu.mem_read(self.reg[0x40240168], 12))
            self.offer = (t + self.fetch * US * (d[2] & 0xffff) // 31232, d[0], d[2] & 0xffff, t)
        else:
            self.reg[a] = v

    # --- the host: takes the packet it was offered, and says when to tune
    def host(self, t):
        if self.offer and t >= self.offer[0]:
            at, addr, size, offered = self.offer
            raw = bytes(self.mu.mem_read(addr, size))
            h = struct.unpack("<16I", raw[:64])
            self.packets.append(dict(at=at, offered=offered, raw=raw[64:], **{k: h[i] for k, i in H.items()}))
            self.offer, self.taken = None, True
            if len(self.packets) == 1:
                self.began = at
            ms = (at - self.began) / US / 1000
            while self.plan and self.plan[0][0] <= ms:
                _, mhz, how, *ahead = self.plan.pop(0)
                start = max(at + 100 * US, self.digits[-1][0] + self.gap * US if self.digits else 0)
                if how == "now":
                    digits = base6(mhz, 5)
                else:  # so many ms after the end of the packet it has just got
                    place = h[H["chunk"]] + h[H["parts"]] + int((ahead or [self.ahead])[0] * 1000 * US) // (256 * self.tps) if how != "past" else h[H["chunk"]] - 2000
                    digits = base6(place & 0x7fff, 6) + base6(mhz, 5)
                    self.asked.append((place, mhz))
                digits = [-sum(d - 1 for d in digits) % 6 + 1] + digits
                if how == "lose":  # one digit does not arrive
                    digits = digits[:3] + digits[4:]
                for i, d in enumerate(digits + [7]):
                    self.digits.append((start + i * self.gap * US, (d & 6) << 1 | d & 1))
            if at - self.began >= self.end:
                self.message = True
        return (0x800 if self.taken else 0) | (0x100 if self.message else 0)

    def run(self):
        Chip.count += 1
        self.skipped = Chip.count > 1 and Chip.count % PART[1] != PART[0]  # (the first one finds STILL)
        if self.skipped:
            return self
        self.errors = []
        mu = self.mu
        for r, v in ((UC_ARM_REG_R0, 0), (UC_ARM_REG_R1, ARG), (UC_ARM_REG_SP, 0x20010000), (UC_ARM_REG_LR, BACK | 1)):
            mu.reg_write(r, v)
        mu.emu_start(sym["entry"] | 1, BACK)
        self.state(self.now())
        self.res = struct.unpack("<32I", mu.mem_read(RES, 128))
        return self


def base6(v, n):
    return [v // 6 ** (n - 1 - i) % 6 + 1 for i in range(n)]


def samples(p):  # a packet's samples: the number of its first one, whether all follow each other, and the marks of each four
    n = p["parts"] * 64
    w = struct.unpack(f"<{n}I", p["raw"][:4 * n])
    b = [(x >> (28, 20, 24, 16)[j] & 15) << 4 | x >> (12, 4, 8, 0)[j] & 15 for x in w for j in range(4)]
    for skip in range(4):  # (the recorder's fours need not begin where a packet does)
        g = [(b[i] | b[i + 1] << 8 | b[i + 2] << 16, b[i + 3]) for i in range(skip, len(b) - 3, 4)]
        if all(g[i + 1][0] == g[i][0] + 1 for i in range(len(g) - 1)):
            return 4 * g[0][0] - skip, True, [f for _, f in g]
    return 0, False, []


def each(p):  # a packet's samples, also where they do not follow each other: each one's number (None: not to be told) and mark
    n = p["parts"] * 64
    w = struct.unpack(f"<{n}I", p["raw"][:4 * n])
    b = [(x >> (28, 20, 24, 16)[j] & 15) << 4 | x >> (12, 4, 8, 0)[j] & 15 for x in w for j in range(4)]
    out = [(None, 0)] * len(b)
    for skip in range(4):
        g = [(b[i] | b[i + 1] << 8 | b[i + 2] << 16, b[i + 3]) for i in range(skip, len(b) - 3, 4)]
        j = 0
        while j < len(g):  # fours that count on, eight or more of them: the recorder's (two can do so by chance, out of step)
            e = j
            while e + 1 < len(g) and g[e + 1][0] == g[e][0] + 1:
                e += 1
            if e - j >= 7:
                for m in range(j, e + 1):
                    for i in range(4):
                        out[skip + 4 * m + i] = (4 * g[m][0] + i, g[m][1])
            j = e + 1
    return out


def edge(x, c):
    """Two tunes in place, the recorder x samples ahead of the program's count at the second one (behind: under 0): what the
    packets about that tune hold. (old samples: delivered before; samples that cannot be told, which under 32 old ones in a
    row are; samples of the old frequency in the packets after the hole; of the new one in those before it; the time that
    is missing between the two frequencies, in samples; how far the numbers of the other samples are off)"""
    if c.skipped:
        return None
    seen, old, dark, early, late, last, first, off, far = -1, 0, 0, 0, 0, -1, None, None, 0
    for p in c.packets:
        s = each(p)
        if off is None:
            off = p["chunk"] * 256 + p["sub"] - s[0][0]
        for i, (k, f) in enumerate(s):
            if k is None:
                dark += p["tuned"] >= 1
                continue
            e = f & 0x7f
            if p["tuned"] >= 1 and k < seen - 8:
                old += 1
            elif p["tuned"] >= 1 and e == p["tuned"] and abs(p["chunk"] * 256 + p["sub"] + i - k - off) > abs(far):
                far = p["chunk"] * 256 + p["sub"] + i - k - off
            early += p["tuned"] == 1 and e == 2
            late += p["tuned"] == 2 and e == 1
            last = max(last, k) if e == 1 else last
            first = k if first is None and e == 2 else first
            seen = max(seen, k)
    r = (old, dark, late, early, first - last - 1, far)
    print(f"     the recorder {abs(x)} samples {'ahead of' if x >= 0 else 'behind'} the count at a tune: {old} old samples, {dark} not to be told; {late} of the old frequency"
          f" after the hole, {early} of the new one before it; {r[4]} samples of time missing between the two; the numbers of the rest off by {far}")
    return r


def check(name, c, tuned, refused=0, slip=False, whole=True, tol=1, starts=1, quiet=False):
    """tuned: tunes that are to be done; None: some are refused, how many is not known, but none is done wrongly.
    whole: each tune leaves one gap and there is no other, and the recorder started `starts` times. slip: the recorder is not
    where the clock says, and only that is looked at. tol: samples by which a packet's number may be off, beside a third of
    one for each tune in place."""
    if c.skipped:
        return True
    r, tps, bad = c.res, c.tps, list(c.errors)
    tol += ((r[20] & 0xffff) + 2) // 3  # (a tune in place is timed in the steps of a loop: a third of a sample each, here)
    if r[0] != 0x600d or r[9] != 2:
        bad.append(f"ended with {r[0]:#x}, why {r[9]}")
    if (c.mac, c.mac_to, c.idle) != (3, 3, False):
        bad.append(f"the MAC is left in state {c.mac}, asked for {c.mac_to}, its idle interrupt {'not ' if c.idle else ''}cleared")
    if tuned is None:
        tuned, refused = r[11] & 0xffff, r[11] >> 16
        if not refused or tuned >= len(c.asked) or any(m not in (2405, 2475) for m in c.mhz[1:]):
            bad.append("no tune was refused, or one went elsewhere than asked")
    if (r[11] & 0xffff, r[11] >> 16, r[4], r[3]) != (tuned, refused, 0, 0):
        bad.append(f"tuned {r[11] & 0xffff}, refused {r[11] >> 16}, late {r[4]}, dropped {r[3]}: expected {tuned}, {refused}, 0, 0")
    if c.stolen or c.denied:
        bad.append(f"{c.stolen} words read from a half that was the recorder's, {c.denied} samples the recorder could not write")
    off, run, gaps, holes, ages, delays, marked, wrong_mhz, nxt, far = None, None, 0, [], [], [], 0, 0, None, 0
    for p in c.packets:
        first, follow, marks = samples(p)
        gap = p["chunk"] != nxt
        if gap and nxt is not None:
            gaps += 1
            holes.append(((p["chunk"] - nxt) * 256 * tps / US, p["tuned"], nxt, p["chunk"]))
        if not follow:
            bad.append(f"packet {p['number']}: its samples do not follow each other")
        o = p["chunk"] * 256 + p["sub"] - first  # the number it says, against the one its first sample has
        if off is None:
            off = o
        if gap:  # (after a tune or a new start: within `tol` of where the clock says; between two of them nothing moves)
            run = o
        far = max(far, abs(o - off))
        if o != run or abs(o - off) > tol:
            bad.append(f"packet {p['number']}: its samples are {o - off} from where its number says")
        marked += sum(f >> 7 for f in marks)
        wrong_mhz += sum(c.mhz[f & 0x7f] != p["mhz"] for f in marks)
        nxt = p["chunk"] + p["parts"]
        taken = c.first + first * tps  # when its first sample was taken; its last
        ages.append((p["offered"] - taken) / US)
        delays.append(((p["at"] - taken) / US, (p["at"] - taken - p["parts"] * 256 * tps) / US))
    if marked or wrong_mhz:
        bad.append(f"{marked} groups of samples taken while the chip tuned, {wrong_mhz} from another frequency than their packet says")
    if whole and (gaps != tuned or c.starts != starts):
        bad.append(f"{gaps} gaps and {c.starts} starts of the recorder, expected {tuned} and {starts}")
    # when each tune began, against the place that was asked for
    errs = []
    if c.asked and len(c.tuning) == len(c.asked) == len(c.rests) and off is not None:
        for (place, mhz), (t, _), rested in zip(c.asked, c.tuning, c.rests):
            full = place
            t_place = c.first + (full * 256 - off) * tps
            errs.append(((rested - t_place) / US, (t - t_place) / US))
    ring = (r[18] & 0x7fff) - (r[19] & 0x7fff)
    ring = (ring + 16384) % 32768 - 16384
    if slip:
        bad = [] if abs(ring) > 300 else ["the recorder stood still, and the program's end does not show it"]
    else:
        sg = lambda v: v - (1 << 32) if v >> 31 else v
        if r[21] and not (-1 - tol <= sg(r[24]) <= sg(r[25]) <= -1 + tol):
            bad.append(f"at the end of one of {r[21]} stretches of tunes in place the recorder was {sg(r[24])} to {sg(r[25])} samples from the count")
        if (r[20] & 0xffff) + c.starts - 1 + (r[11] >> 16) < (r[11] & 0xffff) or bool(r[21]) != bool(r[20]):
            bad.append(f"{r[20] & 0xffff} tunes in place in {r[21]} stretches, {c.starts} starts, {r[11] & 0xffff} tunes")
    if not slip and abs(ring + 1) > tol:
        bad.append(f"the recorder ended {ring} samples from where the clock says")
    out = f"{'ok  ' if not bad else 'FAIL'} {name}: {len(c.packets)} packets, {r[11] & 0xffff} tunes"
    if holes:
        hs = [h[0] for h in holes]
        out += f", holes of {min(hs):.0f} to {max(hs):.0f} us"
    if errs:
        out += f"; the MAC asked {min(e[0] for e in errs):+.1f} to {max(e[0] for e in errs):+.1f} us from its sample, tuning from {min(e[1] for e in errs):+.1f} to {max(e[1] for e in errs):+.1f}"
    d0, d1 = [d[0] for d in delays[2:]], [d[1] for d in delays[2:]]
    out += f"; a sample is with the host {min(d1):.0f} to {max(d0):.0f} us after it was taken, {(sum(d0) + sum(d1)) / 2 / len(d0):.0f} on average"
    out += f" (with the chip {sum(ages[2:]) / len(ages[2:]):.0f} us from a packet's first sample until it is offered, {max(ages[2:]):.0f} at most)"
    out += f"; a half packed {r[5] / US:.0f} us after its end at worst; numbers off by {far} samples at most; ring {ring:+d}"
    if r[21]:
        out += f"; {r[20] & 0xffff} in place ({r[20] >> 16} waited) in {r[21]} stretches, the count off by {r[24] - (r[24] >> 31 << 32):+d} to {r[25] - (r[25] >> 31 << 32):+d} at their ends"
    c.ring = ring
    if quiet:
        return not bad
    print(out)
    for b in bad[:6]:
        print("     " + b)
    return not bad


every = lambda n, ms, first=5.3, how="at": [(first + i * ms, (2405, 2475)[i & 1], how) for i in range(n)]
wrap = (1 << 32) - 25 * 1000 * US  # the cycle counter goes through 0 in the middle of the stream
# What this model's recorder needs as P_STILL: found as on the chip, from where it ends after tunes with 0 (without any: at -1)
STILL = 0
check("", c := Chip(tunes=every(8, 4.1), ahead=12, ms=45).run(), 8, quiet=True)
STILL = round((-1 - c.ring) * 12 / 8)
print(f"P_STILL for this model: {STILL} cycles (8 tunes with 0 ended {c.ring:+d})")
ok = True
ok &= check("no tune", Chip(ms=30).run(), 0)
ok &= check("no tune, 40 MS/s", Chip(ms=20, fast=True, fetch=430).run(), 0)
ok &= check("at once (as before), 3", Chip(tunes=every(3, 15.1, how="now"), ms=55).run(), 3, whole=False)
ok &= check("at once, the MAC still on its way to active when the stream starts", Chip(tunes=every(2, 15.1, how="now"), ms=40, rising=100).run(), 2, whole=False)
ok &= check("at a sample, by a new start, 24 of them 4.13 ms apart", Chip(place=0, tunes=every(24, 4.13), ms=125).run(), 24, whole=False)
ok &= check("at a sample, in place, 12 of them 8.13 ms apart", Chip(tunes=every(12, 8.13), ms=125).run(), 12, tol=6)
ok &= check("in place, 4.1 ms apart", Chip(tunes=every(12, 4.1), ahead=12, ms=70).run(), 12)
ok &= check("in place, two 0.5 ms apart (the second waits until the first is packed)", Chip(tunes=[(5, 2405, "at", 20), (9, 2475, "at", 16.5)], ms=40).run(), 2)
ok &= check("in place, the MAC in a frame for 0.3, 2 and 0.05 ms", Chip(tunes=every(3, 9.77), rest=[300, 2000, 50], ms=50).run(), 3, tol=3 * 60)
ok &= check("in place, the MAC in a frame until after the stream's end", Chip(tunes=every(1, 9.77), rest=[90000], ms=40).run(), 0)
ok &= check("in place, the MAC in a frame when a tune at once comes", Chip(tunes=[(5, 2405, "at"), (26, 2475, "now")], rest=[90000], ms=50).run(), 1, whole=False)
ok &= check("in place, the MAC still on its way to active when the stream starts", Chip(tunes=every(2, 8.13), ms=45, rising=100).run(), 2)
ok &= check("by a new start, the same", Chip(place=0, tunes=every(2, 8.13), ms=45, rising=100).run(), 2, whole=False)
ok &= check("a digit lost; a place that has passed", Chip(tunes=[(5, 2405, "lose"), (12, 2475, "past")], ms=40).run(), 1, refused=1)
ok &= check("digits 0.02 ms apart (they run into each other: refused, none done wrongly)", Chip(tunes=every(6, 4.1), gap=20, ahead=8, ms=45).run(), None)
ok &= check("5 GHz asked at a sample: refused", Chip(tunes=[(5, 5745, "at")], ms=30).run(), 0, refused=1)
ok &= check("40 MS/s, at a sample: by a new start", Chip(fast=True, fetch=430, tunes=every(3, 8.13), ms=50).run(), 3, whole=False)
ok &= check("in place, then at once, which drops the two that wait, then in place", Chip(tunes=[(5, 2405, "at"), (14, 2475, "at"), (18, 2420, "now"), (30, 2470, "at")], ms=70).run(), 2, whole=False)
ok &= check("the cycle counter goes through 0: in place", Chip(tunes=every(6, 8.13), ms=80, clock=wrap).run(), 6)
ok &= check("the same, by a new start", Chip(place=0, tunes=every(6, 8.13), ms=80, clock=wrap).run(), 6, whole=False)
ok &= check("in place, but the recorder stands still 40 us less than the program counts: seen at the end", Chip(tunes=every(8, 4.1), ahead=12, ms=45, pause=lambda: -40).run(), 8, slip=True)
err = random.Random(1)
ok &= check("in place 4.1 ms apart, the standstill off by up to 1 us each", Chip(tunes=every(16, 4.1), ahead=12, ms=80, pause=lambda: err.uniform(-1, 1)).run(), 16, tol=16 * 20)
ok &= check("the same, a new start after every 6", Chip(tunes=every(16, 4.1), ahead=12, ms=80, pause=lambda: err.uniform(-1, 1), renew=6).run(), 16, whole=False, tol=6 * 20)
ok &= check("0.5 us longer than counted each, 16 tunes: 8 us behind", Chip(tunes=every(16, 4.1), ahead=12, ms=80, pause=lambda: 0.5).run(), 16, tol=16 * 12)
c = Chip(tunes=every(16, 4.1), ahead=12, ms=80, pause=lambda: 3).run()
if not c.skipped:
    bad = not check("", c, 16, tol=16 * 70, quiet=True)
    print(f"{'ok  ' if bad else 'FAIL'} 3 us longer each, 48 us behind: old samples get into a half, and the check {'says so' if bad else 'does not see it'}")
    ok &= bad
ok &= check("the same, a new start after every 3", Chip(tunes=every(16, 4.1), ahead=12, ms=80, pause=lambda: 3, renew=3).run(), 16, whole=False, tol=3 * 70)
# Where the limits are, with the recorder set off from the count by the first of two tunes (FINDINGS.md has the table). The
# parts left out at a tune are the right ones up to 200 samples ahead and 256 behind, and further by where in a part the
# recorder stops (here: 304 and 473); beyond, samples of the one frequency stand on the other's side of the hole. Old samples
# come only when it is more than LATER (512 samples) behind: the end of every half of the ring from then on. (Some 50 samples
# of a stream cannot be told at the packets' ends; under 32 old ones in a row cannot either.)
print("the recorder off the count at a tune (the first of two sets it off, the second is looked at):")
for x in (0, 150, 201, 300, 456, 600, -100, -256, -300, -500, -520, -700):
    it = iter((-x / 20.0, 0.0, 0.0))
    r = edge(x, Chip(tunes=[(5, 2405, "at", 20), (13.1, 2475, "at", 20)], ms=45, pause=lambda: next(it)).run())
    if r:
        old, dark, late, early, hole, far = r
        good = (old + dark > 100) == (x < -512) and (late == 0 or x > 200) and (early == 0 or x < -256) and (late > 0 or x < 456) and (early > 0 or x > -512) and abs(far - x) <= 4
        print(f"{'ok  ' if good else 'FAIL'} {'as' if good else 'NOT as'} the limits say")
        ok &= good
# 125 tunes a second for 60 s is hours here. What adds up is a sum, so by count: how far the recorder is from where the program
# has it at worst, with the standstill off by up to 1 us each time, over 200 such streams
if PART[0] == 0:
    for us, renew in ((1, 0), (1, 256), (1, 16), (0.1, 0), (0.1, 256)):
        worst = 0.0
        for _ in range(200):
            e = 0.0
            for i in range(7500):
                e = 0.0 if renew and i % (renew + 1) == renew else e + err.uniform(-us, us)
                worst = max(worst, abs(e))
        print(f"by count, 7500 tunes off by up to {us} us each, {'a new start after every ' + str(renew) if renew else 'no new start'}: {worst:.1f} us at worst of 200 streams (10 us: the parts left out are the right ones; 25: a half is whole)")
if os.environ.get("LONG"):  # (6 minutes)
    ok &= check("0.9 s: the 15 bits of a tune's sample go round twice", Chip(tunes=every(20, 42.1), ms=900).run(), 20)
sys.exit(0 if ok else 1)
