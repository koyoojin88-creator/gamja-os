// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 저장 칩(NAND, 16GB)을 읽는 도구(폰의 리눅스에서 root 로 돈다). 읽기만 한다.
 *
 *   nand id                      칩 넷의 번호
 *   nand read 파일 칩 쪽 [개수]   잇달아 읽는다. 칩은 0~3(0·1 은 버스 0, 2·3 은 버스 1)
 *   nand sample 파일 개수         칩마다 고르게 떨어진 자리를 읽는다
 *   nand list 파일 목록           목록에 적힌 자리를 차례로 읽는다. 목록은 한 줄에 "칩 쪽", 4096줄까지
 *   nand get 파일 경로            iOS 시스템 영역의 파일 하나를 이름으로 찾아 꺼낸다(find.c). 이것만 암호를 풀어 그대로 적는다
 *
 * 칩에 보내는 명령은 OPS 의 넷뿐이다. 쓰기(80·10)와 지우기(60·D0)는 여기에 없고 넣지 않는다.
 * 파일은 권한 600 으로 만들고, get 말고는 한 쪽이 struct rec(머리 32바이트 + 8192바이트)다. 암호는 풀지 않는다(맥의 look.py 가 푼다).
 * 순서와 값의 근거는 docs/hardware.md '저장 칩(NAND)' 절에 있다.
 * 감자 OS 는 켤 때 이 회로의 클럭(0x26, 0x27)을 끈다. 읽는 동안만 켜고 처음 값으로 되돌린다. DMA 클럭(0x25)은 켜져 있는지 읽어 보기만 한다.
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
#include "find.h"

enum { PAGE = 8192, META = 10, SECTORS = 16, PAGES = 128, BLOCKS = 4148, CHIPS = 4 };
/* 저장 칩 제어기의 칸(버스마다 하나) */
enum { CFG = 0, CTRL = 4, STAT = 8, PEND = 0xC, INTEN = 0x10, DATA = 0x14, SPARE = 0x18, ON = 0x400, TIMING = 0x408, CHIP = 0x40C,
       GO = 0x410, CMD = 0x414, ADDR0 = 0x418, ADDR1 = 0x41C, NADDR = 0x420, NDATA = 0x424, FINT = 0x440, FSTAT = 0x444, BYTE = 0x448,
       WANT = 0x44C, ECC = 0x808, ECCRES = 0x80C, ECCST = 0x810, ECCINT = 0x814 };
enum { RESET = 0xFF, READID = 0x90, READST = 0x70, READ = 0x3000 /* 00, 주소, 30 */ };
static const uint32_t OPS[] = { RESET, READID, READST, READ };
#define SLOW 0xFFFFu			/* 가장 느린 박자. openiBoot 도 번호를 읽을 때 이 값을 쓴다 */
#define BUF 0x4FF00000u			/* 커널이 비켜 둔 화면 메모리 뒤. 소리 고리(0x4FE00000~0x4FE41000)와 겹치지 않는다 */
#define LIMIT 100000			/* 어느 기다림이든 0.1초 */
enum { CHAIN = 0, SPAREAT = 0x800, DATAAT = 0x1000, BUFLEN = 0x4000 };
enum { OK = 0, BLANK = 1, BADECC = 2, STUCK = 3 };

struct rec {
	char magic[4];			/* "NPG1" */
	uint32_t chip, page, state;	/* state 는 OK·BLANK·BADECC */
	uint8_t fixed, pad;		/* 고친 비트가 가장 많은 구역의 수 */
	uint8_t meta[META];
	uint32_t eccst;
	uint8_t data[PAGE];
};
_Static_assert(sizeof(struct rec) == 32 + PAGE, "머리는 32바이트다");

typedef volatile uint32_t reg;
static volatile sig_atomic_t stop;
static const char *at = "";		/* 마지막으로 기다린 자리 */

#ifdef FAKE
#include "test/fake.c"
#else
static reg *fmi[2], *clk, *vic[2], *cdma[2][2];
static volatile uint8_t *buf;

static uint32_t rd(int b, int r) { return fmi[b][r / 4]; }
static void poke(int b, int r, uint32_t v) { fmi[b][r / 4] = v; }
static uint32_t gate(int n) { return clk[0x78 / 4 + n]; }
static void gate_wr(int n, uint32_t v) { clk[0x78 / 4 + n] = v; }
static uint32_t dma(int b, int k, int r) { return cdma[b][k][r]; }
static void dma_wr(int b, int k, int r, uint32_t v) { cdma[b][k][r] = v; }
static uint32_t irq_on(int i) { return vic[i][0x10 / 4]; }

