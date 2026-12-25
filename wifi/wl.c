/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * 와이파이 칩(브로드컴 BCM4325)을 켜서 다루는 시험 도구. 드라이버 없이 /dev/mem 으로 SDIO 컨트롤러를 직접 다룬다.
 *
 *   wl id     칩을 깨워 번호를 읽고, 쓴 것을 모두 되돌린다
 *   wl ram    칩 안의 램 전체에 무늬를 쓰고 되읽어 견준다. 칩의 CPU 는 세워 둔 채이고 펌웨어는 넣지 않는다
 *   wl fw 펌웨어 설정   둘(fetch_ios.sh 가 만든 fw.bin 과 nvram.bin)을 칩의 램에 넣고 CPU 를 풀어 돌기 시작하는지 본다.
 *             끝나면 칩을 다시 리셋에 묶으니 펌웨어는 사라진다. 전파를 내는 명령은 보내지 않는다
 *   wl ask 펌웨어 설정   fw 에 이어 펌웨어에 판·칩 정보·무선 주소를 묻는다. 주소는 설정의 것과 같은지만 찍는다.
 *             이어서 같은 물음을 500번 되풀이하고 3초를 가만히 기다려, 칩의 부름(인터럽트)을 놓치거나 헛울리는지 센다
 *   wl scan 펌웨어 설정  무선을 켜고 주변 공유기를 찾는다. 공유기가 스스로 알리는 신호를 듣기만 하고 묻는 신호는 보내지 않는다.
 *             이웃의 것도 들어 있으니 이름과 주소는 찍지 않고 채널별 개수와 세기만 찍는다
 *   wl country 펌웨어 설정  나라를 한국으로 바꾸고 되읽는다. 무선은 켜지 않는다
 *   wl join 펌웨어 설정 열쇠  공유기에 붙어 열쇠까지 맞춘 뒤 바로 끊는다. 신호를 보낸다. 자료는 보내지 않는다.
 *             열쇠는 key.py 가 만든다. 공유기의 이름과 주소는 찍지 않는다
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
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#define NO_ANSWER 3
#define GATE	0xBF100104
#define RESET	(0x16 * 8 + 5)	/* 와이파이 칩: 0 이면 리셋에 묶임 */
#define BB_RST	(0x14 * 8 + 7)	/* 통신 칩: 1 이면 리셋에 묶임 */
#define BB_KEY	(0x14 * 8 + 5)	/* 통신 칩의 켜기 단추 */

/* 칩 안 버스. 부품마다 4KB 씩이고 끝에 부품을 켜고 끄는 칸이 있다(리눅스 ssb_regs.h 의 이름) */
#define BUS	0x18000000u
#define SDIOD	(BUS + 0x2000)
#define ARM	(BUS + 0x3000)
#define SOCRAM	(BUS + 0x4000)
#define TMSLOW	0xF98		/* 1 리셋, 0x10000 클럭, 0x20000 클럭을 늘 켬 */
#define TMSHIGH	0xF9C
#define IMSTATE	0xF90
#define IDHIGH	0xFFC
#define RAMSIZE	0x60000u

enum { ID, RAM, FW, ASK, SCAN, COUNTRY, JOIN };
static uint32_t fw[RAMSIZE / 4], nv[1024];	/* 펌웨어와 설정. 64 의 배수로 채워 둔다 */
static int fw_len, nv_len;

static int extra;	/* 1 이면 다음 읽기에서 낱말 하나를 먼저 버린다 */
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
static int xfer(int write, int fn, uint32_t addr, uint32_t *buf, int len)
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
			printf("  자료가 온 때 뺀 낱말 %08x\n", R32(0x20));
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

/* 기능 1 의 창으로 주고받는다. addr 은 칩 안 버스의 주소이고 창은 미리 맞춰 둔다 */
static int move(int write, uint32_t addr, uint32_t *buf, int len)
{
	return xfer(write, 1, addr, buf, len);
}

/* 창을 addr 이 든 32KB 로 옮긴다. 같은 창이면 그대로 둔다 */
static int window(uint32_t addr)
{
	static uint32_t now_at = 1;

	addr &= ~0x7FFFu;
	if (addr == now_at)
		return 0;
	if (rw(1, 1, 0x1000A, addr >> 8 & 0x80) < 0 || rw(1, 1, 0x1000B, addr >> 16) < 0 || rw(1, 1, 0x1000C, addr >> 24) < 0)
		return -1;
	now_at = addr;
	return 0;
}

static int rd(uint32_t addr, uint32_t *v)
{
	return window(addr) || move(0, addr, v, 4);
}

static int wr(uint32_t addr, uint32_t v)
{
	return window(addr) || move(1, addr, &v, 4);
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
	if (window(BUS))
		return 1;
	printf("창 %02x %02x %02x\n", rw(0, 1, 0x1000A, 0), rw(0, 1, 0x1000B, 0), rw(0, 1, 0x1000C, 0));
	for (i = 0; i < 4; i++) {
		if ((v = rw(0, 1, i, 0)) < 0)
			return 1;
		id2 |= (uint32_t)v << 8 * i;
	}
	printf("한 바이트씩 %08x\n", id2);
	/*
	 * 실패한 읽기가 받는 칸에 낱말을 남기면 그 뒤가 모두 밀린다(리셋해도, 도구를 다시 돌려도 남는다).
	 * 다른 칸을 네 번 읽은 다음의 칩 번호가 맞으면 밀리지 않은 것이다. 아니면 한 낱말씩 빼며 다시 본다.
	 */
	for (i = 0; ; i++) {
		if (rd(BUS + IDHIGH, &id) || rd(BUS + IDHIGH, &id) || rd(BUS + IDHIGH, &id) || rd(BUS + IDHIGH, &id) || rd(BUS, &id))
			return 1;
		printf("한 번에 네 바이트 %08x\n", id);
		if (id && id == id2)
			break;
		if (i == 6) {
			printf("두 방법의 값이 다름\n");
			return 1;
		}
		if (i & 1) {		/* 자료가 온 때에 하나 더 뺀다 */
			extra = 1;
			if (rd(BUS, &id))
				return 1;
		} else {		/* 쉬는 때에 뺀다 */
			printf("  쉬는 때 뺀 낱말 %08x\n", R32(0x20));
		}
	}
	printf("칩 번호 %04x 판 %x 꾸러미 %x\n", id & 0xFFFF, id >> 16 & 15, id >> 20 & 15);
	return 0;
}

