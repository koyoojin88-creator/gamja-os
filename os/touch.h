// SPDX-License-Identifier: GPL-3.0-or-later
/* 3GS 터치 칩(Zephyr2) 드라이버. 커널 드라이버가 아니라 /dev/mem 으로 직접 다룬다. 설명은 touch.c */
#ifndef TOUCH_H
#define TOUCH_H
#include <stdint.h>

typedef struct { int id, state, x, y; } Finger;	/* x·y 는 칩 좌표 그대로 */
#define T_DOWN 3	/* 리눅스 apple_z2.c: 3 = 닿음, 4 = 움직임, 그 밖은 떨어짐 */
#define T_MOVE 4

extern int t_verbose, t_mode, t_fast, t_slow;	/* 기록 찍기, SPI 모드(0·3), 펌웨어 속도 나누기, 보통 속도 나누기(24MHz 를 나눈다) */

int  touch_map(void);				/* 레지스터 자리 잡기. 0 이면 됨 */
int  touch_power(int on);			/* 전원·클럭. 0 이면 됨 */
void touch_reset(void);
int  touch_boot(const char *dir);		/* 전원부터 펌웨어·보정값·실행까지. 0 이면 됨 */
int  touch_ready(void);				/* 칩이 할 말이 있나(ATN) */
int  touch_read(Finger *f, int max);		/* 프레임 하나. 손가락 수, 없으면 -1 */
int  touch_talk(const uint8_t *tx, uint8_t *rx, int n, int divider);
int  touch_report(int id, uint8_t *out, int max);	/* 칩 정보. 길이, 실패 -1 */
void touch_regs(const char *t);
int  touch_pmu(int r);
#endif
