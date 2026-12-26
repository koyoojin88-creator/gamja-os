/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * 와이파이 칩(브로드컴 BCM4325)과 주고받는 말. 펌웨어를 넣어 돌리고, 명령을 묻고, 자료와 알림을 제자리로 보낸다.
 * 칩까지 가는 길은 bus.h 뒤에 있어 폰의 칩과 시험용 흉내 칩을 가리지 않는다. 순서와 값의 근거는 docs/hardware.md 와 docs/wifi.md.
 */
#include "chip.h"
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>

#define TMSLOW	0xF98		/* 1 리셋, 0x10000 클럭, 0x20000 클럭을 늘 켬 */
#define TMSHIGH	0xF9C
#define IMSTATE	0xF90
#define IDHIGH	0xFFC

int chatty, broken;
uint32_t fw[RAMSIZE / 4], nv[1024], pkt[1024];
int fw_len, nv_len, waiting;
struct seen seen;
struct net net;
void (*on_data)(const uint8_t *frame, int len);
static uint32_t win = 1;	/* 지금 창. 1 은 모른다는 뜻 */
static uint32_t token;		/* 설정 글의 길이. 램 맨 끝에 적는다 */
static uint8_t seq, room, hold;	/* 다음에 보낼 차례, 이 차례 앞까지 보내도 된다, 0 이 아니면 자료를 보내지 말라 */

/* 기능 1 의 창으로 주고받는다. addr 은 칩 안 버스의 주소이고 창은 미리 맞춰 둔다 */
/* 창을 addr 이 든 32KB 로 옮긴다. 같은 창이면 그대로 둔다 */
static int window(uint32_t addr)
{
	addr &= ~0x7FFFu;
	if (addr == win)
		return 0;
	if (rw(1, 1, 0x1000A, addr >> 8 & 0x80) < 0 || rw(1, 1, 0x1000B, addr >> 16) < 0 || rw(1, 1, 0x1000C, addr >> 24) < 0)
		return -1;
	win = addr;
	return 0;
}

/* 기능 1 의 창으로 주고받는다. 창(32KB)을 넘지 않게 부르는 쪽이 나눈다 */
int chip_move(int write, uint32_t addr, uint32_t *buf, int len)
{
	return window(addr) || xfer(write, 1, addr, buf, len);
}

int rd(uint32_t addr, uint32_t *v)
{
	return chip_move(0, addr, v, 4);
}

int wr(uint32_t addr, uint32_t v)
{
	return chip_move(1, addr, &v, 4);
}

/* 칩 안 버스(0x18000000)의 첫 레지스터가 칩 번호다 */
int chip_wake(void)
{
	uint32_t id = 0, id2 = 0;
	int i, v;

	win = 1;	/* 새로 켠 칩은 아무것도 기억하지 않는다 */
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
	say("칩 클럭 %02x%s\n", rw(0, 1, 0x1000E, 0), i ? "" : " (준비되지 않음)");
	if (!i)
		return 1;
	rw(1, 1, 0x1000E, 0x21);	/* 기본 클럭을 붙잡아 둔다 */
	usleep(1000);
	rw(1, 1, 0x1000F, 0);		/* 칩 안의 끌어올림 저항 끄기 */
	say("붙잡은 뒤 %02x\n", rw(0, 1, 0x1000E, 0));
	if (window(BUS))
		return 1;
	say("창 %02x %02x %02x\n", rw(0, 1, 0x1000A, 0), rw(0, 1, 0x1000B, 0), rw(0, 1, 0x1000C, 0));
	for (i = 0; i < 4; i++) {
		if ((v = rw(0, 1, i, 0)) < 0)
			return 1;
		id2 |= (uint32_t)v << 8 * i;
	}
	say("한 바이트씩 %08x\n", id2);
	/*
	 * 실패한 읽기가 받는 칸에 낱말을 남기면 그 뒤가 모두 밀린다(리셋해도, 도구를 다시 돌려도 남는다).
	 * 다른 칸을 네 번 읽은 다음의 칩 번호가 맞으면 밀리지 않은 것이다. 아니면 한 낱말씩 빼며 다시 본다.
	 */
	for (i = 0; ; i++) {
		if (rd(BUS + IDHIGH, &id) || rd(BUS + IDHIGH, &id) || rd(BUS + IDHIGH, &id) || rd(BUS + IDHIGH, &id) || rd(BUS, &id))
			return 1;
		say("한 번에 네 바이트 %08x\n", id);
		if (id && id == id2)
			break;
		if (i == 6) {
			printf("두 방법의 값이 다름\n");
			return 1;
		}
		if (i & 1) {		/* 자료가 온 때에 하나 더 뺀다 */
			bus_drop(1);
			if (rd(BUS, &id))
				return 1;
		} else {
			bus_drop(0);
		}
	}
	say("칩 번호 %04x 판 %x 꾸러미 %x\n", id & 0xFFFF, id >> 16 & 15, id >> 20 & 15);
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
		say("부품 %08x 상태가 %08x\n", core, v);
	return v != 0x10000;
}

