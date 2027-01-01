// SPDX-License-Identifier: GPL-2.0-only
// Runs on the AIC8800D80's Cortex-M4 beside its Wi-Fi firmware (fmacfw_8800d80_u02.bin, ../tools/fetch-firmware.sh: the addresses are
// that build's): records I/Q into the chip's 128 KiB ring without a gap, packs it to 4+4 bits and sends it over SDIO.
// After henkwiedig's live.c and live4.c (sbc-groundstations, branch runcam-analog-rx, MIT: LICENSE.sbc-groundstations), which found how
// all of this is done; new here: the settings at PAR, the source and the rate among them, and the count for a test.
//
// It lies at 0x170800 (link.ld; henkwiedig: "free chip RAM is only 0x170000-0x175800", and his program kept its settings and
// results in the part of it below 0x171000, with this firmware build), sits on the "read memory" command and starts when that is
// asked for the address MAGIC; interrupts are off until the end, which
// comes when the host sends a message (any: it stays for the firmware to take after), or has taken no packet for about 200 ms, or
// when the MAC did not come back from a tune.
//
// A packet, 31232 bytes (BLOCKS): 16 words of header (H_...), 30976 samples of 4+4 bits, the rest unused.
//
// The host's words while it streams (word()) are not messages (a message ends the stream): the host writes them to the SDIO
// function's register 2, whose bits show at SD + 0x120 here until taken. Only bits 0, 2 and 3 are used: bit 1 is the driver's own, and
// bits 4 and up do not arrive (measured). The three make 1..7: 1..6 is a digit of base 6 plus one, the most significant first,
// and 7 ends a number. Its first digit makes the sum of all its digits a multiple of 6. With five more: tune to that many MHz at
// once, or, a number under 256, that gain (gain()). With eleven more: the last five are MHz again and the six before them say
// when: the low 15 bits of the sample / 256 (as H_CHUNK) at which the program itself begins to tune, up to 0x6000 of them
// ahead. Any other count or sum: digits ran into each other (two that come before the program looks are one to it), and nothing
// is done.
//
// A tune at once (told:) starts the recorder anew: what the ring held and the packet begun are not sent. One at its place, within
// 2.4 GHz only (no clock of the chip is switched there: FINDINGS), ends the packet where it is, short (H_PARTS), and with P_PLACE
// the recorder is not started anew: it stands still while the MAC rests for the tune, and only that time and the part of 256
// samples around it are missing (look(), and "a tune that the recorder went through" in run()). P_STILL: cycles that it stands
// still beyond what the program times, a number found on the chip. P_RENEW: after so many such tunes one by a new start (0: never).
typedef unsigned int u32;
typedef volatile u32 v32;
#define R(a) (*(v32 *)(a))
#define CY R(0x4032011c) // 240 MHz
#define US R(0x40320120)
#define MAGIC 0x174ff0
#define SAVE ((u32 *)0x172000) // the headers of the firmware's packet pool, which SLOTS lie over
#define NSAVE 1000
#define RES ((v32 *)0x174000)
#define PAR ((v32 *)0x174800)
#define DESC ((v32 *)0x174900)
#define ID R(0x1748fc) // from the host: goes into every packet, which tells a stream's packets from the one's before
#define ORIG 0x152519 // the command's own handler
// A packet's header: SDIO's own word; the packet's number; its first sample / 256 (also over packets that were dropped, so a gap has
// its length; the rest of that division is H_SUB, the same in all packets until the recorder is started anew); ID; how many packets were whole when the host was offered this one (more than NUMBER + 1: it is behind); a packet's
// time in cycles; the MHz its samples were taken at (0: the host did not say); how often the stream was tuned so far; the gain;
// how many times 256 samples it has (fewer than a packet holds: a tune at its place ended it); H_SUB
enum { H_SDIO, H_NUMBER, H_CHUNK, H_ID, H_WHOLE, H_CYCLES, H_MHZ, H_TUNED, H_GAIN, H_PARTS, H_SUB, H_WORDS = 16 };
// PAR; RATE 0x60: 20 MS/s, 0x40: 40; CYCLES: a half of the ring lasts; PROBE 2: tune to MHZ and no more; PLACE 1: a tune at its
// place with the recorder running (20 MS/s only: at 40 there is no time for it)
enum { P_PACKETS, P_WIDTH, P_SOURCE, P_RATE, P_CYCLES, P_COUNT, P_PROBE, P_MHZ, P_GAIN, P_PLACE, P_STILL, P_RENEW };
// What the recorder runs on, the low bits here: 0, the receiver's own clock, with samples in two's complement; 80 MS/s, of which RATE takes
// every fourth or second, at any frequency. (2, the converter's clock: the carrier / 62.5 or / 58.75, offset binary: FINDINGS)
#define CLOCK R(0x4034202c)
#define CTL R(0x40342004)
#define SD 0x40240000
#define SD_MESSAGE 0x100 // in SD + 0x1c: the host has sent one (seen by sending one; the firmware takes it on this bit, at 0x13415c)
#define BLOCKS 61 // of 512 bytes in a packet, the most under 0x8000 bytes; also in the driver and in aic8800.h (kPacket)
#define SLOT (BLOCKS * 512)
#define PARTS ((SLOT - 64) / 256) // of 256 samples in a packet; a half of the ring has 64
#define NS 6 // packets that can wait, three in each of two pieces of the pool, 0x17000 bytes each
#define RUN 8 // parts packed between two looks at the host (service(), word()): a look costs more than its code shows
#define slot(i) ((u32 *)(((i) % NS < NS / 2 ? 0x1a8000 : 0x1c4000) + (i) % (NS / 2) * SLOT))
#define QN 6 // tunes that can wait for their place
#define SOON 10500 // cycles: longer than a run of packing
#define LATER 6144 // cycles after a half's end, by the count, at which it is taken with P_PLACE: two parts, for what the count is off (look())
static struct { u32 fill, iss, done, t, maxs, maxq, w0; } g; // (w0: the firmware's own width word)
static struct {
  u32 lo, hi, n, sum, mhz, at; // the host's digits (word()): the last five, those before them, how many, their sum; mhz and at: as
                          // the last 7 left them
  u32 p0, t0, per, sub;   // the recorder's place, in parts of 256 samples, at the cycle t0; the cycles of a part; the cycles by
                          // which its parts begin after a multiple of 256 samples of the stream
  u32 base;               // the part the ring began with at the recorder's last start
  u32 place, mac, gain, cur; // P_PLACE; the MAC's state, as it was when the recorder first started; the fixed gain; the MHz the
                          // receiver is tuned to
  u32 qn, asked, refused; // tunes that wait; the MAC was asked to rest for the first of them
  u32 cut, at0, at1, mhz1; // one done while the recorder ran, which the packing has not come to: the parts at0 up to at1 are left out
  u32 jump, still, renew, since, seen; // the parts by which those after it are numbered higher; P_STILL, P_RENEW; such tunes
                          // since the recorder's last start; the cycle of the last look that found the MAC not at rest
  struct { u32 at, mhz; } q[QN];
} h;

