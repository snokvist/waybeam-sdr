// SPDX-License-Identifier: GPL-2.0-only
// Runs on the AIC8800D80's Cortex-M4 in place of ../tx/tone.c: analog video (PAL, FM) out of lines that the host sends. Each packet is one picture
// line of pal.h: its number and 704 frequencies. The sync, the blank lines and the time are this program's: a line that is missing or late is
// shown black, and the picture stands. It ends, the output stage off, when it has sent LINES, when the host sends a message, or when no line
// has come in time for 100 ms. What the registers are: ../TX.md. Interrupts are off and the MAC is at rest meanwhile.
#include "../tx/tone.h"
#include "../tx/place.h"
// The time is the processor's own SysTick, which the firmware leaves off: the clock at CY takes long to read.
// LINES: how many at most. OUTPUT: as in tone.c, 0: not touched. AMP: the tone's amplitude. RATE: the recorder's, 0: off. The rest: frequencies, 14 bits each: blank, sync, and three between them
enum { P_LINES, P_OUTPUT, P_AMP, P_RATE, P_BLANK, P_SYNC, P_EDGE1, P_EDGE2, P_EDGE3 };
// What is said after: lines sent; with a picture; picture lines that had none; packets too late; why it ended; the most that an edge of the sync
// was late, in cycles, and how many syncs by over 24; the same for the end of a line's points; the fewest and the most packets waiting; of a sync's
// 1128 cycles the most that its work took; SysTick's cycles in 1000 us; mark()'s place;
// the most that a line's first point was late
enum { R_DONE, R_LINES, R_SHOWN, R_EMPTY, R_OLD, R_WHY, R_LATE, R_UNEVEN, R_POINTS, R_SLOW, R_FEW, R_MANY, R_WORK, R_OUT0, R_OUT1, R_BACK, R_TAKEN, R_GIVEN, R_BADCHAIN, R_CLOCK, R_MARK, R_START, R_N = 24 };
enum { W_LINES = 1, W_MESSAGE, W_STARVED, W_NOTHING, W_CHAIN, W_CLOCK, W_MARK, W_STAGE };
#define MAX_LINES 156250 // 10 s
#define MAX_STEP 4       // of the gain
#define MAX_AMP 0x200
#define EIGHTS 88 // of points a line: 704
#define GOOD 0 // the place of a write after mark()'s, modulo 3: 1 is the bad one, 2 the other good one
#define LINE 15360 // cycles
#define STARVED 1563 // lines
#define FIRST 1368   // cycles from the middle of a line's sync edge to its first point (pal.h: kFirst)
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
#define flank ((u32(*)[10])0x174100) // (beside the results, as the program's own 4 KiB are nearly full)
// the sync's two edges, 0.25 us: a half word that is not used, eight frequencies, and what points() reads beyond them
static inline int edge(u32 due, u32 on, int down) { // its middle at DUE
  return points((const volatile unsigned short *)flank[down] + 2, on, due - 27, 1) - LATE;
}
static inline void note(int l) {
  if (l > (int)late)
    late = l;
}