/* 부품이 아는 자리에 있고, CPU 가 서 있고, 램 크기가 맞는지 본 뒤 램을 켠다. 하나라도 다르면 아무것도 쓰지 않는다 */
int chip_ready(void)
{
	static const struct { uint32_t at; int id; const char *name; } want[] = {
		{ SDIOD, 0x80D, "SDIO" }, { ARM, 0x825, "CPU" }, { SOCRAM, 0x80E, "램" },
	};
	uint32_t v, at;
	int i;

	for (at = BUS; at <= SOCRAM; at += 0x1000) {	/* 다섯뿐이다. 그 뒤를 읽으면 자료가 깨져 온다 */
		if (rd(at + IDHIGH, &v))
			return 1;
		say("부품 %08x: %08x 번호 %03x 판 %x\n", at, v, v >> 4 & 0x8FF, (v >> 8 & 0x70) | (v & 15));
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
	say("칩의 CPU 상태 %08x\n", v);
	if (!(v & 1)) {
		printf("칩의 CPU 가 리셋에 묶여 있지 않아 멈춤\n");
		return 1;
	}
	if (core_on(SOCRAM) || rd(SOCRAM, &v))
		return 1;
	at = (v >> 4 & 15) << ((v & 15) + 14);
	say("램 정보 %08x: %u바이트\n", v, at);
	if (at != RAMSIZE) {
		printf("램 크기가 384KB 가 아니라 멈춤\n");
		return 1;
	}
	return 0;
}

/* 램의 at 부터 쓰고 되읽어 견준다. len 은 64 의 배수 */
static int put(uint32_t at, uint32_t *src, int len, const char *name)
{
	static uint32_t got[4096];
	int n, i, k, bad = 0;

	for (i = 0; i < len; i += n) {
		n = 0x4000 - ((at + i) & 0x3FFF);
		n = n < len - i ? n : len - i;
		if (chip_move(1, at + i, src + i / 4, n))
			return 1;
	}
	for (i = 0; i < len; i += n) {
		n = 0x4000 - ((at + i) & 0x3FFF);
		n = n < len - i ? n : len - i;
		if (chip_move(0, at + i, got, n))
			return 1;
		for (k = 0; k < n / 4; k++)
			bad += got[k] != src[i / 4 + k];
	}
	say("%s: %05x 부터 %d바이트, 되읽어 다른 낱말 %d\n", name, at, len, bad);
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
void chip_log(void)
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
 * 칩이 할 말이 생기면 자료 줄 1번(DAT1)으로 알린다. 칩 쪽(CCCR 4: 전체·기능 1·기능 2)을 켜 둔다. 순서는 iOS 의 enableInterrupts 와 같다.
 * 커널은 한 번 울리면 막아 두고 bus_arm 이 다시 연다. 할 말이 남아 있으면 바로 또 울린다.
 */
static int irq_on(void)
{
	if (bus_fd() < 0)
		return 0;
	if (rw(1, 0, 4, 7) < 0 || rw(0, 0, 4, 0) != 7) {
		printf("칩의 인터럽트가 안 켜짐\n");
		return 1;
	}
	return 0;
}

/* 칩이 부를 때까지 ms 동안 잔다. 불렀으면 1 */
static int irq_wait(double ms)
{
	struct pollfd p = { bus_fd(), POLLIN, 0 };

	if (p.fd < 0) {
		usleep(500);
		return 1;
	}
	bus_arm();
	if (poll(&p, 1, (int)ms + 1) != 1)
		return 0;
	bus_take();
	seen.irq++;
	return 1;
}

/*
 * 글 하나의 머리는 12바이트다: 길이, 길이를 뒤집은 값, 차례, 통로(0 명령, 1 알림, 2 자료), 0, 머리 길이, 멈춤 표시, 보내도 되는 차례의 끝, 0 둘.
 * 온 글이 있으면 pkt 에 읽고 길이를 돌려준다. 기다리지 않는다. 없으면 0, 길이 깨졌으면 -1 이고 그때는 칩을 처음부터 다시 켜야 한다.
 */
static int pull(int called)
{
	uint8_t *h = (uint8_t *)pkt;
	uint32_t v, mail;
	int len;

	if (rd(SDIOD + 0x20, &v) || (v && wr(SDIOD + 0x20, v)))
		goto bad;
	seen.look++;
	if (called && seen.irq && !(v & 0xE0) && !waiting && bus_fd() >= 0 && seen.idle++ < 3)
		say("  헛울림: 칩의 대기 칸 %02x, 이유 %08x\n", rw(0, 0, 5, 0), v);
	seen.missed += !called && (v & 0xE0);	/* 안 불렀는데 할 말이 있었다 */
	if (v & 0x80) {
		if (rd(SDIOD + 0x4C, &mail) || wr(SDIOD + 0x40, 2))	/* 읽었다고 알린다 */
			goto bad;
		say("  쪽지 %08x\n", mail);
	}
	if (v & 0x40)
		waiting = 1;
	if (!waiting)
		return 0;
	if (xfer(0, 2, 0, pkt, 64))
		goto bad;
	len = h[0] | h[1] << 8;
	if (!len && !h[2] && !h[3]) {	/* 더 없다 */
		waiting = 0;
		return 0;
	}
	if ((len ^ (h[2] | h[3] << 8)) != 0xFFFF || len < 12 || len > (int)sizeof(pkt) || h[7] < 12 || h[7] > len) {
		printf("  글의 머리가 이상함 %08x %08x %08x\n", pkt[0], pkt[1], pkt[2]);
		goto bad;
	}
	if (len > 64 && xfer(0, 2, 0, pkt + 16, (len - 64 + 63) & ~63))
		goto bad;
	say("  받은 글: 길이 %d 차례 %d 통로 %d 머리 %d, 보내도 되는 차례 %d 앞까지\n", len, h[4], h[5] & 15, h[7], h[9]);
	hold = h[8];
	room = (uint8_t)(h[9] - seq) > 64 ? seq + 2 : h[9];	/* 말이 안 되는 값이면 조금만 믿는다. 리눅스와 같다 */
	return len;
bad:
	broken = 1;
	return -1;
}

int get(int ms)
{
	double end = now() + ms;
	int len, called = 1;

	for (;;) {
		if (!waiting)		/* 먼저 들여다보지 않는다. 부를 때까지 자고, 끝내 안 부르면 한 번만 본다 */
			called = irq_wait(end > now() ? end - now() : 0);
		if ((len = pull(called)))
			return len;
		if (!waiting && now() >= end)
			return 0;
	}
}

/*
 * 칩이 스스로 알리는 일(통로 1). 이더넷 글 꼴이고 종류가 886C 다. 그 뒤 10바이트를 건너면 판 2, 표시 2, 일 4, 결과 4,
 * 까닭 4 가 큰 자리부터 온다. 공유기 주소도 들어 있어 이 넷만 찍는다.
 */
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
		say("  모르는 알림, 길이 %d\n", len);
		return;
	}
	e = h + i + 12;
	flags = e[2] << 8 | e[3];
	type = e[6] << 8 | e[7];
	status = e[10] << 8 | e[11];
	reason = e[14] << 8 | e[15];
	say("  알림 %u: 결과 %u 까닭 %u 표시 %x (%.0fms)\n", type, status, reason, flags, now());
	if (type == 5 || type == 6 || type == 11 || type == 12)
		net.by = type, net.why = reason;
	if (type == 0)
		net.named = status;
	if (type == 16)
		net.linked = flags & 1;
	if (type == 46)
		net.keyed = status;
	if (type == 5 || type == 6 || type == 11 || type == 12)
		net.lost = 1;
}

