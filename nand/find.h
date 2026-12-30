/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 저장 칩(NAND)에서 iOS 시스템 영역의 파일을 찾아 읽는다. 읽기만 한다. 부팅 로더에서도 쓰게 표준 함수와 메모리 할당에 기대지 않는다 */
#ifndef FIND_H
#define FIND_H
#include <stdint.h>

enum { NF_PAGE = 8192, NF_META = 10 };
enum { NF_OK = 0, NF_BLANK = 1, NF_BAD = 2 };

/* 쪽 하나를 읽는다. 칩은 0~3(0·1 은 버스 0, 2·3 은 버스 1). data 는 8192, meta 는 10바이트. 암호는 풀지 않고 준다 */
typedef int (*nf_page)(int chip, uint32_t page, uint8_t *data, uint8_t *meta);

struct nf_file {
	uint64_t size;
	uint32_t run[8][2];		/* 조각: 시작 칸, 칸 수 */
	uint32_t id;
	uint32_t from, more[8][2];	/* 여덟을 넘는 조각은 그때그때 찾아 둔다. from 은 more 의 첫 칸 */
};

/* 모두 0 이면 됨, -1 이면 안 됨. 까닭은 nf_why.
 * old 가 0 이면 낡은 목록을 거절한다. 1 이면 마지막 목록으로 열고 1 을 돌려준다. 이때는 옛 내용이 섞여 나올 수 있어, 읽은 것을 검사값으로 따로 거를 때만 쓴다 */
int nf_start(nf_page read, int old);
int nf_open(const char *path, struct nf_file *f);			/* 맨 위부터의 경로. 앞의 / 는 있어도 없어도 된다 */
int nf_read(struct nf_file *f, uint64_t at, void *to, uint32_t n);	/* 끝을 넘으면 안 됨 */
extern const char *nf_why;
#endif
