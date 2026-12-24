// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 화면을 끄고 케이블이 빠진 동안 CPU(600MHz)와 거기서 갈라지는 메모리·버스 클럭을 절반으로 낮춘다.
 *
 * 레지스터를 고르고 무엇을 같이 바꿔야 하는지는 iOS 6.1.6 의 AppleS5L8920XPerformanceController 를 읽고 알았다.
 *  - 0xBF100004 (PLL0), 0xBF10000C (PLL2): 비트 1~3 이 마지막에 2 로 나누는 횟수다. 둘 다 하나 올린다.
 *  - 0xBFC00010 (메모리 제어기): 메모리를 새로 고치는 간격을 메모리 클럭 수로 센다. 클럭이 절반이면 값도 절반이어야
 *    실제 간격이 그대로다. 늦어지면 내용이 사라지므로, 낮출 때는 이것부터 쓰고 올릴 때는 맨 나중에 쓴다.
 * 전압은 touch.c 의 touch_core 가 바꾼다. 값은 이 폰의 iBSS 가 둔 것을 읽은 것이고(2026-12-15), 다르면 아무것도 하지 않는다.
 * 커널의 타이머 드라이버가 다시 걸기 전에 멈추는 판이어야 한다. 그전 판은 절반 속도에서 알람을 놓쳐 시계가 멈춘다.
 */
#include "cpu.h"
#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>

typedef volatile uint32_t reg;
static reg *clk, *mcu;
static int fuse = -1;			/* 칩마다 다르게 새긴 전압 값, 못 읽었으면 -1 */
enum { PLL0 = 1, PLL2 = 3, BUS = 4, CPU = 0x4C / 4, REFRESH = 4 };
static const uint32_t pll0[2] = { 0x00669601, 0x00669603 }, pll2[2] = { 0x00666403, 0x00666405 }, refresh[2] = { 0x617, 0x30B };

static void set(reg *r, uint32_t v) { *r = v; (void)*r; }	/* 되읽어 실제로 쓰일 때까지 기다린다 */

int cpu_open(void)
{
#ifndef __arm__
	return -1;				/* 시험용 가상머신에서는 이 주소가 다른 것이다 */
#endif
	int fd;
	void *a, *b, *f;

	if (mcu)
		return 0;
	if ((fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC)) < 0)
		return -1;
	a = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0xBF100000);
	b = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0xBFC00000);
	f = mmap(NULL, 0x1000, PROT_READ, MAP_SHARED, fd, 0xBF500000);
	close(fd);
	if (a == MAP_FAILED || b == MAP_FAILED)
		return -1;
	if (f != MAP_FAILED) {
		fuse = ((reg *)f)[3] >> 16 & 63;
		munmap(f, 0x1000);
	}
	clk = a;
	mcu = b;
	return 0;
}

/* 600MHz 전압은 1175 + 25 * (새긴 값 / 8) mV 다(iOS 6.1.6 의 iBEC). touch_core 가 되돌려 놓는 1300mV 와 같은 칩에서만 전압을 바꾼다 */
int cpu_core_1300(void) { return fuse >> 3 == 5; }

int cpu_is_slow(void)
{
	if (!mcu || clk[BUS] != 0xC04 || clk[CPU] != 0xC0301)
		return -1;
	for (int i = 0; i < 2; i++)
		if (clk[PLL0] == pll0[i] && clk[PLL2] == pll2[i] && mcu[REFRESH] == refresh[i])
			return i;
	return -1;
}

int cpu_slow(int on)
{
	int now = cpu_is_slow();

	if (now < 0 || now == !!on)
		return now < 0 ? -1 : 0;
	if (on)
		set(&mcu[REFRESH], refresh[1]);
	set(&clk[PLL0], pll0[!!on]);
	set(&clk[PLL2], pll2[!!on]);
	if (!on)
		set(&mcu[REFRESH], refresh[0]);
	return cpu_is_slow() == !!on ? 0 : -1;
}
