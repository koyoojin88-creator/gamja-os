// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 3GS 화면 회로 끄고 켜기. 패널(Pinot) ← MIPI DSI(0x89000000) ← CLCD(0x85400000) ← 화면 메모리 순으로 물려 있다.
 *
 * 화면 뒤의 불만 끄면 이 셋은 계속 돈다. 화면 메모리를 되풀이해 읽어 패널로 보낸다.
 * 순서는 iOS 6.1.6 의 ApplePinotLCD::_lcdEnable 과 AppleSamsungMIPIDSI 를 읽고 맞췄고,
 * 레지스터 이름과 뜻은 openiBoot plat-s5l8920 의 clcd.c·mipi_dsim.c(GPL-3.0-or-later)를 보고 다시 썼다.
 * 값은 이 폰의 iBSS 가 켜 둔 상태에서 읽은 것이다(2026-12-15). 크기나 패널이 다르면 끄지 않는다.
 *
 * 끄기: 패널 화면 끔(28) → 잠자기(10) → 0.13초 → MIPI 빠른 전송 끔 → MIPI 재우기 → 패널 리셋 → CLCD 멈춤 → 클럭 끔
 * 켜기: 클럭 → (깊은 잠 뒤면 CLCD 값 다시 쓰기) → MIPI 깨우기 → 리셋 풀기 → 패널 깨우기(11) → 0.14초 → 빠른 전송 → CLCD → 화면 켬(29)
 */
#include "lcd.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

typedef volatile uint32_t reg;
static reg *gpio, *clk, *dsi, *clcd;
const char *lcd_why = "";

enum { STATUS = 0, SWRST = 1, CLKCTRL = 2, CONFIG = 4, ESCMODE = 5, MDRESOL = 6, INTSRC = 11,
       PKTHDR = 13, RXFIFO = 15, FIFOTHLD = 16, FIFOCTRL = 17, PLLCTRL = 19, PLLTMR = 20, PHY0 = 21, PHY1 = 22 };
enum { RST = 5 * 8, G_DSI = 0x19, G_CLCD1 = 0x1B, G_CLCD2 = 0x2B, G_CLCD0 = 0x2F, VID = 0x1B10 / 4 };
#define CFG   0x07807003u	/* 선 하나, 화면 모드 */
#define CLKS  0x11180004u	/* 빠른 전송(비트 31)을 뺀 값 */
#define PLL   0x06831572u
#define PLLEN 0x00800000u

static reg *gate(int n) { return clk + 0x78 / 4 + n; }

static int until(reg *r, uint32_t mask, uint32_t want, const char *what)	/* 0.1초까지 기다린다 */
{
	struct timespec a, b;

	clock_gettime(CLOCK_MONOTONIC, &a);
	for (;;) {
		if ((*r & mask) == want)
			return 0;
		clock_gettime(CLOCK_MONOTONIC, &b);
		if ((b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000 > 100)
			return (*r & mask) == want ? 0 : (lcd_why = what, -1);
		usleep(50);
	}
}

int lcd_open(void)
{
#ifndef __arm__
	return -1;				/* 시험용 가상머신에서는 이 주소가 다른 것이다 */
#endif
	static const uint32_t at[4] = { 0x83000000, 0xBF100000, 0x89000000, 0x85400000 };
	reg **to[4] = { &gpio, &clk, &dsi, &clcd };
	int fd;

	if (clcd)
		return 0;
	if ((fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC)) < 0)
		return -1;
	for (int i = 0; i < 4; i++) {
		void *p = mmap(NULL, i == 3 ? 0x2000 : 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, at[i]);

		if (p == MAP_FAILED)
			return close(fd), -1;
		*to[i] = p;
	}
	close(fd);
	return 0;
}

int lcd_is_on(void)
{
	return (*gate(G_DSI) & 15) && (*gate(G_CLCD1) & 15) && (*gate(G_CLCD2) & 15) && (gpio[RST] & 1);
}

int lcd_cmd(int c)
{
	dsi[PKTHDR] = 5 | c << 8;		/* 인자 없는 명령 */
	return until(&dsi[FIFOCTRL], 1 << 22, 1 << 22, "명령이 나가지 않음");
}

