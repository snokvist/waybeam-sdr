/* SPDX-License-Identifier: GPL-2.0-only */
/* Registers of the CYW43439 as the programs here use them. Names and uses: docs/registers.md of cyw43-fun. */
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
#define D11 0x18001000u	/* the Wi-Fi MAC */
#define R16(o) (*(volatile u16 *)(D11 + (o)))
#define R32(o) (*(volatile u32 *)(D11 + (o)))
#define CYC (*(volatile u32 *)0xE0001004)
#define udelay(n) ((void (*)(u32))0x80bab5)(n)	/* the ROM's */

static inline u16 phy_r(u16 a) { R16(0x3fc) = a; (void)R16(0x3fc); return R16(0x3fe); }
static inline void phy_w(u16 a, u16 v) { R16(0x3fc) = a; (void)R16(0x3fc); R16(0x3fe) = v; }
static inline void phy_m(u16 a, u16 mask, u16 v) { phy_w(a, (phy_r(a) & ~mask) | v); }
static inline void phy_fast(u16 a, u16 v) { R32(0x3fc) = a | (u32)v << 16; }	/* address and value in one write */
static inline u16 radio_r(u16 a) { R16(0x3d8) = a; return R16(0x3da); }
static inline void radio_w(u16 a, u16 v) { R16(0x3d8) = a; R16(0x3da) = v; }
static inline void radio_m(u16 a, u16 mask, u16 v) { radio_w(a, (radio_r(a) & ~mask) | v); }

/* Interrupts off and bus faults only noted: a read of a PHY register that is not there is one */
#define CCR (*(volatile u32 *)0xE000ED14)
#define CFSR (*(volatile u32 *)0xE000ED28)
#define DSB() __asm__ volatile("dsb\n isb" ::: "memory")
static inline u32 guard_on(void) { u32 c = CCR; __asm__ volatile("cpsid f"); CCR = c | 0x100; DSB(); CFSR = 0xff00; DSB(); return c; }
static inline void guard_off(u32 c) { DSB(); CFSR = 0xff00; CCR = c; DSB(); __asm__ volatile("cpsie f"); }
static inline int faulted(void) { u32 f; DSB(); f = CFSR & 0xff00; if (f) CFSR = 0xff00; return f != 0; }

/* A 32-bit count down at the CPU's clock in the core's own registers, set by the firmware before each thing it does. At 0, 26.3 s
 * later at 163.2 MHz, it takes the CPU away, interrupts off or not. A program that stays has to set it again. */
#define DEADMAN (*(volatile u32 *)0x18003094)
