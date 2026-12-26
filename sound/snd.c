// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 소리 칩(CS42L61, i2c0 의 0x4A)을 하나씩 확인하는 시험 도구. 값과 순서는 docs/hardware.md '소리' 절에 있다.
 *
 *   snd show        지금 값만 읽는다(리셋 핀, 자료 핀, 클럭 스위치, 켜져 있으면 PWM)
 *   snd id [횟수]   리셋을 풀고 칩 번호 세 바이트를 읽은 뒤 리셋 핀을 처음 값으로 되돌린다. 클럭은 켜지 않는다
 *   snd held        리셋을 풀지 않고 불러 본다. 답이 없어야 맞다(핀은 건드리지 않는다)
 *   snd mclk        6MHz(PWM 2번)를 잠깐 켜고 어느 핀이 흔들리는지 찾는다. 칩은 리셋에 묶어 둔다
 *   snd on          칩을 iOS 순서대로 켠다. 스피커와 수화기는 끄고 이어폰은 음소거한 채라 소리가 나지 않는다
 *   snd dump        칩의 레지스터 0x00~0x7F
 *   snd dma         DMA 통로들의 상태를 읽기만 한다
 *   snd flow [초] [표본 속도]  무음 자료를 고리로 이어 I2S 0번으로 내보내며 속도를 잰다. 칩이 켜져 있든 묶여 있든 음소거는 건드리지 않는다
 *   snd tone 크기 [L|R|N|B] [S|A|G]  on 뒤에. 섞기는 0x44·0x45 를 연다. S 는 0x44·0x49, A 는 0x44(왼쪽 이어폰) 만, G 는 0x23 도 같은 크기로 맞춘다. 뒤에 P 를 붙이면(AP) 자료를 0 이상의 짝수로만 만든다. H 를 더 붙이면(APH) 자료가 네 배(최대의 100분의 1)다. 이어폰으로 1초 낸다. 1000Hz 를 왼쪽만(L) 한 번, 오른쪽만(R) 두 번, 좌우를 뒤집어(N) 세 번 끊어 울린다. 없거나 B 면 양쪽에 이어서 1초다. 크기는 -60~0(dB)이고 자료는 H 가 없으면 최대의 400분의 1 이다. 끝나면 스스로 음소거한다
 *   snd wave 파일 [L|R|N|B]  tone 이 내보낼 자료를 파일로만 쓴다(하드웨어를 건드리지 않는다)
 *   snd off         칩을 리셋에 묶고 6MHz 를 멈추고 클럭 스위치를 끈다. on 뒤에는 꼭 부른다
 * PWM 0번은 진동 모터가 쓰니 건드리지 않는다.
 */
#include <fcntl.h>
#include <math.h>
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
static int mem;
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

static int wr(int r, int v)
{
	int ok;

	flock(lock, LOCK_EX);
	st();
	ok = wbyte(CODEC << 1);
	ok += wbyte(r);
	ok += wbyte(v);
	sp();
	spin(200);
	flock(lock, LOCK_UN);
	return ok == 3;
}

static int get(int r)
{
	uint8_t v;

	return rd(CODEC, r, &v, 1) == 3 ? v : -1;
}

/* 6MHz. 멈출 때는 이 통로의 제어 값과 클럭 스위치를 0 으로 둔다(둘 다 감자 OS 에서 처음부터 꺼져 있다) */
static void mclk(int on)
{
	if (on) {
		clk[G_PWM] |= 0xF;
		spin(100);
		printf("PWM 처음 값: 0번 제어 %08x, 2번 %08x %08x 제어 %08x\n", pwm[6], pwm[4], pwm[5], pwm[8]);
		pwm[4] = 2, pwm[5] = 2, pwm[8] = 0x4003;	/* 24MHz 를 센다고 보고 절반씩 */
	} else if ((clk[G_PWM] & 0xF) == 0xF) {
		pwm[8] = 0;
		spin(100);
		clk[G_PWM] &= ~0xF;
	}
}

#define PINS 368
static void moves(int *n)
{
	for (int p = 0; p < PINS; p++) {
		int a = pin(p);

		n[p] = 0;
		for (int i = 0; i < 1500; i++) {
			int b = pin(p);

			n[p] += a != b;
			a = b;
		}
	}
}