int lcd_read(int type, int cmd, uint8_t *b, int max)
{
	uint32_t w;
	int n;

	dsi[INTSRC] = ~0u;
	dsi[PKTHDR] = type | cmd << 8;
	if (until(&dsi[INTSRC], 1 << 18, 1 << 18, "패널이 답하지 않음") || (dsi[INTSRC] & 0x210000))
		return -1;
	w = dsi[RXFIFO];
	if ((w & 0x3F) != 0x1A && (w & 0x3F) != 0x1C) {		/* 짧은 답은 한두 글자가 머리에 들어 온다 */
		b[0] = w >> 8;
		b[1] = w >> 16;
		return 2;
	}
	n = w >> 8 & 0xFFFF;
	for (int i = 0; i < n; i++, w >>= 8) {
		if (!(i & 3)) {
			if (until(&dsi[FIFOCTRL], 1 << 24, 0, "답이 끊김"))
				return -1;
			w = dsi[RXFIFO];
		}
		if (i < max)
			b[i] = w;
	}
	return n < max ? n : max;
}

static int fast(int on)				/* 빠른 전송. 화면 그림은 이것으로 간다 */
{
	if (on)
		dsi[CLKCTRL] |= 1u << 31;
	else
		dsi[CLKCTRL] &= ~(1u << 31);
	return until(&dsi[STATUS], 1 << 10, on ? 1 << 10 : 0, on ? "빠른 전송 켜기" : "빠른 전송 끄기");
}

static int dsi_reset(void)			/* 리셋하면 PLL 설정이 지워져 다시 건다 */
{
	dsi[SWRST] = 1;
	dsi[PLLCTRL] = PLL & ~PLLEN;
	dsi[PHY0] = 0;
	dsi[PHY1] = 0;
	dsi[PLLCTRL] = PLL;
	return until(&dsi[STATUS], 1 << 20, 1 << 20, "MIPI 리셋") | until(&dsi[STATUS], 1u << 31, 1u << 31, "MIPI PLL");
}

static int dsi_sleep(void)			/* 선 둘을 모두 멈춤 → 재움 */
{
	int bad;

	dsi[ESCMODE] = 0x100080;
	usleep(1000);
	dsi[ESCMODE] = 0x80;
	bad = until(&dsi[STATUS], 0x103, 0x103, "MIPI 멈춤");
	dsi[ESCMODE] = 0x8A;
	return bad | until(&dsi[STATUS], 0x230, 0x230, "MIPI 재우기");
}

static int dsi_up(void)
{
	static const uint32_t size[5] = { 0x81E00140, 0xD0060006, 0x000F000E, 0x02000001, 0x0000000A };	/* 320×480, 여백, 동기 */
	int bad;

	dsi[CLKCTRL] = 0x10000004;
	dsi[PLLCTRL] = PLL & 0x0F000000;
	dsi[PHY0] = 0;
	dsi[PHY1] = 0;
	dsi[PLLTMR] = 0x493E0;
	dsi[PLLCTRL] = PLL & ~PLLEN;
	dsi[PLLCTRL] = PLL;
	bad = until(&dsi[STATUS], 1u << 31, 1u << 31, "MIPI PLL 첫 번째");
	bad |= dsi_reset();
	for (int i = 0; i < 5; i++)
		dsi[MDRESOL + i] = size[i];
	dsi[CONFIG] = CFG | 0x24;		/* 재우고 깨우는 동안은 선 둘 */
	dsi[CLKCTRL] = CLKS | 0x300000;
	dsi[FIFOCTRL] = 0x1F;
	dsi[FIFOTHLD] = 0x1FF;
	bad |= dsi_sleep();
	dsi[CONFIG] = CFG;
	dsi[CLKCTRL] = CLKS;
	dsi[ESCMODE] = 0x8F;
	bad |= until(&dsi[STATUS], 0x210, 0, "MIPI 깨우기");
	dsi[ESCMODE] = 0x8A;
	usleep(1000);
	dsi[ESCMODE] = 0x80;
	bad |= until(&dsi[STATUS], 0x101, 0x101, "MIPI 준비");
	dsi[INTSRC] = ~0u;
	return bad;
}

static int dsi_down(void)
{
	int bad = dsi_reset();

	dsi[CONFIG] = (dsi[CONFIG] & ~0x7Fu) | 0x27;
	dsi[CLKCTRL] = (dsi[CLKCTRL] & ~0xF00000u) | 0x300000;
	bad |= dsi_sleep();
	dsi[CLKCTRL] = 0;
	dsi[CONFIG] = 0x02000000;
	dsi[ESCMODE] = 0;
	dsi[PLLCTRL] = 0;
	return bad;
}

