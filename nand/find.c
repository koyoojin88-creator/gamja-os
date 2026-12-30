// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 저장 칩에서 파일을 찾는다. 아래에서 위로 VSVFL(불량 블록) → YAFTL(논리 쪽 번호) → LwVM(파티션) → HFS+(파일) 차례다.
 * 꼴의 근거는 files.py 머리글과 docs/hardware.md '저장 칩(NAND)' 절에 있다. files.py 와 다른 점:
 *   - 목록을 통째로 읽지 않고 나무를 타고 내려가 이름 하나만 찾는다. 그래서 몇십 쪽만 읽는다.
 *   - 눌러 담은 파일(decmpfs)은 풀지 않는다. 우리가 넣을 커널은 눌러 담지 않을 것이라 필요가 없다. 만나면 안 됨으로 답한다.
 *   - 한글 이름은 풀어쓴 꼴(NFD)로 주어야 한다. 심볼릭 링크는 따라가지 않는다.
 * 칩에서 온 값은 상했을 수 있으니 자리와 개수를 쓰기 전에 모두 범위를 본다.
 */
#include "find.h"

enum { CHIPS = 4, PPB = 128, BLOCKS = 4148, SPAN = CHIPS * PPB, PAGE = NF_PAGE, NODE = 32768 };
enum { INDEX = 0x04, DATA = 0x10, CLEAN = 0x20, VFL = 0x80 };
#define NONE 0xFFFFFFFFu

const char *nf_why = "";
#define FAIL(s) return nf_why = (s), -1

