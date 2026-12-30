// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 저장 칩 로더. 리눅스 없이 저장 칩의 iOS 시스템 영역에서 파일을 읽는다. 칩에는 쓰지 않는다.
 *
 * 하는 일은 묶을 때(pack.py) 정한다. 파일은 여럿(대개 같은 것 두 벌)을 줄 수 있다.
 *   - 부팅 묶음을 함께 보냈으면: 파일을 모두 읽어 보고 크기·CRC·꼬리표를 적은 뒤, 읽기가 되든 안 되든 함께 온 묶음을 켠다(시험용).
 *   - 파일 경로만 주었으면: 차례로 읽어 꼬리표의 검사값이 맞는 첫째 것을 켠다. 하나도 없으면 켜지 않고 멈춘다.
 * 한 일은 화면에 영어로 짧게, REPORT 에 한국어로 자세히 남는다. 켜진 뒤 boot/report.sh 로 읽는다.
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include "boot.h"
#include "../nand/chip.h"
#include "../nand/find.h"

extern struct { char magic[4]; uint32_t at, size; char path[180]; } config;
_Noreturn void leave(uint32_t to);
static _Noreturn void halt(void) { for (;;) __asm__ volatile("wfi"); }

/* ---- gcc 가 부르는 것들 ---- */

void *memset(void *p, int c, size_t n)
{
	for (uint8_t *q = p; n--;)
		*q++ = c;
	return p;
}
void *memmove(void *to, const void *from, size_t n)
{
	uint8_t *p = to;
	const uint8_t *q = from;

	if (p <= q || p >= q + n) {
		if (!(((uintptr_t)p | (uintptr_t)q) & 3))
			for (; n >= 4; n -= 4, p += 4, q += 4)
				*(uint32_t __attribute__((may_alias)) *)p = *(const uint32_t __attribute__((may_alias)) *)q;
		while (n--)
			*p++ = *q++;
	} else
		while (n--)
			p[n] = q[n];
	return to;
}
void *memcpy(void *to, const void *from, size_t n) { return memmove(to, from, n); }
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int memcmp(const void *a, const void *b, size_t n)
{
	const uint8_t *p = a, *q = b;

	for (; n--; p++, q++)
		if (*p != *q)
			return *p - *q;
	return 0;
}
uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d)	/* 몫은 r0, 나머지는 r1. 이 CPU 에는 나눗셈 명령이 없다 */
{
	uint32_t q = 0, r = 0;

	for (int i = 31; d && i >= 0; i--) {
		r = r << 1 | (n >> i & 1);
		if (r >= d) {
			r -= d;
			q |= 1u << i;
		}
	}
	return (uint64_t)r << 32 | q;
}
uint32_t __aeabi_uidiv(uint32_t n, uint32_t d) { return __aeabi_uidivmod(n, d); }

/* ---- 화면(영어 한 줄씩)과 적는 글 ---- */

static uint32_t row = 24;		/* 위 16줄에는 shim.S 가 띠를 그린다 */

static void show(const char *s)
{
	/* 세 칸 다섯 줄 글꼴. 한 자리가 한 줄이고 숫자의 비트 셋이 점이다 */
	static const char font[][6] = {
		['A' - ' '] = "25755", ['B' - ' '] = "65656", ['C' - ' '] = "34443", ['D' - ' '] = "65556", ['E' - ' '] = "74647", ['F' - ' '] = "74644",
		['G' - ' '] = "34553", ['H' - ' '] = "55755", ['I' - ' '] = "72227", ['J' - ' '] = "11152", ['K' - ' '] = "55655", ['L' - ' '] = "44447",
		['M' - ' '] = "57755", ['N' - ' '] = "65555", ['O' - ' '] = "25552", ['P' - ' '] = "65644", ['Q' - ' '] = "25563", ['R' - ' '] = "65655",
		['S' - ' '] = "34216", ['T' - ' '] = "72222", ['U' - ' '] = "55557", ['V' - ' '] = "55552", ['W' - ' '] = "55775", ['X' - ' '] = "55255",
		['Y' - ' '] = "55222", ['Z' - ' '] = "71247", ['0' - ' '] = "75557", ['1' - ' '] = "26227", ['2' - ' '] = "71747", ['3' - ' '] = "71717",
		['4' - ' '] = "55711", ['5' - ' '] = "74717", ['6' - ' '] = "74757", ['7' - ' '] = "71111", ['8' - ' '] = "75757", ['9' - ' '] = "75717",
		['.' - ' '] = "00002", ['-' - ' '] = "00700",
	};
	volatile uint32_t *fb = (volatile uint32_t *)SCREEN;

	for (uint32_t x = 8; *s && x < 320 - 12; s++, x += 12) {
		const char *g = *s >= ' ' && *s <= 'Z' ? font[*s - ' '] : "";

		for (int i = 0; i < 15 && *g; i++)
			if ((g[i / 3] - '0') >> (2 - i % 3) & 1)
				for (int k = 0; k < 9; k++)
					fb[(row + i / 3 * 3 + k / 3) * 320 + x + i % 3 * 3 + k % 3] = 0x00DDA963;
	}
	row = row < 440 ? row + 22 : 24;
}