/* 부품을 리셋했다가 켠다. iOS 와 같은 순서이고, 쓴 것이 닿도록 쓸 때마다 되읽는다 */
static int core_on(uint32_t core)
{
	uint32_t v;

	if (wr(core + TMSLOW, 0x30001) || rd(core + TMSLOW, &v) || wr(core + TMSHIGH, 0) || wr(core + IMSTATE, 0) ||
	    wr(core + TMSLOW, 0x30000) || rd(core + TMSLOW, &v) || wr(core + TMSLOW, 0x10000) || rd(core + TMSLOW, &v))
		return 1;
	if (v != 0x10000)
		printf("부품 %08x 상태가 %08x\n", core, v);
	return v != 0x10000;
}

/* 부품이 아는 자리에 있고, CPU 가 서 있고, 램 크기가 맞는지 본 뒤 램을 켠다. 하나라도 다르면 아무것도 쓰지 않는다 */
static int ready(void)
{
	static const struct { uint32_t at; int id; const char *name; } want[] = {
		{ SDIOD, 0x80D, "SDIO" }, { ARM, 0x825, "CPU" }, { SOCRAM, 0x80E, "램" },
	};
	uint32_t v, at;
	int i;

	for (at = BUS; at <= SOCRAM; at += 0x1000) {	/* 다섯뿐이다. 그 뒤를 읽으면 자료가 깨져 온다 */
		if (rd(at + IDHIGH, &v))
			return 1;
		printf("부품 %08x: %08x 번호 %03x 판 %x\n", at, v, v >> 4 & 0x8FF, (v >> 8 & 0x70) | (v & 15));
	}
	for (i = 0; i < 3; i++) {
		if (rd(want[i].at + IDHIGH, &v))
			return 1;
		if ((v >> 4 & 0x8FF) != (uint32_t)want[i].id) {
			printf("%s 부품이 %08x 에 없어 멈춤\n", want[i].name, want[i].at);
			return 1;
		}
	}
	if (rd(ARM + TMSLOW, &v))
		return 1;
	printf("칩의 CPU 상태 %08x\n", v);
	if (!(v & 1)) {
		printf("칩의 CPU 가 리셋에 묶여 있지 않아 멈춤\n");
		return 1;
	}
	if (core_on(SOCRAM) || rd(SOCRAM, &v))
		return 1;
	at = (v >> 4 & 15) << ((v & 15) + 14);
	printf("램 정보 %08x: %u바이트\n", v, at);
	if (at != RAMSIZE) {
		printf("램 크기가 384KB 가 아니라 멈춤\n");
		return 1;
	}
	return 0;
}

static int ram(void)
{
	static uint32_t buf[4096], got[4096];
	const uint32_t size = RAMSIZE;
	uint32_t v, at;
	int i, pass, bad = 0;
	double t;

	if (ready())
		return 1;
	for (pass = 0; pass < 2; pass++) {	/* 자리마다 다른 값, 둘째 바퀴는 뒤집어서 */
#define PAT(a)	(((a) * 0x9E3779B1u ^ (a) >> 7) ^ (pass ? ~0u : 0))
		t = now();
		for (at = 0; at < size; at += sizeof(buf)) {
			for (i = 0; i < 4096; i++)
				buf[i] = PAT(at + i * 4);
			if (window(at) || move(1, at, buf, sizeof(buf)))
				return 1;
		}
		printf("쓰기 %.0fms", now() - t);
		t = now();
		for (at = 0; at < size; at += sizeof(buf)) {
			if (window(at) || move(0, at, got, sizeof(got)))
				return 1;
			for (i = 0; i < 4096; i++)
				if (got[i] != PAT(at + i * 4) && bad++ < 8)
					printf("\n  %05x: 쓴 값 %08x 읽은 값 %08x", at + i * 4, PAT(at + i * 4), got[i]);
		}
		printf(", 읽기 %.0fms, 다른 낱말 %d\n", now() - t, bad);
	}
	if (rd(ARM + TMSLOW, &v))
		return 1;
	printf("끝난 뒤 칩의 CPU 상태 %08x\n", v);
	return bad || !(v & 1);
}

/* 램의 at 부터 쓰고 되읽어 견준다. len 은 64 의 배수 */
static int put(uint32_t at, uint32_t *src, int len, const char *name)
{
	static uint32_t got[4096];
	int n, i, k, bad = 0;

	for (i = 0; i < len; i += n) {
		n = 0x4000 - ((at + i) & 0x3FFF);
		n = n < len - i ? n : len - i;
		if (window(at + i) || move(1, at + i, src + i / 4, n))
			return 1;
	}
	for (i = 0; i < len; i += n) {
		n = 0x4000 - ((at + i) & 0x3FFF);
		n = n < len - i ? n : len - i;
		if (window(at + i) || move(0, at + i, got, n))
			return 1;
		for (k = 0; k < n / 4; k++)
			bad += got[k] != src[i / 4 + k];
	}
	printf("%s: %05x 부터 %d바이트, 되읽어 다른 낱말 %d\n", name, at, len, bad);
	return bad;
}

