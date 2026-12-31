// SPDX-License-Identifier: GPL-2.0-only
// Runs on the AIC8800D80's Cortex-M4 beside its Wi-Fi firmware (fmacfw_8800d80_u02.bin, ../tools/fetch-firmware.sh: the addresses are
// that build's): records I/Q into the chip's 128 KiB ring without a gap, packs it to 4+4 bits and sends it over SDIO.
// After henkwiedig's live.c and live4.c (sbc-groundstations, branch runcam-analog-rx, MIT: LICENSE.sbc-groundstations), which found how
// all of this is done; new here: the settings at PAR, the source and the rate among them, and the count for a test.
//
// It sits on the "read memory" command and starts when that is asked for the address MAGIC; interrupts are off until the end, which
// comes when the host sends a message (any: it stays for the firmware to take after), or has taken no packet for about 200 ms, or
// when the MAC did not come back from a tune.
//
// A packet, 31232 bytes (BLOCKS): 16 words of header (H_...), 30976 samples of 4+4 bits, the rest unused.
//
// The host's words while it streams (word()) are not messages (a message ends the stream): the host writes them to the SDIO
// function's register 2, whose bits show at SD + 0x120 here until taken. Only bits 0, 2 and 3 are used: bit 1 is the driver's own, and
// bits 4 and up do not arrive (measured). The three make 1..7: 1..6 is a digit of base 6 plus one, the most significant of five
// first; 7 after them: tune to that many MHz, or, a number under 256, that gain (gain()).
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
// its length); ID; how many packets were whole when the host was offered this one (more than NUMBER + 1: it is behind); a packet's
// time in cycles; the MHz its samples were taken at (0: the host did not say); how often the stream was tuned so far
enum { H_SDIO, H_NUMBER, H_CHUNK, H_ID, H_WHOLE, H_CYCLES, H_MHZ, H_TUNED, H_GAIN, H_WORDS = 16 };
// PAR; RATE 0x60: 20 MS/s, 0x40: 40; CYCLES: a half of the ring lasts; PROBE 2: tune to MHZ and no more
enum { P_PACKETS, P_WIDTH, P_SOURCE, P_RATE, P_CYCLES, P_COUNT, P_PROBE, P_MHZ, P_GAIN };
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
static struct { u32 fill, iss, done, t, maxs, maxq; } g;

// The firmware's own
#define STATE R(0x40320038) // the MAC: where it is in bits 0..3, where it is to go in 4..7; 0 idle, 3 active
#define NEST R(0x1822d8)    // how deep its "interrupts off" is nested: at 0 its "on again" turns them on, also when they were off before
#define ENV ((const unsigned char *)0x182690) // the channel the PHY is on: band, width, three frequencies of 16 bits, transmit power, flags
#define phy_set_channel ((void (*)(const void *, u32))0x12321d)
struct chan { unsigned char band, type; unsigned short prim, centre1, centre2; signed char power; unsigned char flags; };

// Any whole MHz, not only a Wi-Fi channel's. As the firmware changes a channel (its 0x149758, under the MM task's 0x14497c): with the
// MAC idle. Call it with interrupts off. 0: done; 1: not a frequency for this; 2: the MAC did not come to rest within `wait`
// microseconds, nothing is changed; 3: it did not come back within `wait`. RES[13..15]: microseconds until idle, tuned, active again.
// Nothing may go over SDIO while the chip's clocks change: see TUNE_WAIT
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

// `e`: gain() of it after the tune, which may have loaded the firmware's table again; 256: no
__attribute__((optimize("Os"), noinline)) static u32 tune(u32 mhz, u32 e, u32 wait) {
  const struct chan c = {mhz > 4000, 0, (unsigned short)mhz, (unsigned short)mhz, 0, (signed char)ENV[8], 0};
  const u32 st = STATE & 15, t = US;
  u32 err = 0, t2;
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
  STATE = st << 4;
  t2 = US;
  while ((STATE & 15) != st && US - t2 < wait)
    ;
  R(0x40328070) = 4; // the MAC's "idle" interrupt: the firmware did not ask for it
  RES[15] = US - t;
  return err ? err : (STATE & 15) != st ? 3 : 0;
}

