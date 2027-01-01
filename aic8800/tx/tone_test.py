#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Offline check of tone.c: its machine code in an emulator (Python's unicorn) with a model of the clock, the MAC's state and plain
# registers. Checked: every register is as before at the end; the output stage is touched only when asked for, is on for no more
# than 2.3 ms and off before the rest is put back; settings beyond the limits change nothing; interrupts are off while it sends and as
# before at the end; the recorder ends stopped. Not the chip: what the registers do is the board's to show. It builds tone.c first.
import os, struct, subprocess, sys

try:
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
    from unicorn.arm_const import UC_CPU_ARM_CORTEX_M4, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PRIMASK
except ImportError:
    print("tone_test: no unicorn here (pip install unicorn): not checked")
    sys.exit(77)
here = os.path.dirname(os.path.abspath(__file__))
subprocess.run([os.path.join(here, "build.sh")], check=True, stdout=subprocess.DEVNULL)
code = open(os.path.join(here, "build", "tone.bin"), "rb").read()
CODE, RES, WORDS, PAR, ARG, BACK, ORIG = 0x171000, 0x174000, 0x174600, 0x174800, 0x174F00, 0x300000, 0x152518
TONE, OUT, STATE, CY, US, END, CTL = 0x4034206C, 0x40344088, 0x40320038, 0x4032011C, 0x40320120, 0x40342228, 0x40342004
TICK = 12  # cycles that pass with each look at a clock


