// SPDX-License-Identifier: GPL-2.0-only
// Runs on the AIC8800D80's Cortex-M4 beside its Wi-Fi firmware, as ../firmware/stream.c does and in its place: makes a waveform for at
// most 2 ms by writing the test tone's register again and again, a word being an amplitude and a frequency, and records meanwhile
// what comes to the transmitter's digital side. What the registers are and how it is known: ../TX.md.
// Interrupts are off and the MAC is at rest until the end; every register is put back as it was, but for the
// recorder's control, which ends at 0: stopped.
#include "tone.h"
#include "place.h"
#define WORDS ((v32 *)0x174600) // the waveform, over and over
#define LONG(n) (RING + 32768 - (n)) // or a long one, once, at the end of the recorder's ring
// PERIOD: cycles from one word to the next, by the clock; 0: as fast as it goes. TURNS, if not 0: so many turns of a delay loop between
// them instead, which is more even. CYCLES: how long. RATE: the recorder's, as in stream.c. OUTPUT: 0, the output stage is not
// touched; else its low byte. ONCE: 1, the long one, as fast as it goes (9 cycles a word), each word on a good place
// of the transmitter's clock; 2: with the recorder, for up to 2000 words. SUM: its words' sum, or it is not sent. PLACE: 0, or 1 and 2 to try the others
enum { P_COUNT, P_PERIOD, P_TURNS, P_CYCLES, P_RATE, P_OUTPUT, P_ONCE, P_SUM, P_PLACE };
enum { R_DONE, R_STATE, R_CYCLES, R_END, R_WRITES, R_LATE, R_OUT0, R_OUT1, R_BACK, R_MARK, R_N = 16 };
#define MAX_WORDS 128
#define MAX_LONG 24576 // 0.92 ms
#define MAX_HEARD 2000
#define HEARD ((v32 *)0x172000) // or here, with the recorder: while it runs, a read of its ring gives what was read last
#define MAX_CYCLES 480000
#define MAX_WAIT 48000 // the time is looked at once a word, or with TURNS once a round of the waveform: neither may last longer
#define MAX_STEP 13 // of the gain: 14 and 15 are said to be broken

#ifndef BURST_LEAD
#define BURST_LEAD 36 // as LEAD: with 34 to 38 the first is on its cycle (measured)
#endif
// N words from P on, the first at the cycle DUE, the others 9 cycles apart: as fast as the register takes them, and a multiple of 3, so that all have its place
static __attribute__((noinline)) void burst(const v32 *p, u32 n, u32 due) {
  u32 at = 12 - due, x = *p++, y;
  n--;
  until(due - BURST_LEAD);
  __asm__ volatile(".p2align 3\n ldr.w %[y], [%[tick]]\n sub.w %[y], %[at], %[y]\n sbfx %[y], %[y], #0, #24\n usat %[y], #4, %[y], lsl #1\n"
                   "burst_jump: add pc, %[y]\n nop\n" GAP(7) " mov.n r12, r12\n" PUT ".p2align 3\n 1: ldr.w %[x], [%[p]], #4\n" PUT " subs.w %[n], %[n], #1\n bne.w 1b\n"
                   : [p] "+r"(p), [n] "+r"(n), [x] "+r"(x), [y] "=&l"(y) : [at] "r"(at), [tick] "l"(TICK), [reg] "r"(TONE) : "cc", "memory");
}

