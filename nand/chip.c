// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 저장 칩에서 쪽 하나를 읽는 회로 순서. 읽기만 한다. 홀로 짓지 않고 끼워 넣는다: 리눅스 도구는 nand.c, 로더는 boot/main.c.
 * 끼우는 쪽이 먼저 갖춰 둘 것: 칸 읽고 쓰기(rd, poke, gate, gate_wr, dma, dma_wr, irq_on), 시각 us(), 쉬기 usleep(),
 * 회로가 쓸 메모리 buf(물리 주소 BUF), 준비 open_all(), printf·puts·memset·memcpy·memcmp, 그만두기 exit(), 멈추라는 표시 stop.
 * 칩에 보내는 명령은 OPS 에 있는 것뿐이고 wr() 이 그 밖의 것을 막는다.
 */
typedef uint32_t __attribute__((may_alias)) word;
static const char *at = "";		/* 마지막으로 기다린 자리 */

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
	for (int i = SPAREAT / 4; i < (DATAAT + PAGE) / 4; i++)	/* 캐시 없는 메모리라 낱말로 옮긴다 */
		((volatile word *)buf)[i] = 0xA5A5A5A5;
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
	for (int i = 0; i < PAGE / 4; i++)
		((word *)r->data)[i] = ((volatile word *)buf)[DATAAT / 4 + i];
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

/* find.c 에 줄 읽기 함수 */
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