/* 램의 글을 읽는다. addr 은 4 의 배수가 아니어도 된다 */
static int text(uint32_t addr, char *out, int len)
{
	uint32_t v = 0;
	int i;

	for (i = 0; i < len; i++, addr++) {
		if ((!i || !(addr & 3)) && rd(addr & ~3u, &v))
			return -1;
		out[i] = v >> (addr & 3) * 8;
	}
	return 0;
}

/*
 * 펌웨어는 켜지면 램 맨 끝의 낱말(설정 글의 길이를 적어 둔 자리)을 자기 정보 묶음의 주소로 바꾼다.
 * 묶음과 기록의 꼴은 리눅스 brcmfmac 의 sdpcm_shared 와 rte_console 에서 가져왔다.
 */
static void shared(uint32_t token)
{
	static char log[8192];
	uint32_t at, w[7], c[5];
	int i, n;

	if (rd(RAMSIZE - 4, &at))
		return;
	printf("램 맨 끝 %08x%s\n", at, at == token ? " (넣은 그대로)" : "");
	if (at == token || !at || at & 3 || at > RAMSIZE - sizeof(w))
		return;
	for (i = 0; i < 7; i++)
		if (rd(at + i * 4, &w[i]))
			return;
	printf("펌웨어 정보: 표시 %08x(판 %d%s%s) 기록 자리 %08x\n", w[0], w[0] & 0xFF,
	       w[0] & 0x200 ? ", 단언 실패" : "", w[0] & 0x400 ? ", 예외로 멈춤" : "", w[5]);
	if (!w[5] || w[5] & 3 || w[5] > RAMSIZE - sizeof(c))
		return;
	for (i = 0; i < 5; i++)
		if (rd(w[5] + i * 4, &c[i]))
			return;
	printf("기록: 자리 %08x 크기 %u 쓴 곳 %u\n", c[2], c[3], c[4]);
	n = c[4] < c[3] ? c[4] : c[3];
	if (n > (int)sizeof(log) - 1)
		n = sizeof(log) - 1;
	if (c[2] >= RAMSIZE || c[3] > RAMSIZE - c[2] || text(c[2], log, n))
		return;
	for (i = 0; i < n; i++)
		putchar(log[i] == '\n' || (log[i] >= 32 && log[i] < 127) ? log[i] : ' ');
	printf("\n--- 기록 끝\n");
}

/*
 * 펌웨어와 주고받는 글. 꼴은 docs/hardware.md '펌웨어에 묻는 법'.
 * 글 하나는 머리 12바이트(길이, 길이를 뒤집은 값, 차례, 통로, 0, 머리 길이, 0 넷)와 내용이다. 통로 0 이 명령이다.
 */
static uint32_t pkt[1024];
static int waiting;	/* 펌웨어가 보낼 글이 있다고 알렸다 */

/* 글 하나를 받는다. 길이를 돌려주고, ms 안에 안 오면 0, 오류면 -1 */
static int uio = -1;	/* /dev/uio0. 없거나 WL_POLL 을 주면(-1) 0.5ms 마다 들여다본다 */
static struct { int irq, look, missed, idle; } seen;

/*
 * 칩이 할 말이 생기면 자료 줄 1번(DAT1)으로 알린다. 칩 쪽(CCCR 4: 전체·기능 1·기능 2)을 켜고 컨트롤러의 카드 인터럽트를 연다.
 * 순서는 iOS 의 enableInterrupts 와 같다. 커널은 한 번 울리면 막아 두고, 여기서 1 을 쓰면 다시 연다. 할 말이 남아 있으면 바로 또 울린다.
 */
static int irq_on(void)
{
	if (uio < 0)
		return 0;
	if (rw(1, 0, 4, 7) < 0 || rw(0, 0, 4, 0) != 7) {
		printf("칩의 인터럽트가 안 켜짐\n");
		return 1;
	}
	R32(0x34) = 0x00FF0133;
	R32(0x38) = 0x100;
	return 0;
}

/* 칩이 부를 때까지 ms 동안 잔다. 불렀으면 1 */
static int irq_wait(double ms)
{
	struct pollfd p = { uio, POLLIN, 0 };
	uint32_t n = 1;

	if (uio < 0) {
		usleep(500);
		return 1;
	}
	/* 컨트롤러는 한 번 선 표시를 붙잡아 둔다. 켜기 비트를 내렸다 올려야 지워진다. 칩이 아직 부르고 있으면 곧 다시 선다 */
	R32(0x34) = 0x00FF0033;
	R32(0x34) = 0x00FF0133;
	if (write(uio, &n, 4) != 4 || poll(&p, 1, (int)ms + 1) != 1 || read(uio, &n, 4) != 4)
		return 0;
	seen.irq++;
	return 1;
}

