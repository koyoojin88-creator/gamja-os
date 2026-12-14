// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 배터리. 두 칩에 묻는다. 쓰는 것은 전원 칩의 USB 한도(0x27)와 USB 입력 멈춤(0x0d 비트 2) 둘뿐이다.
 *
 * 1) 잔량계(TI bq27540): 배터리 안의 칩이고, 선 하나(HDQ)로 시리얼 포트 4번(0x82900000)에 물려 있다.
 *    HDQ 는 선을 낮추는 길이로 1 과 0 을 가른다. 57600 으로 맞춘 시리얼 포트의 한 글자를 한 비트로 쓰면 길이가 맞는다.
 *      보낼 때 0xFE = 35us 낮춤 = 1, 0xC0 = 122us 낮춤 = 0. 칩의 답은 1 이 0xFE, 0 이 0xE0 으로 온다.
 *    순서: 길게 낮춤(끊기) → 명령 여덟 비트(낮은 자리부터, 맨 윗자리 0 이면 읽기) → 칩이 답 여덟 비트를 보낸다.
 *    선이 하나라 보낸 것도 그대로 되돌아온다. 쓰기 명령은 만들지 않는다. 잔량계에는 잠금과 초기화 명령도 있다.
 * 2) 전원 칩(i2c0 0x74) 0x06: 비트 0 USB 전원 있음, 비트 1·2 충전 중, 비트 3 다 참, 비트 4 온도가 벗어남, 비트 5 시간 초과.
 *    iOS 6.1.6 의 전원 칩 드라이버가 이 값을 쓰는 방식에서 읽어 냈다. 충전은 칩이 알아서 한다.
 *    0x27 의 아래 네 비트는 USB 에서 끌어 쓸 한도다. 3 = 100mA, 8 = 450mA(iBSS 가 쓰던 값). 케이블을 다시 꽂으면 칩이 3 으로 되돌린다.
 *    0x0d 비트 2 를 켜면 USB 에서 전기를 받지 않는다. 켰다 바로 끄면 칩이 충전을 처음부터 다시 판단한다.
 *    iOS 도 "다 참"인데 잔량이 95% 아래면 이렇게 한다.
 *    iOS 는 0x27 에 0x80 을 더해 쓴다. 충전 전류(0x28) 같은 다른 설정은 iBSS 가 둔 그대로다.
 */
#include "battery.h"
#include "touch.h"
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

enum { ULCON = 0, UCON = 1, UFCON = 2, UTRSTAT = 4, UERSTAT = 5, UTXH = 8, URXH = 9, UBAUD = 10 };
static volatile uint32_t *uart;
static int lock = -1;
int b_verbose;

static long long us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

int battery_open(void)
{
#ifndef __arm__
	return -1;				/* 시험용 가상머신에서는 이 주소가 다른 것이다 */
#endif
	volatile uint32_t *clk;
	int fd;

	if (uart)
		return 0;
	if (touch_map())			/* 전원 칩에 묻는 함수가 이것을 쓴다 */
		return -1;
	if ((fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC)) < 0)
		return -1;
	clk = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0xBF100000);
	void *u = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0x82900000);
	close(fd);
	if (clk == MAP_FAILED || u == MAP_FAILED || (clk[0x78 / 4 + 0x1E] & 0xF) != 0xF)
		return -1;			/* 클럭이 꺼져 있으면 읽다가 멈출 수 있다 */
	lock = open("/tmp/battery.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	uart = u;
	return 0;
}

static void baud(int n)				/* 24MHz 를 16 으로 나눠 쓴다 */
{
	for (int i = 0; i < 50 && !(uart[UTRSTAT] & 4); i++)
		usleep(200);			/* 다 내보낼 때까지 */
	uart[UBAUD] = 24000000 / 16 / n - 1;
}

static void flush(void) { uart[UFCON] = 7; usleep(1); uart[UFCON] = 1; }

/* 글자 하나. 받는 통이 16글자라 쉬면서 기다려도 잃지 않는다 */
static int get(int wait)
{
	long long e = us() + wait;

	while (!(uart[UTRSTAT] & 1)) {
		if (us() > e)
			return -1;
		usleep(300);
	}
	return uart[URXH] & 0xFF;
}

