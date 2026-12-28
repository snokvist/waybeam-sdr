/* SPDX-License-Identifier: GPL-2.0-only */
/* The transmitter on the chip's CPU: packets on their slots, each put together by the PSM (seq.psm). It tunes, switches the amplifier on
 * just before a packet and off after it, and hops. The host (send.py) keeps a ring of 64 packets filled; a slot without one stays empty,
 * and after a second of that it ends. The way onto the air follows cyw43-fun's cyw_radio.c (MIT, (c) 2026 Vladimir Smitka).
 *
 * What keeps it from staying on the air: the chip's watchdog resets it half a second after the last slot was begun; nothing is sent when
 * the oscillator has not locked, outside the band, late, or with the chip too hot; and the PSM is stopped before the transmitter is, so it cannot start it again. */
#include "../firmware/d11.h"
/* 0 packets (0: until 31), 1 PSM bytes, 2 digital gain, 3 cycles a slot, 4 the start's delay, 6 the amplifier
 * (PHY 0x4b5 | 0x4fb << 16), 7 status, 8 sent, 9 bus fault, 10 oscillator, 11 PSM words wrong, 15 dry: the transmitter stays off, 16 the most degrees C, 17 18 19 its temperature: now, the highest,
 * before the first packet, 21 library words
 * wrong, 25 26 fixes(), 27 cycles play_on() took, 28 left out or not in tune, 29 packets the host has put in, 30 late, 31 stop, 32 empty, 33 slots, 34 least cycles to spare */
#define CTL ((volatile u32 *)0x25000)
#define FREQ ((const u16 *)0x37000)	/* 48 u16 a frequency, as a first tune */
#define PSM ((const u32 *)0x22000)
#define LIB ((const u32 *)0x28000)	/* 8192 words */
#define PICK ((const u32 *)0x30000)	/* 1248 words of 32 bits */
#define PKT ((const u32 *)0x32000)	/* 64 words each: 0 frequency, 1 symbols, 2 PSM step | 65536 / step - 1 << 16, 3 delay (0: b[4]); from 4 on the symbols */
#define ROM(f, ...) ((u32 (*)(u32, ...))((f) | 1))(__VA_ARGS__)
#define MEM_ADDR R32(0x160)
#define MEM_DATA R32(0x164)
#define REPORT R16(0x4c4)
#define ASK R16(0x4c6)
#define SETUP 120000	/* cycles a slot's preparation takes at most, with a retune */
#define LEAD 8000	/* cycles, 49 us */
#define WDOG (*(volatile u32 *)0x18000634)
#define phy_struct ((u32 *)0x36000)
#define PH ((u32)phy_struct)
#define P8(p, o) (*(u8 *)((u8 *)(p) + (o)))
#define P16(p, o) (*(u16 *)((u8 *)(p) + (o)))
#define P32(p, o) (*(u32 *)((u8 *)(p) + (o)))
static const u8 all_regs[31] = {0x62, 0x53, 0x54, 0x57, 0x58, 0x64, 0x51, 0x5c, 0x5d, 0x5a, 0x5b, 0x63, 0x56, 0x59, 0x61, 0x55,
				0x5f, 0x52, 0x4e, 0x4f, 0x4d, 0x4c, 0x4a, 0x4b, 0x48, 0x49, 0x45, 0x46, 0x18, 0x3c, 0x86};
static const u16 ratio_regs[10] = {0x657, 0x658, 0x980, 0x981, 0x984, 0x985, 0x986, 0x9b1, 0x9ae, 0x9ad};
static void spin(u32 c) { u32 t = CYC; while (CYC - t < c); }
static u32 tune(const u16 *v)	/* 1: the oscillator has locked */
{
	u32 i, t;
	for (i = 0; i < 31; i++) radio_w(all_regs[i], v[i]);
	radio_m(0x3d, 0x1000, 0); radio_m(0x71, 0x1000, 0); radio_m(0x72, 0x2000, 0);
	radio_m(0x8a, 0x100, 0x100); radio_m(0x1b, 0x700, 0); radio_m(0x51, 1, 0); spin(200); radio_m(0x51, 1, 1);
	radio_m(0xa0, 0x100, 0x100); radio_m(0x42, 0x10, 0); radio_m(0xa0, 0x200, 0x200); radio_m(0x42, 0x20, 0); spin(200);
	radio_m(0x42, 0x10, 0x10); radio_m(0x42, 0x20, 0x20); spin(200); radio_m(0x42, 0x80, 0x80); radio_m(0x42, 0x40, 0x40);
	for (t = CYC; !(radio_r(0x65) & 1) && CYC - t < 400000;);
	radio_m(0x8a, 0x100, 0);
	for (i = 0; i < 10; i++) phy_w(ratio_regs[i], v[32 + i]);
	return radio_r(0x65) & 1;
}
static void table(u32 id, u32 at, const void *from, u32 count, u32 bits) { u32 d[5] = {(u32)from, count, id, at, bits}; ROM(0x874960, PH, d); }
/* Degrees C, by cyw43-fun's scale (the firmware's own); 0.15 ms, and only between packets. The sensor is read through the way samples come in, which
 * bit 1 of 0x492 opens: without it no measurement ends, and what is read is an old one or nonsense. 999: it has not ended */