static int findclk(void)
{
	static int before[PINS], during[PINS], after[PINS];

	moves(before);
	mclk(1);
	spin(1000);
	moves(during);
	mclk(0);
	moves(after);
	for (int p = 0; p < PINS; p++)
		if (before[p] || during[p] || after[p])
			printf("핀 %x.%d (%08x): 끔 %d, 켬 %d, 끔 %d\n", p >> 3, p & 7, gpio[p], before[p], during[p], after[p]);
	return 0;
}

/* 켜는 순서. 마스크가 FF 면 통째로 쓴다. 근거는 docs/hardware.md '소리' */
static const struct { uint8_t r, m, v; } up[] = {
	{ 0x07, 0x05, 0x05 },	/* iOS 순서에는 없다. 스피커와 수화기를 먼저 꺼 둔다 */
	{ 0x20, 0x80, 0x80 },	/* 이것도 없다. 스피커 음소거 */
	{ 0x06, 0x80, 0x00 }, { 0x0A, 0x3F, 0x10 }, { 0x1B, 0x40, 0x40 }, { 0x10, 0x80, 0x00 },
	{ 0x22, 0xFF, 0xC4 }, { 0x24, 0xFF, 0xC4 },	/* 이어폰과 라인 출력. 비트 7 이 음소거 */
	{ 0x06, 0x01, 0x00 }, { 0x07, 0x0A, 0x00 }, { 0x0C, 0x80, 0x00 }, { 0x10, 0x80, 0x80 },
	{ 0x1B, 0x05, 0x05 }, { 0x11, 0x04, 0x04 }, { 0x41, 0x18, 0x18 },
	{ 0x00, 0xFF, 0x99 }, { 0x7E, 0xFF, 0xA6 }, { 0x7F, 0xFF, 0x6B }, { 0x00, 0xFF, 0x00 },
	{ 0x26, 0x03, 0x01 }, { 0x27, 0x03, 0x03 },
};
#define N_UP (int)(sizeof(up) / sizeof(*up))

static void off(void) { pin_out(RST, 0); mclk(0); }

static int on(void)
{
	int want[128], bad = 0;

	if (gpio[RST] & 1) {
		puts("칩이 이미 풀려 있다. off 부터 부른다");
		return 1;
	}
	memset(want, -1, sizeof(want));
	pin_out(RST, 0);
	spin(10000);
	pin_out(RST, 1);
	spin(1000);
	printf("05 = %02x\n", get(0x05));
	mclk(1);
	for (int i = 0; i < N_UP; i++) {
		int r = up[i].r, m = up[i].m, o = get(r), v = (o & ~m & 0xFF) | up[i].v;

		if (o < 0 || !wr(r, v)) {
			printf("%d번째(%02x)에서 답이 없다. 끈다\n", i, r);
			off();
			return 1;
		}
		if (r != 0x7E && r != 0x7F)
			want[r] = v;
	}
	spin(75000);
	for (int r = 0; r < 128; r++) {
		int v;

		if (want[r] < 0)
			continue;
		v = get(r);
		if (v != want[r])
			bad++;
		printf("%02x: 쓴 값 %02x, 읽은 값 %02x%s\n", r, want[r], v, v == want[r] ? "" : "  다름");
	}
	printf("켬. 다른 칸 %d, 05 = %02x\n", bad, get(0x05));
	return 0;
}

static void dump(void)
{
	for (int r = 0; r < 128; r++)
		printf("%02x%s", get(r) & 0xFF, r % 16 == 15 ? "\n" : " ");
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

static int id(void)
{
	uint32_t rst = gpio[RST];
	uint8_t b[3] = { 0 }, v = 0;
	int a, q;

	pin_out(RST, 0);
	spin(10000);
	pin_out(RST, 1);
	spin(1000);
	a = rd(CODEC, 0x81, b, 3);
	gpio[RST] = rst;
	q = rd(PMU, 0x06, &v, 1);
	printf("%d차례 답, %02x %02x %02x %s | 전원 칩 %d차례 답, %02x | 리셋 핀 %08x\n", a, b[0], b[1], b[2],
	       a == 3 && b[0] == 0x42 && b[1] == 0xA6 && b[2] >> 4 == 1 ? "맞음" : "아님", q, v, gpio[RST]);
	return a == 3;
}

/* ---- 자료 흘리기: 메모리 → CDMA 통로 0x15 → I2S 0번 ---- */
#define CH 0x15
#define G(n) (0x78 / 4 + (n))
#define RING 0x4FE00000u	/* 화면 메모리 뒤, 커널이 비켜 둔 자리(장치 트리의 framebuffer_mem) */
#define DATA (RING + 0x1000)
#define SEGS 64
#define SEG 4096

static reg *map(uint32_t at, int n)
{
	void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, mem, at);

	return p == MAP_FAILED ? NULL : p;
}