static uint32_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }
static uint64_t le64(const uint8_t *p) { return le32(p) | (uint64_t)le32(p + 4) << 32; }
static uint32_t be16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return be16(p) << 16 | be16(p + 2); }
static uint64_t be64(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static int same(const void *a, const void *b, uint32_t n)
{
	const uint8_t *p = a, *q = b;

	while (n--)
		if (*p++ != *q++)
			return 0;
	return 1;
}
static void copy(void *to, const void *from, uint32_t n)
{
	uint8_t *p = to;
	const uint8_t *q = from;

	while (n--)
		*p++ = *q++;
}

/* ---- AES-128 풀기(CBC). 열쇠 둘은 openiBoot 에 공개된 값이고 기기마다 같다 ---- */

static const uint32_t KEYS[2][4] = { { 0xAB42A792, 0xBF69C908, 0x12946C00, 0xA579CCD3 },	/* 관리 쪽 */
				     { 0x95AE5DF6, 0x426C900E, 0x58CC54B2, 0xCEEE78FC } };	/* 자료 쪽 */
static uint8_t inv[256];
static uint32_t td[4][256], sched[2][44];

static uint8_t mul(uint8_t a, uint8_t b)
{
	uint8_t r = 0;

	for (; b; b >>= 1, a = a << 1 ^ (a & 0x80 ? 0x1B : 0))
		if (b & 1)
			r ^= a;
	return r;
}
static uint32_t mix(uint32_t x)		/* 역 MixColumns 한 칸 */
{
	uint8_t a = x, b = x >> 8, c = x >> 16, d = x >> 24;

	return (uint32_t)(mul(a, 14) ^ mul(b, 11) ^ mul(c, 13) ^ mul(d, 9)) | (uint32_t)(mul(a, 9) ^ mul(b, 14) ^ mul(c, 11) ^ mul(d, 13)) << 8 |
	       (uint32_t)(mul(a, 13) ^ mul(b, 9) ^ mul(c, 14) ^ mul(d, 11)) << 16 | (uint32_t)(mul(a, 11) ^ mul(b, 13) ^ mul(c, 9) ^ mul(d, 14)) << 24;
}
static void aes_init(void)
{
	uint8_t box[256], p = 1, q = 1;

	do {				/* p 는 3 을 곱해 가고 q 는 그 역수다 */
		p ^= p << 1 ^ (p & 0x80 ? 0x1B : 0);
		q ^= q << 1;
		q ^= q << 2;
		q ^= q << 4;
		q ^= q & 0x80 ? 0x09 : 0;
		box[p] = q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4) ^ 0x63;
	} while (p != 1);
	box[0] = 0x63;
	for (int i = 0; i < 256; i++)
		inv[box[i]] = i;
	for (int i = 0; i < 256; i++) {
		uint32_t x = mix(inv[i]);

		for (int k = 0; k < 4; k++)
			td[k][i] = k ? x << 8 * k | x >> (32 - 8 * k) : x;
	}
	for (int k = 0; k < 2; k++) {
		uint32_t *w = sched[k];
		uint8_t rc = 1;

		for (int i = 0; i < 44; i++) {
			uint32_t t;

			if (i < 4) {
				w[i] = KEYS[k][i];
				continue;
			}
			t = w[i - 1];
			if (i % 4 == 0) {
				t = t >> 8 | t << 24;
				t = box[t & 255] | box[t >> 8 & 255] << 8 | box[t >> 16 & 255] << 16 | (uint32_t)box[t >> 24] << 24;
				t ^= rc;
				rc = rc << 1 ^ (rc & 0x80 ? 0x1B : 0);
			}
			w[i] = w[i - 4] ^ t;
		}
		for (int i = 4; i < 40; i++)
			w[i] = mix(w[i]);
	}
}
static void unlock(int key, uint32_t n, uint8_t *b)	/* 쪽 하나를 제자리에서 푼다. 시작 값은 번호 n 에서 나온다 */
{
	const uint32_t *w = sched[key];
	uint32_t prev[4];

	for (int i = 0; i < 4; i++)
		prev[i] = n = n & 1 ? n >> 1 ^ 0x80000061 : n >> 1;
	for (int at = 0; at < PAGE; at += 16) {
		uint32_t c[4], s[4], t[4];

		for (int i = 0; i < 4; i++)
			s[i] = (c[i] = le32(b + at + 4 * i)) ^ w[40 + i];
		for (int r = 9; r; r--) {
			for (int i = 0; i < 4; i++)
				t[i] = td[0][s[i] & 255] ^ td[1][s[(i + 3) & 3] >> 8 & 255] ^ td[2][s[(i + 2) & 3] >> 16 & 255] ^
				       td[3][s[(i + 1) & 3] >> 24] ^ w[4 * r + i];
			for (int i = 0; i < 4; i++)
				s[i] = t[i];
		}
		for (int i = 0; i < 4; i++) {
			uint32_t x = inv[s[i] & 255] | inv[s[(i + 3) & 3] >> 8 & 255] << 8 | inv[s[(i + 2) & 3] >> 16 & 255] << 16 |
				     (uint32_t)inv[s[(i + 1) & 3] >> 24] << 24;

			x ^= w[i] ^ prev[i];
			prev[i] = c[i];
			for (int k = 0; k < 4; k++)
				b[at + 4 * i + k] = x >> 8 * k;
		}
	}
}

/* ---- VSVFL ---- */

static nf_page page_of;
static uint32_t blocks, pool, control[3];
static uint16_t swap[CHIPS][820];		/* 예비 블록 pool+i 가 대신하는 블록 */
static uint8_t big[PAGE], meta[NF_META];

