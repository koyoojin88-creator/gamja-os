/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * 와이파이 칩(브로드컴 BCM4325)을 켜서 번호를 읽는 시험 도구. 드라이버 없이 /dev/mem 으로 SDIO 컨트롤러를 직접 다룬다.
 *
 *   wl id     칩을 깨워 번호를 읽고, 쓴 것을 모두 되돌린다
 *
 * SDIO 컨트롤러는 0x80000000 이고 레지스터는 SD 협회의 표준(SDHCI 3.0) 그대로다. 클럭 스위치는 0x23 번(0xBF100104)이다.
 * 바로 옆 0x24·0x25 번(0xBF100108·10C)은 끄면 폰이 느려지니 건드리지 않는다.
 * 와이파이 칩은 통신 칩(전화·데이터)이 켜져 있을 때만 답한다. 전원선만 켜거나 리셋에 묶어 두면 답이 없다.
 * 감자 OS 는 통신 칩을 꺼 두니, 읽는 동안만 켰다가 다시 끈다.
 * 리셋은 GPIO 16.5 로 0 이면 칩을 붙잡고 1 이면 놓는다. 데이터 핀(11.2~11.7)은 부트로더가 맞춰 둔 그대로 쓴다.
 * 칩 정보에는 이 폰만의 무선 주소가 들 수 있어, 제조사·제품·판 이름 말고는 종류와 길이만 찍는다.
 */
#include "../os/touch.h"
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define GATE	0xBF100104
#define RESET	(0x16 * 8 + 5)	/* 와이파이 칩: 0 이면 리셋에 묶임 */
#define BB_RST	(0x14 * 8 + 7)	/* 통신 칩: 1 이면 리셋에 묶임 */
#define BB_KEY	(0x14 * 8 + 5)	/* 통신 칩의 켜기 단추 */

static volatile uint8_t *sd;
static volatile uint32_t *gpio, *gate;

#define R8(o)	(*(volatile uint8_t *)(sd + (o)))
#define R16(o)	(*(volatile uint16_t *)(sd + (o)))
#define R32(o)	(*(volatile uint32_t *)(sd + (o)))

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* 조건이 될 때까지 ms 동안만 기다린다 */
#define WAIT(ms, cond) ({ double end_ = now() + (ms); int ok_; while (!(ok_ = !!(cond)) && now() < end_) usleep(50); ok_ || (cond); })

static volatile void *map(int fd, uint32_t at)
{
	void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, at & ~4095u);

	return p == MAP_FAILED ? NULL : (volatile uint8_t *)p + (at & 4095);
}

/* 명령 하나. flags 는 SDHCI 명령 레지스터의 아래 여덟 비트. 0 이면 됨, 아니면 오류 비트 */
static int cmd(int idx, uint32_t arg, int flags, uint32_t *resp)
{
	uint16_t err;

	if (!WAIT(50, !(R32(0x24) & 1)))
		return -1;
	R32(0x30) = 0xFFFFFFFF;
	R32(0x08) = arg;
	R16(0x0E) = idx << 8 | flags;
	if (!WAIT(100, R16(0x30) & 0x8001))
		return -2;
	err = R16(0x32);
	if (resp)
		*resp = R32(0x10);
	if (err) {
		R8(0x2F) = 2;		/* 명령 줄만 다시 */
		WAIT(50, !(R8(0x2F) & 2));
	}
	return err;
}

#define R1	0x1A	/* 48비트, 검사합·번호 확인 */
#define R4	0x02	/* 48비트, 확인 없음 */

/* CMD52: 한 바이트 읽기·쓰기 */
static int rw(int write, int fn, uint32_t addr, uint8_t v)
{
	uint32_t r;
	int e = cmd(52, (uint32_t)write << 31 | fn << 28 | addr << 9 | (write ? v : 0), R1, &r);

	if (e || (r & 0xCB00)) {
		printf("  CMD52 %s fn%d %05x 실패: 오류 %x 답 %x\n", write ? "쓰기" : "읽기", fn, addr, e, r);
		return -1;
	}
	return r & 0xFF;
}

/* CMD53: 기능 1 에서 네 바이트를 한 번에 읽는다 */
static int read4(uint32_t addr, uint32_t *out)
{
	uint32_t r;
	int e;

	R16(0x04) = 4;
	R16(0x06) = 1;
	R16(0x0C) = 0x10;	/* 읽기, 한 묶음, CPU 가 나름 */
	e = cmd(53, 1u << 28 | 1u << 26 | addr << 9 | 4, R1 | 0x20, &r);
	if (e || (r & 0xCB00)) {
		printf("  CMD53 실패: 오류 %x 답 %x\n", e, r);
		return -1;
	}
	if (!WAIT(100, R16(0x30) & 0x8020) || R16(0x32)) {
		printf("  자료가 안 옴: 상태 %08x\n", R32(0x30));
		return -1;
	}
	*out = R32(0x20);
	WAIT(50, R16(0x30) & 2);
	return 0;
}

