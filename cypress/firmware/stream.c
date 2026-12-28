/* SPDX-License-Identifier: GPL-2.0-only */
/* The receiver on the chip's CPU (Cortex-M3), called once through hook.S; it keeps the CPU until it is told to stop, so
 * the Wi-Fi firmware stands still meanwhile and has to be started again after it.
 *
 *   radio -> capture ring, 20 MS/s -> PSM (ddc.py) -> its output ring -> this loop -> 256 KiB ring in RAM -> SDIO -> host
 *
 * It tunes, sets the gain, loads the PSM, starts the capture, moves the samples and hops: at once, or at a given sample
 * from a queue, to 0.4 us. The control block, its offsets and the frequency table are src/cyw43.cpp's.
 *
 * Capture, tuning and gain follow cyw43-fun (chip/cyw_radio.c, MIT, (c) 2026 Vladimir Smitka); that the oscillator needs
 * only the seven registers below when it stays in the band, and shorter calibration times, was measured here. */
#include "d11.h"

struct control {
	volatile u32 stop, written;		/* written: bytes in the RAM ring, free running */
	volatile u32 late, max_behind;		/* this loop behind the PSM, in words */
	volatile u32 hop_seq, hop_done, hop_freq, hop_at;	/* hop now: ++hop_seq; hop_at: the word it began at */
	volatile u32 hop_cycles, source, unused, cal;
	volatile u32 gain, fault, error, psm_bytes;
	volatile u32 psm_lag, unused2, rested, unused3;
	volatile u32 queued, unused4, hopped, unused5;
};
struct hop { volatile u32 word, freq; };
struct done { volatile u32 word, info; };	/* info: cycles | calibration code << 16 */
struct freq { u16 radio[7], pad, phy[10], pad2[2]; };	/* for a hop */

#define CTL ((struct control *)0x25000)
#define FREQ ((const struct freq *)0x25100)
#define QUEUE ((struct hop *)0x25e00)
#define LOG ((struct done *)0x25f00)
#define PSM ((const u32 *)0x22000)
#define TUNE ((const u16 *)0x24000)		/* 31 radio values and, from 32 on, 10 of the PHY: the first tune */
#define RING ((u32 *)0x28000)
#define RING_WORDS 65536u
#define MEM_ADDR R32(0x160)			/* the PSM's memories: program at 0, shared memory at 1 << 16 */
#define MEM_DATA R32(0x164)
#define REPORT R16(0x4c4)
#define ASK R16(0x4c6)
#define BLOCK 64u

static const u8 all_regs[31] = {0x62, 0x53, 0x54, 0x57, 0x58, 0x64, 0x51, 0x5c, 0x5d, 0x5a, 0x5b, 0x63, 0x56, 0x59, 0x61, 0x55,
				0x5f, 0x52, 0x4e, 0x4f, 0x4d, 0x4c, 0x4a, 0x4b, 0x48, 0x49, 0x45, 0x46, 0x18, 0x3c, 0x86};
static const u8 hop_regs[7] = {0x3c, 0x45, 0x46, 0x86, 0x55, 0x4e, 0x4f};
static const u16 ratio_regs[10] = {0x657, 0x658, 0x980, 0x981, 0x984, 0x985, 0x986, 0x9b1, 0x9ae, 0x9ad};
static u16 v8a, v51, v42;

static void spin(u32 cycles) { u32 t = CYC; while (CYC - t < cycles); }