int battery_reg(int r)
{
	int got[16], n = 0, v = 0;

	if (r & ~0x7F || battery_open())
		return -1;
	flock(lock, LOCK_EX);
	uart[ULCON] = 7;			/* 8비트, 멈춤 비트 둘 */
	uart[UCON] = 1 | 1 << 2 | 1 << 10;	/* 직접 읽고 쓰기, 24MHz */
	flush();
	baud(9600);
	uart[UTXH] = 0;				/* 0.9ms 낮춤 = 끊기 */
	usleep(1500);
	baud(57600);
	usleep(200);
	flush();
	for (int i = 0; i < 8; i++)
		uart[UTXH] = r >> i & 1 ? 0xFE : 0xC0;
	while (n < 16 && (got[n] = get(8000)) >= 0)
		n++;
	flock(lock, LOCK_UN);
	if (b_verbose) {
		printf("%02x: %d글자", r, n);
		for (int i = 0; i < n; i++)
			printf(" %02x", got[i]);
		printf("  오류 %x\n", uart[UERSTAT]);
	}
	if (n != 16)
		return -1;
	for (int i = 0; i < 8; i++) {
		if ((got[i] >= 0xF0) != (r >> i & 1))	/* 되돌아온 명령이 다르면 선이 어긋난 것 */
			return -1;
		v |= (got[8 + i] >= 0xF0) << i;
	}
	return v;
}

int battery_word(int r, int *v)
{
	for (int k = 0; k < 4; k++) {		/* 읽는 사이에 윗자리가 바뀌면 다시 */
		int h = battery_reg(r + 1), l = battery_reg(r), h2 = battery_reg(r + 1);

		if (h >= 0 && l >= 0 && h == h2) {
			*v = h << 8 | l;
			return 0;
		}
	}
	return -1;
}

int battery_power(void)
{
	int s = battery_open() ? -1 : touch_pmu(6);

	return s < 0 ? -1 : s & 1;
}

int battery_limit(void)
{
	int v = battery_open() ? -1 : touch_pmu(0x27);

	return v == 0x83 ? 100 : v == 0x88 ? 450 : -1;
}

int battery_set_limit(int ma)
{
	int v = ma == 100 ? 0x83 : ma == 450 ? 0x88 : 0, old;

	if (!v || battery_open())
		return -1;
	old = touch_pmu(0x27);
	if (old < 0 || (old & 0x70))		/* 알던 꼴이 아니면 쓰지 않는다 */
		return -1;
	return old == v || (touch_pmu_wr(0x27, v) && touch_pmu(0x27) == v) ? 0 : -1;
}

int battery_resume(void)
{
	int v = battery_open() ? -1 : touch_pmu(0x0D);

	for (int i = 0; i < 5 && v == 4; i++) {
		touch_pmu_wr(0x0D, 0);
		v = touch_pmu(0x0D);
	}
	return v < 0 || v & 4 ? -1 : 0;
}

int battery_restart(void)
{
	if (battery_open() || touch_pmu(0x0D) != 0)	/* 알던 값이 아니면 쓰지 않는다 */
		return -1;
	touch_pmu_wr(0x0D, 4);
	return battery_resume();
}

int battery_read(Battery *b)
{
	int cur, t, s;

#ifndef __arm__					/* 시험: 값을 글로 받는다(퍼센트 mV mA mAh 가득 온도 상태) */
	FILE *f = fopen("/tmp/battery-demo", "r");
	int n = f ? fscanf(f, "%d %d %d %d %d %d %d", &b->percent, &b->mv, &b->ma, &b->mah, &b->full_mah, &b->temp, &b->state) : 0;

	if (f)
		fclose(f);
	return n == 7 ? 0 : -1;
#endif
	if (battery_open() || battery_word(0x2C, &b->percent) || battery_word(0x08, &b->mv) || battery_word(0x14, &cur) ||
	    battery_word(0x10, &b->mah) || battery_word(0x12, &b->full_mah) || battery_word(0x06, &t) || b->percent > 100)
		return -1;
	b->ma = (int16_t)cur;
	b->temp = t - 2732;
	s = touch_pmu(6);
	if (s < 0)
		return -1;
	b->state = !(s & 1) ? BAT_ALONE : s & 6 ? (b->ma < -20 ? BAT_SHORT : BAT_CHARGING) : s & 0x10 ? BAT_HEAT : s & 8 ? BAT_DONE : s & 0x20 ? BAT_TIMEOUT : BAT_IDLE;
	return 0;
}
