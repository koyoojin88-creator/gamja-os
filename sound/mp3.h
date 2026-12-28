// SPDX-License-Identifier: GPL-3.0-or-later
/* MP3 파일을 푸는 프로세스를 따로 띄운다. 푼 소리는 44100Hz, 16비트, 좌우로 파이프에 나온다. */
#ifndef MP3_H
#define MP3_H
#include <sys/types.h>

struct mp3 {			/* 푸는 쪽이 적고 부른 쪽이 읽는다 */
	volatile int total;	/* 곡의 길이(ms). 풀 수 있는 곳이 없으면 0 */
};

/* from(ms)부터 푼다. 회로를 열기 전에 부른다. 푸는 쪽은 권한을 내려놓고 돌고, 부른 쪽이 죽으면 함께 죽는다. 파이프를 돌려주고 실패하면 -1 */
int mp3_open(const char *path, int from, struct mp3 **info, pid_t *pid);
#endif
