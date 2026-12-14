/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * 3GS 리눅스 로더(shim). 패치된 iBSS 가 send_data 로 받은 묶음을 0x41000000 에 두고 `run` 으로 0x41000001(Thumb)에 뛴다.
 * 묶음 배치(pack.py 가 만든다): +0x00000 이 코드, +0x10000 장치 트리(DTB), +0x20000 zImage.
 *
 * 하는 일
 *  1. ARM 모드로 바꾸고 IRQ·FIQ 를 막는다. SVC 모드를 확인한다.
 *  2. 화면 맨 위에 파란 띠(시작했다).
 *  3. 0x41000000 이 가상=물리(같은 주소)로 매핑돼 있는지 페이지 표에서 본다. 아니면 빨간 띠를 그리고 멈춘다.
 *  4. D 캐시를 모두 비우고(clean+invalidate) MMU·D 캐시·I 캐시를 끈다. TLB·I 캐시를 무효화한다.
 *  5. 화면 맨 위 두 번째 줄에 초록 띠(커널로 넘어간다). 이때부터는 물리 주소로 쓴다.
 *  6. r0=0, r1=0xffffffff(장치 트리 사용), r2=DTB 주소로 zImage 에 뛴다.
 * 커널이 화면 드라이버를 띄우기 전에 죽으면 초록 띠만 남는다.
 */
	.syntax unified
	.equ	LOAD,	0x41000000
	.equ	DTB,	LOAD + 0x10000
	.equ	ZIMAGE,	LOAD + 0x20000
	.equ	FB,	0x4fd00000
	.equ	STRIDE,	1280		/* 320 * 4 */
	.equ	BLUE,	0x000060ff
	.equ	GREEN,	0x0000d060
	.equ	RED,	0x00ff2020

	.text
	.thumb
	.global	_start
_start:
	adr	r0, arm_entry
	bx	r0

	.align	2
	.arm
arm_entry:
	cpsid	if
	mrs	r0, cpsr
	bic	r0, r0, #0x1f
	orr	r0, r0, #0x13		/* SVC */
	msr	cpsr_c, r0

	ldr	r0, =BLUE
	mov	r1, #0			/* 0~7번째 줄 */
	bl	bar

	/* 페이지 표: TTBR0 의 0x410 번째 항목이 0x41000000 섹션을 가리키는지 */
	mrc	p15, 0, r0, c2, c0, 0
	bic	r0, r0, #0x3f00
	bic	r0, r0, #0x00ff		/* 16KB 정렬 */
	add	r0, r0, #0x1000
	ldr	r1, [r0, #0x40]		/* 0x410 * 4 = 0x1040 */
	and	r2, r1, #3
	cmp	r2, #2			/* 섹션 항목이어야 한다 */
	bne	not_identity
	lsr	r1, r1, #20
	ldr	r2, =0x410
	cmp	r1, r2
	bne	not_identity

	bl	v7_flush_dcache_all

	mrc	p15, 0, r0, c1, c0, 0
	bic	r0, r0, #0x0005		/* M, C */
	bic	r0, r0, #0x1000		/* I */
	mcr	p15, 0, r0, c1, c0, 0
	isb
	mov	r0, #0
	mcr	p15, 0, r0, c7, c5, 0	/* I 캐시 무효화 */
	mcr	p15, 0, r0, c8, c7, 0	/* TLB 무효화 */
	mcr	p15, 0, r0, c7, c5, 6	/* 분기 예측 무효화 */
	dsb
	isb

	ldr	r0, =GREEN
	mov	r1, #8			/* 8~15번째 줄 */
	bl	bar

	mov	r0, #0
	mvn	r1, #0
	ldr	r2, =DTB
	ldr	r3, =ZIMAGE
	bx	r3

not_identity:
	ldr	r0, =RED
	mov	r1, #8
	bl	bar
1:	wfi
	b	1b

/* bar: r0 = 색, r1 = 시작 줄. 여덟 줄을 칠한다. r0~r3, r12 를 쓴다. */
bar:
	ldr	r2, =FB
	ldr	r3, =STRIDE
	mla	r2, r1, r3, r2		/* 시작 주소 */
	ldr	r3, =(STRIDE * 8)
	add	r3, r2, r3		/* 끝 주소 */
2:	str	r0, [r2], #4
	cmp	r2, r3
	blo	2b
	dsb
	bx	lr

/*
 * v7_flush_dcache_all: CLIDR 이 알려 주는 모든 데이터 캐시 단계를 set/way 로 clean+invalidate.
 * 리눅스 arch/arm/mm/cache-v7.S 의 같은 이름 함수를 줄인 것이다. r0~r7, r9~r11 을 쓴다.
 */
v7_flush_dcache_all:
	push	{r4-r7, r9-r11, lr}
	dmb
	mrc	p15, 1, r0, c0, c0, 1	/* CLIDR */
	ands	r3, r0, #0x7000000
	mov	r3, r3, lsr #23		/* LoC * 2 */
	beq	finished
	mov	r10, #0			/* 캐시 단계 * 2 */
loop1:
	add	r2, r10, r10, lsr #1	/* 단계 * 3 */
	mov	r1, r0, lsr r2
	and	r1, r1, #7		/* 이 단계의 캐시 종류 */
	cmp	r1, #2
	blt	skip			/* 데이터 캐시가 없으면 건너뛴다 */
	mcr	p15, 2, r10, c0, c0, 0	/* CSSELR */
	isb
	mrc	p15, 1, r1, c0, c0, 0	/* CCSIDR */
	and	r2, r1, #7
	add	r2, r2, #4		/* 줄 길이 log2 */
	ldr	r4, =0x3ff
	ands	r4, r4, r1, lsr #3	/* 최대 way 번호 */
	clz	r5, r4
	ldr	r7, =0x7fff
	ands	r7, r7, r1, lsr #13	/* 최대 set 번호 */
loop2:
	mov	r9, r4
loop3:
	orr	r11, r10, r9, lsl r5
	orr	r11, r11, r7, lsl r2
	mcr	p15, 0, r11, c7, c14, 2	/* DCCISW */
	subs	r9, r9, #1
	bge	loop3
	subs	r7, r7, #1
	bge	loop2
skip:
	add	r10, r10, #2
	cmp	r3, r10
	bgt	loop1
finished:
	mov	r10, #0
	mcr	p15, 2, r10, c0, c0, 0
	dsb
	isb
	pop	{r4-r7, r9-r11, pc}

	.ltorg