// The firmware's own
#define STATE R(0x40320038) // the MAC: where it is in bits 0..3, where it is to go in 4..7; 0 idle, 3 active
#define NEST R(0x1822d8)    // how deep its "interrupts off" is nested: at 0 its "on again" turns them on, also when they were off before
#define ENV ((const unsigned char *)0x182690) // the channel the PHY is on: band, width, three frequencies of 16 bits, transmit power, flags
#define phy_set_channel ((void (*)(const void *, u32))0x12321d)
struct chan { unsigned char band, type; unsigned short prim, centre1, centre2; signed char power; unsigned char flags; };

// Any whole MHz, not only a Wi-Fi channel's. As the firmware changes a channel (its 0x149758, under the MM task's 0x14497c): with the
// MAC idle. Call it with interrupts off. 0: done; 1: not a frequency for this; 2: the MAC did not come to rest within `wait`
// microseconds (0: it rests already), nothing is changed; 3: it did not come back to its state `st`. RES[13..15]: microseconds
// until idle, tuned, active again.
// Nothing may go over SDIO while the chip's clocks change: see TUNE_WAIT. Within 2.4 GHz none changes (read from the firmware:
// its 0x1213c0 switches the clock over only for another multiplier than the one at 0x4050900c, and the 2.4 GHz path, 0x121580,
// always asks for the same one): on that the tunes at a sample rely, during which the host goes on fetching. Not tried yet.
// 5 GHz has three parts, to 5334, to 5604 and above, with receive gain tables of their own, which the firmware swaps in that call,
// as it does the band's: measured to work with the MAC idle, as here. With the MAC active that hung the chip.
#define TUNE_WAIT 1000  // in a stream: with the 200 us for the recorder and some 150 us of phy_set_channel (measured) that is 1.4 ms at
                        // most after the host's last byte, and the driver keeps the bus to itself for 2 ms from then (aicsdr_tell())
