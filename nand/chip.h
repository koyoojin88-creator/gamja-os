/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 저장 칩 제어기의 칸과 쪽 하나의 꼴. nand.c(리눅스)와 boot/main.c(로더)가 함께 쓴다 */
#ifndef CHIP_H
#define CHIP_H
#include <stdint.h>

enum { PAGE = 8192, META = 10, SECTORS = 16, PAGES = 128, BLOCKS = 4148, CHIPS = 4 };
/* 저장 칩 제어기의 칸(버스마다 하나) */
enum { CFG = 0, CTRL = 4, STAT = 8, PEND = 0xC, INTEN = 0x10, DATA = 0x14, SPARE = 0x18, ON = 0x400, TIMING = 0x408, CHIP = 0x40C,
       GO = 0x410, CMD = 0x414, ADDR0 = 0x418, ADDR1 = 0x41C, NADDR = 0x420, NDATA = 0x424, FINT = 0x440, FSTAT = 0x444, BYTE = 0x448,
       WANT = 0x44C, ECC = 0x808, ECCRES = 0x80C, ECCST = 0x810, ECCINT = 0x814 };
enum { RESET = 0xFF, READID = 0x90, READST = 0x70, READ = 0x3000 /* 00, 주소, 30 */ };
static const uint32_t OPS[] = { RESET, READID, READST, READ };
#define SLOW 0xFFFFu			/* 가장 느린 박자. openiBoot 도 번호를 읽을 때 이 값을 쓴다 */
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
#endif
