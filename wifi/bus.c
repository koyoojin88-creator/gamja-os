/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * 와이파이 칩까지 가는 길. 드라이버 없이 /dev/mem 으로 SDIO 컨트롤러를 직접 다루고, 인터럽트만 /dev/uio0 으로 받는다.
 *
 * SDIO 컨트롤러는 0x80000000 이고 레지스터는 SD 협회의 표준(SDHCI 3.0) 그대로다. 클럭 스위치는 0x23 번(0xBF100104)이다.
 * 바로 옆 0x24·0x25 번(0xBF100108·10C)은 끄면 폰이 느려지니 건드리지 않는다.
 * 와이파이 칩은 통신 칩(전화·데이터)이 켜져 있을 때만 답한다. 전원선만 켜거나 리셋에 묶어 두면 답이 없다.
 * 감자 OS 는 통신 칩을 꺼 두니, 읽는 동안만 켰다가 다시 끈다.
 * 리셋은 GPIO 16.5 로 0 이면 칩을 붙잡고 1 이면 놓는다. 데이터 핀(11.2~11.7)은 부트로더가 맞춰 둔 그대로 쓴다.
 */
#include "bus.h"
#include "../os/touch.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>

#define NO_ANSWER 3
#define GATE	0xBF100104
#define RESET	(0x16 * 8 + 5)	/* 와이파이 칩: 0 이면 리셋에 묶임 */
#define BB_RST	(0x14 * 8 + 7)	/* 통신 칩: 1 이면 리셋에 묶임 */
#define BB_KEY	(0x14 * 8 + 5)	/* 통신 칩의 켜기 단추 */

static int mine;	/* 핀과 전원 칩이 아는 값인 것을 보고 켜기 시작했다. 그 전에는 끄기도 하지 않는다 */
static int extra;	/* 1 이면 다음 읽기에서 낱말 하나를 먼저 버린다 */
static volatile uint8_t *sd;
static volatile uint32_t *gpio, *gate;
static int uio = -1;	/* /dev/uio0. 없거나 WL_POLL 을 주면 -1 */

#define R8(o)	(*(volatile uint8_t *)(sd + (o)))
#define R16(o)	(*(volatile uint16_t *)(sd + (o)))
#define R32(o)	(*(volatile uint32_t *)(sd + (o)))

double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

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
int rw(int write, int fn, uint32_t addr, uint8_t v)
{
	uint32_t r;
	int e = cmd(52, (uint32_t)write << 31 | fn << 28 | addr << 9 | (write ? v : 0), R1, &r);

	if (e || (r & 0xCB00)) {
		printf("  CMD52 %s fn%d %05x 실패: 오류 %x 답 %x\n", write ? "쓰기" : "읽기", fn, addr, e, r);
		return -1;
	}
	return r & 0xFF;
}

/* 끊긴 전송은 컨트롤러에 '읽는 중'으로 남는다. 클럭이 도는 동안 두 줄을 다시 시작해 푼다. 받는 칸에 남은 낱말은 이것으로 안 비워진다 */
static void unstick(void)
{
	R8(0x2F) = 6;
	if (!WAIT(50, !(R8(0x2F) & 6)) || (R32(0x24) & 0x303))
		printf("  컨트롤러가 안 풀림: 상태 %08x\n", R32(0x24));
}

/*
 * CMD53: 자료를 주고받는다. 네 바이트씩 읽고 쓴다는 표시로 0x8000 을 더한다. 64 의 배수면 묶음으로, 그보다 작으면 바이트로 센다.
 * 기능 1 은 칩 안 버스의 창(32KB)이라 자리가 하나씩 늘고, 기능 2 는 펌웨어와 글을 주고받는 통로라 자리가 그대로다.
 */