#define TUNE_ALONE 10000 // the host waits for the answer; the driver's sleep thread writes to the chip 30 ms after the last traffic
// The receive gain. The firmware's table has five groups of 16 entries (five words of RF settings each), two groups for 2.4 GHz
// and three for the three parts of 5 GHz; the AGC picks the entry, from the least gain (0) to the most (15). e < 16: that entry
// of each group in all 16 places of the group, so that whatever the AGC picks is the same gain. Else: the firmware's own table
// again, automatic. By the firmware's loader (0x1237dc), with the MAC idle.
#define load_gain ((void (*)(u32, u32, u32, const u32 *))0x1237dd)
__attribute__((optimize("Os"), noinline)) static void gain(u32 e) {
  const u32 *const *const p = (const u32 *const *)0x16e6d8; // the firmware's pointers to its 5 GHz groups, the last first
  const u32 *const t[5] = {(const u32 *)0x16e458, (const u32 *)0x16e598, p[2], p[1], p[0]};
  u32 *const w = (u32 *)0x174400, g, i; // (80 words between RES and PAR: not on the firmware's stack)
  for (g = 0; g < 5; g++) {
    for (i = 0; i < 80; i++)
      w[i] = t[g][e < 16 ? 5 * e + i % 5 : i];
    load_gain(0, 16 * g, 16, w);
  }
}

// The recorder was stopped at the cycle `at`, after tunes in place: how far its place is from where the program has it, in
// samples (with what a stop takes), for who judges the count. RES[21..25]: how often, the sum, that of the squares, the least, the most
__attribute__((optimize("Os"), noinline)) static void off(u32 at) {
  const int e = (int)((R(0x40342228) - (h.p0 - h.base) * 256 - (at - h.t0) / (h.per >> 8)) << 17) >> 17;
  RES[21]++, RES[22] += (u32)e, RES[23] += (u32)(e * e);
  if (RES[21] == 1 || e < (int)RES[24])
    RES[24] = (u32)e;
  if (RES[21] == 1 || e > (int)RES[25])
    RES[25] = (u32)e;
}

// The MAC to its state `st` again, after it was asked to rest, whether it came to rest or not. 0: it is there
__attribute__((optimize("Os"), noinline)) static u32 back(u32 st, u32 wait) {
  const u32 t = US;
  STATE = st << 4;
  while ((STATE & 15) != st && US - t < wait)
    ;
  R(0x40328070) = 4; // the MAC's "idle" interrupt: the firmware did not ask for it
  return (STATE & 15) != st;
}

// `e`: gain() of it after the tune, which may have loaded the firmware's table again; 256: no
__attribute__((optimize("Os"), noinline)) static u32 tune(u32 mhz, u32 e, u32 wait, u32 st) {
  const struct chan c = {mhz > 4000, 0, (unsigned short)mhz, (unsigned short)mhz, 0, (signed char)ENV[8], 0};
  const u32 t = US;
  u32 err = 0, gone;
  if (mhz < 2350 || mhz > 6150 || (mhz > 2850 && mhz < 4850)) // where the synthesizer locks, less some 30 MHz at each end (FINDINGS)
    return 1;
  STATE = 0; // what its hal_machw_idle_req() (0x14d874) writes; the timer that one sets is not needed
  while ((STATE & 15) && US - t < wait)
    ;
  RES[13] = US - t;
  if (STATE & 15)
    err = 2;
  else {
    NEST++;
    phy_set_channel(&c, 0);
    if (e != 256)
      gain(e);
    NEST--;
    RES[14] = US - t;
  }
  gone = back(st, wait > TUNE_WAIT ? wait : TUNE_WAIT);
  RES[15] = US - t;
  return err ? err : gone ? 3 : 0;
}

