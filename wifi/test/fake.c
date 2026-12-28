/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * 흉내 와이파이 칩. 폰의 bus.c 자리에 넣어, 가상머신에서 wifi 와 wl 을 폰에서 쓰는 코드 그대로 돌린다.
 *
 * 칩의 램과 레지스터, 펌웨어의 명령, 보내도 되는 차례, 공유기를 흉내 낸다. 공유기 너머는 다른 네트워크 이름공간(FAKE_AP)의 장치 ap0 다.
 * 칩이 싫어할 일을 프로그램이 하면 "위반:" 을 찍는다. 시험은 /tmp/fake.cmd 에 한 줄씩 써서 고장을 낸다(command 를 본다).
 * 폰에서 본 것(docs/hardware.md)만큼만 맞다. 전기와 시간, 진짜 공유기가 하는 일은 흉내 내지 않는다.
 */
#include "../bus.h"
#include "../chip.h"
#include <fcntl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <sched.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>

#define WINDOW	12	/* 폰의 칩은 늘 받은 것보다 12 앞까지 열어 주었다 */
#define SLOTS	256
static struct { uint8_t b[4096]; int len; } q[SLOTS];	/* 폰으로 갈 글 */
static unsigned int head, tail, at;	/* at 은 지금 글에서 읽은 바이트 */
static uint8_t ram[RAMSIZE], csr[0x20], cccr[0x300];
static uint32_t reg[0x5000 / 4], win, status, mail;
static uint8_t want, max, tx, pmk[32];
static int power, runs, up, linked, kr, ev = -1, ep = -1, ap = -1, cmdfd = -1, armed;
static int glue = 1, pm, deaf, stall, held, badkey, absent, xz, dead, failx, fuzz, slow, stale, violations, rssi = -40;

double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

static void wrong(const char *f, ...)
{
	va_list a;

	violations++;
	fprintf(stderr, "위반: ");
	va_start(a, f);
	vfprintf(stderr, f, a);
	va_end(a);
	fputc('\n', stderr);
}

static void ring(void)
{
	if (armed && (status & 0xE0) && write(ev, &(uint64_t){ 1 }, 8) != 8)
		perror("eventfd");
}

/* 폰으로 갈 글을 줄에 세운다. body 는 머리 뒤의 내용 */
static void put(int way, const void *body, int n)
{
	int hdr = way ? 12 + rand() % 2 * 2 : 12, len = hdr + n, i;
	uint8_t *b = q[head % SLOTS].b;

	if (!runs || head - tail == SLOTS || len > 4096)
		return;
	memset(b, 0, 4096);
	b[4] = tx++;
	b[5] = way;
	b[7] = hdr;
	b[8] = held ? 0xFF : 0;
	b[9] = max;
	if (n)
		memcpy(b + hdr, body, n);
	if (fuzz && rand() % 100 < fuzz) {		/* 머리의 내용, 알림, 자료, 답을 아무렇게나 망가뜨린다 */
		for (i = 1 + rand() % 8; i; i--)
			b[4 + rand() % (len - 4)] = rand();
		if (rand() % 4 == 0)
			len = rand() % 100 ? 12 + rand() % 60 : rand() % 5000;
	}
	b[0] = len;
	b[1] = len >> 8;
	b[2] = ~len;
	b[3] = ~len >> 8;
	if (fuzz && rand() % 20000 < fuzz)
		b[rand() % 4] ^= 1 << rand() % 8;
	q[head++ % SLOTS].len = len;
	status |= 0x40;
	ring();
}

static void event(int type, int stat, int why, int flags)
{
	uint8_t e[92] = { 0 };

	e[12] = 0x88;
	e[13] = 0x6C;
	e[25] = 2;
	e[27] = flags;
	e[31] = type;
	e[35] = stat;
	e[39] = why;
	put(1, e, sizeof(e));
}

static void unlink_ap(int why)
{
	if (!linked)
		return;
	linked = 0;
	event(11, 0, why, 0);
	event(16, 0, 2, 0);
}