int xfer(int write, int fn, uint32_t addr, uint32_t *buf, int len)
{
	int blocks = len >= 64 ? len / 64 : 0, unit = blocks ? 64 : len, i, e;
	uint32_t r, arg = (uint32_t)fn << 28 | (fn == 1 ? 1u << 26 : 0) | ((addr & 0x7FFF) | 0x8000) << 9;

	R16(0x04) = unit;
	R16(0x06) = blocks ? blocks : 1;
	R16(0x0C) = (write ? 0 : 0x10) | (blocks > 1 ? 0x22 : 0);	/* CPU 가 나름 */
	e = cmd(53, arg | (uint32_t)!!write << 31 | (blocks ? 1u << 27 | blocks : (uint32_t)len), R1 | 0x20, &r);
	if (e || (r & 0xCB00)) {
		printf("  CMD53 %s %08x 실패: 오류 %x 답 %x\n", write ? "쓰기" : "읽기", addr, e, r);
		unstick();
		return -1;
	}
	for (e = 0; e < len; e += unit) {
		if (!WAIT(100, R16(0x30) & (write ? 0x8010 : 0x8020)) || R16(0x32))
			goto bad;
		R16(0x30) = write ? 0x10 : 0x20;
		if (extra) {
			extra = 0;
			r = R32(0x20);
			say("  자료가 온 때 뺀 낱말 %08x\n", r);
		}
		for (i = 0; i < unit; i += 4) {
			if (write)
				R32(0x20) = *buf++;
			else
				*buf++ = R32(0x20);
		}
	}
	if (WAIT(100, R16(0x30) & 0x8002) && !R16(0x32))
		return 0;
bad:
	printf("  자료 %s %08x 가 %d/%d 에서 멈춤: 상태 %08x\n", write ? "쓰기" : "읽기", addr, e, len, R32(0x30));
	unstick();
	return -1;
}

/* 무선 칩으로 가는 핀. 통신 칩이 꺼진 채 이 핀들을 붙잡고 있으면 다시 켜도 시작하지 않을 때가 있다(2026-12-26 낮에 스물네 번 잇달아).
 * iOS 처럼 켜는 동안 입력으로 풀어 두면 켜졌다. 와이파이 리셋(16.5)은 bus_off 가 이미 풀어 둔다 */
static const struct { int no; uint32_t held, loose; } air[] = {
	{ 0x11 * 8 + 2, 0x630, 0x610 },		/* SDIO 클럭 */
	{ 0x08 * 8 + 6, 0x230, 0x210 },		/* 시리얼 3번 보내기 */
	{ 0x15 * 8 + 6, 0x213, 0x210 },		/* 블루투스 리셋 */
};
#define AIR	(int)(sizeof(air) / sizeof(*air))

/* 전원선, 단추 누름, 리셋 풀기, 단추 놓기 */
static void modem_on(void)
{
	int i;

	for (i = 0; i < AIR; i++)
		gpio[air[i].no] = air[i].loose;
	usleep(110000);
	touch_pmu_wr(0x52, 0x09);
	usleep(100000);
	gpio[BB_KEY] = 0x213;
	usleep(100000);
	gpio[BB_RST] = 0x212;
	usleep(500000);
	gpio[BB_KEY] = 0x212;
	usleep(10000);
	for (i = 0; i < AIR; i++)
		gpio[air[i].no] = air[i].held;
}

static int call_card(void)
{
	uint32_t r = 0, rca;
	int e, i;

	extra = 0;
	R8(0x2F) = 1;
	if (!WAIT(100, !(R8(0x2F) & 1))) {
		printf("컨트롤러 리셋이 안 끝남\n");
		return 1;
	}
	say("컨트롤러 판 %04x 능력 %08x 상태 %08x\n", R16(0xFE), R32(0x40), R32(0x24));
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
	unstick();
	/* iOS 순서: 클럭을 내보내면서 리셋을 붙잡았다 놓는다 */
	for (i = 0; i < 20; i++) {	/* 통신 칩이 깨어나는 동안은 답이 없다 */
		gpio[RESET] = 0x212;
		usleep(12000);
		gpio[RESET] = 0x213;
		usleep(150000);
		if (!(e = cmd(5, 0, R4, &r)))
			break;
	}
	say("CMD5 %d번째: 오류 %x 답 %08x\n", i + 1, e, r);
	if (e)
		return NO_ANSWER;
	for (i = 0; i < 100 && !(r >> 31); i++) {
		if ((e = cmd(5, 0x300000 & r ? 0x300000 : r & 0xFFFF00, R4, &r)))
			break;
		usleep(10000);
	}
	say("CMD5 %d번 더: 오류 %x 답 %08x, 준비 %d, 기능 %d개, 메모리 %d\n", i, e, r, r >> 31, r >> 28 & 7, r >> 27 & 1);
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
	return 0;
}