static u32 lines(u32 place) { // why it ended
  const u32 most = PAR[P_LINES], on = ON | PAR[P_AMP];
  u32 number, line, since = 0, due = NOW + 2400, shown = 0;
  int over = 0, begun = 0;
  while ((due - place) % 3 != GOOD) // and there it stays: all that is added to it from here on is a multiple of 3
    due++;
  number = R(R(q.head));
  line = number % 625;
  for (u32 n = 0;; n++) {
    const volatile unsigned short *picture = 0;
    const u32 row = (line >= 22 && line < 22 + 288) || (line >= 312 + 22 && line < 312 + 22 + 288);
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
      } else if (k)
        continue;
      if (BEFORE(at - 27) < -24)
        RES[R_UNEVEN]++;
      note(edge(at, on, 1));
      if (k == 0) { // the work, while the frequency stands
        const u32 w = NOW;
        if (shown) { // the line before
          drop();
          RES[R_SHOWN]++;
          if (over > (int)RES[R_POINTS])
            RES[R_POINTS] = over;
          if (over > 24)
            RES[R_SLOW]++;
          if (begun > (int)RES[R_START])
            RES[R_START] = begun;
          shown = 0;
        }
        if (wide != 564) { // (a short one has no time for it)
          give();
          take();
        }
        for (u32 i = 0; i < 5 && q.n; i++) {
          const u32 p = R(q.head); // (the SDIO part writes there too: each read takes some 20 cycles)
          const int ahead = (int)(R(p) - number);
          if (ahead >= 0) {
            if (!ahead && row)
              picture = (const volatile unsigned short *)(p + 8);
            break;
          }
          if (i < 4) { // too late
            drop();
            RES[R_OLD]++;
          }
        }
        if (q.n < RES[R_FEW])
          RES[R_FEW] = q.n;
        if (q.n > RES[R_MANY])
          RES[R_MANY] = q.n;
        const u32 l = (NOW - w) & 0xffffff;
        if (l > RES[R_WORK])
          RES[R_WORK] = l;
      }
      if (picture) { // (a picture line has one sync. From its end to the first point there are some 100 cycles, and the way there takes most of them: nothing else here)
        const int l = edge(at + wide, on, 0);
        begun = -BEFORE(due + FIRST - LEAD);
        over = points(picture, on, due + FIRST, EIGHTS) - LATE; // (its last point is blank)
        note(l);
        shown = 1; // (what is to be noted waits for the next sync: there is time then)
        since = 0;
        break;
      }
      note(edge(at + wide, on, 0));
    }
    if (!picture) {
      since++;
      if (row)
        RES[R_EMPTY]++;
    }
    RES[R_LINES] = n + 1;
    const u32 why = q.bad ? W_CHAIN : since >= STARVED ? W_STARVED : SDST & MESSAGE ? W_MESSAGE : n + 1 == most ? W_LINES : 0;
    if (why) {
      if (shown) {
        RES[R_SHOWN]++;
        drop();
      }
      return why;
    }
    due += LINE;
    number++;
    if (++line == 625)
      line = 0;
  }
}

#define tone R(TONE)
static void run(void) {
  const u32 output = PAR[P_OUTPUT], amp = PAR[P_AMP], rate = PAR[P_RATE];
  u32 m, i, t;
  for (i = 0; i < R_N; i++)
    RES[i] = 0;
  for (i = 0; i < sizeof q / 4; i++)
    ((v32 *)&q)[i] = 0;
  late = 0;
  if (!PAR[P_LINES] || PAR[P_LINES] > MAX_LINES || !amp || amp > MAX_AMP || (rate & ~0x60u) ||
      (output && ((output & 63) > MAX_STEP || (output & ~0x3fu) != 0x80)))
    return;
  if (R(OUT) & 0x700000) { // the output stage is on already, by somebody else's hand: not with it, and not put back so
    RES[R_WHY] = W_STAGE;
    return;
  }
  for (u32 down = 0; down < 2; down++)
    for (i = 0; i < 20; i++) {
      const u32 k = i < 1 ? 0 : i - 1;
      ((volatile unsigned short *)flank[down])[i] = PAR[P_BLANK + (k > 2 ? down : down ? 2 + k : 4 - k)] & 0x3fff;
    }
  RES[R_FEW] = ~0u;
  __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(m));
  const u32 tick = R(TICK_CTL), top = R(TICK_TOP);
  R(TICK_CTL) = 0;
  R(TICK_TOP) = 0xffffff;
  R(TICK) = 0; // (a write: it begins anew)
  R(TICK_CTL) = 5;
  wait_us(1); // (to the edge of one)
  i = NOW;
  wait_us(1000);
  RES[R_CLOCK] = (NOW - i) & 0xffffff;
  // Enough of the host's lines first: nothing is changed without them
  t = US;
  while (q.n < 60 && US - t < 1000000 && !(SDST & MESSAGE))
    take();
  if (RES[R_CLOCK] < 239000 || RES[R_CLOCK] > 241000)
    RES[R_WHY] = W_CLOCK;
  else if (q.n < 60)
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
      tone = ON | 1000u << 12 | amp; // inside the chip only, so far: what the recorder hears says where a write may fall
      CTL = 0x341;
      wait_us(5);
      R(TICK) = 0;
      const u32 place = RES[R_MARK] = mark();
      CTL = 0x349;
      t = CY;
      while ((END >> 31) && CY - t < 48000)
        ;
      CTL = 0;
      tone = ON;
      if (output && place < 3) { // the tone at amplitude 0 first
        tone = ON;
        R(OUT) = (out & ~0xffu) | 0x700000 | output;
        wait_us(20);
      }
      if (rate)
        CTL = 0x301 | rate;
      tone = ON | amp | (PAR[P_BLANK] & 0x3fff) << 12;
      RES[R_WHY] = place < 3 ? lines(place) : W_MARK;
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
  R(TICK_CTL) = tick & 7;
  R(TICK_TOP) = top;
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
