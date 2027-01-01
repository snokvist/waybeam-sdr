#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Offline check of pack() in stream.c: its machine code, run in an emulator (Python's unicorn: pip install unicorn), against the
# plain meaning of the format: for every value of a sample's top byte with nothing, all ones and anything in the bits below
# it and in its neighbour, for random words and several lengths. Also counts its loop as this chip was found to take it
# (FINDINGS.md): an instruction 1 cycle, a load of n words n + 2, a single store 2, the branch back 3. A count: the time on
# the chip is what the tool prints after every stream ("a half packed in ... us").
#   pack_test.py [stream.elf]      (without: builds stream.c with build.sh, which then also writes src/aic8800_fw.h anew)
import os, random, struct, subprocess, sys, tempfile

try:
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS
    from unicorn.arm_const import UC_CPU_ARM_CORTEX_M4, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_SP, UC_ARM_REG_LR
except ImportError:
    print("pack_test: no unicorn here (pip install unicorn): not checked")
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
RING, OUT, STACK, BACK = 0x100000, 0x1a8000, 0x200000, 0x300000
BASE = sym["entry"] & ~1 # (the program's first function: link.ld)


def nibble(byte):  # the top 8 of a sample's 12 bits, two's complement: clipped to +-512 of +-2048, in steps of 64
    return min(max(((byte ^ 0x80) - 0x60) >> 2, 0), 15)


def plain(words):
    out = []
    for i in range(0, len(words), 4):
        s = [(nibble(w >> 24), nibble(w >> 8 & 0xff)) for w in words[i:i + 4]]
        out.append(s[0][0] << 28 | s[2][0] << 24 | s[1][0] << 20 | s[3][0] << 16 | s[0][1] << 12 | s[2][1] << 8 | s[1][1] << 4 | s[3][1])
    return out


def run(words):
    mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    mu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M4)
    for at, size in ((BASE, 0x2000), (RING, 0x20000), (OUT, 0x10000), (STACK - 0x1000, 0x1000), (BACK, 0x1000)):
        mu.mem_map(at, size)
    mu.mem_write(BASE, code)
    mu.mem_write(RING, struct.pack(f"<{len(words)}I", *words))
    mu.mem_write(OUT, b"\xee" * (len(words) + 16))
    for r, v in ((UC_ARM_REG_R0, RING), (UC_ARM_REG_R1, OUT), (UC_ARM_REG_R2, RING + 4 * len(words)), (UC_ARM_REG_SP, STACK), (UC_ARM_REG_LR, BACK | 1)):
        mu.reg_write(r, v)
    mu.emu_start(sym["pack"] | 1, BACK)
    n = len(words) // 4
    got = list(struct.unpack(f"<{n}I", mu.mem_read(OUT, 4 * n)))
    assert mu.mem_read(OUT + 4 * n, 16) == b"\xee" * 16, "wrote past its end"
    return got


def cycles():  # of the loop, for 8 samples
    lines = subprocess.run([C + "objdump", "-d", "--no-show-raw-insn", elf], check=True, capture_output=True, text=True).stdout.split("<pack>:")[1].splitlines()
    ops = [l.split("\t", 1)[1] for l in lines if "\t" in l]
    first = next(i for i, o in enumerate(ops) if o.startswith("ldmia"))
    last = next(i for i, o in enumerate(ops) if o.startswith("bne"))
    n = sum(o.count("r") + o.count("sl") + o.count("fp") + 1 if o.startswith(("ldmia", "stmia")) else 2 if o.startswith("str") else 1 for o in ops[first:last]) + 3
    return n / sum(o.startswith("ldmia") for o in ops[first:last])


random.seed(1)
bad = 0
every = [b << 24 | (255 - b) << 8 | random.getrandbits(8) << 16 | random.getrandbits(8) for b in range(256)]  # the low bits are not to matter
low = [x for b in range(256) for x in (b << 24, b << 24 | 0xffffff, b << 8, b << 8 | 0xffff00ff, b << 24 | b << 8 | 0xff00ff, (b << 24 | b << 8) ^ 0x8000ffff)]
low += [0] * (-len(low) % 64)
for words in (every, low, [random.getrandbits(32) for _ in range(64)], [random.getrandbits(32) for _ in range(8 * 256)], [0xffffffff] * 64, [0] * 64):
    if run(words) != plain(words):
        bad += 1
        print(f"FAIL: {len(words)} samples")
print(f"pack: {'ok' if not bad else str(bad) + ' wrong'}; {cycles():.1f} cycles for 8 samples by count")
sys.exit(1 if bad else 0)