static int sys(int chip, uint32_t page, uint8_t *b)	/* 관리 쪽 */
{
	int s = page < BLOCKS * PPB ? page_of(chip, page, b, meta) : NF_BAD;

	if (s == NF_OK)
		unlock(0, page, b);
	return s;
}
static int sound(const uint8_t *b)
{
	uint32_t s = 0, x = 0;

	for (int i = 0; i < 510; i++) {
		s += le32(b + 4 * i);
		x ^= le32(b + 4 * i);
	}
	return s + 0xAABBCCDD == le32(b + 0x7F8) && (x ^ 0xAABBCCDD) == le32(b + 0x7FC);
}
static int open_vfl(void)
{
	uint32_t top = 0;

	for (int c = 0; c < CHIPS; c++) {
		uint32_t ring[4], usn = 0, b;
		int have = 0;

		for (b = 1; b <= 16; b++)
			if (sys(c, b * PPB, big) == NF_OK && meta[9] == VFL)
				break;
		if (b > 16)
			FAIL("관리 블록이 없다");
		for (int i = 0; i < 4; i++)
			ring[i] = le16(big + 0x68E + 2 * i);
		for (int i = 0; i < 4; i++)
			for (uint32_t p = 0; ring[i] < BLOCKS && p < PPB; p += 8) {
				int s = NF_BAD, ok = 0;

				/* 같은 글이 여덟 쪽에 되풀이된다. 하나가 상했으면 다음 것을 본다 */
				for (uint32_t k = 0; k < 8 && !ok; k++) {
					s = sys(c, ring[i] * PPB + p + k, big);
					if (s == NF_BLANK)
						break;
					ok = s == NF_OK && meta[9] == VFL && sound(big);
				}
				if (!ok && s == NF_BLANK)
					break;
				if (!ok || (have && le32(big) <= usn))
					continue;
				usn = le32(big);
				have = 1;
				if (le32(big + 0x6DA) != 0x10001)
					FAIL("칩을 묶는 방식이 0x10001 이 아니다");
				if (le16(big + 0x698) >= BLOCKS || BLOCKS - le16(big + 0x698) > 820 || (pool && le16(big + 0x698) != pool))
					FAIL("예비 블록의 자리가 이상하다");
				pool = le16(big + 0x698);
				for (uint32_t k = 0; k < BLOCKS - pool; k++)
					swap[c][k] = le16(big + 0x26 + 2 * k);
				if (usn >= top) {
					top = usn;
					blocks = le16(big + 0x696);
					for (int k = 0; k < 3; k++)
						control[k] = le16(big + 0x69A + 2 * k);
				}
			}
		if (!have)
			FAIL("검사합이 맞는 관리 정보가 없다");
	}
	if (!blocks || blocks > pool)
		FAIL("블록 수가 이상하다");
	return 0;
}
static uint32_t spot(uint32_t v, int *chip)
{
	static const uint8_t order[CHIPS] = { 0, 2, 1, 3 };	/* 버스를 번갈아 쓴다 */
	uint32_t b = v / SPAN;

	*chip = order[v % CHIPS];
	for (uint32_t i = 0; i < BLOCKS - pool; i++)
		if (swap[*chip][i] == b) {
			b = pool + i;
			break;
		}
	return b * PPB + v % SPAN / CHIPS;
}
static int vsys(uint32_t v, uint8_t *b)
{
	int c;
	uint32_t p = spot(v, &c);

	return sys(c, p, b);
}

/* ---- YAFTL ---- */

static uint32_t total, per, nindex, idx[4096];