/* The sample clock is made from the carrier: ratio_regs tell the PHY by how much */
static void tune(const u16 *v)
{
	u32 i, t;

	for (i = 0; i < 31; i++)
		radio_w(all_regs[i], v[i]);
	radio_m(0x3d, 0x1000, 0);
	radio_m(0x71, 0x1000, 0);
	radio_m(0x72, 0x2000, 0);
	radio_m(0x8a, 0x100, 0x100);
	radio_m(0x1b, 0x700, 0);
	radio_m(0x51, 1, 0);
	spin(200);
	radio_m(0x51, 1, 1);
	radio_m(0xa0, 0x100, 0x100);
	radio_m(0x42, 0x10, 0);
	radio_m(0xa0, 0x200, 0x200);
	radio_m(0x42, 0x20, 0);
	spin(200);
	radio_m(0x42, 0x10, 0x10);
	radio_m(0x42, 0x20, 0x20);
	spin(200);
	radio_m(0x42, 0x80, 0x80);
	radio_m(0x42, 0x40, 0x40);
	for (t = CYC; !(radio_r(0x65) & 1) && CYC - t < 400000;);
	radio_m(0x8a, 0x100, 0);
	for (i = 0; i < 10; i++)
		phy_w(ratio_regs[i], v[32 + i]);
}

static void set_gain(u32 v)	/* a word of the chip's own gain table: switch, LNA1, LNA2, gm, TIA, digital; 4 bits each */
{
	phy_m(0x6da, 0x120, 0x120);
	phy_m(0x4b1, 0xb800, (v >> 20 & 1) << 15 | (v >> 12 & 7) << 11);
	phy_m(0x4fa, 0xf00, (v >> 16 & 15) << 8);
	phy_m(0x53c, 0x1e0f, (v >> 4 & 15) << 9 | (v >> 8 & 15));
	phy_m(0x9ac, 0x3c1, (v & 15) << 6 | 1);
	phy_m(0x979, 0x1ff, 1);
	phy_m(0x4b0, 0x1400, 0x1400);
	phy_m(0x4f9, 0x80, 0x80);
	phy_m(0x53d, 9, 9);
}

static u32 hop(u32 f)	/* 7 to 12 us */
{
	const struct freq *v = FREQ + f;
	u32 k, t = CYC;

	for (k = 0; k < 7; k++)
		radio_w(hop_regs[k], v->radio[k]);
	radio_w(0x8a, v8a | 0x100);	/* the oscillator's calibration, from its start */
	radio_w(0x51, v51 & ~1);
	radio_w(0x51, v51);
	radio_w(0x42, v42 & ~0x10);
	radio_w(0x42, v42 & ~0x30);
	radio_w(0x42, v42 & ~0x20);
	radio_w(0x42, v42);
	for (k = 0; k < 10; k++)
		phy_fast(ratio_regs[k], v->phy[k]);
	while (!(radio_r(0x65) & 1) && CYC - t < 16000);
	radio_w(0x8a, v8a);
	t = CYC - t;
	CTL->hop_cycles = t;
	CTL->cal = radio_r(0x66);
	return t | CTL->cal << 16;
}