static void to_phone(const uint8_t *f, int n)
{
	static uint8_t b[2048];
	int skip = rand() % 3;		/* 네 바이트 머리 뒤에 펌웨어가 더 끼우는 낱말 */

	memset(b, 0xEE, sizeof(b));
	b[0] = 0x20;
	b[1] = b[2] = 0;
	b[3] = skip;
	memcpy(b + 4 + skip * 4, f, n);
	put(glue && linked && rand() % 4 == 0 ? 3 : 2, b, 4 + skip * 4 + n);	/* 묶기를 끄지 않고 붙으면 넷에 하나는 못 읽는 덩어리가 된다 */
}

static void command(char *c)
{
	int n = 0;
	char *v = strchr(c, ' ');

	if (v) {
		*v++ = 0;
		n = atoi(v);
	}
	if (!strcmp(c, "drop"))
		unlink_ap(8);
	else if (!strcmp(c, "deaf"))		/* 펌웨어가 멈춤: 아무 답도 없음 */
		deaf = n;
	else if (!strcmp(c, "stall"))		/* 보낼 차례를 안 늘려 줌 */
		stall = n;
	else if (!strcmp(c, "held"))		/* 자료를 보내지 말라는 표시 */
		held = n, put(1, NULL, 0);
	else if (!strcmp(c, "badkey"))
		badkey = n;
	else if (!strcmp(c, "absent"))		/* 공유기가 꺼짐 */
		absent = n;
	else if (!strcmp(c, "xz"))		/* 나라가 안 바뀜 */
		xz = n;
	else if (!strcmp(c, "dead"))		/* 앞으로 n 번 켜지지 않음 */
		dead = n;
	else if (!strcmp(c, "failx"))		/* 다음 전송 n 번이 끊김 */
		failx = n;
	else if (!strcmp(c, "slow"))		/* 명령마다 n ms 늦게 답하고 그 앞에 자료를 끼움 */
		slow = n;
	else if (!strcmp(c, "rssi"))		/* 신호 세기 */
		rssi = n;
	else if (!strcmp(c, "fuzz"))		/* 글의 n % 를 망가뜨림 */
		fuzz = n;
	else if (!strcmp(c, "cut")) {		/* 길이와 그 뒤집은 값이 안 맞는 글 */
		put(2, "잘린 글", 10);
		q[(head - 1) % SLOTS].b[2] ^= 0x10;
	} else if (!strcmp(c, "long")) {	/* 받는 칸보다 긴 길이를 대는 글 */
		uint8_t *b = q[head % SLOTS].b;

		put(2, "긴 글", 7);
		b[0] = 5000 & 0xFF;
		b[1] = 5000 >> 8;
		b[2] = ~b[0];
		b[3] = ~b[1];
		q[(head - 1) % SLOTS].len = 5000;
	} else if (!strcmp(c, "odd")) {		/* 머리는 맞고 내용이 짧거나 엉뚱한 자료와 알림 */
		uint8_t b[64];

		for (n = 0; n < 40; n++) {
			memset(b, 0xFF, sizeof(b));
			put(1 + (n & 1), b, n);
		}
		memset(b, 0, sizeof(b));
		b[16] = 0x88;			/* 공중에서 온 척하는 알림 */
		b[17] = 0x6C;
		put(2, b, 60);
		put(7, b, 60);
	} else
		wrong("모르는 시험 명령 %s", c);
	fprintf(stderr, "흉내: %s %d\n", c, n);
}

/* 바깥 일을 들여온다: 시험 명령과 공유기 쪽에서 온 글 */
static void outside(void)
{
	static char line[256];
	static int fill;
	uint8_t f[2048];
	char *e;
	int n;

	while ((n = read(cmdfd, line + fill, sizeof(line) - 1 - fill)) > 0) {
		fill += n;
		line[fill] = 0;
		while ((e = strchr(line, '\n'))) {
			*e = 0;
			command(line);
			memmove(line, e + 1, strlen(e + 1) + 1);
			fill = strlen(line);
		}
	}
	while (head - tail < SLOTS - 60 && (n = read(ap, f, sizeof(f))) > 0)
		if (linked && !deaf)
			to_phone(f, n);
}