/* 자료 글(통로 2): 머리 뒤에 네 바이트가 더 있고, 그 마지막 바이트의 네 배만큼 건너면 이더넷 글이다. 꼴이 다르면 그 글만 버린다 */
static void data(int len)
{
	uint8_t *h = (uint8_t *)pkt;
	int at = h[7] + 4;

	if (len == h[7])	/* 보내도 되는 차례만 알리는 빈 글 */
		return;
	if (len >= at)
		at += h[at - 1] * 4;
	if (len < at + 14 || len > at + FRAME || (h[at + 12] == 0x88 && h[at + 13] == 0x6C)) {	/* 886C 는 칩의 알림이라 앱에 줄 것이 아니다 */
		seen.bad++;
		return;
	}
	seen.data++;
	if (on_data)
		on_data(h + at, len - at);
}

/* 알림과 자료를 제자리로 보낸다. 명령의 답이면 1 */
static int sorted(int len)
{
	int way = ((uint8_t *)pkt)[5] & 15;

	if (way == 1)
		event(len);
	if (way == 2)
		data(len);
	if (way == 3)		/* 여러 글을 묶은 덩어리. unglue 로 꺼 두었으니 오지 않아야 한다 */
		seen.bad++;
	return way == 0;
}

int chip_hear(int ms)
{
	int len = get(ms);

	if (len > 0)
		sorted(len);
	return len;
}

