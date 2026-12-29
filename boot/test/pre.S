/* SPDX-License-Identifier: GPL-3.0-or-later */
/* iBSS 처럼 MMU 와 캐시를 켠 채 로더로 뛴다. 0x5E000000 에 둔다. WRONG 이면 로더 자리를 다른 물리 주소(0x5D000000)에 대응시킨다 */
	.syntax unified
	.arm
	.text
	ldr	r0, =0x5E100000
	mov	r1, #0
	ldr	r2, =0x1C0E
1:	orr	r3, r1, r2
	str	r3, [r0], #4
	adds	r1, r1, #0x100000
	bcc	1b
	ldr	r0, =0x5E100000
#ifdef WRONG
	ldr	r3, =0x5D001C0E
	add	r1, r0, #0x1000
	str	r3, [r1, #0x40]
#endif
	mcr	p15, 0, r0, c2, c0, 0
	mov	r1, #0
	mcr	p15, 0, r1, c2, c0, 2
	mvn	r1, #0
	mcr	p15, 0, r1, c3, c0, 0
	mcr	p15, 0, r1, c8, c7, 0
	isb
	mrc	p15, 0, r1, c1, c0, 0
	ldr	r2, =0x1805
	orr	r1, r1, r2
	mcr	p15, 0, r1, c1, c0, 0
	isb
	ldr	pc, =0x41000001
	.ltorg