#define UP(n) (((n) + PAGE - 1) / PAGE)
static int open_ftl(int old)	/* 0 됨, 1 낡은 목록으로 됨 */
{
	uint32_t best = 0, b = NONE, at, size, tp = 0, last = NONE;

	for (int i = 0; i < 3; i++)
		if (control[i] < blocks && vsys(control[i] * SPAN, big) == NF_OK && meta[9] == CLEAN && (b == NONE || le32(meta + 4) > best)) {
			best = le32(meta + 4);
			b = control[i];
		}
	if (b == NONE)
		FAIL("YAFTL 의 저장된 목록이 없다");
	for (at = 0;; at += size + 1) {
		if (at >= SPAN || vsys(b * SPAN + at, big) != NF_OK || meta[9] != CLEAN || !same(big, "CX01", 4)) {
			if (!old || last == NONE)
				FAIL("YAFTL 의 저장된 목록이 낡았다");
			at = last;	/* total 들은 아직 그 목록의 것이다 */
			break;
		}
		total = le32(big + 8);
		nindex = le16(big + 0x5C);
		tp = le16(big + 0x5E);
		per = le16(big + 0x60);
		if (!nindex || nindex > 4096 || !per || per > PAGE / 4 || tp > 8)
			FAIL("YAFTL 의 저장된 목록이 이상하다");
		size = 2 + 2 * tp + UP(nindex * 4) + UP(blocks) + UP(blocks * 2) + UP(blocks * 4) + 2 * UP(blocks * 2);
		/* 칩을 다시 쓰기 시작할 때 바로 뒤에 한 쪽이 더 적힌다. 비어 있으면 이것이 마지막 목록이다 */
		if (at + size < SPAN && vsys(b * SPAN + at + size, big) == NF_BLANK) {
			last = NONE;
			break;
		}
		last = at;
	}
	for (uint32_t i = 0; i < nindex; i++) {
		if (i % (PAGE / 4) == 0 && (vsys(b * SPAN + at + 2 + 2 * tp + i / (PAGE / 4), big) != NF_OK || meta[9] != CLEAN))
			FAIL("YAFTL 의 저장된 목록을 읽지 못했다");
		idx[i] = le32(big + i % (PAGE / 4) * 4);
	}
	return last != NONE;
}

struct slot { uint32_t what, used; uint8_t b[PAGE]; };	/* what 은 번호+1, 0 이면 빔 */
static struct slot tocs[2], pages[8];
static uint32_t tick;

static struct slot *pick(struct slot *s, int n, uint32_t what)	/* 든 칸, 없으면 가장 오래 안 쓴 칸 */
{
	struct slot *old = s;

	for (int i = 0; i < n; i++) {
		if (s[i].what == what) {
			old = s + i;
			break;
		}
		if (s[i].used < old->used)
			old = s + i;
	}
	old->used = ++tick;
	return old;
}
static const uint8_t *logical(uint32_t n)	/* 논리 쪽 하나. 적힌 적 없으면 0 으로 찬 쪽 */
{
	struct slot *p = pick(pages, 8, n + 1), *t;
	uint32_t i = n / per, v = NONE;
	int c, s;

	if (p->what == n + 1)
		return p->b;
	p->what = 0;
	if (n >= total || i >= nindex)
		return nf_why = "칩보다 뒤를 읽으려 한다", (void *)0;
	if (idx[i] != NONE) {
		t = pick(tocs, 2, i + 1);
		if (t->what != i + 1) {
			t->what = 0;
			if (idx[i] >= blocks * SPAN || vsys(idx[i], t->b) != NF_OK || meta[9] != INDEX || le32(meta) != i)
				return nf_why = "색인의 꼬리표가 다르다", (void *)0;
			t->what = i + 1;
		}
		v = le32(t->b + n % per * 4);
	}
	if (v == NONE) {
		for (int k = 0; k < PAGE; k++)
			p->b[k] = 0;
	} else {
		uint32_t q = v < blocks * SPAN ? spot(v, &c) : NONE;

		s = q < BLOCKS * PPB ? page_of(c, q, p->b, meta) : NF_BAD;
		if (s != NF_OK || le32(meta) != n || !(meta[9] & DATA))
			return nf_why = "논리 쪽을 읽지 못했다", (void *)0;
		unlock(1, n, p->b);
	}
	p->what = n + 1;
	return p->b;
}

/* ---- LwVM: 첫 파티션(System) ---- */

static uint32_t shift;
static uint16_t chunk[1024];
static uint64_t partlen;