static volatile uint8_t *const report = (volatile uint8_t *)REPORT;
static uint32_t used;

static void out(char c)
{
	if (used < REPORTLEN - 9) {
		report[8 + used++] = c;
		*(volatile uint32_t *)(REPORT + 4) = used;
	}
}
static __attribute__((format(printf, 1, 2))) int printf(const char *f, ...)	/* %d %u %x %X %s 와 0 으로 채운 폭만 안다 */
{
	va_list v;

	va_start(v, f);
	for (; *f; f++) {
		char b[12];
		uint32_t n, wide = 0, base = 10;
		int i = 0;

		if (*f != '%') {
			out(*f);
			continue;
		}
		for (f++; *f >= '0' && *f <= '9'; f++)
			wide = wide * 10 + *f - '0';
		if (*f == 's') {
			for (const char *s = va_arg(v, const char *); *s; s++)
				out(*s);
			continue;
		}
		n = va_arg(v, uint32_t);
		if (*f == 'd' && (int32_t)n < 0) {
			out('-');
			n = -n;
		} else if (*f == 'x' || *f == 'X')
			base = 16;
		do
			b[i++] = (*f == 'X' ? "0123456789ABCDEF" : "0123456789abcdef")[n % base];
		while ((n /= base) || (uint32_t)i < (wide < 9 ? wide : 9));
		while (i)
			out(b[--i]);
	}
	va_end(v);
	return 0;
}
#define puts(s) printf("%s\n", s)

static void hex(const char *name, uint32_t v)	/* 화면에 "이름 1234ABCD" */
{
	char s[24];
	int n = 0;

	while (*name && n < 12)
		s[n++] = *name++;
	s[n++] = ' ';
	for (int i = 28; i >= 0; i -= 4)
		s[n++] = "0123456789ABCDEF"[v >> i & 15];
	s[n] = 0;
	show(s);
}

_Noreturn void fault(int kind, uint32_t pc, uint32_t where, uint32_t why)
{
	static const char *const name[] = { "", "UNDEFINED", "SVC", "FETCH FAULT", "DATA FAULT" };

	show(name[kind]);
	hex("PC", pc);
	hex("AT", where);
	hex("WHY", why);
	halt();
}
static _Noreturn void exit(int n)	/* 허락하지 않은 명령을 막았을 때만 온다 */
{
	hex("STOPPED", n);
	halt();
}

/* ---- 저장 칩 ---- */

static int stop;

#ifdef PAPER				/* QEMU 시험: 메모리에 둔 쪽들(files.py --selftest 가 만든 것)을 칩으로 삼는다 */
static uint32_t now;
static uint32_t us(void) { return now += 7; }
static int raw(int chip, uint32_t page, uint8_t *data, uint8_t *meta)
{
	const struct rec *r = (const struct rec *)0x60000000;

	for (; !memcmp(r->magic, "NPG1", 4); r++)
		if (r->chip == (uint32_t)chip && r->page == page) {
			memcpy(data, r->data, PAGE);
			memcpy(meta, r->meta, META);
			return r->state;
		}
	return NF_BLANK;
}
static int setup(void) { return 0; }
static int look_ids(void) { return 0; }
static void put_back(void) { }
#else
#ifdef FAKE
#define fflush(f) ((void)0)
#define _exit(n) exit(n)
#define atexit(f) ((void)f)
#ifndef BAD
#define BAD 0
#endif
static const char *getenv(const char *s) { (void)s; return BAD; }
static int strcmp(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a - *b; }
#include "../nand/test/fake.c"
#else
typedef volatile uint32_t reg;
static volatile uint8_t *buf = (volatile uint8_t *)BUF;

static uint32_t rd(int b, int r) { return *(reg *)(0x81200000 + b * 0x100000 + r); }
static void poke(int b, int r, uint32_t v) { *(reg *)(0x81200000 + b * 0x100000 + r) = v; }
static uint32_t gate(int n) { return ((reg *)0xBF100078)[n]; }
static void gate_wr(int n, uint32_t v) { ((reg *)0xBF100078)[n] = v; }
/* 통로 5·6 이 버스 0 의 자료·꼬리표, 7·8 이 버스 1 */
static uint32_t dma(int b, int k, int r) { return ((reg *)(0x87000000 + (5 + b * 2 + k) * 0x1000))[r]; }
static void dma_wr(int b, int k, int r, uint32_t v) { ((reg *)(0x87000000 + (5 + b * 2 + k) * 0x1000))[r] = v; }
static uint32_t irq_on(int i) { (void)i; return 0; }	/* 여기서는 인터럽트를 모두 막고 돈다. 리눅스는 켜질 때 스스로 정한다 */
static uint32_t us(void)	/* 24MHz 를 센다. 32비트가 한 바퀴 도는 178초 안에 다시 부르기만 하면 맞다 */
{
	static uint32_t last, left, all, on;
	uint32_t t = *(reg *)0xBF100200;

	left += on ? t - last : 0;
	on = 1;
	last = t;
	all += left / 24;
	left %= 24;
	return all;
}
static void usleep(uint32_t n) { uint32_t t = us(); while (us() - t < n) ; }
static int open_all(void) { return 0; }
#endif
#include "../nand/chip.c"
#endif

