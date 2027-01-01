// SPDX-License-Identifier: GPL-2.0-only
// Runs on the AIC8800D80's Cortex-M4 in place of ../tx/tone.c: analog video (PAL, FM) out of lines that the host sends. Each packet is one picture
// line of pal.h: its number and 764 frequencies. The sync, the blank lines and the time are this program's: a line that is missing or late is
// shown black, and the picture stands. It ends, the output stage off, when it has sent LINES, when the host sends a message, or when no line
// has come in time for 100 ms. What the registers are: ../TX.md. Interrupts are off and the MAC is at rest meanwhile.
#include "../tx/tone.h"
// LINES: how many at most. OUTPUT: as in tone.c, 0: not touched. AMP: the tone's amplitude. TURNS, NOPS: of the delay between two points, to
// make it 18 cycles (R_POINTS says what they made). RATE: the recorder's, 0: off. The rest: frequencies, 14 bits each: blank, sync, and three between them
enum { P_LINES, P_OUTPUT, P_AMP, P_TURNS, P_NOPS, P_RATE, P_BLANK, P_SYNC, P_EDGE1, P_EDGE2, P_EDGE3 };
// What is said after: lines sent; with a picture; picture lines that had none; packets too late; why it ended; the most that the program
// was late for an edge, in cycles; the cycles of the first picture line's 764 points, and the least and the most of all; the fewest and the most
// packets waiting; of a sync's 1128 cycles the most that its work took
enum { R_DONE, R_LINES, R_SHOWN, R_EMPTY, R_OLD, R_WHY, R_LATE, R_POINTS, R_LEAST, R_MOST, R_FEW, R_MANY, R_WORK, R_OUT0, R_OUT1, R_BACK, R_TAKEN, R_GIVEN, R_BADCHAIN, R_N = 24 };
enum { W_LINES = 1, W_MESSAGE, W_STARVED, W_NOTHING, W_CHAIN };
#define MAX_LINES 156250 // 10 s
#define MAX_STEP 4       // of the gain
#define MAX_AMP 0x200
#define POINTS 764
#define LINE 15360 // cycles
#define STARVED 1563 // lines
// The SDIO part and the firmware's free list of its buffers (../TX.md, "From the host")
#define SD 0x40240000
#define SDST R(SD + 0x1c)
#define MESSAGE 0x100
#define DATA 0x400
#define TAIL R(0x1879d4)

static struct { // the packets that wait, first to last; those to give back; counts
  u32 head, tail, n, used, used_tail, used_n, taken, given, bad;
} q;

static void lock(u32 b) {
  R(SD + 0x148) = b;
  while (R(SD + 0x148) & (b << 1))
    ;
}
#define unlock(b) (R(SD + 0x14c) = (b))

// What has come: a chain of buffers, each {data, next, header}, to the end of those that wait (as the firmware's handler at 0x1340be takes one)
static void take(void) {
  if (!(SDST & DATA))
    return;
  const u32 head = R(SD + 0x188), end = R(SD + 0x18c), info = R(SD + 0x190);
  lock(16);
  if (!(info >> 8 & 4))
    R(SD + 0x160) = R(end + 4);
  unlock(16);
  R(SD + 0x18) = DATA;
  R(end + 4) = 0;
  if (q.n)
    R(q.tail + 4) = head;
  else
    q.head = head;
  q.tail = end;
  q.n += info & 0xff;
  q.taken += info & 0xff;
}

// The first that waits is done with
static void drop(void) {
  const u32 d = q.head;
  q.head = R(d + 4);
  q.n--;
  if (q.n && !q.head) { // the chain was shorter than its count
    q.bad++;
    q.n = 0;
  }
  R(d + 4) = 0;
  R(d + 8) = 0;
  if (q.used_n)
    R(q.used_tail + 4) = d;
  else
    q.used = d;
  q.used_tail = d;
  q.used_n++;
}

// Those back to the end of the free list (as the firmware at 0x133080)
static void give(void) {
  if (!q.used_n)
    return;
  lock(1);
  if (!(R(SD + 0x154) & 0xff))
    R(SD + 0x150) = q.used;
  else
    R(TAIL + 4) = q.used;
  TAIL = q.used_tail;
  R(SD + 0x154) = R(SD + 0x154) + q.used_n;
  unlock(1);
  q.given += q.used_n;
  q.used_n = 0;
}