static void answer(uint32_t op, uint32_t flags, const uint8_t *data, int n, int len)
{
	static uint32_t a[4 + 512];
	uint8_t *d = (uint8_t *)(a + 4);
	int bad = 0;

	memset(a, 0, sizeof(a));
	if (len > 2048 || n > 2048) {
		wrong("명령 %u 의 길이 %d", op, len);
		return;
	}
	memcpy(d, data, n);
	if (slow) {
		uint8_t f[60] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 2, 0, 0, 0, 0, 9, 0x88, 0xB5 };

		usleep(slow * 1000);
		for (int i = 0; i < 40; i++)	/* 답보다 앞선 자료. 버려지면 안 된다 */
			to_phone(f, 60);
	}
	if (op == 0)
		a[4] = 0x14E46C77;
	else if (op == 1)
		a[4] = 1;
	else if (op == 83)
		memcpy(d, kr ? "KR\0" : "XZ\0", 4);
	else if (op == 84) {
		if (up)
			wrong("켠 뒤에 나라를 바꿈");
		kr = !xz && !memcmp(d, "KR", 3);
	} else if (op == 2) {
		if (!kr)
			wrong("나라를 정하지 않고 켬");
		up = 1;
	} else if (op == 3) {
		unlink_ap(0);
		up = 0;
		stale = 1;
	} else if (op == 268)
		memcpy(pmk, d + 4, 32);
	else if (op == 52)
		unlink_ap(8);
	else if (op == 127)
		a[4] = rssi;
	else if (op == 162)
		a[4] = up;
	else if (op == 86)
		pm = d[0];
	else if (op == 98)
		a[4] = 0x14E4;
	else if (op == 217)
		for (a[4] = 13, bad = 13; bad; bad--)
			a[4 + bad] = bad;
	else if (op == 262 && !strcmp((char *)d, "ver"))
		strcpy((char *)d, "흉내 펌웨어");
	else if (op == 262 && !strcmp((char *)d, "cur_etheraddr"))
		memcpy(d, "\x02\x00\x00\x00\x00\x07", 6);
	else if (op == 262 && !strcmp((char *)d, "bus:txglom"))
		memcpy(d, &glue, 4);
	else if (op == 263 && !strcmp((char *)d, "bus:txglom"))
		memcpy(&glue, d + 11, 4);
	else if (op != 263 && op != 262 && op != 26 && op != 20 && op != 22 && op != 38 && op != 134 && op != 165)
		bad = 1;
	a[0] = op;
	a[1] = len;
	a[2] = (flags & 0xFFFF0000) | bad;
	a[3] = bad ? -23 : 0;
	put(0, a, 16 + len);
	if (op != 26 || stale)		/* 폰의 칩은 무선을 내린 뒤에는 이름을 줘도 아무 말이 없었다 */
		return;
	if (!up || !kr)
		wrong("켜지 않고, 또는 나라 없이 붙으려 함");
	if (pm != 2)
		wrong("절전을 켜지 않고 붙으려 함");
	if (linked)
		wrong("붙은 채로 또 붙으려 함");
	if (absent) {
		event(0, 3, 0, 0);
		return;
	}
	event(3, 0, 0, 0);
	event(7, 0, 0, 0);
	event(16, 0, 0, 1);
	event(0, 0, 0, 0);
	linked = 1;
	for (n = 0; n < 32 && pmk[n] == (uint8_t)(n * 7 + 1); n++)	/* run.sh 가 만드는 열쇠 */
		;
	if (badkey || n < 32)
		unlink_ap(15);
	else
		event(46, 6, 0, 18);
}

