// SPDX-License-Identifier: GPL-3.0-or-later
/* 흉내 저장 칩 제어기. nand.c 가 이 파일을 끼워 넣는다(-DFAKE). FAKE_BAD 로 고장을 고르고, 규칙을 어기면 끝 코드 9 로 죽는다.
 * 규칙: 클럭이 꺼진 회로를 건드리지 않는다 · 칩을 고르지 않고 명령하지 않는다 · 단계를 건너뛰지 않는다 · 되돌리고 끝낸다 */
static uint32_t R[2][0x900 / 4], G[64], D[2][2][8];
static uint8_t mem[BUFLEN] __attribute__((aligned(8)));
static volatile uint8_t *buf = mem;
static struct { int sel, step, sector, idat; uint32_t addr; long long ready, dmaend, reset; } S[2];
static long long now;
static int lastcmd[2];
static const char *bad_is;

static int bad(const char *s) { return bad_is && !strcmp(bad_is, s); }
static void foul(const char *s, int v) { printf("규칙 어김: %s (%x)\n", s, v); fflush(stdout); _exit(9); }
static long long us(void) { return now += 1; }
#define usleep(n) (now += (n))
static uint32_t gate(int n) { return G[n]; }

static void gate_wr(int n, uint32_t v)
{
	if (n != 0x26 && n != 0x27)
		foul("남의 클럭을 씀", n);
	if (!bad("gate") || !(v & 0xF))
		G[n] = v;
	if (v & 0x80000000) {
		memset(R[n - 0x26], 0, sizeof(R[0]));
		memset(&S[n - 0x26], 0, sizeof(S[0]));
	}
}

static uint32_t irq_on(int i) { return bad(i ? "irq1" : "irq0") ? i ? 0x8000 : 0x40000000 : 0; }

/* 쪽마다 다른 내용. 시험하는 쪽(run.sh)이 같은 식으로 견준다 */
static uint8_t want_byte(int chip, uint32_t page, int i) { return (chip * 53 + page * 7 + (page >> 8) * 11 + (page >> 16) * 13 + i * 31 + (i >> 8)) & 0xFF; }
static int blank(uint32_t p) { return p % 128 == 111; }

static uint32_t rd(int b, int r)
{
	uint32_t v = R[b][r / 4];
	int chip = b * 2 + (S[b].sel == 2);

	if ((G[0x26 + b] & 0xF) != 0xF || G[0x26 + b] >> 31)
		foul("꺼진 회로를 읽음", r);
	now++;
	switch (r) {
	case BYTE:
		if (lastcmd[b] == READID)
			return "\x98\xD7\x94\x32\x76\x56\x08\x00"[S[b].idat++ & 7] ^ (bad("id") && chip == 2 ? 0x11 : 0);
		return 0xE0;
	case PEND:
		if (S[b].step == 2 && (R[b][INTEN / 4] & 0x100) && now >= S[b].ready && !bad("busy"))
			v |= 0x100;
		if (S[b].step == 4 && now >= S[b].dmaend && !bad("nodata"))
			v |= 2;
		return v;
	case STAT:
		return bad("stat") && S[b].step == 4 ? 4 : 0;
	case ECCST:
		return bad("ecc") ? 8 : blank(S[b].addr) ? 0x40 : 0;
	case ECCRES:
		return S[b].sector++ == 3 ? 5 << 16 : bad("ecc") ? 1 : 1 << 16;
	}
	return v;
}

