#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# video.c in an emulator (unicorn) with models of the clock, the MAC and the SDIO part: is the frame PAL's, is a missing line black, does it end
# with the output stage off, and does every buffer of the host's go back? Time goes on by 3 cycles a turn of until() and 6 a read of a register or the timer: the real times are measured on the chip.
import os, random, struct, subprocess, sys
from multiprocessing import Pool
from unicorn import *
from unicorn.arm_const import *

os.chdir(os.path.dirname(os.path.abspath(__file__)))  # (build.sh first)
SD, TONE, OUT, STATE, CTL = 0x40240000, 0x4034206C, 0x40344088, 0x40320038, 0x40342004
POOL, DSC, N = 0x1A0000, 0x19E000, 127
BLANK, SYNC, EDGES = 100, 20, (88, 60, 32)
LINE = 15360
AT = {l.split()[2]: int(l.split()[0], 16) for l in subprocess.run(["nm", "build/video.elf"], capture_output=True, text=True).stdout.splitlines()}
SIZE = {l.split()[3]: int(l.split()[1], 16) for l in subprocess.run(["nm", "-S", "build/video.elf"], capture_output=True, text=True).stdout.splitlines() if len(l.split()) == 4}
TURN, FROM, TO = AT["until_turn"], AT["points_from"], AT["points_to"]
ENTRY = 21  # cycles from until() to the loop: with 19 to 24 the first write is in its place, a window as wide as the chip's (leads of 32 to 38)
SLOW, SHARED = 0, 20  # as an earlier program's delays on the chip say: cycles more for a read of the chip's RAM outside the loop; for one of the host's packets and their list, which the SDIO part uses too
PLACE = 2  # where the transmitter's clock is against the processor's, modulo 3


