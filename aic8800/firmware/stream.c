// SPDX-License-Identifier: GPL-2.0-only
// Runs on the AIC8800D80's Cortex-M4 beside its Wi-Fi firmware (fmacfw_8800d80_u02.bin, ../tools/fetch-firmware.sh: the addresses are
// that build's): records I/Q into the chip's 128 KiB ring without a gap, packs it to 4+4 bits and sends it over SDIO.
// After henkwiedig's live.c and live4.c (sbc-groundstations, branch runcam-analog-rx, MIT: LICENSE.sbc-groundstations), which found how
// all of this is done; new here: the settings at PAR, the source and the rate among them, and the count for a test.
//
// It sits on the "read memory" command and starts when that is asked for the address MAGIC; interrupts are off until the end, which
// comes when the host sends a message (any: it stays for the firmware to take after), or has taken no packet for about 200 ms.
//
// A packet, 23552 bytes (BLOCKS): 16 words of header (H_...), 23040 samples of 4+4 bits, the rest unused.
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
// time in cycles
enum { H_SDIO, H_NUMBER, H_CHUNK, H_ID, H_WHOLE, H_CYCLES, H_WORDS = 16 };
enum { P_PACKETS, P_WIDTH, P_SOURCE, P_RATE, P_CYCLES, P_FRACTION, P_COUNT, P_PROBE }; // PAR; RATE 0x60: 1/4, 0x40: 1/2 of the source's; CYCLES.FRACTION: a half of the ring
#define CTL R(0x40342004)
#define SD 0x40240000
#define SD_MESSAGE 0x100 // in SD + 0x1c: the host has sent one (seen by sending one; the firmware takes it on this bit, at 0x13415c)
#define BLOCKS 46 // of 512 bytes in a packet; also in the driver and in aic8800.h (kPacket)
#define SLOT (BLOCKS * 512)
#define PARTS (BLOCKS / 46 * 90) // of 256 samples in a packet; a half of the ring has 64
#define NS (8 * 46 / BLOCKS) // packets that can wait: two pieces of the pool, 0x17000 bytes each
#define slot(i) ((u32 *)(((i) & NS / 2 ? 0x1c4000 : 0x1a8000) + ((i) & (NS / 2 - 1)) * SLOT))
static struct { u32 fill, iss, done, t, maxs, maxq; } g;

static void service(void) {
  if (g.iss != g.done) {
    if (!(R(SD + 0x1c) & 0x800))
      return;
    (void)R(SD + 0x194);
    R(SD + 0x18) = 0x800;
    g.done++;
    const u32 d = CY - g.t;
    if (d > g.maxs)
      g.maxs = d;
  }
  if (g.fill == g.iss)
    return;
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
}

// 256 samples -> 256 bytes: the 12-bit values clipped to +-512, in steps of 64, offset binary 0..15.
// A word from the top nibble down: I0 I2 I1 I3 Q0 Q2 Q1 Q3
__attribute__((naked, noipa)) static void pack(const u32 *p, u32 *o) {
  __asm__ volatile(
      ".macro pr a b\n lsr \\b,\\b,#8\n sel \\a,\\a,\\b\n uqadd8 \\a,\\a,r10\n uqsub8 \\a,\\a,r11\n.endm\n"
      ".macro qd o a b c d\n pr \\a \\b\n pr \\c \\d\n and \\a,r12,\\a,lsl #2\n and \\c,lr,\\c,lsr #2\n orr \\o,\\a,\\c\n.endm\n"
      "push {r4-r11,lr}\n mov r10,#0xa0000\n msr APSR_g,r10\n mov r10,#0x60606060\n mov r11,#0xc0c0c0c0\n mov r12,#0xf0f0f0f0\n mov lr,#0x0f0f0f0f\n .balign 8\n"
      "1:\n.rept 16\n ldmia r0!,{r2-r9}\n qd r2 r2 r3 r4 r5\n qd r3 r6 r7 r8 r9\n stmia r1!,{r2,r3}\n.endr\n"
      " tst r0,#0x200\n bne 1b\n pop {r4-r11,pc}\n");
}

