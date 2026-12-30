/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * 저장 칩 로더의 시작. 패치된 iBSS 의 `run` 이 0x41000001(Thumb)로 뛴다. MMU 가 켜져 있든 꺼져 있든 받는다.
 *  1. 인터럽트를 막고 SVC 모드로 간다. 지금 도는 자리의 가상 주소와 물리 주소가 같은지 본다(다르면 빨간 띠를 그리고 멈춘다).
 *  2. 데이터 캐시를 끄고 비운 뒤 MMU 를 끈다. 이 사이에 메모리에 쓰지 않는다.
 *  3. 자기를 HOME 으로 옮기고 우리 페이지 표로 MMU 와 캐시를 켠다. 표에서 가상 주소는 모두 물리 주소와 같다.
 *  4. main 으로 간다. 넘길 때는 leave(주소)가 캐시를 끄고 비운 뒤 Thumb 로 뛴다. MMU 는 켜 둔다(shim.S 가 표를 보고 끈다).
 */
#include "boot.h"
	.syntax unified
	.text
	.global	_start
#ifdef NOR_ENTRY
	.arm
_start:
	b	enter			/* NOR: LLB 의 넘김(blx 로 ARM)이 로드 주소로 뛴다 */
#else
	.thumb
_start:
	adr	r0, enter		/* DFU: 패치 iBSS 의 run 이 0x41000001(Thumb)로 뛴다 */
	bx	r0
#endif
	.align	5
	.global	config			/* +0x20. pack.py 가 채운다 */
config:
	.ascii	"NBC1"
	.word	0, 0			/* 뒤에 붙은 부팅 묶음의 자리(처음부터)와 크기. 크기 0 이면 없음 */
	.space	180			/* 읽을 파일 경로들(UTF-8). 저마다 0 으로 끝나고, 빈 것이 끝이다 */

	.align	5
	.arm
enter:
	cpsid	aif, #0x13
	sub	r4, pc, #(. + 8 - _start)	/* 받은 자리 */
	mcr	p15, 0, r4, c7, c8, 0	/* 이 주소를 읽으면 어디가 나오나 */
	isb
	mrc	p15, 0, r0, c7, c4, 0
	eor	r1, r0, r4
	tst	r0, #1
	bne	lost
	tst	r0, #2			/* 16MB 묶음이면 위 8비트만 준다 */
	lsreq	r1, r1, #12
	lsrne	r1, r1, #24
	cmp	r1, #0
	bne	lost

	bl	caches_off
	mrc	p15, 0, r0, c1, c0, 0
	bic	r0, r0, #1		/* MMU */
	mcr	p15, 0, r0, c1, c0, 0
	isb
	bl	forget

	ldr	r0, =HOME		/* 옮기고 bss 를 지운다 */
	ldr	r1, =_data_end
	ldr	r2, =_bss_end
	mov	r3, r4
1:	ldr	r5, [r3], #4
	str	r5, [r0], #4
	cmp	r0, r1
	blo	1b
	mov	r5, #0
2:	cmp	r0, r2
	strlo	r5, [r0], #4
	blo	2b

	ldr	r0, =TABLE		/* 1MB 칸 4096개 */
	mov	r1, #0
3:	ldr	r2, =0xC16		/* 장치: 실행 못 함 */
	lsr	r3, r1, #20
	cmp	r3, #0x400
	blo	4f
	cmp	r3, #0x500
	bhs	4f
	ldr	r2, =0x1C0E		/* 메모리: 캐시 씀 */
	ldr	r5, =(SCREEN >> 20)
	cmp	r3, r5
	addne	r5, r5, #1
	cmpne	r3, r5			/* 화면과 그 다음 1MB(적는 글, 저장 칩 회로)는 캐시 없음 */
	ldreq	r2, =0x1C12
