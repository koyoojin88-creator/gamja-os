// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 3GS 터치 칩(멀티터치 N1, 칩 번호 4E3101A4) 드라이버. 아이폰 3G 의 Zephyr2 와 부트로더 말은 같고 레지스터가 다르다.
 *
 * 칩은 켤 때마다 펌웨어를 넣어 줘야 한다. 순서는 이렇다.
 *   전원(PMU 0x11 의 0x40)·클럭(PMU 0x50) → 리셋(GPIO 14.1)을 놓음 → 칩이 ATN(GPIO 16.4)을 내림
 *   → 펌웨어 → 근접 보정값 → 화면 보정값(묶음마다 4BC1 이면 받은 것) → 클럭 설정 네 번 → 보정 명령 → 실행 → 손가락 프레임
 * 클럭 설정을 빼면 펌웨어를 다 받고도 칩의 CPU 가 시작하지 않는다(2026-12-14).
 * 칩과 주고받는 절차는 openiBoot plat-s5l8900/multitouch-z2.c(아이폰 3G, GPL-3.0-or-later)를 보고 다시 썼다.
 * 그 밖의 근거: 리눅스 drivers/spi/spi-apple.c(SPI 레지스터),
 *       Trognon docs/research/2026-10-16-touch-n88-preconditions.md(핀과 전원).
 *
 * 전원 칩은 터치 전원·클럭(0x11, 0x50), 화면 불(0x26), CPU 전압(0x14, 0x23), 통신 칩 켜기(0x52), 깊은 잠에서 깨울 알람(0x40~0x4A)만 쓰고(USB 한도는 battery.c), 읽은 값이 알던 값이 아니면 쓰지 않는다. 핀 인터럽트는 커널 드라이버(port/drivers/gpio-s5l8920.c)만 만진다.
 * 펌웨어와 보정값은 이 폰의 iOS 에서 꺼낸 것이라(touch/fetch_ios.sh) 밖에 나눠 주지 않는다.
 */
#include "touch.h"
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

typedef volatile uint32_t reg;
static reg *gpio, *spi, *clk;
static int i2c_lock = -1;
int t_verbose, t_mode = 0, t_fast = 3, t_slow = 24;	/* 8MHz, 1MHz. 펌웨어는 12MHz 로도 들어갔지만 4ms 밖에 안 줄어 8MHz 로 둔다 */
#define LOG(...) do { if (t_verbose) printf(__VA_ARGS__); } while (0)

#define PIN(port, n) (8 * 0x##port + (n))
#define SCL PIN(04, 0)
#define SDA PIN(04, 1)
#define CS  PIN(13, 0)
#define RST PIN(14, 1)
#define ATN PIN(16, 4)
#define BB_RST PIN(14, 7)	/* 통신 칩: 1 이면 리셋에 묶임 */
#define BB_KEY PIN(14, 5)	/* 통신 칩의 켜기 단추. 쉴 때 0 */
#define BB_UP  PIN(15, 0)	/* iBSS 가 켜 둔 동안 1, 끄면 0 */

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
int touch_ready(void)      { return !pin(ATN); }

int touch_map(void)
{
	static const uint32_t at[3] = { 0x83000000, 0x82100000, 0xBF100000 };
	reg **to[3] = { &gpio, &spi, &clk };
	int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);

	if (fd < 0)
		return -1;
	for (int i = 0; i < 3; i++) {
		void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, at[i]);

		if (p == MAP_FAILED)
			return -1;
		*to[i] = p;
	}
	close(fd);
	if (i2c_lock < 0)
		i2c_lock = open("/tmp/pmu.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	return 0;
}

/* 터치 칩과 말하는 SPI1 의 클럭(0x0A). 꺼진 채 레지스터를 읽으면 멈출 수 있어 건드리기 전에 본다. 전원 칩은 핀으로 다뤄 이 클럭과 상관없다 */
static int spi_on(void) { return (clk[0x78 / 4 + 0xA] & 0xF) == 0xF; }

