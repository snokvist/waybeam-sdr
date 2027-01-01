// SPDX-License-Identifier: GPL-2.0-only
// Runs on the AIC8800D80's Cortex-M4 beside its Wi-Fi firmware, as ../firmware/stream.c does and in its place: makes a waveform for at
// most 2 ms by writing the test tone's register again and again, a word being an amplitude and a frequency, and records meanwhile
// what comes to the transmitter's digital side. What the registers are and how it is known: ../TX.md.
// Interrupts are off and the MAC is at rest until the end; every register is put back as it was, but for the
// recorder's control, which ends at 0: stopped.
typedef unsigned int u32;
typedef volatile u32 v32;
#define R(a) (*(v32 *)(a))
#define CY R(0x4032011c) // 240 MHz
#define US R(0x40320120)
#define MAGIC 0x174ff0
#define RES ((v32 *)0x174000)
#define WORDS ((v32 *)0x174600) // the waveform, over and over
#define PAR ((v32 *)0x174800)
#define ORIG 0x152519 // the "read memory" command's own handler
#define RING ((v32 *)0x100000)
#define STATE R(0x40320038) // the MAC: where it is in bits 0..3, where it is to go in 4..7
#define CTL R(0x40342004)   // the recorder
#define END R(0x40342228)   // bit 31: it runs yet
#define TONE 0x4034206c     // amplitude in bits 0..11, frequency in 12..25 (signed, 160 MHz / 32768 a step), bit 28: on
#define OUT 0x40344088      // the output stage: bits 20..22 on, its low byte the gain step (0..5), stronger (6), by hand (7)
#define ON (1u << 28)
// PERIOD: cycles from one word to the next, by the clock; 0: as fast as it goes. TURNS, if not 0: so many turns of a delay loop between
// them instead, which is more even. CYCLES: how long. RATE: the recorder's, as in stream.c. OUTPUT: 0, the output stage is not
// touched; else its low byte
enum { P_COUNT, P_PERIOD, P_TURNS, P_CYCLES, P_RATE, P_OUTPUT };
enum { R_DONE, R_STATE, R_CYCLES, R_END, R_WRITES, R_LATE, R_OUT0, R_OUT1, R_BACK, R_N = 16 };
#define MAX_WORDS 128
#define MAX_CYCLES 480000
#define MAX_WAIT 48000 // the time is looked at once a word, or with TURNS once a round of the waveform: neither may last longer
#define MAX_STEP 13 // of the gain: 14 and 15 are said to be broken

// The transmitter's digital side on, as the firmware does it for its own calibration (0x124d3c), and the recorder on the tap behind
// it (the firmware's "dpd tx rx"). Address, bits, value
static const u32 set[][3] = {
    {0x4034202c, 0x8f, 0}, // the recorder's clock: the receiver's
    {0x40342000, 0xffffffff, 0x00f70010},
    {0x4034224c, 0x200, 0},
    {0x40342034, 0xffffffff, 8},
    {0x40340010, 1u << 24, 1u << 24},
    {0x40342008, 1u << 25, 1u << 25},
    {0x4034202c, 1u << 17, 0},
    {0x4034202c, 0xbf000, 0xb6000},
    {0x403420d4, 0x80, 0x80},
    {0x403420c8, 8, 8},
    {0x4034226c, 0xc00, 0x800},
    {0x40342024, 0x7000000, 0x6000000},
    {0x40342078, 0x30000000, 0x20000000},
    {0x40342274, 1u << 31, 1u << 31},
    {0x40342030, 0x100, 0x100},
};
#define NSET (sizeof set / sizeof *set)
static u32 old[NSET];

static void wait_us(u32 us) {
  const u32 t = US;
  while (US - t < us)
    ;
}

static void run(void) {
  const u32 count = PAR[P_COUNT], period = PAR[P_PERIOD], turns = PAR[P_TURNS], cycles = PAR[P_CYCLES], rate = PAR[P_RATE], output = PAR[P_OUTPUT];
  v32 *const tone = (v32 *)TONE;
  u32 m, i, t, n = 0, late = 0;
  for (i = 0; i < R_N; i++)
    RES[i] = 0;
  if (!count || count > MAX_WORDS || cycles > MAX_CYCLES || period > MAX_WAIT || turns > MAX_WAIT || count * (3 * turns + 9) > MAX_WAIT ||
      (output && ((output & 63) > MAX_STEP || (output & ~0x7fu) != 0x80)))
    return;
  for (i = 0; i < count; i++)
    if (WORDS[i] & ~0x13ffffffu) // amplitude, frequency and bit 28: what the others do is not known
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
    for (i = 0; i < 32768; i++)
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
    CTL = 0x301 | rate;
    const u32 t0 = CY;
    if (turns) {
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