// What the host wrote to register 2, if anything. After a 7: 4, h.mhz at once; 5, h.mhz at the sample 256 * h.at; 6, a number that
// is not whole. The driver's own bit is left for the firmware
static u32 word(void) {
  const u32 b = R(SD + 0x120) & 13, v = (b & 1) | (b >> 1 & 6), n = h.sum % 6 ? 0 : h.n;
  if (!b)
    return 0;
  R(SD + 0x120) = b; // taken
  if (!R(SD + 0x120))
    R(SD + 0x18) = 0x2000; // and the interrupt it made, as the firmware's handler would
  if (v < 7) {
    h.hi = h.hi * 6 + h.lo / 1296, h.lo = h.lo % 1296 * 6 + v - 1, h.sum += v - 1, h.n++;
    return 0;
  }
  h.mhz = h.lo, h.at = h.hi % 46656, h.lo = h.hi = h.n = h.sum = 0;
  return n == 6 ? 4 : n == 12 ? 5 : 6;
}

// Offers the host the next packet when it has taken the last. The SDIO part's status, for who wants more of it: a read is slow
static u32 service(void) {
  const u32 st = R(SD + 0x1c);
  if (g.iss != g.done) {
    if (!(st & 0x800))
      return st;
    (void)R(SD + 0x194);
    R(SD + 0x18) = 0x800;
    g.done++;
    const u32 d = CY - g.t;
    if (d > g.maxs)
      g.maxs = d;
  }
  if (g.fill == g.iss)
    return st;
  slot(g.iss)[H_WHOLE] = g.fill;
  DESC[0] = (u32)slot(g.iss);
  DESC[1] = 0;
  DESC[2] = 0x80000000 + SLOT;
  g.iss++;
  g.t = CY;
  __asm__ volatile("dsb");
  R(SD + 0x148) = 0x40;
  while (R(SD + 0x148) & 0x80)
    ;
  R(SD + 0x168) = (u32)DESC;
  R(SD + 0x16c)++;
  R(SD + 0x14c) = 0x40;
  return st;
}

static void width(void) { // the firmware writes its own there with every channel
  g.w0 = R(0x40330800);
  if (PAR[P_WIDTH] != 0xffffffff)
    R(0x40330800) = PAR[P_WIDTH];
}

// The part the recorder is in, by the clock; the cycles until it comes to the sample 256 * at of the first tune that waits
static u32 now(void) { return h.p0 + (CY - h.t0) / h.per; }
static int due(void) { return (int)((h.q[0].at - h.p0) * h.per - h.sub + h.t0 - CY); }
static void pop(void) {
  u32 i;
  for (h.qn--, i = 0; i < h.qn; i++)
    h.q[i] = h.q[i + 1];
}

