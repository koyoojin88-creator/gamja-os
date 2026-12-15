// SPDX-License-Identifier: GPL-3.0-or-later
/* 화면 회로(패널, MIPI, CLCD) 끄고 켜기. 설명은 lcd.c */
#ifndef LCD_H
#define LCD_H
#include <stdint.h>
int lcd_open(void);		/* 0 이면 됨 */
int lcd_off(void);		/* 화면 회로를 모두 끈다. 이미 꺼져 있으면 0. 아는 값이 아니면 아무것도 쓰지 않고 -1 */
int lcd_on(void);		/* 다시 켠다. 이미 켜져 있으면 0. 실패하면 -1(다시 불러도 된다) */
int lcd_is_on(void);
int lcd_cmd(int c);		/* 패널에 명령 하나. 0 이면 됨 */
int lcd_read(int type, int reg, uint8_t *b, int max);	/* 패널에서 읽기. 길이, 실패 -1 */
extern const char *lcd_why;	/* 마지막으로 실패한 자리 */
#endif
