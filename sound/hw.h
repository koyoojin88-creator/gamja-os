// SPDX-License-Identifier: GPL-3.0-or-later
/* 소리 칩과 칩셋의 소리 회로. 시험 도구(snd.c)와 소리 프로그램(sound.c)이 함께 쓴다. 근거는 docs/hardware.md '소리' */
#ifndef HW_H
#define HW_H
#include <stdint.h>

#define HZ 44100
#define SEGS 64
#define SEG 4096
#define FRAMES (SEGS * SEG / 4)		/* 고리 한 바퀴의 표본 수. 1.486초 */
#define FENCE 100			/* 나가는 소리는 가장 클 때의 100분의 1(-40dB)을 넘기지 않는다. 귀로 확인한 크기가 여기까지다. 자료를 줄인 것과 소리 칩에서 줄인 것을 더해서 지킨다 */

extern volatile uint32_t *hw_ring;	/* 고리. 하나가 표본 한 쌍이고 아래 16비트가 왼쪽이다 */

int  hw_open(void);		/* 자리를 열고 이 회로를 혼자 쥔다. 0 이 아니면 실패 */
int  hw_on(void);		/* 소리 칩을 켠다. 모두 음소거한 채다. 쓴 값대로 읽히지 않는 칸의 수, 답이 없으면 -1 */
int  hw_start(int hz);		/* 고리를 처음부터 내보내기 시작한다. hw_ring 은 먼저 채워 둔다 */
int  hw_pos(void);		/* 지금 내보내는 자리(표본). 오류면 -1 */
int  hw_ready(int db);		/* 음소거한 채 이어폰 길을 잡는다. 박자가 돌고 나서 부른다. 되면 1 */
int  hw_level(int db);		/* 내는 동안 소리 칩의 크기를 바꾼다. 되면 1 */
int  hw_unmute(void);		/* 연다. hw_ready 뒤 50ms 를 쉬고 부른다. 되면 1 */
int  hw_mute(void);		/* 막는다. 확인하지 못하면 칩을 통째로 묶고 0 */
void hw_stop(void);		/* 내보내기를 멈추고 클럭과 핀을 되돌린다. 돌지 않을 때 불러도 된다 */
void hw_off(void);		/* 소리 칩을 리셋에 묶고 6MHz 를 멈춘다 */
long long hw_us(void);
#endif
