// SPDX-License-Identifier: GPL-3.0-or-later
/* find.c 를 맥에서 시험한다(files.py --selftest 가 짓고 부른다). find_test 칩파일 [경로 결과파일]... OLD=1 이면 낡은 목록도 받는다 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../find.h"

struct rec { char magic[4]; uint32_t chip, page, state; uint8_t fixed, pad, meta[NF_META]; uint32_t ecc; uint8_t data[NF_PAGE]; };
static struct rec *all;
static long count, reads;

static int page(int chip, uint32_t p, uint8_t *data, uint8_t *meta)
{
	if (chip < 0 || chip > 3 || p >= 4148 * 128)
		abort();
	reads++;
	for (long i = 0; i < count; i++)
		if (all[i].chip == (uint32_t)chip && all[i].page == p) {
			memcpy(data, all[i].data, NF_PAGE);
			memcpy(meta, all[i].meta, NF_META);
			return all[i].state;
		}
	return NF_BLANK;
}
int main(int c, char **a)
{
	FILE *f = fopen(a[1], "rb");
	int bad = 0, old;

	fseek(f, 0, SEEK_END);
	count = ftell(f) / (long)sizeof(*all);
	rewind(f);
	all = malloc(count * sizeof(*all));
	if (fread(all, sizeof(*all), count, f) != (size_t)count)
		return 3;
	fclose(f);
	if ((old = nf_start(page, getenv("OLD") != 0)) < 0)
		return printf("열지 못함: %s\n", nf_why), 1;
	printf("여는 데 %ld쪽%s\n", reads, old ? ", 낡은 목록" : "");
	for (int i = 2; i + 1 < c; i += 2) {
		struct nf_file n;
		uint8_t *b;

		reads = 0;
		if (nf_open(a[i], &n) || !(b = malloc(n.size + 1)) || nf_read(&n, 0, b, n.size)) {
			printf("%s: %s\n", a[i], nf_why);
			bad = 1;
			continue;
		}
		if (!nf_read(&n, n.size, b, 1) || (n.size > 9000 && (nf_read(&n, 5, b + 5, 9000) || nf_read(&n, n.size - 7, b + n.size - 7, 7))))
			return 4;
		f = fopen(a[i + 1], "wb");
		fwrite(b, 1, n.size, f);
		fclose(f);
		free(b);
	}
	return bad;
}