static void poke(int b, int r, uint32_t v)
{
	if ((G[0x26 + b] & 0xF) != 0xF || G[0x26 + b] >> 31)
		foul("꺼진 회로에 씀", r);
	now++;
	if (r == FSTAT || r == PEND) {
		R[b][r / 4] &= ~v;
		return;
	}
	R[b][r / 4] = v;
	if (r == CHIP) {
		if (v && ((v != 1 && v != 2) || S[!b].sel))
			foul("칩을 둘 이상 고름", v);
		S[b].sel = v;
	}
	if (r == CMD) {
		if (v != 0xFF && v != 0x90 && v != 0x70 && v != 0x3000 && v)
			foul("읽기가 아닌 명령", v);
		lastcmd[b] = v;
	}
	if (r == CTRL && v != 3)
		foul("받는 방향이 아님", v);
	if (r != GO || !v)
		return;
	if (!S[b].sel)
		foul("칩을 고르지 않고 시킴", v);
	if (bad("dead") && b == 1)
		return;
	if (v == 0x50)
		return;
	if (v == 1 && lastcmd[b] == 0xFF)
		S[b].reset = now + 5000;
	else if (now < S[b].reset)
		foul("리셋이 끝나기 전에 시킴", v);
	else if (v == 9 && lastcmd[b] == READID)
		S[b].idat = 0;
	else if (v == 0xB && lastcmd[b] == READ && R[b][NADDR / 4] == 4) {
		if (bad("cmd"))
			return;
		if (R[b][CFG / 4] != 0x60A2A || R[b][ECC / 4] != 0xF00 || R[b][ECCST / 4] != 0x68)
			foul("쪽 모양이 다름", R[b][CFG / 4]);
		S[b].addr = R[b][ADDR0 / 4] >> 16 | R[b][ADDR1 / 4] << 16;
		S[b].ready = now + 60;
		S[b].step = 1;
	} else if (v == 1 && lastcmd[b] == READST && S[b].step == 1)
		S[b].step = 2;
	else if (v == 1 && lastcmd[b] == 0 && S[b].step == 2 && now >= S[b].ready)
		S[b].step = 3;
	else
		foul("차례가 다름", v);
	R[b][FSTAT / 4] |= v;
}

static uint32_t dma(int b, int k, int r)
{
	now++;
	if (!r && bad("dmabusy") && !D[b][k][5])
		return 0x10000;
	if (!r && (D[b][k][0] & 0x30000) == 0x10000 && now >= S[b].dmaend && !bad("nodata") && !bad("dmastuck")) {
		D[b][k][0] = (D[b][k][0] & ~0x30000u) | (bad("dmaerr") ? 0x40000 : 0x80000);
		D[b][k][3] = bad("dmashort") ? 32 : 0;
	}
	return D[b][k][r];
}

static void dma_wr(int b, int k, int r, uint32_t v)
{
	int chip = b * 2 + (S[b].sel == 2);

	if (r) {
		D[b][k][r] = v;
		return;
	}
	if (v & 4)
		D[b][k][0] = 0x200000;
	else if (v & 0x180000 && !(v & 1))
		D[b][k][0] &= ~0x1C0000u;
	else if (v != 0x1C0009)
		D[b][k][0] = v & 0x18;
	else {
		uint32_t *e = (uint32_t *)(mem + (D[b][k][5] - BUF)), n = k ? 10 : 8192;

		if (S[b].step < 3 || R[b][CTRL / 4] != 3)
			foul("칩이 준비되기 전에 DMA", k);
		if (e[0] != D[b][k][5] + 32 || e[1] != 0x103 || e[3] != n || D[b][k][3] != n || e[8 + 1] ||
		    D[b][k][1] != (k ? 0u : 0x38u) || D[b][k][2] != 0x81200014u + b * 0x100000 + k * 4 || e[2] < BUF || e[2] - BUF + n > BUFLEN)
			foul("DMA 설정이 다름", k);
		for (uint32_t i = 0; i < n; i++)
			mem[e[2] - BUF + i] = want_byte(chip, S[b].addr, k ? 9000 + i : i);
		D[b][k][0] = 0x10000;
		S[b].dmaend = now + 400;
		S[b].step = 4;
	}
}

/* 끝날 때 되돌렸는지 본다 */
static void after(void)
{
	for (int b = 0; b < 2; b++)
		if (G[0x26 + b] != 0x10u * b || S[b].sel || R[b][INTEN / 4] || (D[b][0][0] | D[b][1][0]) & 0x30000)
			foul("되돌리지 않음", b);
}

static int open_all(void)
{
	bad_is = getenv("FAKE_BAD");
	G[0x25] = bad("nodma") ? 0 : 0xF;
	G[0x27] = 0x10;
	atexit(after);
	return 0;
}
