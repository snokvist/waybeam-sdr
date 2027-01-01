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
// can begin for some 9 cycles, so all reading is in the long one: the next eight, then the time; what is left of it is a jump into eight NOPs.
// So the SDIO part, which writes into the same memory, may hold that up by 6 cycles (counted in the chip; eight NOPs, but two of them are needed already) and nothing is late. When it is held up for longer, all eight
// are late by a multiple of 3, and so on a good place: in the picture that is nothing. The next eight make up for 6 cycles of it.
// Measured, the time of each write for each of the jump's 32 places (../TX.md, "The jumps of the phase"):
// - a jump to 2 or 4 bytes after a multiple of 8 costs a cycle more, and not before the first write but after it: seven writes on the bad place. So
//   two NOPs are a branch over the next one instead, which takes their time and comes to 0 or 6 bytes after one;
// - a branch takes 2 cycles, and a gap has the cycles of its 18 instructions only if it is a multiple of 8 bytes long, 48.
#define GAP(n) ".rept " #n "\n nop\n .endr\n"
#define FILL(w) " .rept " #w "\n mov.w r12, r12\n .endr\n .rept 12\n mov.n r12, r12\n .endr\n"
#define PUT " str.w %[x], [%[reg]]\n"
#define LOW(r) " ubfx %[x], %[" #r "], #0, #14\n orr.w %[x], %[on], %[x], lsl #12\n"
#define HIGH(r) " lsr.w %[x], %[" #r "], #16\n orr.w %[x], %[on], %[x], lsl #12\n"
#define EIGHT 156 // cycles
// Where the jump goes, 2 bytes each: 0 to 22, late by 1 cycle and more: to where it is late by 3, 3, 6, 6, 6, 9 and so on; 23 to 31, in time: what is left.
// Later than 23 it begins anew, 32 cycles off: that is the other good place, and the line stays so to its end. Some 10 is the most that was seen
#define WAIT " .rept 7\n b.n 31f\n b.n 32f\n b.n 30f\n .endr\n b.n 31f\n b.n 32f\n nop\n nop\n b.n 27f\n b.n 28f\n 27: nop\n 28: nop\n b.n 31f\n 30: b.n 32f\n 31: mov.n r12, r12\n 32:\n"
#define LEAD 35 // cycles before the first at which the loop is begun: in the middle of those with which the first is on its cycle already
#define LATE (-17) // what points() returns when all was in time
static __attribute__((noinline, unused)) int points(const volatile unsigned short *p, u32 on, u32 due, u32 eights) {
  register u32 a __asm__("r8"), b __asm__("r9"), c __asm__("r10"), d __asm__("r11");
  u32 at = 35 - due, x = on | (u32)p[-1] << 12, y; // (as SysTick counts; its difference, doubled, in six bits is the jump's way)
  until(due - LEAD);
  __asm__ volatile(".p2align 3\n nop.w\n points_from: 2: ldmia.w %[p]!, {r8, r9, r10, r11}\n ldr.w %[y], [%[tick]]\n sub.w %[y], %[at], %[y]\n and.w %[y], %[six], %[y], lsl #1\n"
                   " add pc, %[y]\n nop\n" WAIT PUT
                   LOW(a) " sub.w %[at], %[at], #156\n subs.w %[n], %[n], #1\n" FILL(1) PUT
                   HIGH(a) FILL(3) PUT LOW(b) FILL(3) PUT HIGH(b) FILL(3) PUT LOW(c) FILL(3) PUT HIGH(c) FILL(3) PUT LOW(d) FILL(3) PUT
                   HIGH(d) " bne.w 2b\n points_to:\n"
                   : [p] "+r"(p), [n] "+r"(eights), [at] "+r"(at), [x] "+r"(x), [y] "=&l"(y), [a] "=&r"(a), [b] "=&r"(b), [c] "=&r"(c), [d] "=&r"(d)
                   : [on] "r"(on), [tick] "l"(TICK), [reg] "r"(TONE), [six] "r"(0x3e) : "cc", "memory");
  return -BEFORE(35 - at);
}