/* DMA 의 클럭 스위치(0x25)는 읽기만 한다. 끄거나 고쳐 쓰면 폰 전체가 느려진다 */
static int dma_ok(void) { return (clk[G(0x25)] & 0xF) == 0xF; }

static int dma_show(void)
{
	if (!dma_ok())
		return puts("DMA 클럭이 꺼져 있다"), 1;
	for (int n = 1; n <= 0x1B; n++) {
		reg *d = map(0x87000000 + n * 0x1000, 4096);

		if (!d)
			return 1;
		if (n == CH || d[0] || d[5])
			printf("통로 %02x: %08x %08x %08x %08x %08x %08x %08x\n", n, d[0], d[1], d[2], d[3], d[4], d[5], d[6]);
		munmap((void *)d, 4096);
	}
	return 0;
}

static void dma_idle(reg *d) { d[0] = 2; d[0] = d[0] | 0x18; }

/* 고리 한 바퀴 = 1.486초. 0.3초 쉬고 1초 울리고 나머지는 쉰다. 앞뒤 50ms 는 서서히 키우고 줄인다 */
#define HZ 44100
#define FRAMES (SEGS * SEG / 4)
#define T0 (HZ * 3 / 10)
#define T1 (T0 + HZ)
#define FADE (HZ / 20)
#define PEAK 81.92	/* 16비트 최대의 400분의 1. 칩의 소리 크기가 0dB 로 새더라도 작게 들리게 하는 울타리다. H 를 주면 네 배까지만 */
static int plus;	/* 1 이면 0 이상의 짝수로만. 칩이 한 비트 일찍 읽어도 맨 윗자리가 0 으로 남는다 */
static int big;		/* 1 이면 최대의 100분의 1. 이보다 키우지 않는다 */
static uint32_t frame(int i, char side)
{
	/* 한 번 울리는 길이. 여러 번이면 0.2초 울리고 0.2초 쉰다 */
	int times = side == 'L' ? 1 : side == 'R' ? 2 : side == 'N' ? 3 : 0, len = times ? HZ / 5 : HZ, k = i - T0;
	double e = 1;
	int v;

	if (times)
		k = k < times * 2 * len ? (k < 0 ? k : k % (2 * len)) : -1;
	if (k < 0 || k >= len)
		return 0;
	if (k < FADE)
		e = 0.5 - 0.5 * cos(M_PI * k / FADE);
	else if (k >= len - FADE)
		e = 0.5 - 0.5 * cos(M_PI * (len - k) / FADE);
	v = plus ? 2 * lrint((big ? 4 : 1) * PEAK * e * (1 + sin(2 * M_PI * 1000 * k / HZ)) / 2) : lrint((big ? 4 : 1) * PEAK * e * sin(2 * M_PI * 1000 * k / HZ));
	/* 아래 16비트가 왼쪽, 위가 오른쪽이다. 버퍼를 채우고 시작하는 판으로 열두 번 시작해 열두 번 맞았다(2026-12-27 01:42) */
	return (side == 'R' ? 0 : v & 0xFFFF) | (side == 'L' ? 0 : (uint32_t)(side == 'N' ? -v : v) << 16);
}

static int wave(const char *path, char side)
{
	FILE *f = fopen(path, "wb");

	if (!f)
		return 1;
	for (int i = 0; i < FRAMES; i++) {
		uint32_t v = frame(i, side);

		fwrite(&v, 4, 1, f);
	}
	return fclose(f) != 0;
}

