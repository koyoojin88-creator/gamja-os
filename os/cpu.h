// SPDX-License-Identifier: GPL-3.0-or-later
/* CPU·메모리·버스 속도를 절반으로 낮추고 되돌리기. 설명은 cpu.c */
#ifndef CPU_H
#define CPU_H
int cpu_open(void);		/* 0 이면 됨 */
int cpu_slow(int on);		/* 1 절반(300MHz), 0 보통(600MHz). 이미 그 속도면 0. 아는 값이 아니면 아무것도 쓰지 않고 -1 */
int cpu_core_1300(void);	/* 1 이면 이 칩의 600MHz 전압이 1300mV. cpu_open 뒤에 부른다 */
int cpu_is_slow(void);		/* 1 절반, 0 보통, -1 모르는 값 */
#endif
