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
 * 회로를 다루는 순서는 chip.c 에 있고 로더(boot/)와 함께 쓴다. 칩에 보내는 명령은 OPS(chip.h)의 넷뿐이다. 쓰기(80·10)와 지우기(60·D0)는 여기에 없고 넣지 않는다.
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
#include "chip.h"

#define BUF 0x4FF00000u			/* 커널이 비켜 둔 화면 메모리 뒤. 소리 고리(0x4FE00000~0x4FE41000)와 겹치지 않는다 */
typedef volatile uint32_t reg;
static volatile sig_atomic_t stop;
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

#include "chip.c"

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

static int get(int fd, const char *path)
{
	static uint8_t b[64 * 1024];
	struct nf_file f;
	long long t0 = us(), t1;
	int first;

	if (nf_start(raw, 0))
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
