// SPDX-License-Identifier: GPL-3.0-or-later
/* 배터리 값 읽기와 USB 한도. 설명은 battery.c */
#ifndef BATTERY_H
#define BATTERY_H

enum { BAT_ALONE, BAT_IDLE, BAT_CHARGING, BAT_DONE, BAT_TIMEOUT, BAT_SHORT, BAT_HEAT };
/* USB 전원 없음, 있으나 충전 안 함, 충전 중, 다 참, 시간 초과로 멈춤, 충전 중이라지만 전기가 모자라 닳음, 온도가 벗어나 멈춤 */
typedef struct {
	int percent, mv, ma;		/* ma 는 들어가면 +, 나가면 - (1초 평균) */
	int mah, full_mah, temp;	/* 남은 양, 가득 찼을 때, 온도(0.1도) */
	int state;			/* BAT_* */
} Battery;

extern int b_verbose;
int battery_read(Battery *b);		/* 0 이면 됨 */
int battery_reg(int r);			/* 잔량계 값 한 바이트, 실패 -1 */
int battery_word(int r, int *v);	/* 잔량계 값 두 바이트. 0 이면 됨 */
int battery_power(void);		/* USB 전원이 들어오나. 1·0, 실패 -1 */
int battery_limit(void);		/* USB 에서 끌어 쓸 한도(mA), 모르는 값이면 -1 */
int battery_set_limit(int ma);		/* 100 부터 450 까지. 된 한도(mA)를 돌려준다. 모자란 전원이면 낮게 된다. 실패 -1 */
extern char battery_steps[96];		/* 마지막으로 올릴 때 칸마다 쓴 값과 읽힌 값 */
int battery_restart(void);		/* "다 참"으로 멈춘 충전을 새로 시작시킨다. 0 이면 됨 */
int battery_resume(void);		/* USB 입력이 멈춰 있으면 되돌린다. 0 이면 됨 */
int battery_adc(int ch);			/* 전원 칩으로 잰 전압(mV). 0 시스템, 4 배터리, 6 USB 데이터 선. 실패 -1 */
int battery_lines(int *dp, int *dm);	/* USB 데이터 선 두 개의 전압(mV). 0 이면 됨 */
int battery_charger(void);		/* 꽂힌 것이 벽 충전기인가. 1·0 */
int battery_open(void);			/* 레지스터 자리 잡기. battery_read 는 알아서 부른다 */
#endif