// All that is looked at between two runs of packing, and all the time while the recorder fills its half: the host's packets, its
// words, and a tune whose place has come. 1: the host sent a message. 2: the MAC did not come back from a tune. 4: h.mhz at once,
// a tune or a gain. 8: the tune of h.q[0] now, by a new start of the recorder.
// With P_PLACE that tune is done here, while the recorder runs: the MAC is asked to rest, and at the first look that finds it so
// (the same one, unless a Wi-Fi frame is on the air) the firmware tunes, some 0.15 ms in which nothing else is done.
// The recorder stands still while the MAC rests, and goes on where it was (measured: FINDINGS). Its place cannot be read while
// it runs, so the rest is timed here and counted in: the ring's halves end that much later (h.t0), and what is recorded from
// then on is numbered that much higher (h.jump parts, h.sub). The packing is told which parts to leave out: the one the
// recorder stood in, the one before it, and those of the 10 us after. What the timing is off adds up from tune to tune, in
// where the program has the recorder and in the numbers alike: up to 10 us of it the parts left out are the right ones, up
// to LATER a half of the ring is whole when it is taken. So after P_RENEW such tunes the next one is done by a new start of
// the recorder, which is exact and begins the count anew.
__attribute__((optimize("Os"), noinline)) static u32 look(void) {
  u32 r = service() & SD_MESSAGE ? 1 : 0, t, w0;
  const u32 w = word();
  if (w == 4)
    return r | 4;
  if (w == 5) { // (at most 0x6000 places ahead; what looks further away has been: now)
    const u32 d = (h.at - now()) & 0x7fff;
    if (h.qn == QN || h.mhz < 2350 || h.mhz > 2850 || h.cur > 4000)
      h.refused++;
    else
      h.q[h.qn].at = now() + (d < 0x6000 ? d : 0), h.q[h.qn++].mhz = h.mhz;
  } else if (w)
    h.refused++;
  if (!h.qn || h.cut || due() > 0)
    return r;
  if (!h.place || (h.renew && h.since >= h.renew))
    return r | 8;
  w0 = h.asked;
  if (!w0) { // (it rests within a microsecond, unless a frame is on the air: measured)
    for (STATE = 0, h.asked = 1, h.seen = CY; (STATE & 15) && CY - h.seen < 720;)
      ;
    t = CY;
  } else // after a frame: it came to rest between the last look, which found it busy, and this one
    t = h.seen + (CY - h.seen) / 2;
  if (STATE & 15) {
    h.seen = CY;
    return r;
  }
  h.at0 = h.p0 - 65 + (h.seen - h.t0 + 64 * h.per) / h.per; // the part before the one the recorder was in when it still ran
  h.since += w0 ? 16 : 1; // (after a frame the time is known to some 3 us only)
  RES[20] += w0 ? 0x10001 : 1; // tunes in place, and in the upper half those of them that waited for a frame
  RES[12] = tune(h.q[0].mhz, h.gain < 16 ? h.gain : 256, 0, h.mac);
  t = CY - t + h.still; // the recorder stood still for this long
  h.t0 += t, t += h.sub;
  width();
  for (w0 = US; US - w0 < 10;) // (as after a tune at once)
    ;
  h.at1 = now() + 1, h.mhz1 = h.cur = h.q[0].mhz, h.cut = 1, h.asked = 0;
  h.jump = t / h.per, h.sub = t % h.per, h.base += h.jump, h.p0 += h.jump;
  pop();
  return RES[12] ? r | 2 : r;
}

// Samples from p to end (64 at a time) -> as many bytes: the 12-bit values (signed) clipped to +-512, in steps of 64, offset binary 0..15.
// A word from the top nibble down: I0 I2 I1 I3 Q0 Q2 Q1 Q3. A ring word is two signed 16-bit halves, I and Q with 4 bits of
// nothing below each, so ssat16 clips both at once, to 14 bits; the level is then bits 10..13, in two's complement: that is
// set right for 4 samples at once at the end. 8 samples: a load of 8 words (10 cycles), 24 instructions, two single stores
// (2 cycles each; two together or one of both words cost more). All instructions 4 bytes long: with 2-byte ones among
// them it took a cycle more. pack_test.py checks the bytes; FINDINGS.md has what was measured on the chip.
__attribute__((naked, noipa)) static void pack(const u32 *p, u32 *o, const u32 *end) {
  __asm__ volatile(
      ".macro pr a b\n ssat16 \\a,#14,\\a\n ssat16 \\b,#14,\\b\n lsr.w \\b,\\b,#8\n sel \\a,\\a,\\b\n.endm\n"
      ".macro qd o a b c d\n pr \\a \\b\n pr \\c \\d\n eor \\a,\\a,\\c,lsr #4\n and \\a,r12,\\a,lsl #2\n eor \\o,\\a,\\c,lsr #2\n eor \\o,\\o,#0x88888888\n.endm\n"
      "push {r2,r4-r11,lr}\n mov r8,r0\n mov r9,r1\n mov r12,#0xa0000\n msr APSR_g,r12\n mov r12,#0xf0f0f0f0\n .balign 4\n"
      "1:\n .set k,0\n.rept 8\n ldmia.w r8!,{r0-r7}\n .if k\n str.w lr,[r9,#8*k-4]\n .endif\n qd r0 r0 r1 r2 r3\n str.w r0,[r9,#8*k]\n qd lr r4 r5 r6 r7\n .set k,k+1\n.endr\n"
      " str.w lr,[r9,#60]\n add r9,r9,#64\n ldr r0,[sp]\n cmp r8,r0\n bne 1b\n pop {r2,r4-r11,pc}\n");
}