int chip_work(int called)
{
	int len = pull(called);

	if (len > 0)
		sorted(len);
	return len < 0 ? -1 : len > 0 || waiting;
}

/* 앞으로 더 보내도 되는 글의 수 */
static int left(void)
{
	return (uint8_t)(room - seq) > 64 ? 0 : (uint8_t)(room - seq);
}

int chip_room(void)
{
	return !hold && left() > 2;	/* 둘은 명령 몫으로 남긴다 */
}

/* 머리를 채워 보낸다. out 은 앞의 12바이트를 비워 둔 것이고 n 은 머리까지의 길이다 */
static int push(uint32_t *out, int n, int way)
{
	uint8_t *h = (uint8_t *)out;

	memset(h, 0, 12);
	h[0] = n;
	h[1] = n >> 8;
	h[2] = ~n;
	h[3] = ~n >> 8;
	h[4] = seq++;
	h[5] = way;
	h[7] = 12;
	if (!xfer(1, 2, 0, out, (n + 63) & ~63))
		return 0;
	broken = 1;
	return -1;
}

int chip_send(const uint8_t *frame, int len)
{
	static uint32_t out[(16 + FRAME + 63) / 64 * 16];

	if (len < 14 || len > FRAME)
		return 0;
	memset(out, 0, sizeof(out));
	out[3] = 0x20;		/* 네 바이트 머리: 판 2. 리눅스가 쓰는 값이고 iOS 에서 읽지는 않았다 */
	memcpy(out + 4, frame, len);
	return push(out, 16 + len, 2);
}

/* 명령 하나를 보내고 답을 buf 에 받는다. 답의 길이를 돌려준다. set 이면 설정을 바꾸는 명령이다. 기다리는 동안 온 자료와 알림도 버리지 않는다 */
int call(const char *what, uint32_t op, int set, void *buf, int len)
{
	static uint32_t out[512];
	static uint16_t id;
	const uint8_t *h = (uint8_t *)pkt;
	uint32_t c[4];
	int in = len < 1400 ? len : 1400;	/* 보내는 글은 짧게 자른다. 뒤는 답이 올 빈자리다 */
	double end = now() + 5000;
	int got;

	say("%s\n", what);
	while (!left()) {
		if ((got = get(1000)) <= 0)
			goto silent;
		sorted(got);
	}
	memset(out, 0, sizeof(out));
	out[3] = op;
	out[4] = len;
	out[5] = (uint32_t)++id << 16 | (set ? 2 : 0);
	memcpy(out + 7, buf, in);
	if (push(out, 12 + 16 + in, 0))
		return -1;
	while (now() < end) {
		if ((got = get(1000)) <= 0)
			goto silent;
		if (!sorted(got) || got < h[7] + 16)
			continue;
		memcpy(c, h + h[7], 16);
		if (c[0] != op || c[2] >> 16 != id)
			continue;
		if (c[2] & 1) {
			printf("%s: 펌웨어가 거절함, 상태 %d\n", what, (int)c[3]);
			return -1;
		}
		got -= h[7] + 16;
		got = got < len ? got : len;
		memcpy(buf, h + h[7] + 16, got);
		return got;
	}
	got = 0;
silent:
	printf("%s: 답이 %s\n", what, got ? "깨짐" : "없음");
	broken = 1;
	return -1;
}