/* ---- 전원 칩: i2c0 을 손으로 흔든다(주소 0x74) ---- */
#define H spin(20)
static void i2c_st(void) { pin_in(SDA); pin_in(SCL); H; pin_out(SDA, 0); H; pin_out(SCL, 0); H; }
static void i2c_sp(void) { pin_out(SDA, 0); H; pin_in(SCL); H; pin_in(SDA); H; }
static void i2c_w(int b) { if (b) pin_in(SDA); else pin_out(SDA, 0); H; pin_in(SCL); H; pin_out(SCL, 0); H; }
static int  i2c_r(void)  { int b; pin_in(SDA); H; pin_in(SCL); H; b = pin(SDA); pin_out(SCL, 0); H; return b; }
static int  i2c_byte(int v) { for (int i = 7; i >= 0; i--) i2c_w(v >> i & 1); return !i2c_r(); }

/* 화면 관리자, 전원 돌보기, 기기 상태 앱이 같은 선을 흔드니 차례를 지킨다. flock 은 한 프로그램 안의 스레드끼리는 막지 못해 하나 더 건다 */
static pthread_mutex_t i2c_turn = PTHREAD_MUTEX_INITIALIZER;
static void i2c_take(void) { pthread_mutex_lock(&i2c_turn); flock(i2c_lock, LOCK_EX); }
static void i2c_give(void) { flock(i2c_lock, LOCK_UN); pthread_mutex_unlock(&i2c_turn); }

int touch_pmu(int r)
{
	int ok, v = 0;

	i2c_take();
	i2c_st();
	ok = i2c_byte(0x74 << 1) & i2c_byte(r);
	i2c_st();
	ok &= i2c_byte(0x74 << 1 | 1);
	for (int i = 0; i < 8; i++)
		v = v << 1 | i2c_r();
	i2c_w(1);
	i2c_sp();
	spin(200);
	i2c_give();
	return ok ? v : -1;
}

int touch_pmu_wr(int r, int v)
{
	int ok;

	i2c_take();
	i2c_st();
	ok = i2c_byte(0x74 << 1) & i2c_byte(r) & i2c_byte(v);
	i2c_sp();
	spin(200);
	i2c_give();
	return ok;
}

/* 전원 칩 0x4C~0x4F 는 1초에 하나씩 오르는 수, 0x64~0x67 은 iOS 가 거기에 더해 시각을 얻는 값이다. 둘 다 읽기만 한다.
 * 읽는 사이 자리올림이 있을 수 있어 iOS 처럼 두 번 읽어 같을 때만 믿는다 */
static int le32(int r, uint32_t *v)
{
	*v = 0;
	for (int i = 0; i < 4; i++) {
		int b = touch_pmu(r + i);

		if (b < 0)
			return -1;
		*v |= (uint32_t)b << 8 * i;
	}
	return 0;
}

uint32_t touch_clock(void)
{
	uint32_t a, b, off, off2;

	for (int i = 0; i < 4; i++)
		if (!le32(0x4C, &a) && !le32(0x4C, &b) && !le32(0x64, &off) && !le32(0x64, &off2) && a == b && off == off2)
			return a + off;
	return 0;
}

/* 깊은 잠에서 깨울 알람. 0x40~0x45 가 달력 시계(초 분 시 일 월 년), 0x46~0x4A 가 알람(분 시 일 월 년)이고 0x40 과 0x4A 의 비트 6 을 세워야 돈다.
 * 알람은 분까지만 맞춰 볼 수 있다. iOS 는 잠들 때마다 달력 시계를 알람의 초만큼 늦춰 써서 그 초에 정각이 되게 하고, 깨면 0x4A 를 0 으로 지운다.
 * 값과 순서는 iOS 6.1.6 의 전원 칩 드라이버에서 읽었다. 리눅스 rtc-da9052.c 의 칩도 칸 순서가 같다. 달력 시계는 이때만 쓰이고, 1초에 하나씩 오르는 0x4C 와는 따로 간다 */