static long long us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

static void *map(int fd, uint32_t where, int n)
{
	void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, where);

	return p == MAP_FAILED ? NULL : p;
}

static int open_all(void)
{
	int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC), one = open("/tmp/nand.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	int ok = fd >= 0 && one >= 0 && !flock(one, LOCK_EX | LOCK_NB);

	ok = ok && (clk = map(fd, 0xBF100000, 4096)) && (buf = map(fd, BUF, BUFLEN));
	for (int b = 0; ok && b < 2; b++) {
		ok = (fmi[b] = map(fd, 0x81200000 + b * 0x100000, 4096)) && (vic[b] = map(fd, 0xBF200000 + b * 0x10000, 4096));
		for (int k = 0; ok && k < 2; k++)	/* 통로 5·6 이 버스 0 의 자료·꼬리표, 7·8 이 버스 1 */
			ok = (cdma[b][k] = map(fd, 0x87000000 + (5 + b * 2 + k) * 0x1000, 4096)) != NULL;
	}
	if (!ok)
		perror("자리를 열지 못했다");
	return ok ? 0 : -1;
}
#endif

static void spin(int n) { long long e = us() + n; while (us() < e) ; }

/* 제어기에 쓰는 길은 이것 하나다. 읽기에 쓰는 명령(OPS, 0 은 비우기)과 받는 방향(CTRL 3)이 아니면 쓰지 않고 끝낸다 */
static void put_back(void);
static void wr(int b, int r, uint32_t v)
{
	int ok = r != CMD || !v, known = r != CTRL || v == 3;

	for (unsigned i = 0; r == CMD && i < sizeof(OPS) / sizeof(*OPS); i++)
		ok |= v == OPS[i];
	if (ok && known)
		return poke(b, r, v);
	printf("허락하지 않은 명령이다: %x = %x. 그만둔다\n", r, v);
	put_back();
	exit(3);
}

static int wait_for(int b, int r, uint32_t mask, uint32_t want, const char *name)
{
	long long e = us() + LIMIT;

	at = name;
	while ((rd(b, r) & mask) != want)
		if (us() > e)
			return -1;
	return 0;
}

/* 몇 단계(명령, 주소, 읽기 준비)를 시키고 끝나기를 기다린 뒤 끝남 표시를 지운다 */
static int go(int b, uint32_t steps, const char *name)
{
	wr(b, GO, steps);
	if (wait_for(b, FSTAT, steps, steps, name))
		return -1;
	wr(b, FSTAT, steps);
	return 0;
}

static void quiet(int b)
{
	wr(b, FINT, 0);
	wr(b, INTEN, 0);
	wr(b, FSTAT, 0x31FFFF);
	wr(b, PEND, 0xF);
}

static void fresh(int b)	/* 제어기를 처음 상태로. 펌웨어도 읽을 때마다 이렇게 한다 */
{
	gate_wr(0x26 + b, gate(0x26 + b) | 0x80000000);
	spin(1);
	gate_wr(0x26 + b, gate(0x26 + b) & ~0x80000000);
	wr(b, ON, 1);
	wr(b, TIMING, SLOW);
	wr(b, ECCINT, 0);
	wr(b, CHIP, 0);
	quiet(b);
}

static void dma_idle(int b, int k) { dma_wr(b, k, 0, 2); dma_wr(b, k, 0, dma(b, k, 0) | 0x18); }

static void dma_stop(int b, int k)
{
	long long e = us() + 10000;

	if ((dma(b, k, 0) & 0x30000) == 0x10000) {
		dma_wr(b, k, 0, 4);
		while (!(dma(b, k, 0) & 0x200000) && us() < e)
			;
	}
	dma_idle(b, k);
	dma_wr(b, k, 0, dma(b, k, 0) | 0x180000);
}

/* 늘 칩 → 메모리 방향이다(설정의 비트 1 이 0) */
static void dma_go(int b, int k)
{
	volatile uint32_t *e = (volatile uint32_t *)(buf + CHAIN + k * 64);
	int n = k ? META : PAGE;

	for (int i = 0; i < 16; i++)
		e[i] = 0;
	e[0] = BUF + CHAIN + k * 64 + 32;
	e[1] = 0x103;			/* 마지막 토막 */
	e[2] = BUF + (k ? SPAREAT : DATAAT);
	e[3] = n;
	__sync_synchronize();
	dma_wr(b, k, 0, 2);
	dma_wr(b, k, 1, k ? 0 : 0x38);	/* 자료는 4바이트씩 여덟 번, 꼬리표는 1바이트씩 */
	dma_wr(b, k, 2, 0x81200000 + b * 0x100000 + (k ? SPARE : DATA));
	dma_wr(b, k, 3, n);
	dma_wr(b, k, 5, BUF + CHAIN + k * 64);
	dma_wr(b, k, 0, 0x1C0009);
}