static int open_part(void)
{
	static const uint8_t type[16] = { 0x6A, 0x90, 0x88, 0xCF, 0x8A, 0xFD, 0x63, 0x0A, 0xE3, 0x51, 0xE2, 0x48, 0x87, 0xE0, 0xB9, 0x8B };
	const uint8_t *h = logical(0);

	if (!h)
		return -1;
	if (!same(h, type, 16) || !le32(h + 40))
		FAIL("파티션 표(LwVM)가 아니다");
	if (le64(h + 512 + 48))
		FAIL("첫 파티션이 잠겨 있다");
	for (shift = 0; shift < 40 && (le64(h + 32) - 1) >> 10 >> shift; shift++)
		;
	if (shift < 13 || shift > 30)
		FAIL("파티션 표의 조각 크기가 이상하다");
	partlen = le64(h + 512 + 40) - le64(h + 512 + 32);
	for (int i = 0; i < 1024; i++)
		chunk[i] = 0;		/* 0 번 조각에는 표가 있어 파일이 들 수 없다 */
	for (int i = 1; i < 1024; i++)
		if (le16(h + 2048 + 2 * i) >> 12 == 0)
			chunk[le16(h + 2048 + 2 * i) & 0x3FF] = i;
	return 0;
}
static int part_read(uint64_t at, uint8_t *to, uint32_t n)
{
	if (at + n < at || at + n > partlen)
		FAIL("파티션을 벗어난다");
	while (n) {
		uint32_t in = at % PAGE, now = PAGE - in < n ? PAGE - in : n, c = at >> shift < 1024 ? chunk[at >> shift] : 0;
		const uint8_t *b;

		if (!c)
			FAIL("파티션 표에 없는 조각이다");
		b = logical(((uint64_t)c << shift | (at & ((1u << shift) - 1))) >> 13);
		if (!b)
			return -1;
		copy(to, b + in, now);
		to += now;
		at += now;
		n -= now;
	}
	return 0;
}

/* ---- HFS+ ---- */

struct tree { struct nf_file f; uint32_t node, root; uint8_t b[NODE]; };	/* 버퍼는 따로 둔다. 목록을 읽다가 조각 나무를 찾을 수 있다 */
static struct tree extents, catalog;
static uint32_t bs, bits;	/* 칸의 크기와 그 비트 수 */

static void set_fork(struct nf_file *f, const uint8_t *b, uint32_t id)
{
	f->size = be64(b);
	f->id = id;
	f->from = NONE;
	for (int i = 0; i < 16; i++)
		f->run[i / 2][i % 2] = be32(b + 16 + 4 * i);
}

/* 열쇠가 want 보다 작거나 같은 마지막 기록. 자료의 시작을 돌려주고, 없으면 0. 결과는 그 나무의 버퍼 안을 가리킨다 */
struct want { int (*cmp)(const struct want *, const uint8_t *key, uint32_t len); uint32_t id, block, n; uint16_t name[255]; };