class Chip:
    def __init__(self, send, lines, output=0x81, amp=0x100, message_at=None, stuck=False, hold=None, rate=0, clock=True, hz=240, stage=0x01000000):
        u = self.u = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M4)
        for a, n in ((0x100000, 0x100000), (0x200000, 0x10000), (0x300000, 0x1000), (0x40200000, 0x200000), (0xE000E000, 0x1000)):
            u.mem_map(a, n)
        u.mem_write(0x171000, open("build/video.bin", "rb").read())
        u.mem_write(0x152518, b"\x70\x47")
        for i in range(N):
            self.put(DSC + 16 * i, POOL + 1600 * i), self.put(DSC + 16 * i + 4, DSC + 16 * (i + 1) if i < N - 1 else 0)
        self.put(0x1879D4, DSC + 16 * (N - 1)), self.put(SD + 0x150, DSC), self.put(SD + 0x154, N)
        for i in range(0x40342000, 0x40342300, 4):
            self.put(i, 0x5A000000 | i & 0xFFFF)
        self.put(0x40342228, 0), self.put(OUT, stage), self.put(STATE, 0x33), self.put(0x40340010, 0), self.put(0xE000E010, 0), self.put(0xE000E014, 0x1387F)
        self.send, self.now, self.next, self.pend, self.log, self.err, self.locks = send, 0, 0, [], [], [], set()
        self.message_at, self.stuck, self.full, self.over, self.exact, self.wrote, self.looks, self.last, self.after = message_at, stuck, None, False, False, 0, 0, 0, 0
        u.mem_write(0x174800, struct.pack("<9I", lines, output, amp, rate, BLANK, SYNC, *EDGES))
        self.put(0x174F00, 0x174FF0)
        self.clock, self.hz, self.open = clock, hz, 0  # (whether the transmitter's is to be found; the processor's; writes to the transmitter with interrupts on)
        self.idle = self.asked = None
        self.went = self.put8 = self.slip = False
        self.hold, self.held = hold, []  # (the SDIO part is in the way of a group's read: by how many cycles)
        self.before = {a: self.get(a) for a in list(range(0x40342000, 0x40342300, 4)) + [OUT, 0x40340010]}
        u.hook_add(UC_HOOK_CODE, self.step, begin=TURN, end=TURN)
        u.hook_add(UC_HOOK_CODE, self.cycles, begin=FROM, end=TO - 1)
        u.hook_add(UC_HOOK_CODE, self.other, begin=0x171000, end=0x172000)
        u.hook_add(UC_HOOK_MEM_READ, self.ram, begin=0x100000, end=0x1FFFFF)
        u.hook_add(UC_HOOK_MEM_READ, self.read, begin=0x40200000, end=0x403FFFFF)
        u.hook_add(UC_HOOK_MEM_WRITE, self.write, begin=0x40200000, end=0x403FFFFF)
        u.hook_add(UC_HOOK_MEM_READ, self.tick, begin=0xE000E018, end=0xE000E01B)
        u.reg_write(UC_ARM_REG_SP, 0x20F000), u.reg_write(UC_ARM_REG_LR, 0x300001), u.reg_write(UC_ARM_REG_R1, 0x174F00)
        u.emu_start(0x171001, 0x300000)
        self.res = struct.unpack("<24I", u.mem_read(0x174000, 96))

    def get(self, a):
        return struct.unpack("<I", self.u.mem_read(a, 4))[0]

    def put(self, a, v):
        self.u.mem_write(a, struct.pack("<I", v & 0xFFFFFFFF))

    def step(self, u, a, n, x):
        self.now += 3
        self.last = 0

    def other(self, u, a, n, x):  # all but until() and the way from it to the loop's end (ENTRY): a cycle an instruction, two more when it goes elsewhere
        if AT["until"] <= a < AT["until"] + SIZE["until"] or AT["points"] <= a < TO:
            self.after = a + n
            return
        self.now += 1 if a == self.after else 3
        self.after = a + n

    def ram(self, u, k, a, n, v, x):
        if not AT["points"] <= self.u.reg_read(UC_ARM_REG_PC) < TO:
            self.now += SHARED if a >= DSC else SLOW

    def cycles(self, u, a, n, x):  # the processor's own, as measured: the jump into the NOPs 3 (so that the long gap can be 22 at the least), a branch there 2, the loop's 3, the load of four words 5, a read after a write waits 9
        h = struct.unpack("<H", u.mem_read(a, 2))[0]
        if h & 0xFFF0 == 0xE8B0:
            self.now = max(self.now, self.wrote + 9) + 5
            h = self.hold(len(self.held)) if self.hold else 0
            self.now += h
            self.held.append(h)
        else:
            self.now += 3 if h & 0xFF87 == 0x4487 else 2 if h & 0xF800 == 0xE000 else 3 if a == TO - 4 else 1
        if self.went:  # to 2 or 4 bytes after a multiple of 8: that costs a cycle, and only after the next write (measured)
            self.slip = a % 8 in (2, 4)
        elif self.put8:
            self.now += self.slip
            self.slip = False
        self.went = h & 0xFF87 == 0x4487 or h & 0xF800 == 0xE000
        self.put8 = h & 0xFFF0 == 0xF8C0
        if a == FROM and self.last != TO - 4:
            self.now += ENTRY
        self.last = a
        self.exact = True

    def deliver(self):  # as many of the host's as fit, 20 in a chain at most; it gives up when there was no room for 50 ms
        if self.get(SD + 0x154) & 0xFF > 2:
            self.full = None
        elif self.full is None:
            self.full = self.now
        elif self.now - self.full > 50000 * 240:
            self.over = True
        if self.over:
            return
        while len(self.pend) < 4:
            chain = []
            while self.get(SD + 0x154) & 0xFF > 2 and len(chain) < 20:
                p = self.send(self.next, self.now)
                if p is None:
                    break
                self.next += 1
                d = self.get(SD + 0x150)
                nx = self.get(d + 4)
                if not nx:
                    self.err.append("the free list ends early")
                    return
                self.u.mem_write(self.get(d), p)
                self.put(SD + 0x150, nx), self.put(SD + 0x154, self.get(SD + 0x154) - 1)
                chain.append(d)
            if not chain:
                return
            self.put(chain[-1] + 4, 0)
            self.pend.append(chain)

    def tick(self, u, k, a, n, v, x):
        self.now += 0 if self.exact else 6
        self.exact = False
        self.put(a, -self.now & 0xFFFFFF)

    def read(self, u, k, a, n, v, x):
        self.now += 6
        if a == 0x4032011C:
            self.put(a, self.now)
        elif a == 0x40320120:
            self.now += 40
            self.put(a, self.now // self.hz)
        elif a == 0x40342238:
            self.looks += 1
            self.now += self.looks * self.looks % 5  # (the chip's reads do not take the same time each)
            self.put(a, 0x10001 if self.clock and (self.now + 7) % 3 == PLACE else 0x1230456)
        elif a == SD + 0x1C:
            if 1 not in self.locks:
                self.deliver()
            self.put(a, (0x400 if self.pend else 0) | (0x100 if self.message_at and self.now > self.message_at else 0))
            if self.pend:
                c = self.pend[0]
                self.put(SD + 0x188, c[0]), self.put(SD + 0x18C, c[-1]), self.put(SD + 0x190, len(c))
        elif a == SD + 0x148:
            self.put(a, 0)
        elif a == STATE:
            self.put(a, 3 if self.stuck else self.get(a) & 0xF0 | self.get(a) >> 4 & 15)

    def write(self, u, k, a, n, v, x):
        v &= 0xFFFFFFFF
        self.now += 0 if self.exact else 1
        self.exact = False
        if a == TONE:
            self.wrote = self.now
        if a in (TONE, OUT, CTL):
            self.log.append((self.now, a, v))
            self.open += not self.u.reg_read(UC_ARM_REG_PRIMASK)
        elif a == 0x40328070:
            self.idle = v
        elif a == STATE:
            self.asked = v
        elif a == SD + 0x148:
            self.locks.add(v)
        elif a == SD + 0x14C:
            self.locks.discard(v)
        elif a == SD + 0x18:
            self.pend.pop(0)
        elif a in (SD + 0x150, SD + 0x154) and 1 not in self.locks:
            self.err.append("the free list without its lock")

    def sent(self):  # the tone's words from the first blank on: before it, the one that the recorder listens to
        t = [(a, v) for a, r, v in self.log if r == TONE and v & 0xFFF and v != self.before[TONE]]
        while t and t[0][1] >> 12 & 0x3FFF != BLANK:
            t.pop(0)
        return t

    def free(self):  # the list's length, and whether it is sound
        d, seen, last = self.get(SD + 0x150), set(), 0
        while d and d not in seen:
            seen.add(d)
            last, d = d, self.get(d + 4)
        return len(seen), len(seen) == self.get(SD + 0x154) == N and last == self.get(0x1879D4)


def rows():  # the numbers of a stream's picture lines
    f = 0
    while True:
        for first in (22, 334):
            for r in range(288):
                yield f * 625 + first + r
        f += 1


def packet(number):
    return struct.pack("<IH", number, 0) + b"".join(struct.pack("<H", 200 + (number * 7 + i) % 3000) for i in range(704)) + bytes(118)


def sender(start=0, lost=(), until=10**9, hold=None):
    g, have = rows(), []
    for _ in range(start):
        next(g)

    def send(i, now):
        while len(have) <= i:
            n = next(g)
            while n in lost:
                n = next(g)
            have.append(n)
        if have[i] >= until or hold and hold[0] < now < hold[1]:
            return None
        return packet(have[i])
    return send


def pulses(c):  # the sync's pulses: (start, length), by the middle of their edges; and what each picture line showed
    out, down, show, word = [], None, {}, lambda w: w >> 12 & 0x3FFF
    t = [(a, word(v)) for a, v in c.sent()]
    for i, (a, w) in enumerate(t):
        if w == SYNC:
            down = down or a
        elif down and w == BLANK:
            out.append((down - 27, a - down)), (down := None)
    return out, t


def case(name):
    bad = []
    ok = lambda x, what: x or bad.append(what)
    if name == "a frame and a half":
        c = Chip(sender(), 940)
        p, t = pulses(c)
        t0 = p[0][0]
        # what PAL says: from line 22 on
        want = []
        for k in range(940):
            line = (22 + k) % 625
            for h in (0, 1):
                i = (2 * line + h + 5) % 625
                if i < 15:
                    want.append((k * LINE + h * LINE // 2, LINE // 2 - 1128 if 5 <= i < 10 else 564))
                elif h == 0:
                    want.append((k * LINE, 1128))
        ok(len(p) == len(want), "%d pulses, not %d" % (len(p), len(want)))
        off = max(abs(a - t0 - b) for (a, _), (b, _) in zip(p, want))
        long = max(abs(a - b) for (_, a), (_, b) in zip(p, want))
        ok(off < 40 and long < 40, "an edge %d cycles off, a pulse %d" % (off, long))
        pic = [w for _, w in t if w >= 200]
        g = rows()
        exp = [200 + (n * 7 + i) % 3000 for n in (next(g) for _ in range(c.res[2])) for i in range(704)]
        ok(pic == exp, "the points are not the host's")
        ok(c.res[1] == 940 and c.res[2] == 288 + 288 + 940 - 625 + 0 - (0 if 940 > 625 + 288 else 0) or c.res[3] == 0, "%d lines, %d shown" % c.res[1:3])
        when = [a for a, v in c.sent() if v >> 12 & 0x3FFF >= 200]
        ok(len(when) % 704 == 0 and all(b - a == (30 if i % 8 == 7 else 18) for k in range(0, len(when), 704) for i, (a, b) in enumerate(zip(when[k : k + 703], when[k + 1 : k + 704]))), "the points are not 18 cycles apart, every eighth 30")
        ok(len({a % 3 for a in when}) == 1, "the points are not all on one place of the transmitter's clock")
        fall = [a for (a, _), k in zip(p, want) if k[1] == 1128 and ((22 + k[0] // LINE) % 625 in range(22, 310) or (22 + k[0] // LINE) % 625 in range(334, 622))]
        first = {x - y for x, y in zip(when[::704], fall)}
        ok(len(fall) == len(when) // 704 and max(first) - min(first) <= 1 and c.res[21] == 0, "a line's first point %d to %d cycles after the sync, late by %d" % (min(first), max(first), c.res[21]))
        edges = [a for a, v in c.sent()[1:] if v >> 12 & 0x3FFF < 200]
        ok({(a - when[0]) % 3 for a in edges} == {0}, "the sync's edges are on another place than the points")
        for off in (0, 1, 2):  # wherever that clock is, the same distance from it
            global PLACE
            PLACE = off
            d = Chip(sender(), 30)
            ok((d.sent()[5][0] - off) % 3 == (when[0] - 2) % 3, "the place was not found")
        PLACE = 2
        ok(c.res[3] == 0 and c.res[4] == 0 and c.res[5] == 1, "empty %d, late %d, why %d" % c.res[3:6])
    elif name == "the sender's own packets":
        f = "build/test-%d.pk" % os.getpid()
        subprocess.run(["build/vtx-pc", "--dump", f, "--frames", "1", "--bars"], check=True, capture_output=True)
        d = open(f, "rb").read()
        os.unlink(f)
        c = Chip(lambda i, now: d[i * 1536 + 4 : (i + 1) * 1536] if i < 576 else None, 60)
        low = c.res[2] and {v & ~0x3FFF000 for _, r, v in c.log if r == TONE and v & 0xFFF and v != c.before[TONE]}
        ok(low == {1 << 28 | 0x100}, "words with other bits than the frequency's, the amplitude and on: %s" % [hex(v) for v in low or ()][:4])
        want = [x for i in range(60) for x in struct.unpack("<704H", d[i * 1536 + 10 : i * 1536 + 1418])]
        ok(c.res[2] == 60 and max(want) < 0x4000 and {x >> 13 for x in want} == {0, 1}, "the sender's points: up to %x" % max(want))
    elif name == "the SDIO part holds the reads up":
        for most, seed in ((8, 4), (20, 5)):  # as long as the long gap makes up for (a line's first group has less of it); and longer, one at a time
            r = random.Random(seed)
            c = Chip(sender(), 60, hold=lambda i: r.randint(1, most) if not i % 4 and r.random() < .4 else 0)
            t = [(a, v >> 12 & 0x3FFF) for a, v in c.sent()]
            when = [a for a, w in t if w >= 200]
            g = rows()
            ok([w for _, w in t if w >= 200] == [200 + (n * 7 + i) % 3000 for n in (next(g) for _ in range(60)) for i in range(704)], "the points are not the host's")
            late = []
            for k in range(0, len(when), 704):
                d = [a - when[k] - (i // 8 * 156 + i % 8 * 18) for i, a in enumerate(when[k : k + 704])]
                base = min(d)  # (a line whose first group is late itself)
                late += [[x - base for x in d[i : i + 8]] for i in range(0, 704, 8)]
            ok(sum(x > 0 for x in c.held) > 200, "nothing was held up: this tests nothing")
            ok(all(len(set(x)) == 1 for x in late), "a group's points are not 18 cycles apart: %s" % [x for x in late if len(set(x)) > 1][:2])
            ok(all(x[0] % 3 == 0 for x in late), "a group is on another place: late by %s" % sorted({x[0] for x in late if x[0] % 3}))
            ok((max(x[0] for x in late) > 8 if most > 8 else True) and (most > 8 or not any(x[0] for i, x in enumerate(late) if i % 88)), "held up by %d at most, late by %d" % (most, max(x[0] for x in late)))
    elif name == "with the recorder on":
        c = Chip(sender(), 40, rate=0x40)
        ok(c.res[2] == 40 and c.res[5] == 1, "shown %d, why %d" % (c.res[2], c.res[5]))
        ok([v for _, r, v in c.log if r == CTL][-3:] == [0x341, 0x349, 0], "the recorder: %s" % [hex(v) for _, r, v in c.log if r == CTL])
    elif name == "the transmitter's clock is not found":
        c = Chip(sender(until=90), 100, clock=False)
        ok(c.res[5] == 7 and not c.res[1] and len(c.sent()) <= 1, "why %d, %d lines, %d words" % (c.res[5], c.res[1], len(c.sent())))  # (the blank's word, inside the chip)
        ok(all(v == 0x01000000 for _, r, v in c.log if r == OUT), "the output stage was switched")
    elif name == "the processor at another speed":
        c = Chip(sender(until=90), 100, hz=160)
        ok(c.res[5] == 6 and not c.log, "why %d, %d writes" % (c.res[5], len(c.log)))
    elif name == "the output stage is on already":
        for output in (0, 0x81):
            c = Chip(sender(until=90), 100, output=output, stage=0x01700081)
            ok(c.res[5] == 8 and not c.log and c.get(OUT) == 0x01700081, "why %d, %d writes" % (c.res[5], len(c.log)))
        return name, bad
    elif name == "lines lost on the way":
        lost = {30, 31, 90, 200}
        c = Chip(sender(lost=lost), 250)
        ok(c.res[3] == 4 and c.res[2] == 246, "empty %d, shown %d" % (c.res[3], c.res[2]))
        ok(len(pulses(c)[0]) == 250, "the sync was not kept")
    elif name == "the host stops":
        c = Chip(sender(until=150), 20000)
        ok(c.res[5] == 3 and c.res[1] < 1750, "why %d, after %d lines" % (c.res[5], c.res[1]))
    elif name == "the host is late for 60 lines, then goes on":
        c = Chip(sender(hold=(40 * LINE, 200 * LINE)), 288)
        ok(c.res[3] > 10 and c.res[4] > 10 and c.res[2] + c.res[3] == 288, "empty %d, too late %d, shown %d" % (c.res[3], c.res[4], c.res[2]))
        last = [w for _, w in pulses(c)[1] if w >= 200][-704:]
        ok(last == [200 + ((22 + 287) * 7 + i) % 3000 for i in range(704)], "it did not catch up")
    elif name == "a message ends it":
        c = Chip(sender(), 5000, message_at=100 * LINE)
        ok(c.res[5] == 2 and c.res[1] < 130, "why %d, after %d lines" % (c.res[5], c.res[1]))
    elif name == "no lines at all":
        c = Chip(lambda i, n: None, 100)
        ok(c.res[5] == 4 and not c.log, "why %d, %d writes" % (c.res[5], len(c.log)))
    elif name == "the MAC does not come to rest":
        c = Chip(sender(until=90), 100, stuck=True)
        ok(c.res[0] == 0x1D1E and not c.log, "done %x, %d writes" % (c.res[0], len(c.log)))
    elif name == "the output stage not asked for":
        c = Chip(sender(), 40, output=0)
        ok(all(v == 0x01000000 for _, r, v in c.log if r == OUT), "the output stage was switched")
        ok(c.res[2] == 40, "shown %d" % c.res[2])
    elif name.startswith("refused"):
        c = Chip(sender(until=90), **{"refused: 11 s": dict(lines=171875), "refused: gain step 5": dict(lines=50, output=0x85), "refused: stronger": dict(lines=50, output=0xC1), "refused: amplitude": dict(lines=50, amp=0x201)}[name])
        ok(c.res[0] == 0 and not c.log, "it ran")
        return name, bad
    o = [(i, v) for i, (_, r, v) in enumerate(c.log) if r == OUT]
    if len(o) == 2 and o[0][1] & 0x700000:
        ok(c.log[o[0][0] - 1][2] & 0xFFF == 0 and c.log[o[1][0] - 1][2] & 0xFFF == 0, "the output stage is switched with the tone on")
        ok(o[1][1] == 0x01000000, "the output stage stays on")
    elif c.log and "not asked" not in name and "not found" not in name:
        bad.append("the output stage: %s" % o)
    for a, v in c.before.items():
        if a not in (0x40342004, 0x40342228, 0x40342238) and c.get(a) != v:
            bad.append("%x: %x, was %x" % (a, c.get(a), v))
    ok(c.get(0xE000E010) == 0 and c.get(0xE000E014) == 0x1387F, "the processor's timer is not as it was")
    n, sound = c.free()
    ok(sound and not c.pend, "%d of %d buffers went back" % (n, N))
    ok(not c.err, str(c.err[:2]))
    ok(not c.locks, "the SDIO part stays locked: %s" % c.locks)
    ok(not c.open and not c.u.reg_read(UC_ARM_REG_PRIMASK), "interrupts: %d writes with them on, %d at the end" % (c.open, c.u.reg_read(UC_ARM_REG_PRIMASK)))
    ctl = [v for _, r, v in c.log if r == CTL]
    ok(not ctl or ctl[-1] == 0, "the recorder runs on")
    if c.res[0]:  # (the MAC was touched)
        ok(c.res[15] == 1 and c.asked == 0x30 and c.idle == 4, "the MAC: back %d, its interrupt %s" % (c.res[15], c.idle))
    ok(c.res[16] == c.res[17], "taken %d, given %d" % c.res[16:18])
    return name, bad


CASES = ["a frame and a half", "the sender's own packets", "the SDIO part holds the reads up", "with the recorder on", "the transmitter's clock is not found", "the processor at another speed", "the output stage is on already", "lines lost on the way", "the host stops", "the host is late for 60 lines, then goes on", "a message ends it", "no lines at all", "the MAC does not come to rest",
         "the output stage not asked for", "refused: 11 s", "refused: gain step 5", "refused: stronger", "refused: amplitude"]
if __name__ == "__main__":
    with Pool(8) as pool:
        r = pool.map(case, CASES, 1)
    for name, bad in r:
        print("%-50s %s" % (name, "ok" if not bad else "FAILED: " + "; ".join(bad[:4])))
    sys.exit(any(b for _, b in r))
