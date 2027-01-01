// SPDX-License-Identifier: GPL-2.0-only
// What tone.c and ../video/video.c share: the registers, and the transmitter's digital side on and off. ../TX.md says what they are
typedef unsigned int u32;
typedef volatile u32 v32;
#define R(a) (*(v32 *)(a))
#define CY R(0x4032011c) // 240 MHz
#define US R(0x40320120)
#define MAGIC 0x174ff0
#define RES ((v32 *)0x174000)
#define PAR ((v32 *)0x174800)
#define ORIG 0x152519 // the "read memory" command's own handler
#define RING ((v32 *)0x100000)
#define STATE R(0x40320038) // the MAC: where it is in bits 0..3, where it is to go in 4..7
#define CTL R(0x40342004)   // the recorder
#define END R(0x40342228)   // bit 31: it runs yet
#define TONE 0x4034206c     // amplitude in bits 0..11, frequency in 12..25 (signed, 160 MHz / 32768 a step), bit 28: on
#define OUT 0x40344088      // the output stage: bits 20..22 on, its low byte the gain step (0..5), stronger (6), by hand (7)
#define ON (1u << 28)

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
#define old ((v32 *)0x174180) // what they were: beside the results, as ../video/video.c nearly fills its 4 KiB

static void wait_us(u32 us) {
  const u32 t = US;
  while (US - t < us)
    ;
}