int bus_init(void)
{
	int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);

	if (fd < 0 || !(sd = map(fd, 0x80000000)) || !(gpio = map(fd, 0x83000000)) || !(gate = map(fd, GATE))) {
		perror("/dev/mem");
		return -1;
	}
	if (touch_map()) {
		printf("전원 칩 자리를 못 잡음\n");
		return -1;
	}
	if (!getenv("WL_POLL"))
		uio = open("/dev/uio0", O_RDWR | O_CLOEXEC);
	return 0;
}

int bus_on(void)
{
	int rail = touch_pmu(0x52), bad;

	if (rail != 0x09 && rail != 0x0B) {
		printf("전원 칩 0x52 가 모르는 값(%02x)이라 멈춤\n", rail);
		return -1;
	}
	if ((gpio[BB_RST] & ~1u) != 0x212 || (gpio[BB_KEY] & ~1u) != 0x212) {
		printf("통신 칩 핀이 모르는 값(%x %x)이라 멈춤\n", gpio[BB_RST], gpio[BB_KEY]);
		return -1;
	}
	for (int i = 0; i < AIR; i++) {
		uint32_t v = gpio[air[i].no];

		if (v != air[i].held && v != air[i].loose) {	/* 풀어 둔 채 죽었을 수 있으니 풀린 값도 받는다 */
			printf("무선 칩 핀 %x.%d 이 모르는 값(%x)이라 멈춤\n", air[i].no / 8, air[i].no % 8, v);
			return -1;
		}
	}
	mine = 1;
	if (rail == 0x09 || *gate & 0xF)	/* 앞의 프로그램이 켜 둔 채 죽었다. 처음부터 한다 */
		bus_off();
	modem_on();
	say("전원선 %02x -> %02x, 통신 칩 리셋 %x\n", rail, touch_pmu(0x52), gpio[BB_RST]);
	*gate |= 0xF;
	usleep(1000);
	bad = call_card();
	if (bad == NO_ANSWER) {
		say("답이 없어 통신 칩을 껐다 다시 켠다\n");
		touch_modem_off();
		usleep(1000000);
		modem_on();
		bad = call_card();
	}
	if (bad == NO_ANSWER)
		printf("와이파이 칩이 답하지 않음\n");
	return bad ? -1 : 0;
}

void bus_off(void)
{
	if (!mine)
		return;
	if (*gate & 0xF) {	/* 클럭이 꺼진 채 컨트롤러를 건드리지 않는다 */
		R32(0x38) = 0;
		R16(0x2C) = 0;
		R8(0x29) = 0;
	}
	gpio[RESET] = 0x212;
	usleep(1000);
	gpio[RESET] = 0x1E;	/* 부트로더가 둔 꼴: 입력, 아래로 끌림 */
	*gate &= ~0xFu;
	if (touch_modem_off())
		printf("통신 칩을 끄지 못했다\n");
	say("끔: 클럭 %x 리셋 핀 %x 통신 칩 리셋 %x 전원선 %02x\n", *gate, gpio[RESET], gpio[BB_RST], touch_pmu(0x52));
}

void bus_drop(int later)
{
	uint32_t v;

	if (later) {
		extra = 1;
		return;
	}
	v = R32(0x20);		/* 쉬는 때에 뺀다 */
	say("  쉬는 때 뺀 낱말 %08x\n", v);
}

int bus_fd(void)
{
	return uio;
}

/* 컨트롤러는 한 번 선 표시를 붙잡아 둔다. 켜기 비트를 내렸다 올려야 지워진다. 칩이 아직 부르고 있으면 곧 다시 선다 */
void bus_arm(void)
{
	uint32_t one = 1;

	R32(0x34) = 0x00FF0033;
	R32(0x34) = 0x00FF0133;
	R32(0x38) = 0x100;
	if (write(uio, &one, 4) != 4)
		perror("/dev/uio0");
}

void bus_take(void)
{
	uint32_t n;

	if (read(uio, &n, 4) != 4)
		perror("/dev/uio0");
}