static u32 late;
// Until the cycle DUE: the clock is slow to read, so the last of it by turns of three cycles
static __attribute__((noinline)) void until(u32 due) {
  int d;
  while ((d = (int)(due - CY)) > 120)
    ;
  if (d < 0) {
    if ((u32)-d > late)
      late = -d;
    return;
  }
  u32 k = (u32)(d * 21846) >> 16; // a third
  if (k)
    __asm__ volatile("until_turn: subs %0, #1\n bne until_turn" : "+r"(k) : : "cc"); // (named for video_test.py)
}

static u32 word[5]; // blank, sync, edges
#define tone R(TONE)
static void edge(u32 due, int down) { // 0.25 us, its middle at DUE
  for (u32 k = 0; k < 4; k++) {
    until(due - 27 + 18 * k);
    tone = k == 3 ? word[down] : word[down ? 2 + k : 4 - k];
  }
}

// The points, each for 18 cycles: TURNS and NOPS as found on the chip
#define LOOP(NOP) \
  "2: ldrh r3, [%0], #2\n mov r2, %3\n orr r3, %2, r3, lsl #12\n str r3, [%4]\n" NOP "3: subs r2, #1\n bne 3b\n subs %1, #1\n bne 2b\n"
static void points(u32 p, u32 on, u32 turns, u32 nops) {
  u32 n = POINTS;
  v32 *const t = (v32 *)TONE;
  if (nops == 0)
    __asm__ volatile(LOOP("") : "+r"(p), "+r"(n) : "r"(on), "r"(turns), "r"(t) : "r2", "r3", "cc", "memory");
  else if (nops == 1)
    __asm__ volatile(LOOP("nop\n") : "+r"(p), "+r"(n) : "r"(on), "r"(turns), "r"(t) : "r2", "r3", "cc", "memory");
  else
    __asm__ volatile(LOOP("nop\n nop\n") : "+r"(p), "+r"(n) : "r"(on), "r"(turns), "r"(t) : "r2", "r3", "cc", "memory");
}

static u32 lines(void) { // why it ended
  const u32 most = PAR[P_LINES], on = ON | PAR[P_AMP], turns = PAR[P_TURNS], nops = PAR[P_NOPS];
  u32 number, line, since = 0, due = CY + 2400;
  number = R(R(q.head));
  line = number % 625;
  for (u32 n = 0; n < most; n++) {
    u32 blank = 0, row = 0;
    for (u32 k = 0; k < 2; k++) {
      u32 in = 2 * line + k + 5; // half lines since the equalizing before a field
      if (in >= 625)
        in -= 625;
      if (in >= 625)
        in -= 625;
      const u32 at = due + k * (LINE / 2);
      u32 wide = 1128; // the sync's 4.7 us
      if (in < 15) {
        wide = in >= 5 && in < 10 ? LINE / 2 - 1128 : 564;
        blank = 1;
      } else if (k)
        continue;
      edge(at, 1);
      const u32 w = CY;
      if (k == 0) { // the work, while the frequency stands
        give();
        take();
        for (u32 i = 0; i < 4 && q.n && (int)(R(R(q.head)) - number) < 0; i++) { // too late
          drop();
          RES[R_OLD]++;
        }
        if (q.n < RES[R_FEW])
          RES[R_FEW] = q.n;
        if (q.n > RES[R_MANY])
          RES[R_MANY] = q.n;
        const u32 l = CY - w;
        if (l > RES[R_WORK])
          RES[R_WORK] = l;
      }
      edge(at + wide, 0);
    }
    if (!blank)
      row = (line >= 22 && line < 22 + 288) || (line >= 312 + 22 && line < 312 + 22 + 288);
    since++;
    if (row) {
      if (q.n && R(R(q.head)) == number) {
        const u32 p = R(q.head) + 4;
        until(due + 1320);
        const u32 a = CY;
        points(p, on, turns, nops);
        const u32 l = CY - a;
        tone = word[0];
        if (!RES[R_SHOWN]++)
          RES[R_POINTS] = l;
        if (l < RES[R_LEAST])
          RES[R_LEAST] = l;
        if (l > RES[R_MOST])
          RES[R_MOST] = l;
        drop();
        since = 0;
      } else
        RES[R_EMPTY]++;
    }
    RES[R_LINES] = n + 1;
    if (q.bad)
      return W_CHAIN;
    if (since >= STARVED)
      return W_STARVED;
    if (SDST & MESSAGE)
      return W_MESSAGE;
    due += LINE;
    number++;
    if (++line == 625)
      line = 0;
  }
  return W_LINES;
}