def run(words, par, rests=True, flip=0, start=1000, stage=0x01000000, mask=0, stuck=False):
    u = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M4)
    for at, size in ((0x100000, 0x100000), (0x200000, 0x10000), (BACK, 0x1000), (0x40300000, 0x100000)):
        u.mem_map(at, size)
    for at in range(0x40340000, 0x40346000, 4):  # every register a value of its own; FLIP: the opposite one, so that each bit is seen to be put back
        u.mem_write(at, struct.pack("<I", (at * 2654435761 ^ flip) & 0xFFFFFFFF))
    for at, v in ((OUT, stage), (STATE, 0x33), (END, 0x80000000 if stuck else 0)):
        u.mem_write(at, struct.pack("<I", v))
    u.mem_write(CODE, code)
    u.mem_write(ORIG, b"\x70\x47")
    u.mem_write(WORDS, struct.pack("<%dI" % len(words), *words))
    u.mem_write(PAR, struct.pack("<6I", *par))
    u.mem_write(ARG, struct.pack("<I", 0x174FF0))
    now = [start]
    open_ = []  # writes to the tone or the output stage with interrupts on
    log = []
    before = bytes(u.mem_read(0x40340000, 0x6000))

    def read(u, kind, at, size, value, data):
        if at in (CY, US):
            now[0] += TICK
            u.mem_write(at, struct.pack("<I", (now[0] if at == CY else now[0] // 240) & 0xFFFFFFFF))

    def write(u, kind, at, size, value, data):
        log.append((now[0], at, value & 0xFFFFFFFF))
        if at in (TONE, OUT) and not u.reg_read(UC_ARM_REG_PRIMASK):
            open_.append(at)

    def step(u, at, size, data):  # the delay loop and the writes take time as well
        now[0] += 1
        if at == ORIG:
            u.reg_write(UC_ARM_REG_R0, 0)

    mac = [3]  # where the MAC is: the low half of its register, which a write does not change

    def state(u, kind, at, size, value, data):
        if rests:
            mac[0] = struct.unpack("<I", u.mem_read(STATE, 4))[0] >> 4 & 15
        u.mem_write(STATE, bytes([u.mem_read(STATE, 1)[0] & 0xF0 | mac[0]]))

    u.hook_add(UC_HOOK_MEM_READ, read, begin=CY, end=US + 3)
    u.hook_add(UC_HOOK_MEM_READ, state, begin=STATE, end=STATE + 3)
    u.hook_add(UC_HOOK_MEM_WRITE, write, begin=0x40320000, end=0x40345FFF)
    u.hook_add(UC_HOOK_CODE, step, begin=CODE, end=CODE + len(code))
    u.reg_write(UC_ARM_REG_SP, 0x20F000)
    u.reg_write(UC_ARM_REG_LR, BACK | 1)
    u.reg_write(UC_ARM_REG_R0, 0)
    u.reg_write(UC_ARM_REG_R1, ARG)
    u.reg_write(UC_ARM_REG_PRIMASK, mask)
    u.emu_start(CODE | 1, BACK, timeout=20000000)
    after = bytearray(u.mem_read(0x40340000, 0x6000))
    after[0x2004:0x2008] = before[0x2004:0x2008]  # the recorder, which ends stopped
    ctl = [v for _, at, v in log if at == CTL]
    kept = before == bytes(after) and u.reg_read(UC_ARM_REG_PRIMASK) == mask and not open_ and (not ctl or ctl[-1] == 0)
    return struct.unpack("<9I", u.mem_read(RES, 36)), log, kept, mac[0]


def check(name, ok):
    print("%-70s %s" % (name, "ok" if ok else "WRONG"))
    return ok


def main():
    w, good = [1 << 28 | i << 12 | 0x100 for i in range(128)], True
    for name, par in (("a word a microsecond", (128, 240, 0, 480000, 0x60)), ("as fast as it goes", (128, 0, 0, 480000, 0x60)),
                      ("by turns", (128, 0, 7, 480000, 0x60)), ("one word", (1, 48000, 0, 480000, 0x40))):
        r, log, same, state = run(w, (*par, 0))
        good &= check(name + ": done, all put back, the output stage not touched", r[0] == 0x600D and same and state == 3 and not any(at == OUT for _, at, _ in log))
        good &= check("   and from the opposite values", run(w, (*par, 0), flip=0xFFFFFFFF)[2])
        sent = [v for _, at, v in log if at == TONE]
        good &= check("   the words in their order", sent[:-1] == [w[i % par[0]] for i in range(r[4])] and r[4] > 5)
        r, log, same, state = run(w, (*par, 0x81))
        out = [(t, v) for t, at, v in log if at == OUT]
        good &= check("   on the air: on once, off once, all put back", r[0] == 0x600D and same and [v for _, v in out] == [0x01700081, 0x01000000])
        on = [i for i, x in enumerate(log) if x[1] == OUT]
        good &= check("   at amplitude 0 when it goes on and off; %.2f ms" % ((out[1][0] - out[0][0]) / 240e3), log[on[0] - 1][1:] == (TONE, 1 << 28) and log[on[1] - 1][1:] == (TONE, 1 << 28) and out[1][0] - out[0][0] < 2.3 * 240e3)
    for name, par in (("no words", (0, 240, 0, 480000, 0x60, 0)), ("129 words", (129, 240, 0, 480000, 0x60, 0)), ("longer than 2 ms", (1, 240, 0, 480001, 0x60, 0)),
                      ("a period over 0.2 ms", (1, 48001, 0, 480000, 0x60, 0x81)), ("turns that make a round too long", (128, 0, 123, 480000, 0x60, 0x81)), ("turns that overflow", (128, 0, 0x55555555, 480000, 0x60, 0x81)),
                      ("gain step 14", (1, 240, 0, 480000, 0x60, 0x8E)), ("the output stage without bit 7", (1, 240, 0, 480000, 0x60, 0x41)), ("more than its low byte", (1, 240, 0, 480000, 0x60, 0x181))):
        r, log, same, _ = run(w + [0], par)
        good &= check("refused: " + name, r[0] == 0 and not log)
    for name, k in (("with a clock that wraps meanwhile", dict(start=2**32 - 300000)), ("with interrupts off already", dict(mask=1)), ("with a recorder that does not end", dict(stuck=True))):
        for mode in ((128, 240, 0), (128, 0, 0), (128, 0, 7)):
            r, log, same, state = run(w, (*mode, 480000, 0x60, 0x81), **k)
            out = [(t, v) for t, at, v in log if at == OUT]
            good &= check("on the air %s, period %d, turns %d" % (name, *mode[1:]), r[0] == 0x600D and same and state == 3 and [v for _, v in out] == [0x01700081, 0x01000000] and 1.9 < (out[1][0] - out[0][0]) / 240e3 < 2.3)
    for bit in (26, 27, 29, 30, 31):
        r, log, same, _ = run(w[:5] + [w[5] | 1 << bit] + w[6:], (128, 240, 0, 480000, 0x60, 0x81))
        good &= check("refused: a word with bit %d" % bit, r[0] == 0 and not log and same)
    for output in (0, 0x81):
        r, log, same, _ = run(w, (128, 240, 0, 480000, 0x60, output), stage=0x01700081)
        good &= check("refused: the output stage is on already, %s" % ("asked for" if output else "not asked for"), r[0] == 0x1D20 and not log and same)
    r, log, same, _ = run(w, (1, 240, 0, 480000, 0x60, 0x81), rests=False)
    good &= check("the MAC does not come to rest: nothing but its state and its interrupt", r[0] == 0x1D1E and same and {at for _, at, _ in log} == {STATE, 0x40328070})
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