static uint32_t crc(const uint8_t *p, uint32_t n)
{
	static uint32_t t[256];
	uint32_t c = 0xFFFFFFFF;

	for (uint32_t i = 0; i < 256; i++) {
		t[i] = i;
		for (int k = 0; k < 8; k++)
			t[i] = t[i] & 1 ? t[i] >> 1 ^ 0xEDB88320 : t[i] >> 1;
	}
	while (n--)
		c = t[(c ^ *p++) & 255] ^ c >> 8;
	return ~c;
}

static int bundle(const uint8_t *b, uint32_t n);

/* pack.py seal 이 붙인 꼬리표 16바이트: "NBE1", 묶음의 크기, CRC-32, CRC-32 를 뒤집은 것 */
static int sealed(const uint8_t *b, uint32_t n)
{
	const uint32_t *t = (const uint32_t *)(b + n - 16);

	if (n < 16 || n % 4 || memcmp(t, "NBE1", 4) || t[1] != n - 16 || t[2] != ~t[3])
		return puts("  꼬리표가 없다"), 0;
	if (crc(b, n - 16) != t[2])
		return puts("  검사값이 다르다"), 0;
	return bundle(b, n - 16) ? puts("  온전한 묶음이다"), 1 : (puts("  부팅 묶음의 꼴이 아니다"), 0);
}

static uint32_t load(const char *path)	/* FILEAT 에 읽고 크기를 돌려준다. 안 되면 0 */
{
	struct nf_file f;
	uint32_t t0 = us(), t1;

	printf("%s\n", path);
	if (nf_open(path, &f))
		return printf("  찾지 못함: %s\n", nf_why), 0;
	if (!f.size || f.size > FILEMAX)
		return puts("  파일이 비었거나 너무 크다"), 0;
	t1 = us();
	hex("READ", f.size);
	if (nf_read(&f, 0, (void *)FILEAT, f.size))
		return printf("  읽지 못함: %s\n", nf_why), 0;
	printf("  찾는 데 %ums, 읽는 데 %ums, %u바이트, crc32 %08x\n", (t1 - t0) / 1000, ((uint32_t)us() - t1) / 1000, (uint32_t)f.size,
	       crc((const uint8_t *)FILEAT, f.size));
	return f.size;
}

static uint32_t fetch(int all)	/* 온전한 묶음을 찾으면 그 크기. all 이면 찾은 뒤에도 나머지를 읽어 본다 */
{
	uint32_t t0 = us(), n, good = 0;
	int old;

	show("OPEN");
	if (setup() || look_ids())
		puts("저장 칩이 답하지 않는다");
	else if ((old = nf_start(raw, 1)) < 0)	/* 낡은 목록도 받는다. 켜는 것은 검사값이 맞는 묶음뿐이다 */
		printf("열지 못함: %s\n", nf_why);
	else {
		printf("여는 데 %ums%s\n", ((uint32_t)us() - t0) / 1000, old ? ", 목록이 낡았다" : "");
		for (const char *p = config.path; *p && (all || !good); p += strlen(p) + 1) {
			int ok;

			n = load(p);
			ok = n && sealed((const uint8_t *)FILEAT, n);
			show(ok ? "GOOD COPY" : n ? "READ BUT NOT SEALED" : "READ FAILED");
			if (ok)
				good = n - 16;
		}
	}
	put_back();
#ifdef FAKE
	after();
#endif
	return good;
}

static int bundle(const uint8_t *b, uint32_t n)	/* port/loader/pack.py 가 만든 꼴인가 */
{
	const uint32_t *z = (const uint32_t *)(b + 0x20000);

	return n > 0x20040 && !memcmp(b + 0x10000, "\xD0\x0D\xFE\xED", 4) && z[9] == 0x016F2818 && z[11] - z[10] == n - 0x20000;
}

void main(uint32_t came)
{
	uint32_t good, from = came + config.at, n = config.size;

	memset((void *)REPORT, 0, 64);
	for (volatile uint32_t *p = (volatile uint32_t *)SCREEN; p < (volatile uint32_t *)SCREEN + 320 * 480; p++)
		*p = 0;
	show("GAMJA LOADER");
	printf("받은 자리 %x, 함께 온 묶음 %u바이트\n", came, n);
	config.path[sizeof(config.path) - 1] = config.path[sizeof(config.path) - 2] = 0;
	good = fetch(n != 0);
	if (!n) {
		from = FILEAT;
		n = good;
	}
	if (!bundle((const uint8_t *)from, n)) {
		puts("켤 묶음이 아니다");
		memcpy((void *)REPORT, "NBL1", 4);
		show("NOTHING TO BOOT");
		halt();
	}
	puts("넘긴다");
	show("BOOT");
	memcpy((void *)REPORT, "NBL1", 4);
	memmove((void *)LOAD, (const void *)from, n);
	leave(LOAD);
}
