// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 소리 칩(CS42L61, i2c0 의 0x4A)과 자료가 나가는 길(메모리 → CDMA 통로 0x15 → I2S 0번). 값과 순서는 docs/hardware.md '소리' 절에 있다.
 * PWM 0번은 진동 모터가 쓰니 건드리지 않는다.
 */
#include "regs.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

reg *gpio, *clk, *pwm, *cdma;
volatile uint32_t *hw_ring;
static reg *cx, *rt, *i2s, *ring;	/* 표본 클럭, DMA 잇기, I2S 0번, 고리(앞 4KB 는 DMA 가 따라갈 차례표) */
static int lock = -1;

long long hw_us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}
void spin(int n) { long long e = hw_us() + n; while (hw_us() < e) ; }

void pin_in(int p)  { gpio[p] = (gpio[p] & ~0x27E) | 0x210; }
void pin_out(int p, int v) { gpio[p] = (gpio[p] & ~0x27F) | 0x212 | v; }
int  pin(int p)     { return gpio[p] & 1; }

/* i2c0 을 손으로 흔든다. 전원 칩과 같은 선이라 os/touch.c 와 같은 잠금을 쥐고 쓴다 */
#define H spin(20)
static void st(void) { pin_in(SDA); pin_in(SCL); H; pin_out(SDA, 0); H; pin_out(SCL, 0); H; }
static void sp(void) { pin_out(SDA, 0); H; pin_in(SCL); H; pin_in(SDA); H; }
static void wbit(int b) { if (b) pin_in(SDA); else pin_out(SDA, 0); H; pin_in(SCL); H; pin_out(SCL, 0); H; }
static int  rbit(void)  { int b; pin_in(SDA); H; pin_in(SCL); H; b = pin(SDA); pin_out(SCL, 0); H; return b; }
static int  wbyte(int v) { for (int i = 7; i >= 0; i--) wbit(v >> i & 1); return !rbit(); }

/* 돌려주는 값은 답한 차례 수다. 3 이면 주소, 레지스터 번호, 다시 부른 주소에 모두 답한 것이다 */
int rd(int chip, int r, uint8_t *b, int n)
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

int get(int r)
{
	uint8_t v;

	return rd(CODEC, r, &v, 1) == 3 ? v : -1;
}

/* 6MHz. 멈출 때는 이 통로의 제어 값과 클럭 스위치를 0 으로 둔다(둘 다 감자 OS 에서 처음부터 꺼져 있다) */
void mclk(int on)
{
	if (on) {
		clk[GATE(0x2D)] |= 0xF;
		spin(100);
		pwm[4] = 2, pwm[5] = 2, pwm[8] = 0x4003;	/* 24MHz 를 센다고 보고 절반씩 */
	} else if ((clk[GATE(0x2D)] & 0xF) == 0xF) {
		pwm[8] = 0;
		spin(100);
		clk[GATE(0x2D)] &= ~0xF;
	}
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

void hw_off(void) { pin_out(RST, 0); mclk(0); }

int hw_on(void)
{
	int want[128], bad = 0;

	memset(want, -1, sizeof(want));
	pin_out(RST, 0);
	spin(10000);
	pin_out(RST, 1);
	spin(1000);
	get(0x05);		/* iOS 가 클럭을 켜기 전에 한 번 읽는다 */
	mclk(1);
	for (int i = 0; i < N_UP; i++) {
		int r = up[i].r, m = up[i].m, o = get(r), v = (o & ~m & 0xFF) | up[i].v;

		if (o < 0 || !wr(r, v)) {
			printf("%d번째(%02x)에서 답이 없다. 끈다\n", i, r);
			hw_off();
			return -1;
		}
		if (r != 0x7E && r != 0x7F)
			want[r] = v;
	}
	spin(75000);
	for (int r = 0; r < 128; r++) {
		int v = want[r] < 0 ? -1 : get(r);

		if (v == want[r])
			continue;
		bad++;
		printf("%02x: 쓴 값 %02x, 읽은 값 %02x\n", r, want[r], v);
	}
	return bad;
}

/* DMA 의 클럭 스위치(0x25)는 읽기만 한다. 끄거나 고쳐 쓰면 폰 전체가 느려진다 */
int dma_ok(void) { return (clk[GATE(0x25)] & 0xF) == 0xF; }
static void dma_idle(void) { cdma[0] = 2; cdma[0] = cdma[0] | 0x18; }

static reg *map(int fd, uint32_t at, int n)
{
	void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, at);

	return p == MAP_FAILED ? NULL : p;
}