// How fast does the recorder run? It records for P_CYCLES << k cycles and says how far it got in the ring: RES[8 + k] the cycles, RES[16 + k]
// its status word, the last sample's place in the low bits. (While it runs that reads 0.)
static void __attribute__((noinline)) probe(void) {
  u32 m, k, t;
  __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(m));
  const u32 w0 = R(0x40330800), s0 = R(0x40342000), s1 = CLOCK, rate = PAR[P_RATE];
  if (PAR[P_WIDTH] != 0xffffffff)
    R(0x40330800) = PAR[P_WIDTH];
  CLOCK = s1 & ~0x8fu;
  R(0x40342000) = PAR[P_SOURCE];
  t = US;
  while (US - t < 2000)
    ;
  for (k = 0; k < 8; k++) {
    CTL = 0x301 | rate;
    t = CY;
    while (CY - t < PAR[P_CYCLES] << k)
      ;
    CTL = 0x309 | rate;
    RES[8 + k] = CY - t;
    t = CY;
    while ((R(0x40342228) >> 31) && CY - t < 48000)
      ;
    RES[16 + k] = R(0x40342228);
    CTL = 0;
  }
  R(0x40342000) = s0;
  CLOCK = s1;
  R(0x40330800) = w0;
  RES[0] = 0x600d;
  __asm__ volatile("msr primask, %0" ::"r"(m));
}

// A packet of n parts is whole
#define DONE(n) \
  do { \
    slot(g.fill)[H_PARTS] = (n), slot(g.fill)[H_NUMBER] = g.fill; \
    if (++g.fill == PAR[P_PACKETS]) \
      goto out; \
  } while (0)

static void run(void) {
  u32 m, i, j, n = 0, k, t, late = 0, drop = 0, part = 0, skip = 0, chunk = 0, mx = 0, why = 0, s0, s1, t1;
  u32 sub = 0, run, hop = 0, sum = 0, halves = 0, taken = 0, heard;
  u32 *o = 0;
  u32 mhz = PAR[P_MHZ], tuned = 0, refused = 0;
  const u32 rate = PAR[P_RATE], cycles = PAR[P_CYCLES], count = PAR[P_COUNT], id = ID;
  __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(m));
  for (i = 0; i < 32; i++)
    RES[i] = 0;
  for (i = 0; i < sizeof g / 4; i++)
    ((u32 *)&g)[i] = 0;
  for (i = 0; i < sizeof h / 4; i++)
    ((u32 *)&h)[i] = 0;
  h.per = cycles / 64, h.place = PAR[P_PLACE] && rate == 0x60, h.gain = PAR[P_GAIN], h.cur = mhz, h.still = PAR[P_STILL], h.renew = PAR[P_RENEW];
  for (i = 0; i < NS; i++)
    for (j = 0; j < SLOT / 4; j++) {
      const u32 a = (u32)(slot(i) + j), w = R(a);
      if ((w >> 8 & 0xffff) == 0x1aa && n < NSAVE) {
        SAVE[2 * n] = a;
        SAVE[2 * n + 1] = w;
        n++;
      }
    }
  width();
  s0 = R(0x40342000);
  s1 = CLOCK;
  CLOCK = s1 & ~0x8fu;
  R(0x40342000) = PAR[P_SOURCE];
  t = US;
  while (US - t < 2000)
    ;
  h.mac = STATE & 15; // (now, not at the start: there it may still be on its way from the tune before the stream, and every
                      // tune of the stream would leave it where it was seen then)
  heard = t1 = US;
  k = 0;