static int dma_wait(int b, int k)
{
	long long e = us() + LIMIT;
	uint32_t v;

	at = k ? "꼬리표 DMA" : "자료 DMA";
	while (!((v = dma(b, k, 0)) & 0xC0000))
		if (us() > e)
			return -1;
	if (v & 0x40000)
		return at = "DMA 오류", -1;
	return dma(b, k, 3) ? at = "DMA 가 덜 받음", -1 : 0;
}

static int read_id(int chip, uint8_t id[8])
{
	int b = chip / 2, bad;
	uint32_t was;

	fresh(b);
	wr(b, CHIP, 1u << chip % 2);
	wr(b, CMD, RESET);
	bad = go(b, 1, "칩 리셋");
	usleep(50000);			/* 펌웨어도 50ms 쉰다 */
	if (!bad) {
		wr(b, CMD, READID);
		wr(b, ADDR0, 0);
		wr(b, NADDR, 0);
		bad = go(b, 9, "번호 명령");
	}
	was = rd(b, TIMING);
	wr(b, TIMING, 0);
	wr(b, NDATA, 0);
	for (int i = 0; !bad && i < 8; i++) {
		wr(b, GO, 0x50);
		spin(2);
		id[i] = rd(b, BYTE);
		wr(b, GO, 0);
	}
	wr(b, TIMING, was);
	wr(b, CHIP, 0);
	return bad;
}

static int steps(int b, int chip, uint32_t page, struct rec *r)
{
	uint32_t v;

	fresh(b);
	wr(b, ECCRES, 1);
	wr(b, ECCST, 0x68);
	wr(b, CFG, 10 << 2 | 10 << 8 | 0x60000 | 2);	/* 꼬리표 10바이트, 512바이트 구역 열여섯 */
	wr(b, ECC, 0xF00);
	wr(b, CHIP, 1u << chip % 2);
	/* 1. 쪽 번호를 주고 읽으라고 한다 */
	wr(b, ADDR1, page >> 16 & 0xFF);
	wr(b, ADDR0, page << 16);
	wr(b, NADDR, 4);
	wr(b, CMD, READ);
	if (go(b, 0xB, "읽기 명령") || wait_for(b, STAT, 4, 0, "회로가 빌 때"))
		return -1;
	/* 2. 칩이 안에서 다 읽었는지 상태로 묻는다 */
	wr(b, TIMING, rd(b, TIMING) & ~0x100000);
	wr(b, WANT, 0x4040);
	wr(b, CMD, READST);
	if (go(b, 1, "상태 명령"))
		return -1;
	quiet(b);
	wr(b, NDATA, 0);
	wr(b, GO, 0x50);
	wr(b, FINT, 0x20);
	wr(b, INTEN, 0x100);
	if (wait_for(b, PEND, 0x100, 0x100, "칩이 다 읽을 때"))
		return -1;
	wr(b, GO, 0);
	quiet(b);
	/* 3. 자료를 받는다 */
	wr(b, CMD, 0);
	if (go(b, 1, "자료로 돌아가기"))
		return -1;
	wr(b, INTEN, 2);
	wr(b, CTRL, 3);
	dma_go(b, 0);
	dma_go(b, 1);
	if (wait_for(b, PEND, 2, 2, "자료 받기") || wait_for(b, STAT, 4, 0, "오류 고치기"))
		return -1;
	wr(b, INTEN, 0);
	r->eccst = rd(b, ECCST);
	for (int i = 0; i < SECTORS; i++)
		if (!((v = rd(b, ECCRES)) & 1) && (v >> 16 & 31) > r->fixed)
			r->fixed = v >> 16 & 31;
	return dma_wait(b, 0) || dma_wait(b, 1) ? -1 : 0;
}