int touch_alarm(uint32_t in)
{
	uint32_t a = 0, b = 1;
	uint8_t v[11];
	struct tm t;
	time_t at;
	int ok, tries = 4;

	ok = touch_pmu(0x4A);
	if (ok < 0 || (ok && !touch_pmu_wr(0x4A, 0)))
		return -1;
	if (!in)
		return touch_pmu(0x4A) ? -1 : 0;
	while (tries-- && (le32(0x4C, &a) || le32(0x4C, &b) || a != b)) ;
	if (a != b || a > INT32_MAX - 60 || in > INT32_MAX - 60 - a)
		return -1;
	at = a + in;
	gmtime_r(&at, &t);
	v[6] = t.tm_min, v[7] = t.tm_hour, v[8] = t.tm_mday, v[9] = t.tm_mon + 1, v[10] = t.tm_year % 100 | 0x40;
	at = (time_t)a - t.tm_sec;
	gmtime_r(&at, &t);
	v[0] = t.tm_sec | 0x40, v[1] = t.tm_min, v[2] = t.tm_hour, v[3] = t.tm_mday, v[4] = t.tm_mon + 1, v[5] = t.tm_year % 100;
	i2c_take();
	i2c_st();
	ok = i2c_byte(0x74 << 1);
	ok &= i2c_byte(0x40);
	for (int i = 0; i < 11; i++)	/* iOS 처럼 한 번에 잇달아 쓴다 */
		ok &= i2c_byte(v[i]);
	i2c_sp();
	spin(200);
	i2c_give();
	for (int i = 6; i < 11; i++)
		ok &= touch_pmu(0x40 + i) == v[i];
	if (!ok)
		touch_pmu_wr(0x4A, 0);
	return ok ? 0 : -1;
}

/* 화면 뒤의 불. iOS 는 전원 칩 0x26 에서 0xC3 을 지우고, 켤 때 비트 0 을 세운다. 밝기(0x25)는 iBSS 가 둔 그대로 쓴다 */
int touch_light(int on)
{
	int v = touch_pmu(0x26);

	if (v != 4 && v != 5)		/* 알던 값이 아니면 쓰지 않는다 */
		return -1;
	return touch_pmu_wr(0x26, on ? 5 : 4) && touch_pmu(0x26) == (on ? 5 : 4) ? 0 : -1;
}

/* CPU 전압. 전원 칩 0x14 의 아래 다섯 비트 × 25mV + 725mV 이고, 0x23 비트 6 을 쓰면 바뀐다(저절로 내려간다).
 * 값은 모두 iOS 가 이 칩에 쓰는 것이다. 세 단계를 둘이 나눠 맡는다.
 *   1300(600MHz) ↔ 1200(300MHz): 화면 관리자가 touch_core 로. 꼭 속도를 먼저 낮추고 부르고, 0 을 받은 뒤에만 속도를 올린다
 *   1200 ↔ 가장 낮은 단계(300MHz 이고 USB 신호 회로가 꺼졌을 때만): 전원 돌보기가 touch_rest 로
 * 읽고 고쳐 쓰는 사이에 다른 쪽이 끼어들면 낮은 전압에서 속도가 오를 수 있어 처음부터 끝까지 잠근다 */
enum { V1300 = 0x17, V1200 = 0x13, V975 = 10 };
static pthread_mutex_t core_turn = PTHREAD_MUTEX_INITIALIZER;