static void run(void) {
  const u32 count = PAR[P_COUNT], period = PAR[P_PERIOD], turns = PAR[P_TURNS], cycles = PAR[P_CYCLES], rate = PAR[P_RATE], output = PAR[P_OUTPUT], once = PAR[P_ONCE], place = PAR[P_PLACE];
  v32 *const tone = (v32 *)TONE;
  u32 m, i, t, n = 0, late = 0;
  for (i = 0; i < R_N; i++)
    RES[i] = 0;
  if (!count || count > (once == 2 ? MAX_HEARD : once ? MAX_LONG : MAX_WORDS) || once > 2 || (once && count < 2) || place > 2 || cycles > MAX_CYCLES || period > MAX_WAIT || turns > MAX_WAIT || (!once && count * (3 * turns + 9) > MAX_WAIT) ||
      (output && ((output & 63) > MAX_STEP || (output & ~0x7fu) != 0x80)))
    return;
  v32 *const words = once == 2 ? HEARD : LONG(count);
  if (once) {
    u32 sum = 0;
    for (i = 0; i < count; i++)
      sum += words[i];
    if (sum != PAR[P_SUM])
      return;
  }
  for (i = 0; i < count; i++)
    if ((once ? words : WORDS)[i] & ~0x13ffffffu) // amplitude, frequency and bit 28: what the others do is not known
      return;
  const u32 out = R(OUT);
  if (out & 0x700000) { // the output stage is on already, by somebody else's hand: this would be on the air unasked, and the stage on afterwards
    RES[R_OUT0] = out;
    RES[R_DONE] = 0x1d20;
    return;
  }
  __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(m));
  const u32 st = STATE & 15;
  RES[R_OUT0] = out;
  STATE = 0;
  t = US;
  while ((STATE & 15) && US - t < 10000)
    ;
  if (STATE & 15)
    RES[R_DONE] = 0x1d1e; // the MAC did not come to rest: nothing is changed
  else {
    for (i = 0; i < 32768 && once != 1; i++)
      RING[i] = 0xdeadbeef;
    const u32 was = *tone;
    for (i = 0; i < NSET; i++) {
      old[i] = R(set[i][0]);
      R(set[i][0]) = (old[i] & ~set[i][1]) | set[i][2];
    }
    wait_us(200);
    const u32 tick = R(TICK_CTL), top = R(TICK_TOP);
    u32 found = 0;
    if (once) { // inside the chip only, so far: what the recorder hears says where a write may fall
      *tone = ON | 1000u << 12 | 0x100;
      CTL = 0x341;
      wait_us(5);
      R(TICK_CTL) = 0;
      R(TICK_TOP) = 0xffffff;
      R(TICK) = 0;
      R(TICK_CTL) = 5;
      wait_us(1);
      found = mark();
      CTL = 0x349;
      t = CY;
      while ((END >> 31) && CY - t < 48000)
        ;
      CTL = 0;
      *tone = ON;
      RES[R_MARK] = found;
    }
    if (output && found < 3) { // after wirenboard's zb_txframe(): the tone at amplitude 0 first
      *tone = ON;
      R(OUT) = (out & ~0xffu) | 0x700000 | output;
      wait_us(20);
    }
    if (once == 2 && !output)
      *tone = ON | 1000u << 12 | 0x100; // (with no tone at its start the recorder hears nothing later either)
    if (once != 1)
      CTL = 0x301 | rate;
    if (once == 2)
      wait_us(110); // (past the 16 KiB into which the firmware writes soon after a run)
    const u32 t0 = CY;
    if (once) {
      if (found < 3) {
        u32 due = NOW + 300;
        while ((due - found) % 3 != place)
          due++;
        burst(words, count, due);
        n = count;
      }
    } else if (turns) {
      while (CY - t0 < cycles) {
        for (i = 0; i < count; i++) {
          u32 d = turns;
          *tone = WORDS[i];
          __asm__ volatile("1: subs %0, #1\n bne 1b" : "+r"(d) : : "cc");
        }
        n += count;
      }
    } else if (!period) {
      while (CY - t0 < cycles) {
        for (i = 0; i < count; i++)
          *tone = WORDS[i];
        n += count;
      }
    } else {
      u32 due = t0;
      for (i = 0; CY - t0 < cycles; n++) {
        while ((int)(CY - due) < 0)
          ;
        *tone = WORDS[i];
        const u32 l = CY - due;
        if (l > late)
          late = l;
        due += period;
        if (++i == count)
          i = 0;
      }
    }
    RES[R_CYCLES] = CY - t0;
    if (output) { // off before anything else
      *tone = ON;
      R(OUT) = out;
    }
    if (once != 1)
      CTL = 0x309 | rate;
    t = CY;
    while ((END >> 31) && CY - t < 48000)
      ;
    RES[R_END] = END;
    CTL = 0;
    *tone = was;
    if (once) {
      R(TICK_CTL) = tick & 7;
      R(TICK_TOP) = top;
    }
    for (i = NSET; i--;)
      R(set[i][0]) = old[i];
    RES[R_WRITES] = n;
    RES[R_LATE] = late;
    RES[R_OUT1] = R(OUT);
    RES[R_DONE] = found < 3 ? 0x600d : 0x1d1f; // (the latter: its clock was not found, nothing was sent)
  }
  STATE = st << 4;
  t = US;
  while ((STATE & 15) != st && US - t < 10000)
    ;
  R(0x40328070) = 4; // the MAC's "idle" interrupt: the firmware did not ask for it
  RES[R_STATE] = st;
  RES[R_BACK] = STATE & 15;
  __asm__ volatile("msr primask, %0" ::"r"(m));
}

__attribute__((section(".entry"), used)) int entry(int id, u32 *p, int d, int s) {
  if (p[0] == MAGIC)
    run();
  return ((int (*)(int, u32 *, int, int))ORIG)(id, p, d, s);
}