static void info(void)
{
	uint32_t p = 0;
	int i, j, t, n, v;

	for (i = 0; i < 3; i++) {
		if ((v = rw(0, 0, 9 + i, 0)) < 0)
			return;
		p |= (uint32_t)v << 8 * i;
	}
	printf("칩 정보 자리 %05x\n", p);
	for (i = 0; i < 64; i++) {
		uint8_t b[256];

		if ((t = rw(0, 0, p++, 0)) < 0 || t == 0xFF)
			return;
		if (!t)
			continue;
		if ((n = rw(0, 0, p++, 0)) < 0)
			return;
		if (t == 0x20 && n == 4) {
			for (j = 0; j < 4; j++)
				b[j] = rw(0, 0, p + j, 0);
			printf("  제조사 %04x 제품 %04x\n", b[0] | b[1] << 8, b[2] | b[3] << 8);
		} else if (t == 0x15) {
			for (j = 0; j < n; j++) {
				v = rw(0, 0, p + j, 0);
				b[j] = v >= 32 && v < 127 ? v : '|';
			}
			printf("  이름 %.*s\n", n > 2 ? n - 2 : 0, b + 2);
		} else {
			printf("  종류 %02x 길이 %d\n", t, n);
		}
		p += n;
	}
}

/* 칩 안 버스(0x18000000)의 첫 레지스터가 칩 번호다 */
static int chip(void)
{
	uint32_t id = 0, id2 = 0;
	int i, v;

	if ((v = rw(0, 0, 2, 0)) < 0 || rw(1, 0, 2, v | 2) < 0)
		return 1;
	if (!WAIT(500, rw(0, 0, 3, 0) & 2)) {
		printf("기능 1 이 준비되지 않음\n");
		return 1;
	}
	rw(1, 0, 0x110, 64);		/* 기능 1 의 묶음 크기 */
	rw(1, 0, 0x111, 0);
	rw(1, 1, 0x1000E, 0x28);	/* 기본 클럭 달라고 하기 */
	i = WAIT(100, rw(0, 1, 0x1000E, 0) & 0x40);
	printf("칩 클럭 %02x%s\n", rw(0, 1, 0x1000E, 0), i ? "" : " (준비되지 않음)");
	if (!i)
		return 1;
	rw(1, 1, 0x1000E, 0x21);	/* 기본 클럭을 붙잡아 둔다 */
	usleep(1000);
	rw(1, 1, 0x1000F, 0);		/* 칩 안의 끌어올림 저항 끄기 */
	printf("붙잡은 뒤 %02x\n", rw(0, 1, 0x1000E, 0));
	rw(1, 1, 0x1000A, 0);
	rw(1, 1, 0x1000B, 0);
	rw(1, 1, 0x1000C, 0x18);
	printf("창 %02x %02x %02x\n", rw(0, 1, 0x1000A, 0), rw(0, 1, 0x1000B, 0), rw(0, 1, 0x1000C, 0));
	if (!read4(0x8000, &id))
		printf("한 번에 네 바이트 %08x\n", id);
	for (i = 0; i < 4; i++) {
		if ((v = rw(0, 1, i, 0)) < 0)
			break;
		id2 |= (uint32_t)v << 8 * i;
	}
	printf("한 바이트씩 %d개 %08x\n", i, id2);
	if (!id || id != id2) {
		printf("두 방법의 값이 다름\n");
		return 1;
	}
	printf("칩 번호 %04x 판 %x 꾸러미 %x\n", id & 0xFFFF, id >> 16 & 15, id >> 20 & 15);
	return 0;
}

