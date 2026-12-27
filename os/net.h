// SPDX-License-Identifier: GPL-3.0-or-later
/* 와이파이 켜고 끄기와 상태. 설명은 net.c */
#ifndef NET_H
#define NET_H
#include <sys/types.h>

/* 화면 관리자가 부른다 */
void net_first(void);			/* 화면 관리자가 떴다. 열쇠가 있으면 켠다 */
void net_want(int on);			/* 사용자가 켰다(1), 껐다(0) */
void net_screen(int on);		/* 화면이 켜졌다(1), 꺼졌다(0) */
int  net_busy(void);			/* 와이파이 프로그램이 아직 돈다. 이동안 CPU 속도를 낮추거나 깊은 잠에 들지 않는다 */
int  net_reap(pid_t pid, int st);	/* 끝난 프로그램이 와이파이면 1, 칩을 켜 둔 채 죽었으면 2, 아니면 0 */
int  net_fd(void);			/* 프로그램이 끝나면 읽을 것이 생긴다. 안 돌면 -1 */
long long net_due(void);		/* net_tick 을 부를 때(ui_ms). 0 이면 없음 */
void net_tick(void);

/* 화면 관리자와 와이파이 앱이 함께 쓴다 */
enum { NET_OFF, NET_NO_KEY, NET_FAIL, NET_REST, NET_START, NET_JOIN, NET_WAIT, NET_ADDR, NET_ON };	/* 앞의 셋이면 꺼져 있는 것이다 */
typedef struct {
	int state;
	int n;				/* NET_FAIL 이면 끝 코드, NET_WAIT 면 까닭(wifi.c 의 why 순서), NET_ADDR·NET_ON 이면 신호 세기(dBm) */
	int bars;			/* 1~3. 이어졌을 때만 */
} Net;
void net_look(Net *n);
#endif