static void run(void) {
  const u32 output = PAR[P_OUTPUT], amp = PAR[P_AMP], rate = PAR[P_RATE];
  u32 m, i, t;
  for (i = 0; i < R_N; i++)
    RES[i] = 0;
  for (i = 0; i < sizeof q / 4; i++)
    ((v32 *)&q)[i] = 0;
  late = 0;
  if (!PAR[P_LINES] || PAR[P_LINES] > MAX_LINES || !amp || amp > MAX_AMP || !PAR[P_TURNS] || PAR[P_TURNS] > 20 || PAR[P_NOPS] > 2 || (rate & ~0x60u) ||
      (output && ((output & 63) > MAX_STEP || (output & ~0x3fu) != 0x80)))
    return;
  for (i = 0; i < 5; i++)
    word[i] = ON | amp | (PAR[P_BLANK + i] & 0x3fff) << 12;
  RES[R_FEW] = RES[R_LEAST] = ~0u;
  __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(m));
  // Enough of the host's lines first: nothing is changed without them
  t = US;
  while (q.n < 60 && US - t < 1000000 && !(SDST & MESSAGE))
    take();
  if (q.n < 60)
    RES[R_WHY] = W_NOTHING;
  else {
    const u32 st = STATE & 15, out = R(OUT);
    RES[R_OUT0] = out;
    STATE = 0;
    t = US;
    while ((STATE & 15) && US - t < 10000)
      ;
    if (STATE & 15)
      RES[R_DONE] = 0x1d1e; // the MAC did not come to rest: nothing is changed
    else {
      const u32 was = tone;
      for (i = 0; i < NSET; i++) {
        old[i] = R(set[i][0]);
        R(set[i][0]) = (old[i] & ~set[i][1]) | set[i][2];
      }
      wait_us(200);
      if (output) { // the tone at amplitude 0 first
        tone = ON;
        R(OUT) = (out & ~0xffu) | 0x700000 | output;
        wait_us(20);
      }
      if (rate)
        CTL = 0x301 | rate;
      tone = word[0];
      RES[R_WHY] = lines();
      tone = ON;
      R(OUT) = out; // off before anything else
      if (rate) {
        CTL = 0x309 | rate;
        t = CY;
        while ((END >> 31) && CY - t < 48000)
          ;
        CTL = 0;
      }
      tone = was;
      for (i = NSET; i--;)
        R(set[i][0]) = old[i];
      RES[R_OUT1] = R(OUT);
      RES[R_DONE] = 0x600d;
    }
    STATE = st << 4;
    t = US;
    while ((STATE & 15) != st && US - t < 10000)
      ;
    R(0x40328070) = 4; // the MAC's "idle" interrupt: the firmware did not ask for it
    RES[R_BACK] = (STATE & 15) == st;
  }
  // None of the host's lines may reach the firmware, and the host may still be sending: nothing goes back at first, so that it finds no room
  // and gives up (the driver after 50 ms: AICSDR_FEED), and all of it when none has come for 80 ms
  t = US;
  while (!q.bad && US - t < 80000) {
    if (SDST & DATA)
      t = US;
    take();
    while (q.n)
      drop();
  }
  give();
  RES[R_LATE] = late;
  RES[R_TAKEN] = q.taken;
  RES[R_GIVEN] = q.given;
  RES[R_BADCHAIN] = q.bad;
  __asm__ volatile("msr primask, %0" ::"r"(m));
}

__attribute__((section(".entry"), used)) int entry(int id, u32 *p, int d, int s) {
  if (p[0] == MAGIC)
    run();
  return ((int (*)(int, u32 *, int, int))ORIG)(id, p, d, s);
}