again: // the recorder from the ring's start, a packet from its start
  CTL = 0x301 | rate;
  j = CY;
  if (k) { // not the first start: where in the stream this one is, to the cycle, counted on from the end (t) of the half that the
           // last one was in. Nothing is rounded away: the sample numbers stay right over any number of starts
    const u32 u = (u32)((int)(j - t) + (int)(h.sub + cycles));
    h.base += 64 * (k - 1) + u / h.per, h.sub = u % h.per;
  }
  t = j;
  part = 0;
  chunk = h.base, sub = h.sub, h.since = 0;
  for (k = 1;; k++) {
    t += cycles;
    h.p0 = h.base + 64 * (k - 1), h.t0 = t - cycles;
    if ((int)(CY - t) > 0) { // the recorder came to the half that it had not been given back yet: what it holds now is not known
      late++;
      goto lost;
    }
    i = US; // the host gone: it has taken no packet for 0.2 s, whether there were any or not
    if (g.done != taken)
      taken = g.done, heard = i;
    else if (i - heard > 200000) {
      why = 1;
      goto out;
    }
    while ((int)(CY - (t = h.t0 + cycles)) < (int)(h.place ? LATER : 720)) // (a tune in place moves the half's end)
      if ((j = look()) > 1)
        goto did;
    CTL = (k & 1 ? 0x201 : 0x101) | rate; // the recorder has the one half, this the other
    const u32 *p = (const u32 *)(k & 1 ? 0x100000 : 0x110000);
    for (i = 0; i < 64; i += run, p += 256 * run, chunk += run) {
      while (h.qn && !h.cut && !h.asked && (u32)(due() - 1) < SOON) // a tune's place comes within this run: it is waited for
        ;
      j = look();
      t = h.t0 + cycles;
      if (j & 1) {
        why = 2;
        goto out;
      }
      if (j)
        goto did;
      run = PARTS - part < 64 - i ? PARTS - part : 64 - i; // parts in one go: to the packet's end or the half's, RUN at most
      if (run > RUN)
        run = RUN;
      if (h.asked) // (the MAC is in a frame: when it comes to rest is to be seen closely)
        run = 1;
      if (h.cut) { // a tune that the recorder went through: the packet ends before it, and the next one begins after it
        if (chunk - h.at0 < h.at1 - h.at0) {
          if (part && !skip)
            DONE(part);
          part = 0;
          run = h.at1 - chunk < 64 - i ? h.at1 - chunk : 64 - i;
          if (chunk + run == h.at1) // (the parts after it are numbered on from the time the recorder stood still)
            h.cut = 0, mhz = h.mhz1, tuned++, chunk += h.jump, sub = h.sub;
          continue;
        }
        if (h.at0 - chunk < run)
          run = h.at0 - chunk;
      }
      if (!part) {
        const u32 q = g.fill - g.done;
        if (q > g.maxq)
          g.maxq = q;
        skip = q >= NS;
        if (skip) {
          drop++;
        } else {
          o = slot(g.fill);
          o[H_SDIO] = 0x1f0000 + SLOT - 4;
          o[H_CHUNK] = chunk;
          o[H_ID] = id;
          o[H_CYCLES] = cycles * PARTS / 64;
          o[H_MHZ] = mhz;
          o[H_TUNED] = tuned;
          o[H_GAIN] = h.gain | (R(0x4033b200) & 0xff) << 8; // and what the AGC last chose, dB
          o[H_SUB] = sub / (cycles >> 14);
          o += H_WORDS;
        }
      }
      if (!skip) {
        pack(p, o, p + 256 * run);
        if (count) // a number at the start of every 256 samples, the rest as packed: so its time is a real stream's
          for (j = 0; j < 64 * run; j += 64)
            o[j] = chunk * 64 + j;
        o += 64 * run;
      }
      part += run;
      if (part == PARTS) {
        part = 0;
        if (!skip)
          DONE(PARTS);
      }
    }
    CTL = 0x301 | rate;
    const u32 d = CY - t; // from the half's end until it is given back: under `cycles`, or the next round is late
    if (d > mx)
      mx = d;
    sum += d >> 8, halves++;
    continue;
  did:
    if (j & 2) {
      why = 3; // the MAC is not as it was: no stream on that
      goto out;
    }
    if (j & 4) { // at once: tunes that wait are dropped
      h.qn = 0;
      if (h.asked && back(h.mac, TUNE_WAIT)) {
        why = 3;
        goto out;
      }
      h.asked = 0;
    } else { // at its place: the packet that was begun is sent as far as it came
      if (part && !skip)
        DONE(part);
      h.mhz = h.q[0].mhz;
      pop();
    }
    hop = 1;
  lost:
    // The recorder from its start again, for another frequency or because it was not kept up with. The packet that was begun is
    // not sent (but see above), and the next one's sample number is where the recorder is by the clock: a gap of the time this
    // took (again:)
    CTL = 0x309 | rate;
    i = CY;
    while ((R(0x40342228) >> 31) && CY - i < 48000)
      ;
    if (h.since)
      off(i);
    CTL = 0;
    if (h.cut) // (what the ring held of it is gone)
      h.cut = 0, mhz = h.mhz1, tuned++;
    if (hop) { // the recorder stands still meanwhile. The next packet is the first of the new frequency and says so
      hop = 0;
      // a number under 256 is a gain (gain()), where the receiver is; a frequency keeps a fixed gain
      const u32 f = h.mhz < 256 ? mhz : h.mhz;
      if ((RES[12] = tune(f, h.mhz < 256 ? h.mhz : h.gain < 16 ? h.gain : 256, TUNE_WAIT, h.mac)) == 3) {
        why = 3;
        goto out;
      }
      if (RES[12])
        refused++;
      else {
        if (h.mhz < 256)
          h.gain = h.mhz;
        h.cur = mhz = f, tuned++;
        width();
      }
      i = US;
      while (US - i < 10) // (measured with this: the first sample after is on the new frequency at full level)
        ;
    }
    goto again;
  }
