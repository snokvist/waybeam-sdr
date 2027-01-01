// SPDX-License-Identifier: GPL-2.0-only
// Where a write to the tone's register may fall: ../TX.md, "The jumps of the phase"
#define TICK 0xe000e018 // SysTick: it counts down, 24 bits
#define TICK_CTL 0xe000e010 // 5: on, by the processor's clock, no interrupt. The firmware leaves it off
#define TICK_TOP 0xe000e014
#define NOW (0u - R(TICK)) // up; only its low 24 bits count
#define BEFORE(due) ((int)(((due) - NOW) << 8) >> 8) // cycles until DUE, within 35 ms
#define LIVE 0x40342238 // the recorder's sample of the moment; 0x10001 when the read falls on one of the three places that a cycle can have
                        // against the transmitter's clock (240 and 160 MHz)
static __attribute__((noinline)) u32 mark(void) { // that place, modulo 3 of NOW; 3: not clear
  u32 bad[3] = {0, 0, 0}, all[3] = {0, 0, 0}, i, t, x;
  for (i = 0; i < 96; i++) {
    __asm__ volatile("ldr %1, [%3]\n ldr %0, [%2]" : "=&l"(t), "=&l"(x) : "l"(TICK), "l"(LIVE) : "memory");
    const u32 k = (0u - t) % 3;
    all[k]++;
    bad[k] += x == 0x10001;
    for (u32 w = i * 5 % 7; w--;)
      __asm__ volatile("nop");
  }
  for (i = 0; i < 3; i++)
    if (all[i] > 5 && bad[i] == all[i] && !bad[(i + 1) % 3] && !bad[(i + 2) % 3] && all[(i + 1) % 3] > 5 && all[(i + 2) % 3] > 5)
      return i;
  return 3;
}

static __attribute__((noinline)) void until(u32 due) { // within a few cycles
  int d;
  while ((d = BEFORE(due)) > 60)
    ;
  u32 k = d > 0 ? (u32)(d * 21846) >> 16 : 0; // a third: turns of three cycles
  if (k)
    __asm__ volatile("until_turn: subs %0, #1\n bne until_turn" : "+r"(k) : : "cc"); // (named for video_test.py)
}

// EIGHTS x 8 frequencies to the register, the first P[-1], from DUE on: 18 cycles each, the eighth 30, every write on its cycle. After a write no read
// can begin for some 9 cycles, so all reading is in the long one: the next eight, then the time; what is left of it is a jump into seven NOPs.
// So the SDIO part, which writes into the same memory, may hold that up by some cycles and nothing is late. When it is held up for longer, the eight begin
// late, and on any place: then the next two gaps are shorter, by 3 and 7 cycles at most, until all is on its cycle again. Two writes at most are on a bad place
// so, if it was 10 cycles or less, and not all eight and some of the next. Returned: how late the last was
#define GAP(n) ".rept " #n "\n nop\n .endr\n"
#define FILL(w) " .rept " #w "\n mov.w r12, r12\n .endr\n .rept 12\n mov.n r12, r12\n .endr\n" // measured: a gap has the cycles of its 18 instructions only if it is a multiple of 8 bytes long, 48
#define PUT " str.w %[x], [%[reg]]\n"
#define LOW(r) " ubfx %[x], %[" #r "], #0, #14\n orr.w %[x], %[on], %[x], lsl #12\n"
#define HIGH(r) " lsr.w %[x], %[" #r "], #16\n orr.w %[x], %[on], %[x], lsl #12\n"
#define EIGHT 156 // cycles
// A gap of 18 cycles that begins with a jump over some of its NOPs: JUMP is what the jump itself takes, and the rest is filled up, to a multiple of 8 bytes for both gaps
#ifndef JUMP
#define JUMP 6 // as the one before the first write seems to take (with what it waits for): NOT measured for these two yet
#endif
#define WIDE(n) " .rept " #n "\n mov.w r0, r0\n .endr\n"
#define SHORT(n) " .rept " #n "\n mov.n r0, r0\n .endr\n"
#if JUMP == 6
#define TAIL1 WIDE(1)
#define TAIL2 SHORT(1)
#define FILL3 " mov.w r0, r0\n" SHORT(14) // (the second gap is 4 bytes short of it)
#elif JUMP == 5
#define TAIL1 SHORT(2)
#define TAIL2 WIDE(1) SHORT(1)
#define FILL3 FILL(3)
#elif JUMP == 4
#define TAIL1 WIDE(3)
#define TAIL2 SHORT(3)
#define FILL3 FILL(3)
#elif JUMP == 3
#define TAIL1 WIDE(2) SHORT(2)
#define TAIL2 WIDE(3) SHORT(1)
#define FILL3 FILL(3)
#endif
#define SKIP(bits) " usat.w r12, #" #bits ", %[y], lsl #1\n add pc, r12\n nop\n" // over as many NOPs as Y says, 0 to 3 or 7
#define LEAD 35 // cycles before the first at which the loop is begun: with 32 to 38 the first is on its cycle already (measured)
#define LATE (-17) // what points() returns when all was in time
static __attribute__((noinline, unused)) int points(const volatile unsigned short *p, u32 on, u32 due, u32 eights) {
  register u32 a __asm__("r8"), b __asm__("r9"), c __asm__("r10"), d __asm__("r11");
  u32 at = 12 - due, x = on | (u32)p[-1] << 12, y; // (as SysTick counts)
  until(due - LEAD);
  __asm__ volatile(".p2align 3\n points_from: 2: ldmia.w %[p]!, {r8, r9, r10, r11}\n ldr.w %[y], [%[tick]]\n sub.w %[y], %[at], %[y]\n sbfx %[y], %[y], #0, #24\n usat r12, #4, %[y], lsl #1\n"
                   " add pc, r12\n nop\n" GAP(7) " mov.n r12, r12\n" PUT
                   LOW(a) " subs.n %[y], #7\n subs.n %[at], #156\n subs.n %[n], #1\n" SKIP(3) SHORT(3) " sub.w %[y], %[y], #3\n" TAIL1 PUT
                   HIGH(a) SKIP(4) SHORT(7) TAIL2 PUT LOW(b) FILL3 PUT HIGH(b) FILL(3) PUT LOW(c) FILL(3) PUT HIGH(c) FILL(3) PUT LOW(d) FILL(3) PUT
                   HIGH(d) " bne.w 2b\n points_to:\n"
                   : [p] "+r"(p), [n] "+l"(eights), [at] "+l"(at), [x] "+r"(x), [y] "=&l"(y), [a] "=&r"(a), [b] "=&r"(b), [c] "=&r"(c), [d] "=&r"(d)
                   : [on] "r"(on), [tick] "l"(TICK), [reg] "r"(TONE) : "r12", "cc", "memory");
  return -BEFORE(12 - at);
}