// How fast does the recorder run? It records for P_CYCLES << k cycles and says how far it got in the ring: RES[8 + k] the cycles, RES[16 + k]
// its status word, the last sample's place in the low bits. (While it runs that reads 0.)
static void __attribute__((noinline)) probe(void) {
  u32 m, k, t;
  __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(m));
  const u32 w0 = R(0x40330800), s0 = R(0x40342000), s1 = R(0x4034202c), rate = PAR[P_RATE];
  if (PAR[P_WIDTH] != 0xffffffff)
    R(0x40330800) = PAR[P_WIDTH];
  R(0x4034202c) = (s1 & ~0x8fu) | 2;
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
  R(0x4034202c) = s1;
  R(0x40330800) = w0;
  RES[0] = 0x600d;
  __asm__ volatile("msr primask, %0" ::"r"(m));
}

static void run(void) {
  u32 m, i, j, n = 0, k, t, fr = 0, late = 0, drop = 0, row = 0, part = 0, skip = 0, chunk = 0, mx = 0, why = 0, s0, s1, w0, t1;
  u32 *o = 0;
  const u32 rate = PAR[P_RATE], cycles = PAR[P_CYCLES], fraction = PAR[P_FRACTION], count = PAR[P_COUNT], id = ID;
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
  s1 = R(0x4034202c);
  R(0x4034202c) = (s1 & ~0x8fu) | 2;
  R(0x40342000) = PAR[P_SOURCE];
  t = US;
  while (US - t < 2000)
    ;
  CTL = 0x301 | rate;
  t = CY;
  t1 = US;
  for (k = 1;; k++) {
    t += cycles;
    fr += fraction;
    if (fr < fraction)
      t++;
    if ((int)(CY - t) > 0)
      late++;
    while ((int)(CY - t) < 720)
      service();
    CTL = (k & 1 ? 0x201 : 0x101) | rate; // the recorder has the one half, this the other
    const u32 *p = (const u32 *)(k & 1 ? 0x100000 : 0x110000);
    for (i = 0; i < 64; i++, p += 256, chunk++) {
      if (!part) {
        const u32 q = g.fill - g.done;
        if (q > g.maxq)
          g.maxq = q;
        skip = q >= NS;
        if (skip) {
          drop++;
          if (++row > 200 * 90 / PARTS) {
            why = 1;
            goto out;
          }
        } else {
          row = 0;
          o = slot(g.fill);
          o[H_SDIO] = 0x1f0000 + SLOT - 4;
          o[H_CHUNK] = chunk;
          o[H_ID] = id;
          o[H_CYCLES] = cycles * PARTS / 64;
          o += H_WORDS;
        }
      }
      if (!skip) {
        if (count)
          for (j = 0; j < 64; j++)
            o[j] = chunk * 64 + j;
        else
          pack(p, o);
        o += 64;
      }
      if (++part == PARTS) {
        part = 0;
        if (!skip) {
          slot(g.fill)[H_NUMBER] = g.fill;
          g.fill++;
          if (g.fill == PAR[P_PACKETS])
            goto out;
        }
      }
      service();
      if (R(SD + 0x1c) & SD_MESSAGE) {
        why = 2;
        goto out;
      }
    }
    CTL = 0x301 | rate;
    const u32 d = CY - t;
    if (d > mx)
      mx = d;
  }
out:
  t1 = US - t1;
  CTL = 0x309 | rate;
  t = CY;
  while ((R(0x40342228) >> 31) && CY - t < 48000)
    ;
  CTL = 0;
  R(0x40342000) = s0;
  R(0x4034202c) = s1;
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
  RES[0] = 0x600d;
  __asm__ volatile("msr primask, %0" ::"r"(m));
}

__attribute__((section(".entry"), used)) int entry(int id, u32 *p, int d, int s) {
  if (p[0] == MAGIC) {
    if (PAR[P_PROBE])
      probe();
    else
      run();
  }
  return ((int (*)(int, u32 *, int, int))ORIG)(id, p, d, s);
}