// What the host wrote to register 2, if anything. 4: tune to *acc MHz. The driver's own bit is left for the firmware
static u32 word(u32 *acc) {
  const u32 b = R(SD + 0x120) & 13, v = (b & 1) | (b >> 1 & 6);
  if (!b)
    return 0;
  R(SD + 0x120) = b; // taken
  if (!R(SD + 0x120))
    R(SD + 0x18) = 0x2000; // and the interrupt it made, as the firmware's handler would
  if (v < 7)
    *acc = (*acc * 6 + v - 1) % 7776; // five digits
  return v == 7 ? 4 : 0;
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

static void run(void) {
  u32 m, i, j, n = 0, k, t, late = 0, drop = 0, part = 0, skip = 0, chunk = 0, mx = 0, why = 0, s0, s1, w0, t1;
  u32 base, run, hop = 0, sum = 0, halves = 0, taken = 0, heard;
  u32 *o = 0;
  u32 mhz = PAR[P_MHZ], tuned = 0, refused = 0, acc = 0, fixed = PAR[P_GAIN];
  const u32 rate = PAR[P_RATE], cycles = PAR[P_CYCLES], count = PAR[P_COUNT], id = ID;
  __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(m));
  for (i = 0; i < 32; i++)
    RES[i] = 0;
  for (i = 0; i < 6; i++)
    ((u32 *)&g)[i] = 0;
  for (i = 0; i < NS; i++)
    for (j = 0; j < SLOT / 4; j++) {
      const u32 a = (u32)(slot(i) + j), w = R(a);
      if ((w >> 8 & 0xffff) == 0x1aa && n < NSAVE) {
        SAVE[2 * n] = a;
        SAVE[2 * n + 1] = w;
        n++;
      }
    }
  w0 = R(0x40330800);
  if (PAR[P_WIDTH] != 0xffffffff)
    R(0x40330800) = PAR[P_WIDTH];
  s0 = R(0x40342000);
  s1 = CLOCK;
  CLOCK = s1 & ~0x8fu;
  R(0x40342000) = PAR[P_SOURCE];
  t = US;
  while (US - t < 2000)
    ;
  heard = t1 = US;
again: // the recorder from the ring's start, a packet from its start
  CTL = 0x301 | rate;
  t = CY;
  part = 0;
  base = chunk;
  for (k = 1;; k++) {
    t += cycles;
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
    while ((int)(CY - t) < 720) {
      service();
      if (word(&acc))
        goto told;
    }
    CTL = (k & 1 ? 0x201 : 0x101) | rate; // the recorder has the one half, this the other
    const u32 *p = (const u32 *)(k & 1 ? 0x100000 : 0x110000);
    for (i = 0; i < 64; i += run, p += 256 * run, chunk += run) {
      run = PARTS - part < 64 - i ? PARTS - part : 64 - i; // parts in one go: to the packet's end or the half's, RUN at most
      if (run > RUN)
        run = RUN;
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
          o[H_GAIN] = fixed | (R(0x4033b200) & 0xff) << 8; // and what the AGC last chose, dB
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
        if (!skip) {
          slot(g.fill)[H_NUMBER] = g.fill;
          g.fill++;
          if (g.fill == PAR[P_PACKETS])
            goto out;
        }
      }
      if (service() & SD_MESSAGE) {
        why = 2;
        goto out;
      }
      if (word(&acc))
        goto told;
    }
    CTL = 0x301 | rate;
    const u32 d = CY - t; // from the half's end until it is given back: under `cycles`, or the next round is late
    if (d > mx)
      mx = d;
    sum += d >> 8, halves++;
    continue;
  told:
    hop = 1;
  lost:
    // The recorder from its start again, for another frequency or because it was not kept up with. The packet that was begun is
    // not sent, and the next one's sample number is where the recorder would be by the clock: a gap of the time this took
    chunk = base + 64 * k + (int)(CY - t) / (int)(cycles / 64);
    CTL = 0x309 | rate;
    t = CY;
    while ((R(0x40342228) >> 31) && CY - t < 48000)
      ;
    CTL = 0;
    if (hop) { // the recorder stands still meanwhile. The next packet is the first of the new frequency and says so
      hop = 0;
      // a number under 256 is a gain (gain()), where the receiver is; a frequency keeps a fixed gain
      const u32 f = acc < 256 ? mhz : acc;
      if ((RES[12] = tune(f, acc < 256 ? acc : fixed < 16 ? fixed : 256, TUNE_WAIT)) == 3) {
        why = 3; // the MAC is not as it was: no stream on that
        goto out;
      }
      if (RES[12])
        refused++;
      else {
        if (acc < 256)
          fixed = acc;
        mhz = f, tuned++;
        w0 = R(0x40330800); // the firmware writes the width there with every channel
        if (PAR[P_WIDTH] != 0xffffffff)
          R(0x40330800) = PAR[P_WIDTH];
      }
      acc = 0;
      i = US;
      while (US - i < 10) // (measured with this: the first sample after is on the new frequency at full level)
        ;
    }
    chunk += (CY - t) / (cycles / 64);
    goto again;
  }
out:
  t1 = US - t1;
  CTL = 0x309 | rate;
  t = CY;
  while ((R(0x40342228) >> 31) && CY - t < 48000)
    ;
  CTL = 0;
  R(0x40342000) = s0;
  CLOCK = s1;
  R(0x40330800) = w0;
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
  RES[11] = tuned | refused << 16;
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
      RES[12] = tune(PAR[P_MHZ], PAR[P_GAIN], TUNE_ALONE);
      RES[0] = 0x600d;
      __asm__ volatile("msr primask, %0" ::"r"(m));
    } else if (PAR[P_PROBE])
      probe();
    else
      run();
  }
  return ((int (*)(int, u32 *, int, int))ORIG)(id, p, d, s);
}