__attribute__((section(".text.entry"))) int entry(void)
{
	struct control *b = CTL;
	u32 i, k, guard, written = 0, words = 0, rd = 0, done = 0, gain = b->gain, seq = b->hop_seq;
	volatile u32 *addr = &R32(0x130), *data = &R32(0x134);

	*(volatile u32 *)0xE000EDFC |= 1 << 24;		/* the cycle counter */
	*(volatile u32 *)0xE0001000 |= 1;
	if (R32(0x120) & 1) {				/* the MAC: off, and wait until it is */
		R32(0x120) &= ~1u;
		for (i = 0; i < 200 && !(R32(0x128) & 1); i++)
			udelay(50);
	}
	guard = guard_on();
	tune(TUNE);
	if (gain)
		set_gain(gain);

	/* the PSM: its microcode stopped, our program in, its shared memory cleared */
	R32(0x120) = 0x04000500;
	spin(16000);
	MEM_ADDR = 1 << 24;
	(void)MEM_ADDR;
	for (i = 0; i < b->psm_bytes / 4; i++)
		MEM_DATA = PSM[i];
	MEM_ADDR = 1 << 25;
	(void)MEM_ADDR;
	for (i = k = 0; i < b->psm_bytes / 4; i++)
		k += MEM_DATA != PSM[i];
	b->error = k;
	MEM_ADDR = 1 << 24 | 1 << 16;
	(void)MEM_ADDR;
	for (i = 0; i < 2048; i++)
		MEM_DATA = 0;

	/* the capture: words 0 to 4095 of the sample memory, round and round */
	R16(0x4f0) |= 0x40;
	phy_w(0x6da, phy_r(0x6da) | 0x2000);
	for (i = 0x7d0; i < 0x7ee; i++)
		if (i != 0x7df && i != 0x7e7)
			phy_w(i, 0);
	R16(0x552) = 0;
	R16(0x554) = 4095;
	phy_w(0x7d1, b->source);
	R16(0x492) = (R16(0x492) & ~0x32) | 0x12;
	phy_w(0x7d4, 0x8012);
	phy_m(0x7d0, 1, 1);
	phy_m(0x7d0, 2, 2);
	phy_m(0x7d0, 2, 0);
	phy_w(0x7e9, 0x161);
	phy_m(0x7d5, 1, 1);

	radio_w(0x53, 10);				/* shorter calibration times, for the hops */
	radio_w(0x63, 9);
	v8a = radio_r(0x8a) & ~0x100;
	radio_w(0x1b, radio_r(0x1b) & ~0x700);
	v51 = radio_r(0x51) | 1;
	radio_w(0xa0, radio_r(0xa0) | 0x300);
	v42 = radio_r(0x42) | 0xf0;
	spin(60000);					/* the ring is full */

	ASK = 0;
	REPORT = 0;
	R32(0x120) = 0x04000506;			/* run, from the start */
	R32(0x120) = 0x04000502;

#define NOW (words + ((REPORT - rd) & 0xffff))		/* words the PSM has made */
	while (!b->stop && !b->error) {
		u32 behind, wait = 0, *q = RING + ((written >> 2) & (RING_WORDS - 1));

		DEADMAN = 0xffffffff;
		do
			behind = (REPORT - rd) & 0xffff;
		while (behind < BLOCK && ++wait < 400000 && !b->stop);
		if (behind < BLOCK) {
			if (!b->stop)
				b->error = 0x10000;	/* the PSM stands still */
			break;
		}
		if (behind > b->max_behind)
			b->max_behind = behind;
		if (behind > 4096)
			b->late++;
		*addr = 0x4000 + ((rd * 4) & 0x3fff);	/* a read of the data goes on to the next word */
		for (k = BLOCK / 8; k; k--) {
			q[0] = *data;
			q[1] = *data;
			q[2] = *data;
			q[3] = *data;
			q[4] = *data;
			q[5] = *data;
			q[6] = *data;
			q[7] = *data;
			q += 8;
		}
		rd += BLOCK;
		words += BLOCK;
		written += 4 * BLOCK;
		b->written = written;

		if (b->gain != gain) {
			gain = b->gain;
			set_gain(gain);
		}
		if (b->hop_seq != seq) {		/* at once; what was queued is void */
			seq = b->hop_seq;
			b->hop_at = NOW;
			hop(b->hop_freq);
			b->hopped = done = b->queued;
			b->hop_done = seq;
		}
		while (done != b->queued) {
			struct hop *h = QUEUE + (done & 31);
			struct done *l = LOG + (done & 31);

			if ((int)(NOW - h->word) < -(int)BLOCK - 8)
				break;			/* not before the next round */
			while ((int)(NOW - h->word) < 0);
			l->word = NOW;
			l->info = hop(h->freq);
			b->hopped = ++done;
		}
	}

	ASK = 1;					/* a PSM stopped while it reads a sample can hang the bus */
	for (i = 0; i < 20000 && ASK != 2; i++);
	b->rested = ASK == 2;
	MEM_ADDR = 1 << 16;
	(void)MEM_ADDR;
	b->psm_lag = MEM_DATA;				/* farthest behind | times lapped << 16 */
	R32(0x120) = 0x04000500;
	phy_m(0x7d0, 1, 0);
	phy_w(0x7e9, 0);
	phy_m(0x7d5, 1, 0);
	R16(0x492) &= ~0x30;
	b->fault = faulted();
	guard_off(guard);
	return 0x600d;
}
