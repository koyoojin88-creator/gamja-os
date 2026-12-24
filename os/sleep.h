// SPDX-License-Identifier: GPL-3.0-or-later
/* 깊은 잠. 설명은 sleep.c */
#ifndef SLEEP_H
#define SLEEP_H

int deep_ready(void);		/* 커널이 잠 표시를 받아 두어 깨어날 수 있다. 1·0 */
int deep_sleep(double *slept);	/* 잠들었다 깨면 0 과 잔 시간(초). 잠들지 못하면 -errno. CPU 를 보통 속도·전압으로 올린 뒤에만 부른다 */
#endif