4:	orr	r2, r2, r1
	str	r2, [r0], #4
	adds	r1, r1, #0x100000
	bcc	3b

	ldr	r0, =TABLE
	mcr	p15, 0, r0, c2, c0, 0	/* TTBR0 */
	mov	r0, #0
	mcr	p15, 0, r0, c2, c0, 2	/* TTBCR */
	mov	r0, #1
	mcr	p15, 0, r0, c3, c0, 0	/* 영역 0 은 표의 권한대로 */
	ldr	r0, =vectors
	mcr	p15, 0, r0, c12, c0, 0
	bl	forget
	mrc	p15, 0, r0, c1, c0, 0
	ldr	r1, =0x72002002		/* TE, AFE, TRE, EE, V(높은 벡터), A(정렬 검사) 끄기 */
	bic	r0, r0, r1
	ldr	r1, =0x1805		/* I, Z, C, M 켜기 */
	orr	r0, r0, r1
	mcr	p15, 0, r0, c1, c0, 0
	isb
	ldr	sp, =STACK
	mov	r0, r4
	ldr	pc, =main

lost:	ldr	r0, =SCREEN
	ldr	r1, =0x00FF2020
	add	r2, r0, #(1280 * 8)
5:	str	r1, [r0], #4
	cmp	r0, r2
	blo	5b
6:	wfi
	b	6b

/* 번역·명령 캐시와 분기 예측을 버린다. r0 을 쓴다 */
forget:	mov	r0, #0
	dsb
	mcr	p15, 0, r0, c8, c7, 0
	mcr	p15, 0, r0, c7, c5, 0
	mcr	p15, 0, r0, c7, c5, 6
	dsb
	isb
	bx	lr

/* 데이터 캐시를 끄고, 모든 단계를 줄마다 내보내고 비운다. 메모리를 건드리지 않는다. r0~r3, r5~r9, r12 를 쓴다 */
caches_off:
	mrc	p15, 0, r0, c1, c0, 0
	bic	r0, r0, #4
	mcr	p15, 0, r0, c1, c0, 0
	isb
	dsb
	mov	r1, #0			/* 단계 */
7:	mrc	p15, 1, r0, c0, c0, 1	/* CLIDR */
	add	r2, r1, r1, lsl #1
	lsr	r0, r0, r2
	ands	r0, r0, #7		/* 0 이면 이 단계부터 없다 */
	beq	10f
	cmp	r0, #2
	blo	9f			/* 명령 캐시뿐 */
	lsl	r2, r1, #1
	mcr	p15, 2, r2, c0, c0, 0
	isb
	mrc	p15, 1, r0, c0, c0, 0	/* CCSIDR */
	and	r3, r0, #7
	add	r3, r3, #4		/* 줄 크기 2^r3 */
	ubfx	r5, r0, #3, #10		/* 마지막 길 */
	ubfx	r6, r0, #13, #15	/* 마지막 칸 */
	clz	r7, r5			/* 길이 하나면 32 인데, 길 번호가 0 뿐이라 얼마를 밀어도 같다 */
8:	mov	r8, r6
11:	orr	r9, r2, r5, lsl r7
	orr	r9, r9, r8, lsl r3
	mcr	p15, 0, r9, c7, c14, 2	/* 내보내고 비우기 */
	subs	r8, r8, #1
	bge	11b
	subs	r5, r5, #1
	bge	8b
9:	add	r1, r1, #1
	cmp	r1, #7
	blo	7b
10:	mov	r0, #0
	mcr	p15, 2, r0, c0, c0, 0
	dsb
	isb
	bx	lr

	.global	leave
	.type	leave, %function
leave:	mov	r4, r0
	cpsid	aif
	bl	caches_off
	bl	forget
	orr	r4, r4, #1
	bx	r4

	.align	5
vectors:
	b	.
	b	v1
	b	v2
	b	v3
	b	v4
	b	.
	b	.
	b	.
	.irp	n, 1, 2, 3, 4		/* 없는 명령, svc, 명령을 못 가져옴, 자료를 못 읽음 */
v\n:	ldr	sp, =(STACK + 0x8000)
	mov	r0, #\n
	mov	r1, lr
	mrc	p15, 0, r2, c6, c0, 0
	mrc	p15, 0, r3, c5, c0, 0
	b	fault
	.endr
	.ltorg