/* ---- 이어폰. 순서와 값은 iOS 드라이버의 것이고 근거는 docs/hardware.md '소리' ---- */
static int put(int r, int m, int v)
{
	int o = get(r);

	return o >= 0 && wr(r, (o & ~m & 0xFF) | v) && get(r) == ((o & ~m & 0xFF) | v);
}

static int split, only44, both;	/* tone 의 S·A·G. S 는 0x07 비트 7 도 쓴다 */
static int hp_mute(void)
{
	int ok = put(0x22, 0x80, 0x80);

	ok &= put(0x1B, 0x03, 0x03);
	ok &= put(0x44, 0xFF, 0x3F) & put(0x45, 0xFF, 0x3F) & put(0x49, 0xFF, 0x3F);
	ok &= put(0x07, 0xA8, 0xA8);
	if (!ok) {
		off();	/* 음소거를 못 확인하면 칩을 통째로 묶는다 */
		puts("음소거를 확인하지 못해 칩을 껐다");
	}
	return ok;
}

/* 음소거한 채 길만 잡는다. 스피커와 수화기는 on 이 꺼 둔 그대로여야 한다 */
static int hp_ready(int db)
{
	if (!(gpio[RST] & 1) || get(0x01) != 0x42 || (get(0x06) & 1) || (get(0x0C) & 0x80))	/* 비트 7 이 서면 소리 칩도 좌우 박자를 낸다. 박자는 칩셋이 낸다 */
		return puts("칩이 켜져 있지 않다. on 부터 부른다"), 0;
	if ((get(0x07) & 5) != 5 || !(get(0x20) & 0x80))
		return puts("스피커나 수화기가 꺼져 있지 않다"), 0;
	for (int r = 0x42; r < 0x4A; r++)
		if (get(r) != 0x3F)
			return printf("%02x 가 막혀 있지 않다\n", r), 0;
	if (get(0x1C) || get(0x1D))
		return puts("덧붙는 소리 크기가 0 이 아니다"), 0;
	return put(0x22, 0xFF, 0x80 | (db & 0x7F)) && put(0x23, 0x7F, both ? db & 0x7F : 0) && put(0x0D, 0x84, 0x80) && put(0x07, split ? 0xA8 : 0x28, 0x00);
}
static int hp_open(void)
{
	return put(0x22, 0x80, 0x00) && put(0x1B, 0x03, 0x00) && put(0x44, 0xFF, 0x00) && (only44 || put(split ? 0x49 : 0x45, 0xFF, 0x00));
}

