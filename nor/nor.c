// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 부팅 칩(NOR, 1MB)을 읽는 도구(폰의 리눅스에서 root 로 돈다). 백업용이고 읽기만 한다.
 *
 *   nor id            칩 번호와 상태
 *   nor dump 파일     1MB 전체를 파일로. 권한 600 으로 만든다
 *
 * 칩에 보내는 명령은 OPS 의 셋뿐이다. 쓰기, 지우기, 쓰기 허용은 여기에 없고 넣지 않는다. 잘못 쓰면 폰이 다시 안 켜진다.
 * 칩은 SPI0(0x82000000)에 물려 있고 고르는 핀은 18.4 다(iOS 장치 트리 spi0 의 function-spi_cs0). 레지스터는 터치의 SPI1 과 같다(os/touch.c).
 * 감자 OS 는 켤 때 SPI0 의 클럭(0x09)을 끈다. 읽는 동안만 켜고 끝나면 처음 값으로 되돌린다.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

typedef volatile uint32_t reg;
static reg *gpio, *spi, *clk;
enum { CTRL = 0, CFG = 1, STATUS = 2, SPIN = 3, TXD = 4, RXD = 8, DIV = 12, RXCNT = 13, TXCNT = 19 };
enum { CS = 8 * 0x12 + 4, GATE = 0x78 / 4 + 9, SIZE = 0x100000, STEP = 256 };
enum { ID = 0x9F, STAT = 0x05, READ = 0x03 };
static const uint8_t OPS[] = { ID, STAT, READ };
static uint32_t gate0, cs0;

static long long us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}
static void spin(int n) { long long e = us() + n; while (us() < e) ; }
static void cs(int v) { gpio[CS] = (gpio[CS] & ~0x27F) | 0x212 | v; }

static void put_back(void)
{
	cs(1);
	gpio[CS] = cs0;
	clk[GATE] = gate0;
}

static int setup(void)
{
	static const uint32_t at[3] = { 0x83000000, 0x82000000, 0xBF100000 };
	reg **to[3] = { &gpio, &spi, &clk };
	int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC), one = open("/tmp/nor.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);

	if (fd < 0 || one < 0 || flock(one, LOCK_EX | LOCK_NB))
		return perror("열기"), -1;
	for (int i = 0; i < 3; i++) {
		void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, at[i]);

		if (p == MAP_FAILED)
			return perror("mmap"), -1;
		*to[i] = p;
	}
	/* 부트로더가 쓰던 핀 그대로인지 본다. 18.1~18.3 은 SPI 기능, 18.4 는 1 을 내는 중(고르지 않음) */
	if ((gpio[CS - 3] & 0x7E) != 0x30 || (gpio[CS - 2] & 0x7E) != 0x30 || (gpio[CS - 1] & 0x7E) != 0x30 || (gpio[CS] & 0x7F) != 0x13) {
		printf("핀이 알던 값이 아니다: %x %x %x %x. 아무것도 하지 않는다\n", gpio[CS - 3], gpio[CS - 2], gpio[CS - 1], gpio[CS]);
		return -1;
	}
	cs0 = gpio[CS];
	gate0 = clk[GATE];
	for (int s = 1; s < 16; s++)
		if (s != SIGKILL)
			signal(s, SIG_IGN);	/* 도중에 그만두면 칩을 고른 채 남는다. 전체가 몇 초라 끝까지 간다 */
	clk[GATE] |= 0xF;
	for (int i = 0; i < 100 && (clk[GATE] & 0xF) != 0xF; i++)
		usleep(100);
	if ((clk[GATE] & 0xF) != 0xF) {
		clk[GATE] = gate0;
		return puts("클럭이 켜지지 않는다"), -1;
	}
	usleep(1000);
	return 0;
}

/* 명령 하나를 보내고 n 바이트를 받는다. 보내는 것은 명령과 주소뿐이고 나머지는 0 이다 */
static int ask(int op, int addr, uint8_t *out, int n)
{
	uint32_t cfg = 0x18 | 0x20 | 0x4000;
	uint8_t head[4] = { op, addr >> 16, addr >> 8, addr };
	int h = op == READ ? 4 : 1, all = h + n, s = 0, r = 0;

	if (!memchr(OPS, op, sizeof(OPS)) || n > STEP || addr < 0 || addr + n > SIZE)
		return -1;
	spi[CTRL] = 0;
	spi[DIV] = 6;		/* 24MHz / 6 = 4MHz. 부트로더는 12MHz 로 읽는다 */
	spi[SPIN] = 2;
	spi[CTRL] = 0xC;
	spi[STATUS] = 0x40000F;
	spi[CFG] = cfg;
	spi[RXCNT] = all;
	spi[TXCNT] = all;
	cs(0);
	spin(2);
	spi[CTRL] = 1;
	spi[CFG] = cfg | 0x200180;
	for (long long e = us() + 100000; r < all && us() < e; ) {
		int have = spi[STATUS] >> 11 & 0x1F;

		while (have-- > 0 && r < all) {
			uint8_t b = spi[RXD];

			if (r >= h)
				out[r - h] = b;
			r++;
		}
		while (s < all && s - r < 16) {
			spi[TXD] = s < h ? head[s] : 0;
			s++;
		}
	}
	spin(2);
	cs(1);
	spi[CFG] = cfg;
	spi[CTRL] = 0;
	spi[STATUS] = spi[STATUS];
	spin(2);
	return r == all ? 0 : -1;
}

static int look(uint8_t id[3])	/* 번호가 말이 되고, 쓰는 중도 쓰기 허용도 아닌지 */
{
	uint8_t st = 0xFF;

	if (ask(ID, 0, id, 3) || ask(STAT, 0, &st, 1))
		return puts("답이 다 오지 않았다"), -1;
	printf("칩 번호 %02X %02X %02X, 상태 %02X\n", id[0], id[1], id[2], st);
	if (!id[0] || id[0] == 0xFF)
		return puts("칩이 답하지 않는다"), -1;
	if (st & 3)
		return puts("쓰는 중이거나 쓰기 허용이 켜져 있다. 그만둔다"), -1;
	return 0;
}

int main(int c, char **a)
{
	static uint8_t all[SIZE];
	int dump = c == 3 && !strcmp(a[1], "dump"), bad = 0, fd = -1;
	uint8_t id[3], id2[3];
	long long t0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (!dump && (c != 2 || strcmp(a[1], "id")))
		return puts("쓰는 법: nor id | nor dump 파일"), 2;
	if (dump && (fd = open(a[2], O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)) < 0)
		return perror(a[2]), 1;
	if (setup())
		return 1;
	t0 = us();
	bad = look(id);
	for (int at = 0; dump && !bad && at < SIZE; at += STEP)
		if (ask(READ, at, all + at, STEP))
			printf("0x%05X 에서 답이 끊겼다\n", at), bad = -1;
	if (!bad && dump)
		bad = look(id2) || memcmp(id, id2, 3);
	put_back();
	printf("되돌림: 클럭 %x, 핀 %x. %lldms\n", clk[GATE], gpio[CS], (us() - t0) / 1000);
	if (dump && !bad && (write(fd, all, SIZE) != SIZE || close(fd)))
		perror(a[2]), bad = -1;
	if (dump && bad)
		unlink(a[2]);
	puts(bad ? "실패" : "됨");
	return bad ? 1 : 0;
}