static int core_take(void)
{
	static int fd = -1;

	pthread_mutex_lock(&core_turn);
	if (fd < 0)
		fd = open("/tmp/core.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	flock(fd, LOCK_EX);
	return fd;
}
static void core_give(int fd) { flock(fd, LOCK_UN); pthread_mutex_unlock(&core_turn); }

/* 얼려지는 프로그램이 전원 칩과 말하던 중에 멈추지 않게, 잠들기 전에 둘 다 쥔다. 쥔 동안 이 파일의 다른 함수를 부르면 멈춘다 */
void touch_hold(int on)
{
	static int fd;

	if (on) {
		fd = core_take();
		i2c_take();
	} else {
		i2c_give();
		core_give(fd);
	}
}

static int core_set(int v, int want)
{
	int s = touch_pmu(0x23);

	if (s < 0 || (s & 0x80))		/* 알던 값이 아니면 쓰지 않는다 */
		return -1;
	if (!touch_pmu_wr(0x14, want) || touch_pmu(0x14) != want) {
		touch_pmu_wr(0x14, v);
		return -1;
	}
	if (!touch_pmu_wr(0x23, s | 0x40))
		return -1;
	usleep(2000);
	return 0;
}

int touch_core(int low)
{
	int fd = core_take(), v = touch_pmu(0x14), r = -1;

	if (low && v == V1200)			/* 올릴 때는 값이 같아도 다시 쓴다. 지난번에 0x23 쓰기만 실패했을 수 있다 */
		r = 0;
	else if (v == V1300 || (v >= V975 && v <= V1200))
		r = core_set(v, low ? V1200 : V1300);
	core_give(fd);
	return r;
}

int touch_half(void) { return clk[1] == 0x00669603; }

/* 가장 낮은 단계는 칩마다 달라서 새긴 값으로 셈한다(iBEC 6.1.6: 975 + 25 × 아래 세 비트). iOS 는 USB 신호 회로나 카메라 회로가
 * 켜져 있으면 이 단계를 쓰지 않는다. 카메라는 감자 OS 가 켜지 않으니 보지 않는다 */
int touch_rest(int on)
{
	static reg *fuse, *phy;
	int fd, v, r = 0;

	if (!phy && (fd = open("/dev/mem", O_RDONLY | O_SYNC | O_CLOEXEC)) >= 0) {
		void *a = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0xBF500000), *b = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0x86000000);

		close(fd);
		if (a != MAP_FAILED && b != MAP_FAILED)
			fuse = a, phy = b;
	}
	if (on && (!phy || !touch_half() || (clk[0x98 / 4] & 0xF) != 0xF || phy[0] != 0x19))	/* 절반 속도, USB 클럭 켜짐, 신호 회로 꺼짐 */
		return -1;
	fd = core_take();
	v = touch_pmu(0x14);
	if (on && v == V1200)
		r = core_set(v, V975 + (fuse[3] >> 16 & 7));
	else if (!on && v < V1200)		/* 못 읽었으면(-1) 실패 */
		r = v >= V975 ? core_set(v, V1200) : -1;
	core_give(fd);
	return r;
}

/* 통신 칩(전화·데이터)을 끈다. iBSS 가 켜 둔 채 넘겨주는데 배터리에 직접 물려 46mA 를 쓴다.
 * 순서는 iOS 의 AppleBaseband::powerOffGated 와 같다: 리셋에 묶고, 단추를 놓고, 전원 칩 2번 핀(0x52)을 끈다(09 켜짐, 0B 꺼짐) */
int touch_modem_off(void)
{
	int v = touch_pmu(0x52);

	if ((v != 0x09 && v != 0x0B) || (gpio[BB_RST] & ~1u) != 0x212 || (gpio[BB_KEY] & ~1u) != 0x212)	/* 알던 값이 아니면 쓰지 않는다 */
		return -1;
	pin_out(BB_RST, 1);
	pin_out(BB_KEY, 0);
	if (v != 0x0B && (!touch_pmu_wr(0x52, 0x0B) || touch_pmu(0x52) != 0x0B))
		return -1;
	for (int i = 0; i < 50 && pin(BB_UP); i++)
		usleep(20000);
	return pin(BB_UP) ? -1 : 0;
}

/* iBSS 가 켜 둔 클럭 가운데 감자 OS 가 쓰지 않는 열 개를 끈다. 합쳐서 5~6mA 다.
 * 번호는 iOS 장치 트리의 device-clocks 표에서 읽었다. 0x0A(SPI1)는 터치, 0x20(시리얼 4번)은 잔량계가 쓰니 넣지 않는다.
 * 소리나 NAND 드라이버를 만들면 그 번호를 여기서 뺀다. 꺼진 블록의 레지스터를 읽으면 멈출 수 있다 */