int hw_open(void)
{
	int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC), one = open("/tmp/sound.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);

	lock = open("/tmp/pmu.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (fd < 0 || lock < 0 || one < 0)
		return puts("자리를 열지 못했다"), 1;
	if (flock(one, LOCK_EX | LOCK_NB))	/* 이 파일은 끝날 때까지 쥐고 있는다 */
		return puts("다른 소리 프로그램이 쓰고 있다"), 1;
	gpio = map(fd, 0x83000000, 4096);
	clk = map(fd, 0xBF100000, 4096);
	pwm = map(fd, 0x83500000, 4096);
	cdma = map(fd, 0x87000000 + CH * 0x1000, 4096);
	cx = map(fd, 0x84300000, 0x5000);
	rt = map(fd, 0x84400000, 4096);
	i2s = map(fd, 0x84500000, 4096);
	ring = map(fd, RING, 0x1000 + SEGS * SEG);
	close(fd);
	if (!gpio || !clk || !pwm || !cdma || !cx || !rt || !i2s || !ring)
		return puts("자리를 열지 못했다"), 1;
	hw_ring = ring + 0x400;
	if (!dma_ok())
		return puts("DMA 클럭이 꺼져 있다"), 1;
	return 0;
}

int hw_start(int hz)
{
	long long t0;
	int at0;

	if (cdma[0] & 0x10000)	/* 비트 16 은 도는 중, 17 은 멈춤. 켠 뒤 한 번도 안 쓴 통로는 둘 다 0 이다 */
		return printf("통로가 쓰이고 있다(%08x). 시작하지 않는다\n", cdma[0]), 1;
	for (int i = 0; i < SEGS; i++) {
		reg *e = ring + i * 8;

		e[0] = RING + (i + 1) % SEGS * 32, e[1] = 3, e[2] = DATA + i * SEG, e[3] = SEG;
		e[4] = e[5] = e[6] = e[7] = 0;
	}
	__sync_synchronize();

	/* 클럭 스위치와 묶음 */
	clk[GATE(0x18)] |= 0xF;
	clk[GATE(4)] |= 0xF;
	spin(100);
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
	if (!(cdma[0] & 0x30000))
		dma_idle();
	cdma[1] = 0xA6;
	cdma[2] = 0x84500000;
	cdma[5] = RING;
	cdma[3] = 0x40000000;
	cdma[0] = 0x19;
	i2s[0x40C / 4] = 0x180FE;
	/* 보내는 버퍼(128바이트)가 다 찬 뒤에 내보낸다. 차는 중에 시작하면 두 바이트가 밀려 좌우가 바뀔 때가 있는 것으로 본다 */
	at0 = cdma[4] - DATA;
	t0 = hw_us();
	while (cdma[4] - DATA != 128 && hw_us() - t0 < 2000)
		;
	if (cdma[4] - DATA != 128) {
		printf("버퍼가 다 차지 않아(+%d → +%d) 시작하지 않는다\n", at0, (int)(cdma[4] - DATA));
		hw_stop();
		return 1;
	}
	i2s[0x400 / 4] = 0x07900101;
	return 0;
}

int hw_pos(void)
{
	static int last;
	uint32_t at = cdma[4] - DATA, now = cdma[0];

	if (now & 0x40000) {
		printf("DMA 오류 %08x, 까닭 %08x\n", now, cdma[6]);
		return -1;
	}
	return at < SEGS * SEG ? last = at / 4 : last;	/* 한 바퀴의 끝에서는 잠깐 고리 밖을 가리킨다 */
}

/* 죽은 프로그램이 남긴 것을 치울 때도 부른다. 클럭이 꺼진 채 I2S 를 건드리면 안 되니 먼저 켠다 */
void hw_stop(void)
{
	long long t0 = hw_us();

	clk[GATE(0x18)] |= 0xF;
	clk[GATE(4)] |= 0xF;
	spin(100);
	i2s[0x40C / 4] = 0x80FF;
	i2s[0x400 / 4] = 0x05100000;
	if (cdma[0] & 0x10000) {
		cdma[0] = cdma[0] | 4;
		while (!(cdma[0] & 0x200000) && hw_us() - t0 < 100000)
			;
		if (!(cdma[0] & 0x200000))
			puts("DMA 가 멈췄다는 답이 없다");
	}
	dma_idle();
	cdma[0] = cdma[0] | 0x180000;	/* 남은 알림을 지운다 */
	rt[0] = 0;
	i2s[0x400 / 4] = 0;
	i2s[0x800 / 4] = 3;
	i2s[0x808 / 4] = 0xF;
	i2s[0x810 / 4] = 0x13000040;
	cx[0x14 / 4] = 0;
	pin_in(DOUT);		/* 켰을 때의 값(0x210) */
	spin(100);
	/* 둘 다 감자 OS 에서 처음부터 꺼져 있다 */
	clk[GATE(4)] &= ~0xF;
	clk[GATE(0x18)] &= ~0xF;
}

/* ---- 이어폰 ---- */
static int put(int r, int m, int v)
{
	int o = get(r);

	return o >= 0 && wr(r, (o & ~m & 0xFF) | v) && get(r) == ((o & ~m & 0xFF) | v);
}

int hw_mute(void)
{
	int ok = put(0x22, 0x80, 0x80);

	ok &= put(0x1B, 0x03, 0x03);
	ok &= put(0x44, 0xFF, 0x3F) & put(0x45, 0xFF, 0x3F);
	ok &= put(0x07, 0x28, 0x28);
	if (!ok) {
		hw_off();	/* 음소거를 못 확인하면 칩을 통째로 묶는다 */
		puts("음소거를 확인하지 못해 칩을 껐다");
	}
	return ok;
}

/* 스피커와 수화기는 hw_on 이 꺼 둔 그대로여야 한다 */
int hw_ready(int db)
{
	if (db < -60 || db > 0)
		return puts("크기는 -60 부터 0 까지다"), 0;
	if (!(gpio[RST] & 1) || get(0x01) != 0x42 || (get(0x06) & 1) || (get(0x0C) & 0x80))	/* 비트 7 이 서면 소리 칩도 좌우 박자를 낸다. 박자는 칩셋이 낸다 */
		return puts("칩이 켜져 있지 않다. hw_on 부터 부른다"), 0;
	if ((get(0x07) & 5) != 5 || !(get(0x20) & 0x80))
		return puts("스피커나 수화기가 꺼져 있지 않다"), 0;
	for (int r = 0x42; r < 0x4A; r++)
		if (get(r) != 0x3F)
			return printf("%02x 가 막혀 있지 않다\n", r), 0;
	if (get(0x1C) || get(0x1D))
		return puts("덧붙는 소리 크기가 0 이 아니다"), 0;
	/* 0x22 하나로 양쪽이 함께 바뀐다. 0x23 은 0 으로 둔다 */
	return put(0x22, 0xFF, 0x80 | (db & 0x7F)) && put(0x23, 0x7F, 0) && put(0x0D, 0x84, 0x80) && put(0x07, 0x28, 0x00);
}

int hw_level(int db)
{
	if (db < -60 || db > 0)
		return 0;
	return put(0x22, 0x7F, db & 0x7F);
}

int hw_unmute(void)
{
	return put(0x22, 0x80, 0x00) && put(0x1B, 0x03, 0x00) && put(0x44, 0xFF, 0x00) && put(0x45, 0xFF, 0x00);
}