static int temperature(void)
{
	u32 a = phy_r(0x4a4), b = phy_r(0x480), c = phy_r(0x6da), m = R16(0x492); int raw;
	R16(0x492) = m | 2; phy_m(0x4d0, 0x20, 0); raw = (short)ROM(0x8738ac, PH, 1); spin(3300);
	R16(0x492) = m; phy_w(0x4a4, a); phy_w(0x480, b); phy_w(0x6da, c); return phy_r(0x4d0) & 0x20 ? 999 : (26127 - 161 * raw + 128) >> 8;
}
#define WATCH 17000	/* 0.5 s of its about 34 kHz */
#define BAND(v) ((v)[15] >= 2398 && (v)[15] <= 2480)
/* The firmware's own control of the power has the last word on gain and corrections. As the ROM's 0x87358c(phy, 0) switches it off */
static void power_control_off(void)
{
	phy_m(0x6da, 0x40, 0); phy_m(0x6a3, 0x10, 0x10); phy_m(0x637, 0x3000, 0); phy_m(0x4d0, 4, 0); phy_m(0x478, 3, 0); phy_w(0x46e, 0); phy_w(0x4a4, 0);
}
static void fixes(u32 carrier, u32 iq)	/* bit 31 of each: use it. carrier: i << 8 | q; iq: a | b << 16, 10 bits each */
{
	u16 v[2] = {iq & 0x3ff, (iq >> 16) & 0x3ff}; u32 c = carrier & 0xffff;
	phy_m(0x9a5, 2, 2);	/* off since the last play_on(): the tables would not take it */
	if (carrier >> 31) table(0, 98, &c, 1, 16);
	if (iq >> 31) table(0, 96, v, 2, 16);
	phy_m(0x631, 0x14, (carrier >> 31 ? 0x10 : 0) | (iq >> 31 ? 4 : 0));
}
static u32 play_on(void)	/* the pieces' registers are set already */
{
	phy_m(0x9a5, 2, 0); phy_m(0x49c, 1, 1); phy_m(0x440, 1, 0); phy_m(0x6d6, 3, 0); phy_m(0x6da, 0x8088, 0x8088);
	phy_m(0x642, 0xff, 0); phy_w(0x640, 0xffff); phy_w(0x641, 0); phy_m(0x63f, 1, 1); spin(330);
	ROM(0x874478, PH, 1, 1); phy_m(0x63f, 2, 2);
	u16 was = R16(0x492) & ~0x1832; R16(0x492) = 0; return was | 0x802;	/* what starts the player: the PSM writes it */
}
static void play_off(void)	/* also when it is off: the ROM's list puts receiving back */
{
	phy_w(0x547, 2); R16(0x492) &= ~0x832; ROM(0x874478, PH, 0, 0); phy_m(0x63f, 2, 2); spin(330);
	ROM(0x86bfa8, PH, 0x89dc12, 0xb); phy_m(0x440, 1, 1); phy_m(0x49c, 1, 0); (void)phy_r(0x49c);
}
__attribute__((section(".text.entry"))) int entry(void)
{
	u32 i, k, guard, t0, bad = 0, locked, tuned = PKT[0], none = 0; static const u32 silence; volatile u32 *b = CTL; u32 digital = b[2];
	*(volatile u32 *)0xE000EDFC |= 1 << 24; *(volatile u32 *)0xE0001000 |= 1;
	if (R32(0x120) & 1) { R32(0x120) &= ~1u; for (i = 0; i < 200 && !(R32(0x128) & 1); i++) udelay(50); if (i == 200) { b[7] = 0x300; return 0xbad; } }	/* the MAC does not stop */
	guard = guard_on(); WDOG = WATCH;
	power_control_off();
	b[7] = 1; locked = tune(FREQ + 48 * PKT[0]); b[10] = radio_r(0x65);
	for (i = 0; i < 1024; i++) phy_struct[i] = 0;
	P32(PH, 0x38) = PH + 0x800; P32(PH, 0x40) = PH + 0x400; P32(PH, 0x44) = D11; P16(PH, 0x52) = 0x1006; P32(PH, 0xdc) = 37400000;
	R32(0x120) = 0x04000500; spin(16000);
	MEM_ADDR = 1 << 24; (void)MEM_ADDR; for (i = 0; i < b[1] / 4; i++) MEM_DATA = PSM[i];
	MEM_ADDR = 1 << 25; (void)MEM_ADDR; for (i = 0; i < b[1] / 4; i++) bad += MEM_DATA != PSM[i];
	MEM_ADDR = 1 << 24 | 1 << 16 | 0x200; (void)MEM_ADDR; for (i = 0; i < 1248; i++) MEM_DATA = PICK[i];
	b[11] = bad; b[7] = 2;
	R16(0x4f0) |= 0x40; phy_m(0x6da, 0x2000, 0x2000); R16(0x492) &= ~0x32; R32(0x130) = 0; for (i = 0; i < 8192; i++) R32(0x134) = LIB[i];
	R32(0x130) = 0; for (i = k = 0; i < 8192; i++) k += R32(0x134) != LIB[i];
	b[21] = k; bad += k;
	phy_w(0x4b5, b[6]); phy_w(0x4fb, b[6] >> 16); phy_m(0x439, 0x780, 7 << 7); phy_m(0x4b0, 0x80, 0x80); phy_m(0x43a, 0x40, 0x40);
	table(0, 0x63, &digital, 1, 16); table(0, 0x73, &digital, 1, 16); table(0x15, 0, &silence, 1, 32);
	fixes(b[25], b[26]); b[12] = faulted(); b[7] = 3;
	b[17] = b[18] = b[19] = temperature();
	t0 = CYC + 400000;
	/* b[0]: how many; 0: until b[31]. The packets lie in a ring of 64; b[29]: how many the host has put in so far */
	b[34] = 0xffffffff;
	for (k = 0; (b[0] ? k < b[0] : !b[31]) && !bad; k++) {
		const u32 *p = PKT + 64 * (k & 63);
		DEADMAN = 0xffffffff;
		if ((int)(t0 - LEAD - CYC) < (int)SETUP) {	/* too late for this slot: leave it out, the next is on time */
			b[30]++; b[33] = k + 1; t0 += b[3]; continue;
		}
		if ((int)(b[29] - k) <= 0) {			/* nothing there to send */
			b[32]++; b[33] = k + 1; WDOG = WATCH; t0 += b[3];
			if (++none * (b[3] >> 10) > 160000) { b[7] = 0x400; break; }	/* a second without the host: the end */
		        while ((int)(CYC - t0) < -(int)(2 * SETUP) && !b[31]); continue;
		}
		WDOG = WATCH;
		none = 0;
		if (k % 25 == 24) { b[17] = temperature(); if ((int)b[17] > (int)b[18]) b[18] = b[17]; }	/* every half second */
		if ((int)b[17] >= (int)b[16]) { b[7] = 0x500; break; }
		if (p[0] != tuned || !locked) locked = tune(FREQ + 48 * p[0]), tuned = p[0];
		if (!locked || !BAND(FREQ + 48 * p[0]) || p[1] > 60 || (!p[3] && !b[4])) { b[28]++; b[33] = k + 1; t0 += b[3]; while ((int)(CYC - t0) < -(int)(2 * SETUP)); continue; }	/* never out of tune */
		R32(0x120) = 0x04000500; spin(1000);
		MEM_ADDR = 1 << 24 | 1 << 16; (void)MEM_ADDR; MEM_DATA = p[1] << 16; MEM_DATA = 0; MEM_DATA = (p[2] & 0xffff) | (b[15] ? 0 : 0x4547u << 16); MEM_DATA = 0; MEM_DATA = p[2] & 0xffff0000;
		MEM_ADDR = 1 << 24 | 1 << 16 | 8; (void)MEM_ADDR; for (i = 0; i < p[1]; i++) MEM_DATA = p[4 + i];
		ASK = 0; REPORT = 0; R32(0x120) = 0x04000506; R32(0x120) = 0x04000502;
		for (i = CYC; REPORT != 1 && CYC - i < 200000;);
		if (REPORT != 1) { b[7] = 0x100 + REPORT; break; }
		if (t0 - LEAD - CYC < b[34]) b[34] = t0 - LEAD - CYC;	/* the least time left before a packet */
		while ((int)(CYC - (t0 - LEAD)) < 0);		/* the amplifier only now: before the packet it has just the carrier's rest to send */
		b[27] = CYC; i = b[15] ? 0 : play_on(); b[27] = CYC - b[27]; MEM_ADDR = 1 << 24 | 1 << 16 | 3; (void)MEM_ADDR; MEM_DATA = i;
		while ((int)(CYC - t0) < 0);
		MEM_ADDR = 1 << 16 | 1; (void)MEM_ADDR; R16(0x164) = p[3] ? p[3] : b[4];
		for (i = CYC; REPORT != 2 && CYC - i < 4000000;);
		i = REPORT; R32(0x120) = 0x04000500;		/* first the PSM, or it could switch the player on again */
		play_off(); b[8]++;
		if (i != 2) { b[7] = 0x200 + i; break; }
		if (!k) b[13] = CYC - t0;
		MEM_ADDR = 1 << 16 | 1; (void)MEM_ADDR; b[14] = MEM_DATA;
		t0 += b[3]; b[33] = k + 1;
	}
	R32(0x120) = 0x04000500; play_off(); WDOG = 0; b[9] = faulted(); if (b[7] == 3) b[7] = 4; guard_off(guard);
	return 0x600d;
}
