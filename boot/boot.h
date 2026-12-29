/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 로더의 메모리 배치. start.S 와 main.c 가 함께 쓴다. 0x4fd00000 부터는 커널이 비켜 두는 자리라 켜진 뒤에도 남는다 */
#ifndef BOOT_H
#define BOOT_H
#define LOAD	0x41000000	/* iBSS 가 받은 것을 두고 뛰는 자리. 부팅 묶음도 여기로 옮겨 넘긴다 */
#define SCREEN	0x4FD00000	/* 320×480, 0x00RRGGBB */
#define REPORT	0x4FE80000	/* 한 일을 적는 글: "NBL1", 길이, 글. 켜진 뒤 리눅스에서 읽는다 */
#define REPORTLEN 0x10000
#define BUF	0x4FEF0000	/* 저장 칩 회로가 쓰는 자리(캐시 없음) */
#define TABLE	0x4FF00000	/* 페이지 표 16KB */
#define HOME	0x4FF04000	/* 로더가 옮겨 가 도는 자리 */
#define STACK	0x4FFF0000
#define FILEAT	0x48000000	/* 저장 칩에서 읽은 파일 */
#define FILEMAX	0x04000000
#endif