static const uint8_t *tree_find(struct tree *t, const struct want *w, const uint8_t **key, uint32_t *left)
{
	uint32_t n = t->root;
	uint8_t *node = t->b;

	nf_why = "나무가 이상하다";
	for (int deep = 0; n && deep < 16; deep++) {
		uint32_t cnt, got = 0, len = 0;

		if (nf_read(&t->f, (uint64_t)n * t->node, node, t->node))
			return 0;
		nf_why = "나무가 이상하다";
		cnt = be16(node + 10);
		if ((node[8] && node[8] != 0xFF) || cnt > t->node / 8)
			return 0;
		for (uint32_t i = 0; i < cnt; i++) {
			uint32_t o = be16(node + t->node - 2 - 2 * i), e = be16(node + t->node - 4 - 2 * i);

			if (o < 14 || e > t->node || o + 6 > e || o + 2 + be16(node + o) + 4 > e)
				return 0;
			if (w->cmp(w, node + o + 2, be16(node + o)) > 0)
				break;
			got = o;
			len = e - o;
		}
		if (!got) {
			nf_why = "그런 파일이 없다";
			return 0;
		}
		cnt = 2 + be16(node + got);
		cnt += cnt & 1;
		if (cnt + 4 > len)
			return 0;
		if (node[8]) {
			*key = node + got;
			*left = len - cnt;
			return node + got + cnt;
		}
		n = be32(node + got + cnt);
	}
	return 0;
}
static int by_block(const struct want *w, const uint8_t *k, uint32_t len)	/* 조각 나무: 파일, 갈래, 시작 칸 */
{
	uint32_t id;

	if (len < 10)
		return 1;
	id = be32(k + 2);
	if (id != w->id)
		return id > w->id ? 1 : -1;
	if (k[0])
		return 1;	/* 자원 갈래(0xFF)는 자료 갈래(0) 뒤에 온다 */
	return be32(k + 6) > w->block ? 1 : be32(k + 6) < w->block ? -1 : 0;
}
static int by_name(const struct want *w, const uint8_t *k, uint32_t len)
{
	uint32_t n, c;

	if (len < 6 || (n = be16(k + 4)) * 2 + 6 > len)
		return 1;
	if (be32(k) != w->id)
		return be32(k) > w->id ? 1 : -1;
	for (uint32_t i = 0; i < n && i < w->n; i++)
		if ((c = be16(k + 6 + 2 * i)) != w->name[i])
			return c > w->name[i] ? 1 : -1;
	return n > w->n ? 1 : n < w->n ? -1 : 0;
}
static int inside(uint32_t (*run)[2], uint32_t b, uint32_t *at, uint32_t *more)	/* 조각들의 b 번째 칸이 어디인가 */
{
	for (int i = 0; i < 8 && run[i][1]; b -= run[i++][1])
		if (b < run[i][1]) {
			*at = run[i][0] + b;
			*more = run[i][1] - b;
			return 1;
		}
	return 0;
}
int nf_read(struct nf_file *f, uint64_t at, void *to, uint32_t n)
{
	uint8_t *p = to;

	if (at + n < at || at + n > f->size)
		FAIL("파일의 끝을 넘는다");
	while (n) {
		uint32_t b = at >> bits, in = at & (bs - 1), where, more, now;

		if (!inside(f->run, b, &where, &more) && !(f->from != NONE && b >= f->from && inside(f->more, b - f->from, &where, &more))) {
			struct want w = { .cmp = by_block, .id = f->id, .block = b };
			const uint8_t *k, *r;
			uint32_t left;

			if (f == &extents.f)
				FAIL("조각 나무가 조각났다");
			r = tree_find(&extents, &w, &k, &left);
			if (!r || left < 64 || be32(k + 4) != f->id || k[2])
				FAIL("파일의 조각을 찾지 못했다");
			f->from = be32(k + 8);
			for (int i = 0; i < 16; i++)
				f->more[i / 2][i % 2] = be32(r + 4 * i);
			if (b < f->from || !inside(f->more, b - f->from, &where, &more))
				FAIL("파일의 조각을 찾지 못했다");
		}
		now = more > (n >> bits) + 1 ? n : more * bs - in;
		if (now > n)
			now = n;
		if (part_read((uint64_t)where * bs + in, p, now))
			return -1;
		p += now;
		at += now;
		n -= now;
	}
	return 0;
}
static int open_tree(struct tree *t, const uint8_t *b, uint32_t id)
{
	uint8_t h[128];

	set_fork(&t->f, b, id);
	if (nf_read(&t->f, 0, h, sizeof(h)))
		return -1;
	t->root = be32(h + 16);
	t->node = be16(h + 32);
	if (h[8] != 1 || t->node < 512 || t->node > NODE || (t->node & (t->node - 1)))
		FAIL("나무의 머리가 이상하다");
	if (id == 4 && h[51] != 0xBC)
		FAIL("이름의 큰 글자와 작은 글자를 가리지 않는 파일 시스템이다");
	return 0;
}
int nf_start(nf_page read, int old)
{
	uint8_t h[512];

	page_of = read;
	pool = blocks = tick = 0;
	for (int i = 0; i < 8; i++)
		pages[i].what = pages[i].used = tocs[i % 2].what = tocs[i % 2].used = 0;
	aes_init();
	if (open_vfl() || (old = open_ftl(old)) < 0 || open_part() || part_read(1024, h, sizeof(h)))
		return -1;
	bs = be32(h + 40);
	if (h[0] != 'H' || (h[1] != 'X' && h[1] != '+') || bs < 512 || bs > 1 << 20 || (bs & (bs - 1)))
		FAIL("HFS+ 가 아니다");
	if (!(be32(h + 4) & 0x100))
		FAIL("파일 시스템이 닫히지 않았다");	/* 일지에만 있는 변경이 있을 수 있다. 일지는 읽지 않는다 */
	for (bits = 0; 1u << bits < bs; bits++)
		;
	return open_tree(&extents, h + 192, 3) || open_tree(&catalog, h + 272, 4) ? -1 : old;
}
static const uint8_t *lookup(struct want *w)	/* 목록에서 이름 하나 */
{
	const uint8_t *k, *r;
	uint32_t left;

	w->cmp = by_name;
	r = tree_find(&catalog, w, &k, &left);
	if (!r)
		return 0;
	if (by_name(w, k + 2, be16(k)))
		return nf_why = "그런 파일이 없다", (void *)0;
	if (be16(r) == 1 ? left < 88 : be16(r) != 2 || left < 248)
		return nf_why = "목록의 기록이 이상하다", (void *)0;
	return r;
}
static void ascii(struct want *w, const char *s) { while (*s) w->name[w->n++] = *s++; }