static int talk(void)
{
	uint32_t r = 0, rca;
	int e, i;

	R8(0x2F) = 1;
	if (!WAIT(100, !(R8(0x2F) & 1))) {
		printf("컨트롤러 리셋이 안 끝남\n");
		return 1;
	}
	printf("컨트롤러 판 %04x 능력 %08x 상태 %08x\n", R16(0xFE), R32(0x40), R32(0x24));
	R32(0x38) = 0;			/* CPU 로 인터럽트는 내지 않는다 */
	R32(0x34) = 0x00FF0033;		/* 상태 칸에는 보이게 */
	R8(0x29) = 0x0F;		/* 3.3V, 켬 */
	R8(0x28) = 0;			/* 한 줄, 보통 속도 */
	R8(0x2E) = 0x0E;
	R16(0x2C) = 1 << 8 | 1;		/* 48MHz / 2. iOS 도 처음부터 25MHz 로 부른다 */
	if (!WAIT(100, R16(0x2C) & 2)) {
		printf("클럭이 안정되지 않음 %04x\n", R16(0x2C));
		return 1;
	}
	R16(0x2C) |= 4;
	/* iOS 순서: 클럭을 내보내면서 리셋을 붙잡았다 놓는다 */
	for (i = 0; i < 20; i++) {	/* 통신 칩이 깨어나는 동안은 답이 없다 */
		gpio[RESET] = 0x212;
		usleep(12000);
		gpio[RESET] = 0x213;
		usleep(150000);
		if (!(e = cmd(5, 0, R4, &r)))
			break;
	}
	printf("CMD5 %d번째: 오류 %x 답 %08x\n", i + 1, e, r);
	if (e)
		return 1;
	for (i = 0; i < 100 && !(r >> 31); i++) {
		if ((e = cmd(5, 0x300000 & r ? 0x300000 : r & 0xFFFF00, R4, &r)))
			break;
		usleep(10000);
	}
	printf("CMD5 %d번 더: 오류 %x 답 %08x, 준비 %d, 기능 %d개, 메모리 %d\n", i, e, r, r >> 31, r >> 28 & 7, r >> 27 & 1);
	if (e || !(r >> 31))
		return 1;
	e = cmd(3, 0, R1, &rca);
	if (e) {
		printf("CMD3 오류 %x\n", e);
		return 1;
	}
	e = cmd(7, rca & 0xFFFF0000, R1, &r);
	if (e) {
		printf("CMD7 오류 %x\n", e);
		return 1;
	}
	printf("SDIO 판 %02x 능력 %02x\n", rw(0, 0, 0, 0), rw(0, 0, 8, 0));
	info();
	return chip();
}

int main(int argc, char **argv)
{
	uint32_t pin0, gate0, bb0;
	int fd = open("/dev/mem", O_RDWR | O_SYNC), bad, rail;

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc != 2 || strcmp(argv[1], "id")) {
		fprintf(stderr, "쓰는 법: wl id\n");
		return 2;
	}
	if (fd < 0 || !(sd = map(fd, 0x80000000)) || !(gpio = map(fd, 0x83000000)) || !(gate = map(fd, GATE))) {
		perror("/dev/mem");
		return 1;
	}
	if (touch_map()) {
		printf("전원 칩 자리를 못 잡음\n");
		return 1;
	}
	rail = touch_pmu(0x52);
	if (rail != 0x09 && rail != 0x0B) {
		printf("전원 칩 0x52 가 모르는 값(%02x)이라 멈춤\n", rail);
		return 1;
	}
	bb0 = gpio[BB_RST];
	if ((bb0 & ~1u) != 0x212 || gpio[BB_KEY] != 0x212) {
		printf("통신 칩 핀이 모르는 값(%x %x)이라 멈춤\n", bb0, gpio[BB_KEY]);
		return 1;
	}
	if (rail == 0x0B) {		/* iBSS 와 iOS 가 켜는 순서: 전원선, 단추 누름, 리셋 풀기, 단추 놓기 */
		touch_pmu_wr(0x52, 0x09);
		usleep(100000);
		gpio[BB_KEY] = 0x213;
		usleep(100000);
		gpio[BB_RST] = 0x212;
		usleep(500000);
		gpio[BB_KEY] = 0x212;
	}
	printf("전원선 %02x -> %02x, 통신 칩 리셋 %x -> %x\n", rail, touch_pmu(0x52), bb0, gpio[BB_RST]);
	gate0 = *gate;
	pin0 = gpio[RESET];
	printf("처음 값: 클럭 %x 리셋 핀 %x\n", gate0, pin0);
	*gate = gate0 | 0xF;
	usleep(1000);
	bad = talk();

	R16(0x2C) = 0;
	R8(0x29) = 0;
	gpio[RESET] = 0x212;
	usleep(1000);
	gpio[RESET] = pin0;
	*gate = gate0;
	gpio[BB_RST] = bb0;
	if (rail == 0x0B)
		touch_pmu_wr(0x52, 0x0B);
	printf("되돌림: 클럭 %x 리셋 핀 %x 통신 칩 리셋 %x 전원선 %02x\n", *gate, gpio[RESET], gpio[BB_RST], touch_pmu(0x52));
	return bad;
}
