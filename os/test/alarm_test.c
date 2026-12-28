// SPDX-License-Identifier: GPL-3.0-or-later
/* 깊은 잠에서 깨울 알람(os/touch.c 의 touch_alarm)을 흉내 낸 전원 칩으로 돌려 본다.
 * 두 선(GPIO 4.0 이 클럭, 4.1 이 자료)을 시간을 물을 때마다 들여다보는 i2c 칩을 두어, 핀을 흔드는 것부터 칩에 남은 값까지 본다. */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

static uint32_t page[3][1024];
static uint8_t r[256];
static int dead, stuck, writes;	/* 답하지 않음, 0x48 에 써도 안 남음, 0x40~0x4A 밖에 쓴 횟수 */
static long long now_us;

static void chip(void)
{
	static int sda = 1, scl = 1, on, phase, n, tx, next, sh, ptr, low;
	uint32_t *c = &page[0][8 * 4], *d = c + 1;
	int nc = *c & 2 ? *c & 1 : 1, nd = (*d & 2 ? *d & 1 : 1) && !low;

	if (scl && nc && sda != nd) {		/* 클럭이 높을 때 자료가 바뀌면 시작이나 끝 */
		on = !nd && !dead;
		phase = -1;
		n = tx = next = low = 0;
	} else if (on && !scl && nc) {
		if (phase < 8 && !tx)
			sh = sh << 1 | nd;
		else if (phase == 8 && tx && nd)
			on = 0;
	} else if (on && scl && !nc) {
		low = 0;
		if (++phase == 9) {
			phase = 0;
			tx = next;
		}
		if (phase == 8 && !tx) {
			sh &= 255;
			if (n == 0)
				on = sh >> 1 == 0x74, next = sh & 1;
			else if (n == 1)
				ptr = sh;
			else {
				if (ptr < 0x40 || ptr > 0x4A)
					writes++;
				if (!(stuck && ptr == 0x48))
					r[ptr] = sh;
				ptr++;
			}
			n++;
			low = on;		/* 받았다 */
		} else if (tx && phase < 8) {
			low = !(r[ptr & 255] >> (7 - phase) & 1);
			ptr += phase == 7;
		}
	}
	nd = (*d & 2 ? *d & 1 : 1) && !low;
	if (!(*d & 2))
		*d = (*d & ~1u) | nd;
	sda = nd;
	scl = nc;
}

static int fake_time(int id, struct timespec *t)
{
	(void)id;
	chip();
	now_us += 25;
	t->tv_sec = now_us / 1000000;
	t->tv_nsec = now_us % 1000000 * 1000;
	return 0;
}
static int fake_open(const char *p, int f, ...) { (void)p; return open("/dev/null", f & ~O_CREAT); }
static void *fake_mmap(void *a, size_t n, int prot, int fl, int fd, off_t at)
{
	(void)a, (void)n, (void)prot, (void)fl, (void)fd;
	return page[at == 0x83000000 ? 0 : at == 0x82100000 ? 1 : 2];
}
#define open fake_open
#define mmap fake_mmap
#define clock_gettime fake_time
#include "../touch.c"

static int bad;
static void want(const char *what, uint32_t count, uint32_t in, int ret)
{
	static const int days[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
	long long s[2];
	int got, ok;

	r[0x4C] = count, r[0x4D] = count >> 8, r[0x4E] = count >> 16, r[0x4F] = count >> 24;
	r[0x4A] = 0x55;			/* 전에 남은 알람 */
	writes = 0;
	got = touch_alarm(in);
	ok = got == ret && !writes;
	if (!ret && in) {		/* 칩이 달력을 세어 알람에 닿을 때까지 몇 초인가 */
		for (int i = 0; i < 2; i++) {
			uint8_t *v = &r[i ? 0x46 : 0x41];
			int y = 1900 + (v[4] & 63), leap = v[2] > 0 && v[3] > 2 && y % 4 == 0;

			if (y < 1970)
				y += 100;
			s[i] = ((((y - 1970) * 365LL + (y - 1969) / 4 + days[(v[3] - 1) & 15] + leap + v[2] - 1) * 24 + v[1]) * 60 + v[0]) * 60;
		}
		ok &= s[1] - s[0] - (r[0x40] & 63) == in && r[0x40] >> 6 == 1 && r[0x4A] >> 6 == 1;
	} else if (!dead) {
		ok &= !(r[0x4A] & 0x40);	/* 안 되면 켜 두지 않는다 */
	}
	printf("%s: %d %s\n", what, got, ok ? "맞음" : "틀림");
	bad |= !ok;
}

int main(void)
{
	touch_map();
	want("두 시간 뒤", 1000000000, 7200, 0);
	want("서른 초 뒤", 86399, 30, 0);
	want("해가 바뀜", 1798761000, 1234, 0);
	want("윤년 2월", 1835395000, 90001, 0);
	want("사흘 뒤", 77777777, 3 * 86400 + 59, 0);
	want("거두기", 1000000000, 0, 0);
	stuck = 1;
	r[0x48] = 0;
	want("써도 안 남음", 1000000000, 7200, -1);
	stuck = 0;
	dead = 1;
	want("답하지 않음", 1000000000, 7200, -1);
	return bad;
}