/* side 가 0 이면 무음, 아니면 L·R·N(뒤집힘)·B(둘 다). 울릴 때는 한 바퀴만 돈다 */
static int flow(int sec, int hz, char side, int db)
{
	reg *d = map(0x87000000 + CH * 0x1000, 4096), *cx = map(0x84300000, 0x5000), *rt = map(0x84400000, 4096), *i2s = map(0x84500000, 4096);
	reg *ring = map(RING, 0x1000 + SEGS * SEG);
	uint32_t pin0 = gpio[DOUT], g18 = clk[G(0x18)], g04 = clk[G(4)], last, st = 0;
	long long t0, t1 = 0, total = 0, stuck = 0;
	int err = 0, n = 0, open = 0, ready = 0;

	if (!d || !cx || !rt || !i2s || !ring || !dma_ok())
		return puts("자리를 못 열었거나 DMA 클럭이 꺼져 있다"), 1;
	if (d[0] & 0x10000) {	/* 비트 16 은 도는 중, 17 은 멈춤. 켠 뒤 한 번도 안 쓴 통로는 둘 다 0 이다 */
		printf("통로가 쓰이고 있다(%08x). 시작하지 않는다\n", d[0]);
		return 1;
	}
	for (int i = 0; i < SEGS * SEG / 4; i++)
		ring[0x400 + i] = side ? frame(i, side) : 0;
	for (int i = 0; i < SEGS; i++) {
		reg *e = ring + i * 8;

		e[0] = RING + (i + 1) % SEGS * 32, e[1] = 3, e[2] = DATA + i * SEG, e[3] = SEG;
		e[4] = e[5] = e[6] = e[7] = 0;
	}
	__sync_synchronize();

	/* 클럭 스위치와 묶음 */
	clk[G(0x18)] = g18 | 0xF;
	clk[G(4)] = g04 | 0xF;
	spin(100);
	printf("켜기 전 묶음 %08x %08x %08x %08x, 잇기 %08x, I2S %08x %08x %08x\n", cx[0x1000], cx[5], cx[6], cx[7], rt[0], i2s[0x100], i2s[0x101], i2s[0x103]);
	fflush(stdout);
	cx[0x4000 / 4] = 7;
	/* 표본 클럭 = 표본 속도 x 64, 기준은 PLL 1번 162MHz */
	cx[0x18 / 4] = 2 * 64 * hz;
	cx[0x1C / 4] = 2 * 64 * hz - 162000000;
	cx[0x14 / 4] = 0xD00;
	/* I2S 준비 */
	i2s[0x400 / 4] = 0;
	i2s[0x408 / 4] = 0x78057805;
	i2s[0x40C / 4] = 0;
	i2s[0x418 / 4] = 0xFC0008;
	i2s[0x41C / 4] = 0x400008;
	i2s[0x420 / 4] = 0x248;
	i2s[0x800 / 4] = 0x103;
	i2s[0x808 / 4] = 0x20F;
	i2s[0x810 / 4] = 0xC3200020;
	gpio[DOUT] = 0x230;	/* 옆의 17.1·17.2 와 같은 제 기능 */
	i2s[0x40C / 4] = 0x80FF;
	i2s[0x400 / 4] = 0x100000;
	i2s[0x404 / 4] = 0;
	/* DMA 통로를 I2S 0번의 내보내기로 잇는다 */
	rt[0] = 0x10002;
	/* 시작: 버퍼를 비워 둔 채 DMA 를 켜고, 그다음에 연다 */
	i2s[0x40C / 4] = 0x80FF;
	i2s[0x400 / 4] = 0x05100000;
	i2s[0x404 / 4] = ~1u;
	if (!(d[0] & 0x30000))
		dma_idle(d);
	d[1] = 0xA6;
	d[2] = 0x84500000;
	d[5] = RING;
	d[3] = 0x40000000;
	d[0] = 0x19;
	i2s[0x40C / 4] = 0x180FE;
	/* 보내는 버퍼(128바이트)가 다 찬 뒤에 내보낸다. 차는 중에 시작하면 두 바이트가 밀려 좌우가 바뀔 때가 있는 것으로 본다 */
	uint32_t at0 = d[4];
	t0 = us();
	while (d[4] - DATA != 128 && us() - t0 < 2000)
		;
	printf("시작 전 버퍼 +%d → +%d(%lld us)\n", (int)(at0 - DATA), (int)(d[4] - DATA), us() - t0);
	if (d[4] - DATA != 128) {
		puts("오류: 버퍼가 다 차지 않아 시작하지 않는다");
		err = 1;
	} else {
		i2s[0x400 / 4] = 0x07900101;
	}

	t0 = us();
	last = DATA;
	while (!err && us() - t0 < sec * 1000000LL) {
		uint32_t at = d[4], now = d[0];

		if (now & 0x40000) {
			printf("DMA 오류 %08x, 까닭 %08x\n", now, d[6]);
			err = 1;
			break;
		}
		if (at >= DATA && at < DATA + SEGS * SEG && at != last) {
			total += (at - last + SEGS * SEG) % (SEGS * SEG);
			last = at;
			t1 = us();
			n++;
		} else if (us() - (t1 ? t1 : t0) > 300000) {
			stuck = 1;
			break;
		}
		/* 재생 회로(0x07 비트 5)는 박자가 돌고 나서 켠다. 좌우가 갈리는 것은 이 순서와 상관없었다. 그 뒤 50ms 를 쉬는 것은 iOS 와 같다 */
		if (side && !ready && total >= 4 * HZ / 50) {
			ready = 1;
			if (!hp_ready(db)) {
				puts("이어폰 길을 잡지 못했다");
				err = 1;
				break;
			}
			printf("재생 켬(%lld us)\n", us() - t0);
			usleep(50000);
		}
		if (side && ready && !open) {	/* 아직 쉬는 자료가 나가는 동안 연다 */
			open = 1;
			if (!hp_open()) {
				puts("이어폰 길을 열지 못했다");
				err = 1;
				break;
			}
			printf("열림(%lld us): 07=%02x 0d=%02x 1b=%02x 22=%02x 23=%02x 05=%02x\n", us() - t0, get(0x07), get(0x0D), get(0x1B), get(0x22), get(0x23), get(0x05));
		}
		if (side && total >= 4 * (T1 + HZ / 50))
			break;
		if (i2s[0x404 / 4] & 1 && !st)
			st = i2s[0x404 / 4], printf("%lld us 뒤 자료가 제때 오지 않았다는 표시 %08x\n", us() - t0, st);
		usleep(2000);
	}
	if (side && hp_mute())
		printf("다시 음소거(%lld us)\n", us() - t0);
	printf("DMA %08x %08x %08x %08x %08x %08x %08x, I2S 상태 %08x\n", d[0], d[1], d[2], d[3], d[4], d[5], d[6], i2s[0x404 / 4]);
	if (stuck)
		puts("자료가 나아가지 않는다");
	if (n > 1)
		printf("%lld 바이트, %lld us, 1초에 %.1f 바이트 = 네 바이트씩 %.1f 번\n", total, t1 - t0, total * 1e6 / (t1 - t0), total * 1e6 / (t1 - t0) / 4);

	/* 멈춤 */
	i2s[0x40C / 4] = 0x80FF;
	i2s[0x400 / 4] = 0x05100000;
	d[0] = d[0] | 4;
	t0 = us();
	while (!(d[0] & 0x200000) && us() - t0 < 100000)
		;
	printf("멈춤 %s(%lld us)\n", d[0] & 0x200000 ? "됨" : "답 없음", us() - t0);
	dma_idle(d);
	d[0] = d[0] | 0x180000;	/* 남은 알림을 지운다 */
	rt[0] = 0;
	i2s[0x400 / 4] = 0;
	i2s[0x800 / 4] = 3;
	i2s[0x808 / 4] = 0xF;
	i2s[0x810 / 4] = 0x13000040;
	cx[0x14 / 4] = 0;
	gpio[DOUT] = pin0;
	spin(100);
	clk[G(4)] = g04;
	clk[G(0x18)] = g18;
	printf("끝 상태 %08x, 스위치 04 %08x 18 %08x, 핀 %08x\n", d[0], clk[G(4)], clk[G(0x18)], gpio[DOUT]);
	return err || stuck;
}

