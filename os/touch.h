// SPDX-License-Identifier: GPL-3.0-or-later
/* 3GS 터치 칩(N1) 드라이버. 커널 드라이버가 아니라 /dev/mem 으로 직접 다룬다. 설명은 touch.c */
#ifndef TOUCH_H
#define TOUCH_H
#include <stdint.h>

typedef struct { int id, state, x, y; } Finger;	/* x·y 는 칩 좌표 그대로 */
#define FINGER_ON(f) ((f).state == 3 || (f).state == 4)	/* 3 = 닿음, 4 = 움직임, 7·5·0 은 떨어지는 중 */
#define FINGER_W 5000	/* 칩 좌표: 왼쪽 아래가 0, 위로 갈수록 y 가 커진다 */
#define FINGER_H 7500

extern int t_verbose, t_mode, t_fast, t_slow;	/* 기록 찍기, SPI 모드(0·3), 펌웨어 속도 나누기, 보통 속도 나누기(24MHz 를 나눈다) */

int  touch_map(void);				/* 레지스터 자리 잡기. 0 이면 됨. 터치 칩의 클럭이 꺼져 있어도 전원 칩은 쓸 수 있다 */
int  touch_power(int on);			/* 전원·클럭. 0 이면 됨 */
void touch_reset(void);
int  touch_boot(const char *dir);		/* 전원부터 펌웨어·보정값·실행까지. 0 이면 됨 */
int  touch_ready(void);				/* 칩이 할 말이 있나(ATN) */
int  touch_read(Finger *f, int max);		/* 프레임 하나. 손가락 수, 없으면 -1 */
int  touch_talk(const uint8_t *tx, uint8_t *rx, int n, int divider);
int  touch_report(int id, uint8_t *out, int max);	/* 칩 정보. 길이, 실패 -1 */
int  touch_peek(uint32_t a, uint32_t *v);	/* 부트로더 상태에서 칩 메모리 읽기. 0 이면 됨 */
int  touch_light(int on);			/* 화면 뒤의 불. 0 이면 됨 */
int  touch_clocks_off(void);			/* 안 쓰는 회로의 클럭을 끈다. 0 이면 됨. touch_map 이 된 뒤에 부른다 */
int  touch_modem_off(void);			/* 통신 칩을 끈다. 이미 꺼져 있어도 0, 안 되면 -1 */
void touch_regs(const char *t);
int  touch_core(int low);			/* CPU 전압. 1 이면 1200mV, 0 이면 1300mV. 속도가 절반일 때만 낮춘다. 0 이면 됨 */
int  touch_half(void);				/* CPU 가 절반 속도인가. touch_map 이 된 뒤에 부른다 */
int  touch_rest(int on);			/* 1 이면 1200mV 에서 가장 낮은 단계로(USB 신호 회로를 끈 뒤에만), 0 이면 1200mV 로. 전원 돌보기만 부른다. 0 이면 됨 */
void touch_hold(int on);			/* 1 이면 다른 프로그램이 전압과 전원 칩을 만지지 못하게 잡는다. 깊은 잠 앞뒤로 */
int  touch_pmu(int r);				/* 전원 칩 레지스터 읽기, 실패 -1 */
uint32_t touch_clock(void);			/* 전원 칩의 시계로 셈한 지금 시각(1970년부터의 초). 못 읽으면 0 */
int  touch_alarm(uint32_t in);		/* 깊은 잠에 들었으면 in 초 뒤에 깨운다. 0 이면 지운다. 0 이면 됨 */
int  touch_pmu_wr(int r, int v);		/* 쓰기. 1 이면 됨. 아무 자리나 쓰지 않는다: 부르는 곳은 touch.c 와 battery.c 뿐 */
#endif
