// SPDX-License-Identifier: GPL-2.0-only
// Runs on the AIC8800D80's Cortex-M4 beside its Wi-Fi firmware, as ../firmware/stream.c does and in its place: makes a waveform for at
// most 2 ms by writing the test tone's register again and again, a word being an amplitude and a frequency, and records meanwhile
// what comes to the transmitter's digital side. What the registers are and how it is known: ../TX.md.
// Interrupts are off and the MAC is at rest until the end; every register is put back as it was.
#include "tone.h"
#define WORDS ((v32 *)0x174600) // the waveform, over and over
#define LONG ((v32 *)0x108000)  // or a long one, once, in the recorder's ring, which is not running then (the firmware writes into its first 16 KiB)
// PERIOD: cycles from one word to the next, by the clock; 0: as fast as it goes. TURNS, if not 0: so many turns of a delay loop between
// them instead, which is more even. CYCLES: how long. RATE: the recorder's, as in stream.c. OUTPUT: 0, the output stage is not
// touched; else its low byte. ONCE: 1, the long one, as fast as it goes, with no recorder; SUM: its words' sum, or it is not sent
enum { P_COUNT, P_PERIOD, P_TURNS, P_CYCLES, P_RATE, P_OUTPUT, P_ONCE, P_SUM };
enum { R_DONE, R_STATE, R_CYCLES, R_END, R_WRITES, R_LATE, R_OUT0, R_OUT1, R_BACK, R_N = 16 };
#define MAX_WORDS 128
#define MAX_LONG 24576 // 0.92 ms
#define MAX_CYCLES 480000
#define MAX_WAIT 48000 // the time is looked at once a word, or with TURNS once a round of the waveform: neither may last longer
#define MAX_STEP 13 // of the gain: 14 and 15 are said to be broken

static void run(void) {
  const u32 count = PAR[P_COUNT], period = PAR[P_PERIOD], turns = PAR[P_TURNS], cycles = PAR[P_CYCLES], rate = PAR[P_RATE], output = PAR[P_OUTPUT], once = PAR[P_ONCE];
  v32 *const tone = (v32 *)TONE;
  u32 m, i, t, n = 0, late = 0;
  for (i = 0; i < R_N; i++)
    RES[i] = 0;
  if (!count || count > (once ? MAX_LONG : MAX_WORDS) || once > 1 || cycles > MAX_CYCLES || period > MAX_WAIT || turns > MAX_WAIT || (!once && count * (3 * turns + 9) > MAX_WAIT) ||
      (output && ((output & 63) > MAX_STEP || (output & ~0x7fu) != 0x80)))
    return;
  if (once) {
    u32 sum = 0;
    for (i = 0; i < count; i++)
      sum += LONG[i];
    if (sum != PAR[P_SUM])
      return;
  }
  __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(m));
  const u32 st = STATE & 15, out = R(OUT);
  RES[R_OUT0] = out;
  STATE = 0;
  t = US;
  while ((STATE & 15) && US - t < 10000)
    ;
  if (STATE & 15)
    RES[R_DONE] = 0x1d1e; // the MAC did not come to rest: nothing is changed
  else {
    for (i = 0; i < 32768 && !once; i++)
      RING[i] = 0xdeadbeef;
    const u32 was = *tone;
    for (i = 0; i < NSET; i++) {
      old[i] = R(set[i][0]);
      R(set[i][0]) = (old[i] & ~set[i][1]) | set[i][2];
    }
    wait_us(200);
    if (output) { // after wirenboard's zb_txframe(): the tone at amplitude 0 first
      *tone = ON;
      R(OUT) = (out & ~0xffu) | 0x700000 | output;
      wait_us(20);
    }
    if (!once)
      CTL = 0x301 | rate;
    const u32 t0 = CY;
    if (once) {
      for (i = 0; i < count; i++)
        *tone = LONG[i];
      n = count;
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
    if (!once)
      CTL = 0x309 | rate;
    t = CY;
    while ((END >> 31) && CY - t < 48000)
      ;
    RES[R_END] = END;
    CTL = 0;
    *tone = was;
    for (i = NSET; i--;)
      R(set[i][0]) = old[i];
    RES[R_WRITES] = n;
    RES[R_LATE] = late;
    RES[R_OUT1] = R(OUT);
    RES[R_DONE] = 0x600d;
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
