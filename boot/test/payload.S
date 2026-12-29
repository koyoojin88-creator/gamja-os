/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 커널 대신 켜지는 시험 글. zImage 머리를 달고, 받은 상태를 0x5F000000 에 적고 멈춘다 */
	.syntax unified
	.arm
	.text
_start:
	.rept	8
	nop
	.endr
	b	1f
	.word	0x016F2818, 0, SIZE
1:	ldr	r4, =0x5F000000
	mrc	p15, 0, r5, c1, c0, 0
	mrs	r6, cpsr
	stmib	r4, {r0-r2, r5, r6}
	ldr	r0, =0x4B4F4F42		/* "BOOK": 다 적었다 */
	str	r0, [r4]
2:	wfi
	b	2b
	.ltorg
	.org	SIZE