int ask(const char *what, uint32_t op, void *buf, int len)
{
	return call(what, op, 0, buf, len);
}

int set(const char *what, uint32_t op, uint32_t v)
{
	return call(what, op, 1, &v, 4) < 0;
}

/* 이름으로 묻기(명령 262). 이름을 넣은 자리에 답이 온다 */
int ask_var(const char *name, void *buf, int len)
{
	memset(buf, 0, len);
	strcpy(buf, name);
	return ask(name, 262, buf, len);
}

/* 이름으로 바꾸기(명령 263). 이름 뒤에 값을 붙여 보낸다 */
int set_var(const char *name, const void *v, int len)
{
	static uint32_t w[64];
	int n = strlen(name) + 1;

	memcpy(w, name, n);
	memcpy((char *)w + n, v, len);
	return call(name, 263, 1, w, n + len) < 0;
}

/* 나라를 한국으로. 켜기 전에 한다. 되읽어 다르면 신호를 보내지 않게 멈춘다 */
int country(void)
{
	union { uint32_t w[33]; char s[132]; } a;
	int i;

	if (ask("지금 나라", 83, memset(&a, 0, sizeof(a)), 4) > 0)
		say("  = %.3s\n", a.s);
	strcpy(memset(&a, 0, sizeof(a)), "KR");
	if (call("나라를 KR 로", 84, 1, &a, 4) < 0)
		return 1;
	if (ask("다시 읽은 나라", 83, memset(&a, 0, sizeof(a)), 4) <= 0)
		return 1;
	say("  = %.3s\n", a.s);
	if (strncmp(a.s, "KR", 3))
		return 1;
	memset(&a, 0, sizeof(a));
	a.w[0] = 32;
	if (ask("쓸 수 있는 채널", 217, &a, sizeof(a)) > 0) {
		say("  =");
		for (i = 0; i < (int)a.w[0] && i < 32; i++)
			say(" %u", a.w[1 + i]);
		say("\n");
	}
	return 0;
}

/*
 * 펌웨어는 자료가 몰리면 여러 글을 한 덩어리로 묶어 보낸다(통로 3). 우리는 하나씩만 읽으니 끈다.
 * 이름의 tx 는 칩 쪽에서 본 것이라 칩이 폰으로 보내는 쪽이다(리눅스 brcmfmac 의 설명과 같다).
 */
int unglue(void)
{
	return set_var("bus:txglom", &(int){ 0 }, 4);
}

/*
 * 공유기에 붙을 채비. 순서는 docs/hardware.md '공유기에 붙는 순서'. key 는 key.py 가 만든 68바이트다: 이름 길이 4, 이름 32, 열쇠 32.
 * 절전 2 는 할 말이 없으면 칩이 무선을 재우고 일이 생기면 바로 깨는 것이다(리눅스의 PM_FAST, iOS 도 같은 명령을 쓴다).
 * 펌웨어의 처음 값 0 으로 두면 붙어서 쉬기만 해도 55mA 를 더 쓴다. 속도와 응답은 그대로였다.
 */