/* 폰이 보낸 글 */
static void from_phone(const uint8_t *b, int size)
{
	int len = b[0] | b[1] << 8;
	uint32_t c[4];

	if ((len ^ (b[2] | b[3] << 8)) != 0xFFFF || len < 12 || ((len + 63) & ~63) != size || b[7] != 12) {
		wrong("보낸 글의 머리 %02x%02x %02x%02x, 크기 %d", b[0], b[1], b[2], b[3], size);
		return;
	}
	if (b[4] != want)
		wrong("차례 %d 여야 하는데 %d", want, b[4]);
	if ((uint8_t)(max - b[4]) == 0 || (uint8_t)(max - b[4]) > WINDOW)
		wrong("허락한 차례 %d 를 넘어 %d 를 보냄", max, b[4]);
	want = b[4] + 1;
	if (deaf)
		return;
	if (!stall || b[5] == 0)
		max = want + WINDOW;
	if (b[5] == 0 && len >= 28) {
		memcpy(c, b + 12, 16);
		answer(c[0], c[2], b + 28, len - 28, c[1]);
	} else if (b[5] == 2 && len >= 16 + 14) {
		if (b[12] != 0x20 || b[15])
			wrong("자료의 머리 %02x %02x", b[12], b[15]);
		if (!linked)
			fprintf(stderr, "흉내: 끊긴 뒤에 온 자료\n");
		else if (held)
			wrong("보내지 말라고 했는데 자료를 보냄");
		else if (write(ap, b + 16, len - 16) != len - 16)
			perror("ap0");
		if (want % 8 == 0 && !stall)	/* 보낼 차례를 알리는 빈 글 */
			put(1, NULL, 0);
	} else {
		wrong("통로 %d 길이 %d", b[5], len);
	}
}

static uint32_t *word(uint32_t a)
{
	static uint32_t none;

	if (a < RAMSIZE)
		return (uint32_t *)(ram + (a & ~3u));
	if (a - BUS < sizeof(reg))
		return reg + (a - BUS) / 4;
	wrong("없는 자리 %08x", a);
	return &none;
}

int rw(int write, int fn, uint32_t addr, uint8_t v)
{
	if (!power) {
		wrong("꺼진 칩에 CMD52");
		return -1;
	}
	if (fn == 0 && addr < sizeof(cccr)) {
		if (write)
			cccr[addr] = v;
		return addr == 3 ? cccr[2] & (runs ? 6 : 2) : cccr[addr];
	}
	if (fn == 1 && addr < 0x8000)
		return *word(win | addr) >> addr % 4 * 8 & 0xFF;
	if (fn != 1 || addr < 0x10000 || addr >= 0x10020) {
		wrong("CMD52 기능 %d 자리 %05x", fn, addr);
		return -1;
	}
	addr -= 0x10000;
	if (write)
		csr[addr] = v;
	if (addr >= 0xA && addr <= 0xC)
		win = (csr[0xA] & 0x80) << 8 | csr[0xB] << 16 | (uint32_t)csr[0xC] << 24;
	return addr == 0xE ? csr[0xE] | (csr[0xE] & 0x28 || csr[0xE] & 1 || runs ? 0x40 : 0) | (runs && csr[0xE] & 0x10 ? 0x80 : 0) : csr[addr];
}

static void boot_fw(void)
{
	uint32_t len = nv_len / 4 - 1;

	if (memcmp(ram, fw, fw_len) || memcmp(ram + RAMSIZE - nv_len, nv, nv_len - 4) || *word(RAMSIZE - 4) != (len | ~len << 16)) {
		wrong("램에 든 펌웨어나 설정이 다름");
		return;
	}
	*word(RAMSIZE - 4) = 0;
	runs = glue = 1;
	pm = 0;
	max = WINDOW;
	mail = 0x00040008;
	status |= 0x80;
	put(1, NULL, 0);
	q[(head - 1) % SLOTS].b[7] = 12;
	q[(head - 1) % SLOTS].b[0] = 12;
	q[(head - 1) % SLOTS].b[2] = ~12;
}