out:
  t1 = US - t1;
  if (h.asked && back(h.mac, TUNE_WAIT) && !why) // the MAC was asked to rest for a tune that is not done now
    why = 3;
  CTL = 0x309 | rate;
  t = CY;
  while ((R(0x40342228) >> 31) && CY - t < 48000)
    ;
  RES[18] = R(0x40342228); // where the recorder stopped, and where the clock says it was when it was told to: for who
  RES[19] = (h.p0 - h.base) * 256 + (t - h.t0) / (cycles >> 14); // wants to know whether it ran evenly (samples, of the ring's 32768)
  if (h.since)
    off(t);
  CTL = 0;
  R(0x40342000) = s0;
  CLOCK = s1;
  R(0x40330800) = g.w0;
  if (why)
    g.fill = g.iss; // what the host was not offered yet is of no use to it
  t = US;
  while (g.fill != g.done && US - t < 2000000)
    service();
  for (i = 0; i < n; i++)
    R(SAVE[2 * i]) = SAVE[2 * i + 1];
  RES[1] = g.fill;
  RES[2] = g.done;
  RES[3] = drop;
  RES[4] = late;
  RES[5] = mx;
  RES[6] = g.maxq;
  RES[7] = g.maxs;
  RES[8] = t1;
  RES[9] = why;
  RES[10] = n;
  RES[11] = tuned | (refused + h.refused) << 16;
  RES[16] = sum;
  RES[17] = halves;
  RES[0] = 0x600d;
  __asm__ volatile("msr primask, %0" ::"r"(m));
}

__attribute__((section(".entry"), used)) int entry(int id, u32 *p, int d, int s) {
  if (p[0] == MAGIC) {
    if (PAR[P_PROBE] == 2) {
      u32 m;
      __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(m));
      RES[12] = tune(PAR[P_MHZ], PAR[P_GAIN], TUNE_ALONE, STATE & 15);
      RES[0] = 0x600d;
      __asm__ volatile("msr primask, %0" ::"r"(m));
    } else if (PAR[P_PROBE])
      probe();
    else
      run();
  }
  return ((int (*)(int, u32 *, int, int))ORIG)(id, p, d, s);
}