static int read_page(int chip, uint32_t page, struct rec *r)
{
	int b = chip / 2, bad;

	memset(r, 0, sizeof(*r));
	memcpy(r->magic, "NPG1", 4);
	r->chip = chip;
	r->page = page;
	if (chip < 0 || chip >= CHIPS || page >= BLOCKS * PAGES)
		return r->state = STUCK;
	for (int i = SPAREAT; i < DATAAT + PAGE; i++)
		buf[i] = 0xA5;
	bad = steps(b, chip, page, r);
	if (bad)
		printf("칩 %d 쪽 %x: '%s' 에서 멈췄다. STAT %x PEND %x FSTAT %x DMA %x %x\n", chip, page, at, rd(b, STAT), rd(b, PEND),
		       rd(b, FSTAT), dma(b, 0, 0), dma(b, 1, 0));
	dma_stop(b, 0);
	dma_stop(b, 1);
	quiet(b);
	wr(b, CHIP, 0);
	if (bad)
		return r->state = STUCK;
	__sync_synchronize();
	for (int i = 0; i < PAGE; i++)
		r->data[i] = buf[DATAAT + i];
	for (int i = 0; i < META; i++)
		r->meta[i] = buf[SPAREAT + i];
	return r->state = r->eccst & 0x40 ? BLANK : r->eccst & 8 ? BADECC : OK;
}

static uint32_t gate0[2];
static int on;

static void put_back(void)
{
	if (!on)
		return;
	for (int b = 0; b < 2; b++) {
		dma_stop(b, 0);
		dma_stop(b, 1);
		if ((gate(0x26 + b) & 0xF) == 0xF) {	/* 꺼진 회로를 건드리면 폰이 멈춘다 */
			quiet(b);
			poke(b, CHIP, 0);
		}
		gate_wr(0x26 + b, gate0[b]);
	}
	on = 0;
	printf("되돌림: 클럭 %x %x\n", gate(0x26), gate(0x27));
}

static int setup(void)
{
	if (open_all())
		return -1;
	if ((gate(0x25) & 0xF) != 0xF)
		return puts("DMA 클럭이 꺼져 있다. 켜지 않고 그만둔다"), -1;
	/* 우리는 인터럽트를 받지 않고 들여다본다. 커널이 켜 두었다면 받을 사람 없는 인터럽트가 쏟아진다 */
	if ((irq_on(0) & 0xC0000000) || (irq_on(1) & 0x78000))
		return puts("이 회로의 인터럽트가 켜져 있다. 그만둔다"), -1;
	for (int b = 0; b < 2; b++)
		for (int k = 0; k < 2; k++)
			if ((dma(b, k, 0) & 0x30000) == 0x10000)
				return puts("DMA 통로가 쓰이고 있다. 그만둔다"), -1;
	for (int b = 0; b < 2; b++)
		gate0[b] = gate(0x26 + b);
	on = 1;
	for (int b = 0; b < 2; b++)
		gate_wr(0x26 + b, gate0[b] | 0xF);
	usleep(1000);
	if ((gate(0x26) & 0xF) != 0xF || (gate(0x27) & 0xF) != 0xF)
		return puts("클럭이 켜지지 않는다"), -1;
	return 0;
}

static int look_ids(void)
{
	static const uint8_t want[4] = { 0x98, 0xD7, 0x94, 0x32 };	/* iOS 장치 트리의 device-readid */
	int good = 0;

	for (int c = 0; c < CHIPS; c++) {
		uint8_t id[8] = { 0 };

		if (read_id(c, id)) {
			printf("칩 %d: '%s' 에서 답이 없다\n", c, at);
			continue;
		}
		printf("칩 %d:", c);
		for (int i = 0; i < 8; i++)
			printf(" %02X", id[i]);
		good += !memcmp(id, want, 4);
		puts(memcmp(id, want, 4) ? " (알던 번호가 아니다)" : "");
	}
	return good == CHIPS ? 0 : -1;
}

static int spot[4096][2];

/* 줄 수를 돌려준다. 꼴이 다른 줄이 하나라도 있으면 0 */
static int load(const char *name)
{
	FILE *f = fopen(name, "re");
	char line[64], end;
	int n = 0;

	if (!f)
		return perror(name), 0;
	while (fgets(line, sizeof(line), f)) {
		if (n == 4096 || sscanf(line, "%d %d %c", &spot[n][0], &spot[n][1], &end) != 2) {
			printf("목록 %d번째 줄이 이상하다\n", n + 1);
			n = 0;
			break;
		}
		n++;
	}
	fclose(f);
	return n;
}

static int seen, stuck;

