// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 소리 칩(CS42L61, i2c0 의 0x4A)을 하나씩 확인하는 시험 도구. 값과 순서는 docs/hardware.md '소리' 절에 있다.
 *
 *   snd show        지금 값만 읽는다(리셋 핀, 자료 핀, 클럭 스위치, 켜져 있으면 PWM)
 *   snd id [횟수]   리셋을 풀고 칩 번호 세 바이트를 읽은 뒤 리셋 핀을 처음 값으로 되돌린다. 클럭은 켜지 않는다
 *   snd held        리셋을 풀지 않고 불러 본다. 답이 없어야 맞다(핀은 건드리지 않는다)
 *   snd idclk [횟수] 위와 같고, 읽는 동안만 6MHz 를 낸다(PWM 2번). 진동 모터가 쓰는 0번은 건드리지 않는다
 */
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
static reg *gpio, *clk, *pwm;
static int lock;

#define PIN(port, n) (8 * 0x##port + (n))
#define SCL PIN(04, 0)
#define SDA PIN(04, 1)
#define RST PIN(14, 6)		/* 0 이면 붙잡힘 */
#define DOUT PIN(17, 3)
#define G_PWM (0x78 / 4 + 0x2D)
#define CODEC 0x4A
#define PMU 0x74

static long long us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}
static void spin(int n) { long long e = us() + n; while (us() < e) ; }

static void pin_in(int p)  { gpio[p] = (gpio[p] & ~0x27E) | 0x210; }
static void pin_out(int p, int v) { gpio[p] = (gpio[p] & ~0x27F) | 0x212 | v; }
static int  pin(int p)     { return gpio[p] & 1; }

/* i2c0 을 손으로 흔든다. 전원 칩과 같은 선이라 os/touch.c 와 같은 잠금을 쥐고 쓴다 */
#define H spin(20)
static void st(void) { pin_in(SDA); pin_in(SCL); H; pin_out(SDA, 0); H; pin_out(SCL, 0); H; }
static void sp(void) { pin_out(SDA, 0); H; pin_in(SCL); H; pin_in(SDA); H; }
static void wbit(int b) { if (b) pin_in(SDA); else pin_out(SDA, 0); H; pin_in(SCL); H; pin_out(SCL, 0); H; }
static int  rbit(void)  { int b; pin_in(SDA); H; pin_in(SCL); H; b = pin(SDA); pin_out(SCL, 0); H; return b; }
static int  wbyte(int v) { for (int i = 7; i >= 0; i--) wbit(v >> i & 1); return !rbit(); }

/* 돌려주는 값은 답한 차례 수다. 3 이면 주소, 레지스터 번호, 다시 부른 주소에 모두 답한 것이다 */
static int rd(int chip, int r, uint8_t *b, int n)
{
	int ok;

	flock(lock, LOCK_EX);
	st();
	ok = wbyte(chip << 1);
	ok += wbyte(r);
	if (chip != PMU)
		sp();
	st();
	ok += wbyte(chip << 1 | 1);
	for (int i = 0; i < n; i++) {
		b[i] = 0;
		for (int k = 0; k < 8; k++)
			b[i] = b[i] << 1 | rbit();
		wbit(i == n - 1);
	}
	sp();
	spin(200);
	flock(lock, LOCK_UN);
	return ok;
}

static void show(void)
{
	uint8_t v = 0;
	int a = rd(PMU, 0x06, &v, 1);

	printf("리셋 핀 14.6 = %08x, 자료 핀 17.3 = %08x\n", gpio[RST], gpio[DOUT]);
	printf("클럭 스위치: I2S0 04=%08x, 소리 18=%08x, PWM 2D=%08x\n", clk[0x78 / 4 + 4], clk[0x78 / 4 + 0x18], clk[G_PWM]);
	if ((clk[G_PWM] & 0xF) == 0xF)
		printf("PWM: %08x %08x / %08x %08x, 제어 %08x %08x %08x\n", pwm[0], pwm[1], pwm[4], pwm[5], pwm[6], pwm[7], pwm[8]);
	printf("전원 칩 06 = %d차례 답, %02x\n", a, v);
}

static int id(int withclk)
{
	uint32_t rst = gpio[RST], gate = clk[G_PWM], p[3];
	uint8_t b[3] = { 0 }, v = 0;
	int a, q;

	if (withclk) {
		clk[G_PWM] = gate | 0xF;
		spin(100);
		p[0] = pwm[4], p[1] = pwm[5], p[2] = pwm[8];
		pwm[4] = 2, pwm[5] = 2, pwm[8] = 0x4003;	/* 24MHz 를 센다고 보고 절반씩 */
	}
	pin_out(RST, 0);
	spin(10000);
	pin_out(RST, 1);
	spin(1000);
	a = rd(CODEC, 0x81, b, 3);
	gpio[RST] = rst;
	if (withclk) {
		pwm[8] = p[2], pwm[4] = p[0], pwm[5] = p[1];
		clk[G_PWM] = gate;
	}
	q = rd(PMU, 0x06, &v, 1);
	printf("%d차례 답, %02x %02x %02x %s | 전원 칩 %d차례 답, %02x | 리셋 핀 %08x, 2D %08x\n", a, b[0], b[1], b[2],
	       a == 3 && b[0] == 0x42 && b[1] == 0xA6 && b[2] >> 4 == 1 ? "맞음" : "아님", q, v, gpio[RST], clk[G_PWM]);
	return a == 3;
}

int main(int c, char **a)
{
	static const uint32_t at[3] = { 0x83000000, 0xBF100000, 0x83500000 };
	reg **to[3] = { &gpio, &clk, &pwm };
	int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC), n = c > 2 ? atoi(a[2]) : 1, ok = 0;
	sigset_t all;

	lock = open("/tmp/pmu.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (c < 2 || fd < 0 || lock < 0)
		return 2;
	for (int i = 0; i < 3; i++)
		if ((*to[i] = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, at[i])) == MAP_FAILED)
			return 2;
	sigfillset(&all);
	sigprocmask(SIG_BLOCK, &all, NULL);	/* 핀을 바꿔 둔 채 끊기지 않게 한다 */
	if (!strcmp(a[1], "show"))
		return show(), 0;
	if (!strcmp(a[1], "held")) {
		uint8_t b[3];
		int k = rd(CODEC, 0x81, b, 3);

		printf("리셋 핀 %08x 인 채: %d차례 답, %02x %02x %02x\n", gpio[RST], k, b[0], b[1], b[2]);
		return 0;
	}
	if (strcmp(a[1], "id") && strcmp(a[1], "idclk"))
		return 2;
	for (int i = 0; i < n; i++)
		ok += id(!strcmp(a[1], "idclk"));
	return ok != n;
}