int main(int c, char **a)
{
	static const uint32_t at[3] = { 0x83000000, 0xBF100000, 0x83500000 };
	reg **to[3] = { &gpio, &clk, &pwm };
	int fd = c > 2 && !strcmp(a[1], "wave") ? -1 : open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC), n = c > 2 ? atoi(a[2]) : 1, ok = 0;
	sigset_t all;

	if (c > 2 && !strcmp(a[1], "wave")) {
		plus = c > 4 && strchr(a[4], 'P'), big = c > 4 && strchr(a[4], 'H');
		return wave(a[2], c > 3 ? *a[3] : 'B');
	}
	mem = fd;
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
	if (!strcmp(a[1], "mclk"))
		return findclk();
	if (!strcmp(a[1], "on"))
		return on();
	if (!strcmp(a[1], "dump"))
		return dump(), 0;
	if (!strcmp(a[1], "dma"))
		return dma_show();
	if (!strcmp(a[1], "flow"))
		return flow(c > 2 ? atoi(a[2]) : 1, c > 3 ? atoi(a[3]) : 44100, 0, 0);
	if (!strcmp(a[1], "tone")) {
		int db = c > 2 && (*a[2] == '-' || !strcmp(a[2], "0")) ? atoi(a[2]) : 1;

		if (db < -60 || db > 0 || (!db && strcmp(a[2], "0")))
			return puts("크기는 -60 부터 0 까지다"), 2;
		split = c > 4 && *a[4] == 'S', only44 = c > 4 && *a[4] == 'A', both = c > 4 && *a[4] == 'G', plus = c > 4 && strchr(a[4], 'P'), big = c > 4 && strchr(a[4], 'H');
		return flow(2, HZ, c > 3 && strchr("LRN", *a[3]) ? *a[3] : 'B', db);
	}
	if (!strcmp(a[1], "off"))
		return off(), show(), 0;
	if (strcmp(a[1], "id"))
		return 2;
	for (int i = 0; i < n; i++)
		ok += id();
	return ok != n;
}