int touch_clocks_off(void)
{
	static const uint8_t no[] = { 0x09, 0x0B, 0x0C, 0x0D,	/* SPI 0, 2, 3, 4 */
				      0x18,			/* 소리 */
				      0x1D, 0x1E, 0x1F,		/* 시리얼 1, 2, 3 */
				      0x26, 0x27 };		/* NAND */
	int left = 0;

	for (unsigned i = 0; i < sizeof(no); i++) {
		reg *r = clk + 0x78 / 4 + no[i];

		*r &= ~0xFu;
		left += (*r & 0xF) != 0;
	}
	return left ? -1 : 0;
}

/* 0x50 은 전원 칩 0번 핀의 기능이다. 0x04 가 기준 시계(32kHz) 내보내기, 0x02 는 그냥 켜짐이라 시계가 나오지 않는다 */
int touch_power(int on)
{
	int a = touch_pmu(0x11), b = touch_pmu(0x50);

	LOG("PMU [11]=%02x [50]=%02x\n", a, b);
	if ((a & ~0x40) != 0xBE || (b != 0x11 && b != 0x13 && b != 0x15)) {
		LOG("알던 값이 아니라 아무것도 쓰지 않았다\n");
		return -1;
	}
	pin_out(RST, 0);
	pin_out(CS, on);
	if (on)
		return touch_pmu_wr(0x11, a | 0x40) && touch_pmu_wr(0x50, 0x15) && touch_pmu(0x11) == 0xFE && touch_pmu(0x50) == 0x15 ? 0 : -1;
	return touch_pmu_wr(0x50, 0x11) && touch_pmu_wr(0x11, a & ~0x40) ? 0 : -1;
}

static void reset(int low_us, int up_us)
{
	pin_out(RST, 0);
	usleep(low_us);
	pin_in(RST);
	usleep(up_us);
}

void touch_reset(void) { reset(200000, 15000); }

/* ---- SPI1 ---- */
enum { CTRL = 0, CFG = 1, STATUS = 2, SPIN = 3, TXD = 4, RXD = 8, DIV = 12, RXCNT = 13, DELAY = 14, TXCNT = 19 };

void touch_regs(const char *t)
{
	if (!spi_on())
		printf("%s: 클럭이 꺼져 있어 읽지 않음\n", t);
	else
		printf("%s: CTRL %x CFG %x STATUS %x PIN %x DIV %x RXCNT %x DELAY %x TXCNT %x\n", t, spi[CTRL], spi[CFG], spi[STATUS],
	       spi[SPIN], spi[DIV], spi[RXCNT], spi[DELAY], spi[TXCNT]);
	printf("GPIO: SCL %x SDA %x CS %x RST %x ATN %x\n", gpio[SCL], gpio[SDA], gpio[CS], gpio[RST], gpio[ATN]);
}

/* 실행(CTRL 1)을 먼저 하고 나서 보낼 것을 채워야 한다. 거꾸로 하면 채운 것이 사라진다(2026-12-13 기기에서 확인) */
int touch_talk(const uint8_t *tx, uint8_t *rx, int n, int divider)
{
	uint32_t cfg = 0x18 | 0x20 | 0x4000 | (t_mode == 3 ? 6 : 0);	/* 주인 쪽, 인터럽트 방식, 24MHz */
	int s = 0, r = 0;

	if (!spi_on()) {
		if (rx)
			memset(rx, 0, n);
		return -1;
	}
	spi[CTRL] = 0;
	spi[DIV] = divider;
	spi[SPIN] = 2;
	spi[CTRL] = 0xC;
	spi[STATUS] = 0x40000F;
	spi[CFG] = cfg;
	spi[RXCNT] = n;
	spi[TXCNT] = n;
	pin_out(CS, 0);
	spin(5);
	spi[CTRL] = 1;
	spi[CFG] = cfg | 0x200180;
	for (long long e = us() + 50000 + n * 8LL * divider / 12; r < n && us() < e; ) {
		int have = spi[STATUS] >> 11 & 0x1F;

		while (have-- > 0 && r < n) {
			uint8_t b = spi[RXD];

			if (rx)
				rx[r] = b;
			r++;
		}
		while (s < n && s - r < 16)
			spi[TXD] = tx[s++];
	}
	spin(10);
	pin_out(CS, 1);
	spi[CFG] = cfg;
	spi[CTRL] = 0;
	spi[STATUS] = spi[STATUS];
	return r == n ? 0 : -1;
}

