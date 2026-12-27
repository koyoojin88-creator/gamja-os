// SPDX-License-Identifier: GPL-3.0-or-later
/* 소리 프로그램 띄우고 거두기. 화면 관리자가 부른다. 설명은 sound.c */
#ifndef SOUND_H
#define SOUND_H
#include <sys/types.h>

int  sound_play(const char *name);	/* "bell" 이면 내고 "" 이면 그만둔다. 내고 있으면 멈추고 새로 낸다. 모르는 이름이면 -1 */
void sound_hold(int ms);		/* 이만큼은 새로 띄우지 않고 미룬다. 화면을 막 켰을 때 부른다 */
int  sound_busy(void);			/* 소리 회로가 켜져 있거나 곧 켠다. 이동안 CPU 속도를 낮추거나 깊은 잠에 들지 않는다 */
int  sound_reap(pid_t pid, int st);	/* 끝난 프로그램이 이것이면 1 */
int  sound_fd(void);			/* 끝나면 읽을 것이 생긴다. 안 돌면 -1 */
long long sound_due(void);		/* sound_tick 을 부를 때(ui_ms). 0 이면 없음 */
void sound_tick(void);
#endif
