// SPDX-License-Identifier: GPL-3.0-or-later
/* 터치 칩의 클럭이 꺼져 있어도 전원 칩을 쓸 수 있고, 그때 SPI 레지스터는 건드리지 않는지 본다(os/touch.c).
 * /dev/mem 대신 빈 메모리를 주고, SPI 자리는 읽거나 쓰면 죽게 막아 둔다. */
#include <fcntl.h>
#include <stdio.h>
#include <sys/mman.h>

static void *page[3];	/* GPIO, SPI1, 클럭 */
static int fake_open(const char *p, int f, ...) { (void)p; return open("/dev/null", f & ~O_CREAT); }
static void *fake_mmap(void *a, size_t n, int prot, int fl, int fd, off_t at)
{
	int i = at == 0x83000000 ? 0 : at == 0x82100000 ? 1 : 2;

	(void)a, (void)fl, (void)fd;
	return page[i] = mmap(NULL, n, i == 1 ? PROT_NONE : prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
}
#define open fake_open
#define mmap fake_mmap
#include "../touch.c"

int main(void)
{
	uint8_t t[2] = { 0x1A, 0xA1 }, r[2] = { 9, 9 };

	if (touch_map()) {
		puts("클럭이 꺼져 있으면 자리를 못 잡음");
		return 1;
	}
	touch_pmu(0x52);		/* 답할 칩은 없지만 끝까지 간다 */
	touch_regs("SPI1");
	if (touch_talk(t, r, 2, t_slow) != -1 || r[0] || r[1]) {
		puts("클럭이 꺼졌는데 터치 칩과 말하려 함");
		return 1;
	}
	puts("터치 클럭 시험 통과");
	return 0;
}