static int wait_atn(int ms)
{
	for (long long e = us() + ms * 1000LL; us() < e; )
		if (touch_ready())
			return 1;
		else if (ms > 3)
			usleep(200);
	return 0;
}

static void hex(const char *t, const uint8_t *b, int n)
{
	if (!t_verbose)
		return;
	printf("%s", t);
	for (int i = 0; i < n; i++)
		printf(" %02X", b[i]);
	puts("");
}

/* ---- 부트로더(HBPP) ---- */
static int ack(int ms)
{
	static const uint8_t t[2] = { 0x1A, 0xA1 };
	uint8_t r[2];
	int came = wait_atn(ms);

	touch_talk(t, r, 2, t_slow);
	LOG("  ATN %s, 답 %02X%02X\n", came ? "옴" : "안 옴", r[0], r[1]);
	return r[0] << 8 | r[1];
}

static void be16(uint8_t *p, unsigned v) { p[0] = v >> 8; p[1] = v; }
static void mid32(uint8_t *p, uint32_t v) { be16(p, v & 0xFFFF); be16(p + 2, v >> 16); }	/* 16비트끼리 자리를 바꾼 순서 */
static unsigned sum(const uint8_t *p, int n) { unsigned s = 0; while (n--) s += *p++; return s; }

static int send_block(uint32_t addr, const uint8_t *d, int n)
{
	uint8_t o[0x400 + 16];

	o[0] = 0x18; o[1] = 0xE1;
	o[2] = 0x30; o[3] = 0x01;
	be16(o + 4, n / 4);
	mid32(o + 6, addr);
	be16(o + 10, sum(o + 4, 6));
	for (int i = 0; i < n; i++)
		o[12 + i] = d[i ^ 1];
	mid32(o + 12 + n, sum(o + 12, n));
	for (int i = 0; i < 5; i++)
		if (touch_talk(o, NULL, n + 16, t_fast) == 0 && ack(200) == 0x4BC1)
			return 0;
	return -1;
}

static uint32_t rd_reg(uint32_t a)
{
	uint8_t t[8] = { 0x1C, 0x73 }, k[8] = { 0x1A, 0xA1, 0x18, 0xE1, 0x18, 0xE1, 0x18, 0xE1 }, r[8];

	mid32(t + 2, a);
	be16(t + 6, sum(t + 2, 4));
	touch_talk(t, r, 8, t_slow);
	wait_atn(100);
	touch_talk(k, r, 8, t_slow);
	hex("  레지스터 답", r, 8);
	return (uint32_t)r[4] << 24 | r[5] << 16 | r[2] << 8 | r[3];
}

/* 부트로더에게 칩 메모리 한 낱말을 읽어 달라고 한다. 합이 맞아야 0 */
int touch_peek(uint32_t a, uint32_t *v)
{
	uint8_t t[8] = { 0x1C, 0x73 }, k[8] = { 0x1A, 0xA1, 0x18, 0xE1, 0x18, 0xE1, 0x18, 0xE1 }, r[8];

	mid32(t + 2, a);
	be16(t + 6, sum(t + 2, 4));
	for (int i = 0; i < 3; i++) {
		touch_talk(t, r, 8, t_slow);
		if (!wait_atn(20))
			continue;
		touch_talk(k, r, 8, t_slow);
		if (r[0] == 0x4C && r[1] == 0x39 && (r[6] << 8 | r[7]) == (int)sum(r + 2, 4)) {
			*v = (uint32_t)r[4] << 24 | r[5] << 16 | r[2] << 8 | r[3];
			return 0;
		}
	}
	return -1;
}