int nf_open(const char *path, struct nf_file *f)
{
	const uint8_t *s = (const uint8_t *)path, *r = 0;
	static struct want w;

	w.id = 2;
	while (*s) {
		if (*s == '/') {
			s++;
			continue;
		}
		if (r && be16(r) != 1)
			FAIL("그런 파일이 없다");
		for (w.n = 0; *s && *s != '/';) {	/* UTF-8 → UTF-16. 두 낱말짜리 글자(이모지)는 받지 않는다 */
			uint32_t c = *s++;
			int more = c < 0x80 ? 0 : c >> 5 == 6 ? 1 : c >> 4 == 14 ? 2 : -1;

			if (more < 0 || w.n == 255)
				FAIL("이름이 이상하다");
			for (c &= more == 2 ? 15 : more ? 31 : 127; more--; c = c << 6 | (*s++ & 63))
				if (*s >> 6 != 2)
					FAIL("이름이 이상하다");
			w.name[w.n++] = c == ':' ? '/' : c;	/* 이름 속의 / 는 : 로 보인다 */
		}
		if (!(r = lookup(&w)))
			return -1;
		w.id = be32(r + 8);
	}
	if (r && be16(r) == 2 && same(r + 48, "hlnkhfs+", 8)) {	/* 하드 링크: 숨은 폴더의 iNode번호 */
		uint32_t n = be32(r + 44), d = 1000000000;

		w.id = 2;
		w.n = 4;
		w.name[0] = w.name[1] = w.name[2] = w.name[3] = 0;
		ascii(&w, "HFS+ Private Data");
		if (!(r = lookup(&w)))
			return -1;
		w.id = be32(r + 8);
		w.n = 0;
		ascii(&w, "iNode");
		while (d > 1 && n < d)
			d /= 10;
		for (; d; d /= 10)
			w.name[w.n++] = '0' + n / d % 10;
		if (!(r = lookup(&w)))
			return -1;
	}
	if (!r || be16(r) != 2 || be16(r + 42) >> 12 != 8)
		FAIL("보통 파일이 아니다");
	if (r[41] & 0x20)
		FAIL("눌러 담은 파일이다");
	set_fork(f, r + 88, be32(r + 8));
	return 0;
}