static int get(int ms)
{
	double end = now() + ms;
	uint8_t *h = (uint8_t *)pkt;
	uint32_t v, mail;
	int len, called = 1;

	for (;;) {
		if (!waiting)		/* 먼저 들여다보지 않는다. 부를 때까지 자고, 끝내 안 부르면 한 번만 본다 */
			called = irq_wait(end > now() ? end - now() : 0);
		if (rd(SDIOD + 0x20, &v) || (v && wr(SDIOD + 0x20, v)))
			return -1;
		seen.look++;
		if (uio >= 0 && called && seen.irq && !(v & 0xE0) && !waiting && seen.idle++ < 3)
			printf("  헛울림: 칩의 대기 칸 %02x, 이유 %08x, 컨트롤러 %08x, 줄 %x\n", rw(0, 0, 5, 0), v, R32(0x30), R32(0x24) >> 20 & 15);
		seen.missed += !called && (v & 0xE0);	/* 안 불렀는데 할 말이 있었다 */
		if (v & 0x80) {
			if (rd(SDIOD + 0x4C, &mail) || wr(SDIOD + 0x40, 2))	/* 읽었다고 알린다 */
				return -1;
			printf("  쪽지 %08x\n", mail);
		}
		if (v & 0x40)
			waiting = 1;
		if (!waiting) {
			if (now() >= end)
				return 0;
			continue;
		}
		if (xfer(0, 2, 0, pkt, 64))
			return -1;
		len = h[0] | h[1] << 8;
		if (!len && !h[2] && !h[3]) {	/* 더 없다 */
			waiting = 0;
			continue;
		}
		if ((len ^ (h[2] | h[3] << 8)) != 0xFFFF || len < 12 || len > (int)sizeof(pkt) || h[7] < 12 || h[7] > len) {
			printf("  글의 머리가 이상함 %08x %08x %08x\n", pkt[0], pkt[1], pkt[2]);
			return -1;
		}
		if (len > 64 && xfer(0, 2, 0, pkt + 16, (len - 64 + 63) & ~63))
			return -1;
		printf("  받은 글: 길이 %d 차례 %d 통로 %d 머리 %d, 보내도 되는 차례 %d 앞까지\n", len, h[4], h[5] & 15, h[7], h[9]);
		return len;
	}
}