static int wr_reg(uint32_t a, uint32_t v, uint32_t mask)
{
	uint8_t t[16] = { 0x1E, 0x33 }, r[16];

	mid32(t + 2, a);
	mid32(t + 6, mask);
	mid32(t + 10, v);
	be16(t + 14, sum(t + 2, 12));
	touch_talk(t, r, 16, t_slow);
	return ack(100) == 0x4AD1 ? 0 : -1;
}

static int load(const char *dir, const char *name, uint8_t *b, int max)
{
	char p[256];
	int fd, n = 0, r;

	snprintf(p, sizeof(p), "%s/%s", dir, name);
	fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	while (n < max && (r = read(fd, b + n, max - n)) > 0)
		n += r;
	close(fd);
	return n;
}

/* ---- 펌웨어가 돈 뒤의 대화: 16바이트 명령, 끝 두 바이트가 합(작은 쪽 먼저) ---- */
static int counter = 1;

/* 칩이 쉬고 있을 수 있어 0.1초마다 한 번은 깨우고 말을 건다 */
static void wake(void)
{
	static long long last;
	uint8_t t[16] = { 0xEE, [14] = 0xEE }, r[16];

	if (us() - last < 100000)
		return;
	last = us();
	touch_talk(t, r, 16, t_slow);
	usleep(2000);
}

static int cmd16(uint8_t *t, uint8_t *r)
{
	unsigned s = sum(t, 14);

	wake();
	t[14] = s; t[15] = s >> 8;
	touch_talk(t, r, 16, t_slow);
	return (r[14] | r[15] << 8) == (int)(sum(r, 14) & 0xFFFF) ? 0 : -1;
}

int touch_report(int id, uint8_t *out, int max)
{
	uint8_t t[16], r[16], a[700], b[700];
	int n = -1;

	for (int i = 0; i < 4 && n < 0; i++) {
		memset(t, 0, 16); t[0] = 0xE3; t[1] = id;
		cmd16(t, r);
		spin(50);
		if (cmd16(t, r) == 0 && r[0] == 0xE3 && !r[2])
			n = r[3] | r[4] << 8;
	}
	hex("  정보 답", r, 16);
	if (n < 0 || n > max || n > 600)
		return -1;
	for (int i = 0; i < 4; i++) {
		int total = n < 12 ? 16 : n + 5;
		unsigned s;

		memset(t, 0, 16); t[0] = n < 12 ? 0xE6 : 0xE7; t[1] = id; t[3] = n; t[4] = n >> 8;
		cmd16(t, r);
		spin(50);
		memset(a, 0, sizeof(a));
		memcpy(a, t, 5);
		a[2] = 1;
		s = sum(t, 5);
		a[total - 2] = s; a[total - 1] = s >> 8;
		touch_talk(a, b, total, t_slow);
		if ((b[total - 2] | b[total - 1] << 8) == (int)(sum(b, total - 2) & 0xFFFF)) {
			memcpy(out, b + 3, n);
			return n;
		}
	}
	return -1;
}