int lcd_off(void)
{
	int bad;

	if (!clcd)
		return -1;
	if (!lcd_is_on())
		return 0;
	lcd_why = "아는 값이 아님";
	if (dsi[CONFIG] != CFG || dsi[PLLCTRL] != PLL || dsi[MDRESOL] != 0x81E00140 || (dsi[CLKCTRL] & ~(1u << 31)) != CLKS ||
	    (clcd[0] & ~2u) != 0x20085 || clcd[0x24 / 4] != 0x4FD00000 || clcd[0x30 / 4] != 0x014001E0 || (gpio[RST] & ~1u) != 0x212)
		return -1;
	lcd_why = "";
	bad = lcd_cmd(0x28) | lcd_cmd(0x10);
	usleep(134000);
	bad |= fast(0) | dsi_down();
	gpio[RST] = 0x212;
	clcd[0] = 0x20084;
	bad |= until(&clcd[0], 2, 2, "CLCD 멈춤");
	clcd[VID] = 0;
	bad |= until(&clcd[VID], 2, 2, "CLCD 화면 멈춤");
	*gate(G_DSI) &= ~15u;
	*gate(G_CLCD1) &= ~15u;
	*gate(G_CLCD2) &= ~15u;
	return bad ? -1 : 0;
}

/*
 * 깊은 잠에서는 화면 회로의 전원도 끊겨 CLCD 의 크기·주소·시간 값이 지워진다. 깨어날 때 도는 LLB 는 화면을 초기화하지 않는다.
 * 순서는 iBEC 6.1.6 의 화면 초기화를 읽었고, 값은 이 폰의 iBSS 가 켜 둔 상태에서 읽은 것이다(2026-12-15).
 * 감마표는 iBEC 처럼 곧은 값(0, 0, 4, 8 … 1020)을 쓴다. iBSS 가 패널에 맞춘 표를 쓰는지는 확인하지 않았다.
 */
static int clcd_init(void)
{
	static const uint32_t set[][2] = {
		{ 0x0000, 0x20084 }, { 0x0300, 0x80000001 }, { 0x1B10, 0 }, { 0x1B14, 0 },
		{ 0x1B1C, 0x00050507 }, { 0x1B20, 0x000B0B0F }, { 0x1B24, 0x013F01DF },		/* 세로·가로 여백과 동기, 320×480 */
		{ 0x0020, 0x00200700 }, { 0x0024, 0x4FD00000 }, { 0x0028, 0x140 }, { 0x002C, 0 },	/* 화소 형식, 화면 메모리, 한 줄 */
		{ 0x0030, 0x014001E0 }, { 0x0038, 0 }, { 0x003C, 0 }, { 0x0034, 0 },
		{ 0x0004, 0x10 }, { 0x0010, 0x80 },						/* 창 하나를 연다 */
	};
	int bad;

	clcd[0] = 0x100;
	bad = until(&clcd[0], 0x100, 0, "CLCD 리셋");
	usleep(1);
	for (unsigned i = 0; i < sizeof(set) / sizeof(set[0]); i++)
		clcd[set[i][0] / 4] = set[i][1];
	for (int w = 4; w <= 6; w++) {			/* 빨강·초록·파랑. 이웃한 두 값을 한 낱말에 담는다 */
		clcd[0x408 / 4] = 0x10000 | w << 12;
		for (int i = 0; i < 256; i++)
			clcd[0x40C / 4] = 1u << 31 | (i ? (i - 1) * 4 : 0) << 10 | i * 4;
		clcd[0x408 / 4] = 0;
	}
	clcd[0x400 / 4] = 1;
	clcd[0x1B38 / 4] = 0x80;
	return bad;
}

int lcd_on(void)
{
	int bad;

	if (!clcd)
		return -1;
	if (lcd_is_on())
		return 0;
	lcd_why = "";
	*gate(G_CLCD0) |= 15;			/* 보통은 iBSS 가 켜 둔 채다. 깊은 잠 뒤에는 꺼져 있다 */
	*gate(G_CLCD2) |= 15;
	*gate(G_CLCD1) |= 15;
	*gate(G_DSI) |= 15;
	gpio[RST] = 0x212;
	bad = clcd[0x24 / 4] ? 0 : clcd_init();
	usleep(10000);
	bad |= dsi_up();
	gpio[RST] = 0x213;
	usleep(7000);
	bad |= lcd_cmd(0x11);
	usleep(139000);
	bad |= fast(1);
	clcd[0] = 0x20085;
	clcd[VID] = 1;
	usleep(20000);				/* 그림 한 장이 지나간 뒤 켠다 */
	bad |= lcd_cmd(0x29);
	usleep(20000);
	if (bad)
		gpio[RST] = 0x212;		/* 다시 부르면 처음부터 한다 */
	return bad ? -1 : 0;
}