static double cpu(void)
{
	struct rusage u;

	getrusage(RUSAGE_SELF, &u);
	return (u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1e3 + (u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e3;
}

/* 물어볼 것이 없을 때 3초를 기다리며 CPU 를 얼마나 쓰는지 본다 */
static int quiet(void)
{
	double t = now(), c = cpu();
	int look = seen.look, got = 0, n;

	while (now() - t < 3000) {
		if ((n = get(3000 - (int)(now() - t))) < 0)
			return 1;
		got += n > 0;
	}
	printf("가만히 %.0fms: 들여다보기 %d번, 온 글 %d개, CPU %.1fms\n", now() - t, seen.look - look, got, cpu() - c);
	return 0;
}

/*
 * 칩이 스스로 알리는 일(통로 1). 이더넷 글 꼴이고 종류가 886C 다. 그 뒤 10바이트를 건너면 판 2, 표시 2, 일 4, 결과 4,
 * 까닭 4 가 큰 자리부터 온다. 공유기 주소도 들어 있어 이 넷만 찍는다.
 */
static struct { int linked, named, keyed, lost; } net = { 0, -1, -1, 0 };

static void event(int len)
{
	uint8_t *h = (uint8_t *)pkt, *e;
	uint32_t type, status, reason, flags;
	int i;

	if (len == h[7])	/* 보내도 되는 차례만 알리는 빈 글 */
		return;
	for (i = h[7] + 12; i < h[7] + 24 && i + 28 <= len; i++)
		if (h[i] == 0x88 && h[i + 1] == 0x6C)
			break;
	if (i >= h[7] + 24 || i + 28 > len) {
		printf("  모르는 알림, 길이 %d\n", len);
		return;
	}
	e = h + i + 12;
	flags = e[2] << 8 | e[3];
	type = e[6] << 8 | e[7];
	status = e[10] << 8 | e[11];
	reason = e[14] << 8 | e[15];
	printf("  알림 %u: 결과 %u 까닭 %u 표시 %x\n", type, status, reason, flags);
	if (type == 0)
		net.named = status;
	if (type == 16)
		net.linked = flags & 1;
	if (type == 46)
		net.keyed = status;
	if (type == 5 || type == 6 || type == 11 || type == 12)
		net.lost = 1;
}

/* 명령 하나를 보내고 답을 buf 에 받는다. 답의 길이를 돌려준다. set 이면 설정을 바꾸는 명령이다 */
static int call(const char *what, uint32_t op, int set, void *buf, int len)
{
	static uint32_t out[512];
	static uint8_t seq;
	static uint16_t id;
	uint8_t *h = (uint8_t *)out;
	uint32_t c[4];
	int in = len < 1400 ? len : 1400;	/* 보내는 글은 짧게 자른다. 뒤는 답이 올 빈자리다 */
	int n = 12 + 16 + in, i, got;

	memset(out, 0, sizeof(out));
	h[0] = n;
	h[1] = n >> 8;
	h[2] = ~n;
	h[3] = ~n >> 8;
	h[4] = seq++;
	h[7] = 12;
	out[3] = op;
	out[4] = len;
	out[5] = (uint32_t)++id << 16 | (set ? 2 : 0);
	memcpy(out + 7, buf, in);
	printf("%s\n", what);
	if (xfer(1, 2, 0, out, (n + 63) & ~63))
		return -1;
	for (i = 0; i < 20; i++) {
		if ((got = get(1000)) <= 0) {
			printf("  답이 %s\n", got ? "깨짐" : "없음");
			return -1;
		}
		h = (uint8_t *)pkt;
		if ((h[5] & 15) == 1)
			event(got);
		if ((h[5] & 15) || got < h[7] + 16)
			continue;
		memcpy(c, h + h[7], 16);
		if (c[0] != op || c[2] >> 16 != id)
			continue;
		if (c[2] & 1) {
			printf("  펌웨어가 거절함: 상태 %d\n", (int)c[3]);
			return -1;
		}
		got -= h[7] + 16;
		got = got < len ? got : len;
		memcpy(buf, h + h[7] + 16, got);
		return got;
	}
	return -1;
}

static int ask(const char *what, uint32_t op, void *buf, int len)
{
	return call(what, op, 0, buf, len);
}

/* 같은 물음을 500번 되풀이해 부름을 놓치는 때가 있는지 본다. 무선과 상관없는 '명령 규약의 판'이다 */
static int many(void)
{
	double t, d, sum = 0, max = 0, c = cpu();
	int i, irq = seen.irq, bad = 0;
	uint32_t v;

	for (i = 0; i < 500; i++) {
		v = 0;
		while (waiting && get(0) > 0)	/* 받을 것을 비워, 다음 답은 반드시 부름을 기다리게 한다 */
			;
		t = now();
		bad += ask("되풀이", 1, &v, 4) != 4 || v != 1;
		d = now() - t;
		sum += d;
		max = d > max ? d : max;
	}
	printf("되풀이 %d번: 틀림 %d, 평균 %.2fms, 가장 늦은 것 %.2fms, 인터럽트 %d번, CPU %.0fms\n", i, bad, sum / i, max, seen.irq - irq, cpu() - c);
	return bad;
}

static int set(const char *what, uint32_t op, uint32_t v)
{
	return call(what, op, 1, &v, 4) < 0;
}

/* 이름으로 묻기(명령 262). 이름을 넣은 자리에 답이 온다 */
static int ask_var(const char *name, void *buf, int len)
{
	memset(buf, 0, len);
	strcpy(buf, name);
	return ask(name, 262, buf, len);
}

/* 이름으로 바꾸기(명령 263). 이름 뒤에 값을 붙여 보낸다 */
static int set_var(const char *name, const void *v, int len)
{
	static uint32_t w[64];
	int n = strlen(name) + 1;

	memcpy(w, name, n);
	memcpy((char *)w + n, v, len);
	return call(name, 263, 1, w, n + len) < 0;
}

/* 칩이 세는 횟수. 앞의 두 칸(판, 길이) 뒤에 보낸 글, 보낸 바이트, 다시 보냄, 보내기 오류, 보낸 관리 글 차례로 온다 */
static int counters(uint32_t *w, int len)
{
	int n = ask_var("counters", w, len);

	if (n < 24)
		return -1;
	printf("  판 %u 길이 %u, 보낸 글 %u 바이트 %u 다시 %u 오류 %u 관리 글 %u\n", w[0] & 0xFFFF, w[0] >> 16, w[1], w[2], w[3],
	       w[4], w[5]);
	return n;
}

/*
 * 주변 공유기 찾기. 차례와 꼴은 iOS 드라이버(iscan)와 같고, 종류를 1(듣기만)로 한다.
 * 결과가 답 하나에 다 안 들어가면 펌웨어가 멈추고 1 을 준다. 그러면 이어서 하라고(2) 다시 시킨다.
 */
static int scan(void)
{
	static union { uint32_t w[512]; char s[2048]; uint8_t b[2048]; } a;
	static uint32_t c0[256], c1[256];
	static uint8_t seen[256][6], b26[16];
	struct { uint32_t version; uint16_t action, zero; uint32_t ssid_len; uint8_t ssid[32], bssid[6], bss_type, scan_type;
		 int32_t nprobes, active, passive, home; uint32_t channels; } q;
	int num[256] = { 0 }, best[256], i, j, k, n, off, len, ch, rssi, count = 0, hidden = 0, bad = 0, status = -1, n0, n1;

	memset(&a, 0, sizeof(a));
	if (ask("나라", 83, &a, 4) > 0)
		printf("  = %.3s\n", a.s);
	b26[26 / 8] = 1 << 26 % 8;	/* 찾기가 끝났다는 알림 */
	if (set_var("event_msgs", b26, 16) || set("듣기만 하기", 49, 1) || set_var("scan_passive_time", &(int){ 110 }, 4))
		return 1;
	if (set("켜기", 2, 0) || set("라디오 풀기", 38, 0x10000))
		return 1;
	memset(&a, 0, sizeof(a));
	if (ask("라디오가 막혀 있나", 37, &a, 4) > 0)
		printf("  = %x\n", a.w[0]);
	memset(&a, 0, sizeof(a));
	a.w[0] = 32;
	if (ask("쓸 수 있는 채널", 217, &a, 132) > 0) {
		printf("  =");
		for (i = 0; i < (int)a.w[0] && i < 32; i++)
			printf(" %u", a.w[1 + i]);
		printf("\n");
	}
	n0 = counters(c0, sizeof(c0));

	memset(&q, 0, sizeof(q));
	q.version = 1;
	q.action = 1;
	memset(q.bssid, 0xFF, 6);
	q.bss_type = 2;		/* 아무 종류나 */
	q.scan_type = 1;	/* 듣기만 */
	q.nprobes = q.active = q.passive = q.home = -1;
	for (i = 0; i < 20 && status; i++) {
		if (status != 2 && set_var("iscan", &q, sizeof(q)))
			return 1;
		usleep(i ? 1000000 : 3000000);
		/* 물을 때는 이름 뒤에 빈자리의 크기를 준다: 상태, 크기, 판, 개수 */
		memset(&a, 0, sizeof(a));
		strcpy(a.s, "iscanresults");
		memcpy(a.s + sizeof("iscanresults") + 4, &(uint32_t){ sizeof(a) - 4 }, 4);
		n = ask("iscanresults", 262, &a, sizeof(a));
		if (n < 16)
			return 1;
		status = a.w[0];
		printf("  상태 %d 크기 %u 판 %u 개수 %u\n", status, a.w[1], a.w[2], a.w[3]);
		if (status < 0 || status > 2)
			return 1;
		q.action = 2;
		if (status == 2)
			continue;
		for (off = 16, j = 0; j < (int)a.w[3]; j++, off += len) {
			if (off + 124 > n || (memcpy(&len, a.b + off + 4, 4), len < 124) || len > n - off) {
				printf("  %d번째 결과의 길이가 이상함\n", j + 1);
				bad = 1;
				break;
			}
			for (k = 0; k < count && memcmp(seen[k], a.b + off + 8, 6); k++)
				;
			if (k < count || count == 256)
				continue;
			memcpy(seen[count++], a.b + off + 8, 6);
			ch = a.b[off + 72];
			rssi = (int16_t)(a.b[off + 78] | a.b[off + 79] << 8);
			hidden += !a.b[off + 18] || !a.b[off + 19];
			if (!num[ch]++ || rssi > best[ch])
				best[ch] = rssi;
		}
	}
	printf("찾은 공유기 %d개(이름을 숨긴 것 %d개)\n", count, hidden);
	for (ch = 0; ch < 256; ch++)
		if (num[ch])
			printf("  채널 %d: %d개, 가장 센 신호 %ddBm\n", ch, num[ch], best[ch]);
	n1 = counters(c1, sizeof(c1));
	printf("그사이 달라진 칸:");
	for (i = 1; i < n0 / 4 && i < n1 / 4; i++)
		if (c0[i] != c1[i])
			printf(" %d:%d", i, (int)(c1[i] - c0[i]));
	printf("\n");
	bad |= set("끄기", 3, 0);
	return bad || status || !count;
}

/* 나라를 한국으로. 켜기 전에 한다. 되읽어 다르면 신호를 보내지 않게 멈춘다 */
static int country(void)
{
	union { uint32_t w[33]; char s[132]; } a;
	int i;

	if (ask("지금 나라", 83, memset(&a, 0, sizeof(a)), 4) > 0)
		printf("  = %.3s\n", a.s);
	strcpy(memset(&a, 0, sizeof(a)), "KR");
	if (call("나라를 KR 로", 84, 1, &a, 4) < 0)
		return 1;
	if (ask("다시 읽은 나라", 83, memset(&a, 0, sizeof(a)), 4) <= 0)
		return 1;
	printf("  = %.3s\n", a.s);
	if (strncmp(a.s, "KR", 3))
		return 1;
	memset(&a, 0, sizeof(a));
	a.w[0] = 32;
	if (ask("쓸 수 있는 채널", 217, &a, sizeof(a)) > 0) {
		printf("  =");
		for (i = 0; i < (int)a.w[0] && i < 32; i++)
			printf(" %u", a.w[1 + i]);
		printf("\n");
	}
	return 0;
}

/* ms 동안, 또는 다 됐거나 틀어질 때까지 칩의 알림을 듣는다. 자료 글은 세기만 하고 버린다 */
static void listen_for(int ms, int joining)
{
	double end = now() + ms;
	uint8_t *h = (uint8_t *)pkt;
	int got, data = 0;

	while (now() < end) {
		if (joining ? (net.linked && net.keyed == 6) || net.named > 0 || net.lost : !net.linked || net.lost)
			break;
		if ((got = get(100)) < 0)
			break;
		if (got && (h[5] & 15) == 1)
			event(got);
		data += got && (h[5] & 15) == 2;
	}
	printf("  버린 자료 글 %d개\n", data);
}

/* 순서는 docs/hardware.md '공유기에 붙는 순서' */
static uint8_t key[128];

static int join(void)
{
	static uint32_t c0[256], c1[256];
	uint8_t mask[16] = { 0 }, pmk[68] = { 32, 0 }, ssid[36];
	static const uint8_t want[] = { 0, 3, 5, 6, 7, 11, 12, 16, 46 };
	int32_t rssi = 0;
	double t;
	int i, bad, joined;

	for (i = 0; i < (int)sizeof(want); i++)
		mask[want[i] / 8] |= 1 << want[i] % 8;
	memcpy(ssid, key, 36);
	memcpy(pmk + 4, key + 36, 32);
	bad = country() || set_var("sup_wpa", &(int){ 1 }, 4) || set_var("event_msgs", mask, 16) ||
	      set("켜기", 2, 0) || set("라디오 풀기", 38, 0x10000) || set("망 종류", 20, 1) || set("인증", 22, 0) ||
	      set("규격 WPA2", 165, 0x80) || set("암호 AES", 134, 4) || call("열쇠", 268, 1, pmk, 68) < 0 ||
	      set_var("sup_wpa_tmo", &(int){ 6000 }, 4);
	memset(pmk, 0, sizeof(pmk));
	if (bad) {
		set("끄기", 3, 0);
		return 1;
	}
	counters(c0, sizeof(c0));
	t = now();
	bad = call("이름", 26, 1, ssid, 36) < 0;
	if (!bad)
		listen_for(12000, 1);
	joined = net.linked && net.keyed == 6;
	printf("%.1f초: %s (이름 %d, 이어짐 %d, 열쇠 %d)\n", (now() - t) / 1000, joined ? "붙었다" : "못 붙었다",
	       net.named, net.linked, net.keyed);
	if (joined && ask("신호 세기", 127, &rssi, 4) > 0)
		printf("  = %ddBm\n", rssi);
	counters(c1, sizeof(c1));
	if (net.linked) {
		bad |= set("끊기", 52, 0);
		listen_for(2000, 0);
		printf("  %s\n", net.linked && !net.lost ? "끊겼다는 알림이 안 옴" : "끊겼다");
	}
	bad |= set("끄기", 3, 0);
	return bad || !joined;
}

static int questions(void)
{
	union { uint32_t w[64]; char s[256]; uint8_t b[256]; } a;
	unsigned int m[6];
	int i, n, bad = 0;
	char *p, *end = (char *)nv + nv_len;

	if (ask("약속된 숫자", 0, memset(&a, 0, sizeof(a)), 4) == 4)
		printf("  = %08x\n", a.w[0]);
	else
		return 1;
	if (ask("명령 규약의 판", 1, memset(&a, 0, sizeof(a)), 4) == 4)
		printf("  = %u\n", a.w[0]);
	else
		bad++;
	if (ask_var("ver", &a, 256) > 0)
		printf("  = %.255s\n", a.s);
	else
		bad++;
	if ((n = ask("칩 정보", 98, memset(&a, 0, sizeof(a)), 64)) > 0) {
		printf("  =");
		for (i = 0; i < n / 4; i++)
			printf(" %x", a.w[i]);
		printf("\n");
	} else {
		bad++;
	}
	if (ask("무선이 켜져 있나", 162, memset(&a, 0, sizeof(a)), 4) == 4)
		printf("  = %u\n", a.w[0]);
	else
		bad++;
	if (ask_var("cur_etheraddr", &a, 32) >= 6) {
		for (p = (char *)nv; p < end && strncmp(p, "macaddr=", 8); p += strlen(p) + 1)
			;
		if (p < end && sscanf(p + 8, "%x:%x:%x:%x:%x:%x", m, m + 1, m + 2, m + 3, m + 4, m + 5) == 6) {
			for (i = 0; i < 6 && m[i] == a.b[i]; i++)
				;
			printf("  = 설정에 넣은 주소와 %s\n", i == 6 ? "같다" : "다르다");
			bad += i != 6;
		} else {
			printf("  설정에 주소가 없다\n");
			bad++;
		}
	} else {
		bad++;
	}
	printf("못 받은 답 %d\n", bad);
	return !!bad;
}

/* 순서는 docs/hardware.md '펌웨어를 올리는 순서' */
static int boot(int mode)
{
	uint32_t token = (nv_len - 1) / 4, v = 0, mail = 0;
	double t = now();
	int c = 0, i, ok;

	token |= ~token << 16;
	if (ready())
		return 1;
	/* 칩 공통부의 핀 설정과 구동 세기(12mA), SDIO 부품 */
	if (wr(BUS + 0x88, 0x000A005A) || wr(BUS + 0x58, 0) || wr(BUS + 0x5C, 0) || wr(BUS + 0x650, 1) ||
	    rd(BUS + 0x654, &v) || wr(BUS + 0x654, (v & ~0x3800u) | 7 << 11) || rd(SDIOD, &v) || wr(SDIOD, v | 2))
		return 1;
	if (rw(1, 1, 0x1000E, 0x08) < 0 || !WAIT(100, (c = rw(0, 1, 0x1000E, 0)) < 0 || c & 0x40) || c < 0) {
		printf("기본 클럭이 안 옴 %02x\n", c);
		return 1;
	}
	if (rd(BUS + 0x618, &v) || wr(BUS + 0x618, v | 0x400) || core_on(SOCRAM) || wr(RAMSIZE - 4, 0))
		return 1;
	if (put(0, fw, fw_len, "펌웨어") || put(RAMSIZE - nv_len, nv, nv_len, "설정") || wr(RAMSIZE - 4, token) ||
	    rd(RAMSIZE - 4, &v) || v != token) {
		printf("넣은 것이 달라 CPU 를 풀지 않음\n");
		return 1;
	}
	if (wr(SDIOD + 0x20, 0xFFFFFFFF))
		return 1;
	printf("넣는 데 %.0fms. 칩의 CPU 를 푼다\n", now() - t);
	if (core_on(ARM))
		return 1;
	usleep(250000);
	if ((c = rw(0, 1, 0x1000E, 0)) < 0 || rw(1, 1, 0x1000E, c | 0x10) < 0)
		return 1;
	t = now();
	ok = WAIT(1000, (c = rw(0, 1, 0x1000E, 0)) < 0 || c & 0x80) && c >= 0;
	printf("빠른 클럭 칸 %02x: %s (%.1fms)\n", c, ok ? "준비됨, 펌웨어가 돈다" : "안 옴", now() - t);
	shared(token);
	if (!ok)
		return 1;
	/* 대화할 준비: 규약 판을 알리고, 기본 클럭을 붙잡은 채 기능 2 를 켠다 */
	if (wr(SDIOD + 0x48, 0x40000) || rw(1, 1, 0x1000E, c | 1) < 0)
		return 1;
	usleep(1000);
	rw(1, 0, 0x210, 64);		/* 기능 2 의 묶음 크기 */
	rw(1, 0, 0x211, 0);
	if ((c = rw(0, 0, 2, 0)) < 0 || rw(1, 0, 2, c | 4) < 0)
		return 1;
	t = now();
	ok = WAIT(1000, (c = rw(0, 0, 3, 0)) < 0 || c & 4) && c >= 0;
	printf("기능 2: %s (준비 칸 %02x, %.1fms)\n", ok ? "준비됨" : "안 됨", c, now() - t);
	if ((c = rw(0, 1, 0x1000E, 0)) < 0 || rw(1, 1, 0x1000E, c & 0x3E) < 0 || rw(1, 1, 0x1000D, 4) < 0 ||
	    rw(1, 1, 0x10008, 8) < 0 || wr(SDIOD + 0x24, 0xE0) || !ok || irq_on())
		return 1;
	if (mode == ASK) {
		t = now();
		ok = !questions();
		printf("물음 %.0fms\n", now() - t);
		ok = !many() && !quiet() && ok;
		shared(token);
		return !ok;
	}
	if (mode == SCAN)
		return scan();
	if (mode == COUNTRY)
		return country();
	if (mode == JOIN)
		return join();
	for (i = 0; i < 3; i++) {
		if (rd(SDIOD + 0x20, &v) || rd(SDIOD + 0x4C, &mail))
			return 1;
		printf("인터럽트 %08x 펌웨어가 보낸 쪽지 %08x\n", v, mail);
		usleep(100000);
	}
	shared(token);
	return !ok;
}

/* 파일을 읽어 64 의 배수로 0 을 채운다. 길이(채우기 전)를 돌려준다 */
static int file(const char *path, void *buf, int max)
{
	FILE *f = fopen(path, "rb");
	int n = f ? (int)fread(buf, 1, max, f) : 0;

	if (f)
		fclose(f);
	if (n < 4 || n == max) {
		fprintf(stderr, "%s: 없거나 비었거나 너무 크다\n", path);
		exit(2);
	}
	return n;
}

/* iBSS 와 iOS 가 통신 칩을 켜는 순서: 전원선, 단추 누름, 리셋 풀기, 단추 놓기 */
static void modem_on(void)
{
	touch_pmu_wr(0x52, 0x09);
	usleep(100000);
	gpio[BB_KEY] = 0x213;
	usleep(100000);
	gpio[BB_RST] = 0x212;
	usleep(500000);
	gpio[BB_KEY] = 0x212;
}

static int talk(int mode)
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
	printf("CMD5 %d번째: 오류 %x 답 %08x\n", i + 1, e, r);
	if (e)
		return NO_ANSWER;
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
	return chip() || (mode == RAM && ram()) || (mode >= FW && boot(mode));
}

int main(int argc, char **argv)
{
	uint32_t pin0, gate0, bb0;
	int fd, bad, rail, mode;

	setvbuf(stdout, NULL, _IOLBF, 0);
	mode = argc == 2 && !strcmp(argv[1], "id") ? ID : argc == 2 && !strcmp(argv[1], "ram") ? RAM :
	       argc == 4 && !strcmp(argv[1], "fw") ? FW :
	       argc == 4 && !strcmp(argv[1], "ask") ? ASK :
	       argc == 4 && !strcmp(argv[1], "scan") ? SCAN :
	       argc == 4 && !strcmp(argv[1], "country") ? COUNTRY :
	       argc == 5 && !strcmp(argv[1], "join") ? JOIN : -1;
	if (mode < 0) {
		fprintf(stderr, "쓰는 법: wl id | wl ram | wl fw|ask|scan|country 펌웨어 설정 | wl join 펌웨어 설정 열쇠\n");
		return 2;
	}
	if (mode >= FW) {
		fw_len = (file(argv[2], fw, sizeof(fw)) + 63) & ~63;
		nv_len = (file(argv[3], nv, sizeof(nv) - 128) + 67) & ~63;	/* 끝 네 바이트는 길이를 적는 자리 */
		if (fw_len + nv_len > (int)RAMSIZE) {
			fprintf(stderr, "둘을 더하면 램보다 크다\n");
			return 2;
		}
	}
	if (mode == JOIN && (file(argv[4], key, sizeof(key)) != 68 || key[0] < 1 || key[0] > 32 || key[1] || key[2] || key[3])) {
		fprintf(stderr, "열쇠 파일의 꼴이 다르다\n");
		return 2;
	}
	fd = open("/dev/mem", O_RDWR | O_SYNC);
	if (fd < 0 || !(sd = map(fd, 0x80000000)) || !(gpio = map(fd, 0x83000000)) || !(gate = map(fd, GATE))) {
		perror("/dev/mem");
		return 1;
	}
	if (mode >= ASK && !getenv("WL_POLL"))
		uio = open("/dev/uio0", O_RDWR);
	if (touch_map()) {
		printf("전원 칩 자리를 못 잡음\n");
		return 1;
	}
	/* 켠 채로 죽으면 통신 칩이 배터리를 계속 쓴다. 셸이 끊겨도 끝까지 가서 되돌린다 */
	signal(SIGHUP, SIG_IGN);
	signal(SIGINT, SIG_IGN);
	signal(SIGTERM, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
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
	if (rail == 0x0B)
		modem_on();
	printf("전원선 %02x -> %02x, 통신 칩 리셋 %x -> %x\n", rail, touch_pmu(0x52), bb0, gpio[BB_RST]);
	gate0 = *gate;
	pin0 = gpio[RESET];
	printf("처음 값: 클럭 %x 리셋 핀 %x\n", gate0, pin0);
	*gate = gate0 | 0xF;
	usleep(1000);
	bad = talk(mode);
	if (bad == NO_ANSWER && rail == 0x0B) {
		printf("답이 없어 통신 칩을 껐다 다시 켠다\n");
		gpio[BB_RST] = 0x213;
		touch_pmu_wr(0x52, 0x0B);
		usleep(1000000);
		modem_on();
		bad = talk(mode);
	}

	R32(0x38) = 0;
	if (mode >= ASK)
		printf("인터럽트 %d번(%s), 헛울림 %d번, 안 불렀는데 할 말이 있던 때 %d번\n", seen.irq, uio < 0 ? "쓰지 않음" : "씀", seen.idle, seen.missed);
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