int xfer(int write, int fn, uint32_t addr, uint32_t *buf, int len)
{
	uint32_t a = win | (addr & 0x7FFF), *p;
	int i;

	outside();
	if (!power || len <= 0 || len & 3 || (len >= 64 && len & 63)) {
		wrong("CMD53 전원 %d 길이 %d", power, len);
		return -1;
	}
	if (failx) {
		failx--;
		return -1;
	}
	if (fn == 2) {
		if (!runs || !(cccr[2] & 4)) {
			wrong("펌웨어 없이 기능 2 를 씀");
			return -1;
		}
		if (write) {
			from_phone((uint8_t *)buf, len);
			return 0;
		}
		memset(buf, 0, len);
		if (head == tail || deaf)
			return 0;
		i = tail % SLOTS;
		if (at + len <= sizeof(q[i].b))
			memcpy(buf, q[i].b + at, len);
		at += len;
		if ((int)at >= q[i].len) {
			tail++;
			at = 0;
		}
		return 0;
	}
	if ((addr & 0x7FFF) + len > 0x8000)
		wrong("창을 넘는 전송 %08x + %d", addr, len);
	for (i = 0; i < len / 4; i++, a += 4) {
		p = word(a);
		if (a == SDIOD + 0x20) {
			if (write)
				status &= ~buf[i];
			else
				buf[i] = deaf ? 0 : status;
		} else if (a == SDIOD + 0x4C && !write)
			buf[i] = mail;
		else if (write) {
			*p = buf[i];
			if (a == CPU_STATE && buf[i] == 0x10000 && !runs)
				boot_fw();
		} else
			buf[i] = *p;
	}
	return 0;
}

int bus_init(void)
{
	struct ifreq r = { .ifr_flags = IFF_TAP | IFF_NO_PI };
	struct epoll_event e = { .events = EPOLLIN };
	int here = open("/proc/self/ns/net", O_RDONLY), there = open(getenv("FAKE_AP") ?: "/run/netns/ap", O_RDONLY);

	srand(getenv("FAKE_SEED") ? atoi(getenv("FAKE_SEED")) : 1);
	strcpy(r.ifr_name, "ap0");
	mkfifo("/tmp/fake.cmd", 0600);
	cmdfd = open("/tmp/fake.cmd", O_RDWR | O_NONBLOCK | O_CLOEXEC);
	ev = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	ep = epoll_create1(EPOLL_CLOEXEC);
	if (here < 0 || there < 0 || setns(there, CLONE_NEWNET) || (ap = open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC)) < 0 ||
	    ioctl(ap, TUNSETIFF, &r) || setns(here, CLONE_NEWNET) || cmdfd < 0 || epoll_ctl(ep, EPOLL_CTL_ADD, ev, &e) ||
	    epoll_ctl(ep, EPOLL_CTL_ADD, ap, &e) || epoll_ctl(ep, EPOLL_CTL_ADD, cmdfd, &e)) {
		perror("흉내 칩");
		return -1;
	}
	close(here);
	close(there);
	return 0;
}

int bus_on(void)
{
	outside();
	if (dead) {
		dead--;
		return -1;
	}
	if (power)
		wrong("켜진 칩을 또 켬");
	/* 새로 켠 칩은 아무것도 기억하지 않는다. 램은 쓰레기로 채운다 */
	memset(ram, 0xA5, sizeof(ram));
	memset(csr, 0, sizeof(csr));
	memset(cccr, 0, sizeof(cccr));
	memset(reg, 0, sizeof(reg));
	head = tail = at = win = status = mail = 0;
	stale = runs = up = linked = kr = tx = want = max = armed = 0;
	reg[0] = 0x05264325;
	*word(SDIOD + 0xFFC) = 0x80D0;
	*word(ARM + 0xFFC) = 0x8250;
	*word(SOCRAM + 0xFFC) = 0x80E0;
	*word(CPU_STATE) = 1;
	*word(SOCRAM) = 0x62;
	power = 1;
	fprintf(stderr, "흉내: 켬\n");
	return 0;
}

void bus_off(void)
{
	if (power)
		fprintf(stderr, "흉내: 끔, 위반 %d\n", violations);
	power = runs = linked = 0;
}

void bus_drop(int later) { (void)later; wrong("밀리지 않은 자료를 뺌"); }
int bus_fd(void) { return ep; }

void bus_arm(void)
{
	armed = 1;
	if (cccr[4] != 7)
		wrong("칩의 인터럽트를 켜지 않고 기다림");
	outside();
	ring();
}

void bus_take(void)
{
	uint64_t n;

	armed = 0;
	if (read(ev, &n, 8) != 8)	/* 공유기나 시험 명령이 깨웠다 */
		n = 0;
}