int join_ready(const uint8_t *key)
{
	static const uint8_t want[] = { 0, 3, 5, 6, 7, 11, 12, 16, 46 };
	uint8_t mask[16] = { 0 }, pmk[68] = { 32, 0 };
	int i, bad;

	for (i = 0; i < (int)sizeof(want); i++)
		mask[want[i] / 8] |= 1 << want[i] % 8;
	memcpy(pmk + 4, key + 36, 32);
	bad = unglue() || set_var("sup_wpa", &(int){ 1 }, 4) || set_var("event_msgs", mask, 16) ||
	      set("켜기", 2, 0) || set("절전", 86, 2) || set("라디오 풀기", 38, 0x10000) || set("망 종류", 20, 1) || set("인증", 22, 0) ||
	      set("규격 WPA2", 165, 0x80) || set("암호 AES", 134, 4) || call("열쇠", 268, 1, pmk, 68) < 0 ||
	      set_var("sup_wpa_tmo", &(int){ 6000 }, 4);
	explicit_bzero(pmk, sizeof(pmk));
	return bad;
}

/* 이름을 준다. 이때부터 칩이 붙기 시작하고 결과는 알림으로 온다(net) */
int join_go(const uint8_t *key)
{
	uint8_t ssid[36];

	net = (struct net){ 0, -1, -1, 0, 0, 0 };
	memcpy(ssid, key, 36);
	return call("이름", 26, 1, ssid, 36) < 0;
}

/* 펌웨어와 설정을 넣고 칩의 CPU 를 풀어, 말을 주고받을 수 있는 데까지 간다 */
int chip_run(void)
{
	uint32_t v = 0;
	double t = now();
	int c = 0, ok;

	token = (nv_len - 1) / 4;
	token |= ~token << 16;
	seq = room = hold = 0;
	waiting = broken = 0;
	net = (struct net){ 0, -1, -1, 0, 0, 0 };
	if (chip_ready())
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
	say("넣는 데 %.0fms. 칩의 CPU 를 푼다\n", now() - t);
	if (core_on(ARM))
		return 1;
	usleep(250000);
	if ((c = rw(0, 1, 0x1000E, 0)) < 0 || rw(1, 1, 0x1000E, c | 0x10) < 0)
		return 1;
	t = now();
	ok = WAIT(1000, (c = rw(0, 1, 0x1000E, 0)) < 0 || c & 0x80) && c >= 0;
	say("빠른 클럭 칸 %02x: %s (%.1fms)\n", c, ok ? "준비됨, 펌웨어가 돈다" : "안 옴", now() - t);
	if (chatty)		/* 펌웨어의 기록에는 이 폰의 주소가 들 수 있어 평소에는 찍지 않는다 */
		chip_log();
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
	say("기능 2: %s (준비 칸 %02x, %.1fms)\n", ok ? "준비됨" : "안 됨", c, now() - t);
	if ((c = rw(0, 1, 0x1000E, 0)) < 0 || rw(1, 1, 0x1000E, c & 0x3E) < 0 || rw(1, 1, 0x1000D, 4) < 0 ||
	    rw(1, 1, 0x10008, 8) < 0 || wr(SDIOD + 0x24, 0xE0) || !ok || irq_on())
		return 1;
	return 0;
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

void chip_files(const char *f, const char *n)
{
	fw_len = (file(f, fw, sizeof(fw)) + 63) & ~63;
	nv_len = (file(n, nv, sizeof(nv) - 128) + 67) & ~63;	/* 끝 네 바이트는 길이를 적는 자리 */
	if (fw_len + nv_len > (int)RAMSIZE) {
		fprintf(stderr, "둘을 더하면 램보다 크다\n");
		exit(2);
	}
}

void key_file(const char *path, uint8_t *key)
{
	uint8_t b[128] = { 0 };

	if (file(path, b, sizeof(b)) != 68 || b[0] < 1 || b[0] > 32 || b[1] || b[2] || b[3]) {
		fprintf(stderr, "열쇠 파일의 꼴이 다르다\n");
		exit(2);
	}
	memcpy(key, b, 68);
	explicit_bzero(b, sizeof(b));
}

int chip_lock(void)
{
	int fd = open("/tmp/wifi.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);

	if (fd >= 0 && !flock(fd, LOCK_EX | LOCK_NB))
		return 0;
	printf("다른 프로그램이 와이파이 칩을 쓰고 있다\n");
	return -1;
}
