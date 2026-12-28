#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""The program for the PSM, the small processor in the chip's Wi-Fi MAC: ddc.py | psm.py makes ddc.bin.

It takes the capture ring (20 MS/s), moves what is at LO + 5 MHz to 0 Hz, sums four samples to one and writes 5 MS/s of 8-bit
I/Q. The receiver's own spike at the LO, and what mirrors about it, end up outside. Verified against the ring, word for word.

  ring     words 0 to 4095 of the sample memory: I in bits 12:0, Q in 28:16 (capture source 8)
  output   words 4096 to 8191, bytes I Q I Q. REPORT = words written, 16 bits
  shared memory 0: the farthest it was behind the ring, in samples; 1: times it was lapped

x[n] * (-j)^n is only a choice of I or Q and a sign, so a sum of four costs 8 additions. Sums are kept modulo 2^13 and cut to
bits SHIFT to SHIFT + 7: a signal over full scale wraps, it does not clip. A block of 64 samples is copied into shared memory
by the MAC's copy engine while the one before is worked on: 16 results in 512 cycles at 164 MHz, with some 10 % to spare.

  ddc.py [SHIFT [count]]   count: every second result is a running number instead, for tests of the way to the host

How to read the ring, the copy engine and .rest: docs/psm.md of cyw43-fun (MIT, (c) 2026 Vladimir Smitka)."""
import sys

SHIFT = int(sys.argv[1]) if len(sys.argv) > 1 else 4
COUNT = "count" in sys.argv
B = 64      # samples a block
BUF = 0x40  # shared memory, in words of 16 bits

print("""
MAXLAG = [0]
LATE   = [1]
place = r1
out   = r2
words = r3
lag   = r4
ai    = r5
aq    = r6
t     = r7
u     = r8
M     = r9
S     = r10
num   = r11
LIM   = r12
    mov 0x0FFF, M
    mov 0x7FFF, S
    mov 0, words
    mov 0x4000, out
    mov 0, num
    mov 3900, LIM""")
print(f"""begin:
    and NEWEST, M, place
    nand place, {B - 1}, place
wait:
    jne ASK, 0, rest
    sub NEWEST, place, lag
    and lag, M, lag
    jl lag, {B + 4}, wait""")


def result(a, half):
    """Four samples at shared memory a -> one result in this half of the output word"""
    def i(n):
        return f"[{a + 2 * n}]"

    def q(n):
        return f"[{a + 2 * n + 1}]"
    if COUNT and half:
        return """    mov num, SAMPLE_HIGH
    add num, 1, num"""
    return f"""    add {i(0)}, 0, ai
    add ai, {q(1)}, ai
    sub ai, {i(2)}, ai
    sub ai, {q(3)}, ai
    add {q(0)}, 0, aq
    sub aq, {i(1)}, aq
    sub aq, {q(2)}, aq
    add aq, {i(3)}, aq
    srx 7, {SHIFT}, ai, 0, t
    srx 7, {SHIFT}, aq, 0, u
    orx 7, 8, u, t, {"SAMPLE_HIGH" if half else "SAMPLE_LOW"}"""


def block(name, this, other, following):
    """Starts the copy of the next block to `this`, works on the one in `other`"""
    print(f"""{name}:
    mov 0, COPY_ON
    mov {2 * this}, COPY_TO
    mov place, COPY_FROM
    mov {4 * B}, COPY_BYTES
    mov 0x805, COPY_ON
    add place, {B}, place
    and place, M, place""")
    for k in range(0, B, 8):
        print("    mov out, SAMPLE")
        print(result(other + 2 * k, 0))
        print(result(other + 2 * k + 8, 1))
        print("    add out, 4, out")
    print(f"""    and out, S, out
    orx 0, 14, 1, out, out
    add words, {B // 8}, words
    mov words, REPORT
{name}_busy:
    jext 0x2F, {name}_busy
{name}_wait:
    jne ASK, 0, rest
    sub NEWEST, place, lag
    and lag, M, lag
    jl lag, {B + 4}, {name}_wait
    jle lag, MAXLAG, {name}_fine
    mov lag, MAXLAG
{name}_fine:
    jl lag, LIM, {following}
    add LATE, 1, LATE
    jmp begin""")


block("a", BUF, BUF + 2 * B, "b")
block("b", BUF + 2 * B, BUF, "a")
print("""rest:
    .rest begin""")
