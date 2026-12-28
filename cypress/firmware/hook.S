/* SPDX-License-Identifier: GPL-2.0-only
 * Put in place of the firmware's pointer to wlc_ioctl(): when the mailbox holds the magic word, the next ioctl calls our
 * code first. In the ioctl's own context, so with the firmware's stack and nothing else running.
 * mailbox: +0 magic, +4 entry | 1, +8 .. +20 arguments, +24 result, +28 done */
.syntax unified
.cpu cortex-m3
.thumb
.equ MBOX, 0x27800
.global start
start:
	push {r0-r4, lr}
	ldr r4, =MBOX
	ldr r3, [r4]
	ldr r2, =0x57534452
	cmp r3, r2
	bne 1f
	movs r3, #0
	str r3, [r4]
	ldr.w ip, [r4, #4]
	ldrd r0, r1, [r4, #8]
	ldrd r2, r3, [r4, #16]
	blx ip
	str r0, [r4, #24]
	movs r3, #1
	str r3, [r4, #28]
1:	pop {r0-r4, lr}
	ldr.w ip, =0x81a3c9	/* wlc_ioctl in the ROM */
	bx ip
.ltorg