static int raw(int chip, uint32_t page, uint8_t *data, uint8_t *meta)
{
	static struct rec r;
	int s = stop || stuck ? STUCK : read_page(chip, page, &r);

	seen++;
	stuck |= s == STUCK;		/* 회로가 답하지 않으면 더 읽지 않는다 */
	memcpy(data, r.data, PAGE);
	memcpy(meta, r.meta, META);
	return s == OK ? NF_OK : s == BLANK ? NF_BLANK : NF_BAD;
}

static int get(int fd, const char *path)
{
	static uint8_t b[64 * 1024];
	struct nf_file f;
	long long t0 = us(), t1;
	int first;

	if (nf_start(raw))
		return printf("열지 못함: %s\n", nf_why), -1;
	first = seen;
	t1 = us();
	if (nf_open(path, &f))
		return printf("찾지 못함: %s\n", nf_why), -1;
	printf("여는 데 %d쪽 %lldms, 찾는 데 %d쪽 %lldms\n", first, (t1 - t0) / 1000, seen - first, (us() - t1) / 1000);
	first = seen;
	t1 = us();
	for (uint64_t at = 0; at < f.size; at += sizeof(b)) {
		uint32_t n = f.size - at < sizeof(b) ? f.size - at : sizeof(b);

		if (nf_read(&f, at, b, n))
			return printf("읽지 못함: %s\n", nf_why), -1;
		if (write(fd, b, n) != (ssize_t)n)
			return perror("쓰기"), -1;
	}
	printf("%llu바이트, %d쪽 %lldms\n", (unsigned long long)f.size, seen - first, (us() - t1) / 1000);
	return 0;
}

static void bye(int s) { (void)s; stop = 1; }

int main(int c, char **a)
{
	static struct rec r;
	static const char *const name[] = { "읽음", "빈 쪽", "고치지 못함" };
	int rdp = c >= 5 && c <= 6 && !strcmp(a[1], "read"), smp = c == 4 && !strcmp(a[1], "sample"), lst = c == 4 && !strcmp(a[1], "list"), one = c == 4 && !strcmp(a[1], "get"), bad, fd = -1, most = 0, n, i, tally[3] = { 0 };
	long long t0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (!rdp && !smp && !lst && !one && (c != 2 || strcmp(a[1], "id")))
		return puts("쓰는 법: nand id | nand read 파일 칩 쪽 [개수] | nand sample 파일 개수 | nand list 파일 목록 | nand get 파일 경로"), 2;
	n = one ? 1 : lst ? load(a[3]) : smp ? atoi(a[3]) : c == 6 ? atoi(a[5]) : 1;
	if (n < 1 || n > 4096)
		return puts("개수는 1 부터 4096 까지다"), 2;
	if ((rdp || smp || lst || one) && (fd = open(a[2], O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)) < 0)
		return perror(a[2]), 1;
	for (i = 1; i < 16; i++)
		if (i != SIGKILL && i != SIGILL && i != SIGFPE)
			signal(i, i == SIGSEGV || i == SIGBUS || i == SIGABRT ? SIG_DFL : bye);	/* 한 쪽을 마치고 그만둔다 */
	t0 = us();
	bad = setup() || look_ids();
	if (!bad && one)
		bad = get(fd, a[3]);
	for (i = 0; !bad && !one && fd >= 0 && i < n && !stop; i++) {
		/* 고른 자리: 칩을 돌아가며, 블록은 끝까지 고르게, 블록 안의 쪽은 흩어서 */
		uint32_t blk = (uint64_t)(i / CHIPS) * BLOCKS / ((n + CHIPS - 1) / CHIPS), page = blk * PAGES + i * 37 % PAGES;
		int s = lst ? read_page(spot[i][0], spot[i][1], &r) :
			read_page(smp ? i % CHIPS : atoi(a[3]), smp ? page : strtoul(a[4], NULL, 0) + i, &r);

		if (s == STUCK || write(fd, &r, sizeof(r)) != sizeof(r)) {
			bad = -1;
			break;
		}
		tally[s]++;
		most = r.fixed > most && s == OK ? r.fixed : most;
	}
	put_back();
	if (fd >= 0 && !one) {
		for (int s = 0; s < 3; s++)
			printf("%s %d, ", name[s], tally[s]);
		printf("한 구역에서 고친 비트는 많아야 %d. %lldms\n", most, (us() - t0) / 1000);
	}
	if (fd >= 0 && close(fd))
		bad = -1;
	puts(bad || stop ? "실패" : "됨");
	return bad || stop ? 1 : 0;
}