int touch_boot(const char *dir)
{
	static uint8_t fw[70000], prox[256], cal[1024];
	int n = load(dir, "n88-touch.fw", fw, sizeof(fw)), np = load(dir, "proxcal.bin", prox, sizeof(prox)),
	    nc = load(dir, "cal.bin", cal, sizeof(cal)), ok = 0;
	uint8_t t[16], r[16];
	uint32_t ver;

	LOG("펌웨어 %d, 근접 보정 %d, 화면 보정 %d 바이트\n", n, np, nc);
	if (n < 1000 || np <= 0 || nc <= 0 || touch_power(1))
		return -1;
	usleep(5000);
	for (int i = 0; i < 4 && !ok; i++) {	/* 처음에는 짧게 해 보고(iOS 도 1~2ms 다), 안 되면 넉넉히 기다리며 절반 속도로 한다 */
		if (i)
			touch_reset();
		else
			reset(2000, 2000);
		LOG("리셋 %d: ATN %d\n", i + 1, !touch_ready());
		for (int k = 0; k < 8 && touch_ready(); k++)
			ack(1);
		for (int k = 0; k < 2 && !ok; k++) {
			long long a = us();
			int e = touch_talk(fw, NULL, n, i ? t_fast * 2 : t_fast);

			LOG("펌웨어 보냄: %s, %lldms\n", e ? "다 못 보냄" : "됨", (us() - a) / 1000);
			ok = ack(300) == 0x4BC1;
		}
	}
	if (!ok)
		return -2;
	if (send_block(0x400180, prox, (np + 3) & ~3) || send_block(0x400200, cal, (nc + 3) & ~3))
		return -3;
	ver = rd_reg(0x10008FFC);
	LOG("칩 판 %08X\n", ver);
	if (ver >> 16 != 0x4E31)			/* 'N1' 이 아니면 아래 레지스터가 맞는지 모른다 */
		return -4;
	if (wr_reg(0x1000300C, 0x16E4, ~0u) ||		/* 주파수 고정 회로(FLL) 배수 */
	    wr_reg(0x1000305C, 0x20, ~0u) ||		/* 기준 클럭 나누기 */
	    wr_reg(0x10003058, 6, ~0u) ||
	    wr_reg(0x10003000, 3, ~0u))			/* 고정 보정 */
		return -4;
	t[0] = 0x1F; t[1] = 0x01;			/* 보정. 끝나기를 65ms 기다린다 */
	touch_talk(t, r, 2, t_slow);
	usleep(65000);
	LOG("보정:\n");
	ack(0);
	memcpy(t, (uint8_t[]){ 0x1D, 0x53, 0x18, 0, 0x10, 0, 0, 1, 0, 0 }, 10);	/* 실행 */
	be16(t + 10, sum(t + 2, 8));
	touch_talk(t, r, 12, t_slow);
	hex("실행 명령 때 답", r, 12);
	for (int i = 0; i < 400 && (!i || !touch_ready()); i++)	/* 칩이 부를 때까지. 길어야 40ms */
		usleep(100);
	for (int i = 0; i < 8; i++) {
		memset(t, 0, 16); t[0] = 0xE2;
		if (cmd16(t, r) == 0 && r[0] == 0xE2) {
			LOG("펌웨어가 돈다: 판 %d, 가장 긴 묶음 %d\n", r[2], r[3] | r[4] << 8);
			counter = 1;
			return 0;
		}
		hex("  판 묻기 답", r, 16);
		usleep(3000);
	}
	return -5;
}

int touch_read(Finger *f, int max)
{
	static uint8_t a[700], b[700];
	uint8_t t[16] = { 0xEB, counter }, r[16], *h = b + 5;
	int len, n = -1, total;
	unsigned s = 0xEB + counter + 1;

	if (cmd16(t, r) == 0 && (len = r[1] | r[2] << 8) && len + 5 <= (int)sizeof(a)) {
		total = len + 5;
		memset(a, 0, total);
		a[0] = 0xEB; a[1] = counter; a[2] = 1;
		a[total - 2] = s; a[total - 1] = s >> 8;
		touch_talk(a, b, total, t_slow);
		hex("  프레임", b, total);
		if ((b[0] == 0xEA || b[0] == 0xEB) && !(sum(b, 5) & 0xFF) &&
		    (b[total - 2] | b[total - 1] << 8) == (int)(sum(h, total - 7) & 0xFFFF) && (h[0] == 0x44 || h[0] == 0x43)) {
			n = total > 5 + 18 ? h[16] : 0;
			for (int i = 0; i < n && i < max; i++) {
				const uint8_t *p = h + h[2] + i * h[17];

				if (p + 8 > b + total) {
					n = i;
					break;
				}
				f[i] = (Finger){ p[0], p[1], (int16_t)(p[4] | p[5] << 8), (int16_t)(p[6] | p[7] << 8) };
			}
			n = n > max ? max : n;
		}
	} else {
		hex("  길이 답", r, 16);
	}
	counter = 3 - counter;
	return n;
}
