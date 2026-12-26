/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 와이파이 칩까지 가는 길. 폰에서는 bus.c 가 SDIO 컨트롤러로, 가상머신 시험에서는 test/fake.c 가 흉내 칩으로 채운다 */
#ifndef BUS_H
#define BUS_H
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

int bus_init(void);		/* 자리만 잡는다. 칩은 그대로다. 0 이면 됨 */
int bus_on(void);		/* 통신 칩과 와이파이 칩을 켜고 부른다. 0 이면 됨 */
void bus_off(void);		/* 둘 다 끈다. 어떤 상태에서 몇 번을 불러도 된다 */
int rw(int write, int fn, uint32_t addr, uint8_t v);	/* CMD52: 한 바이트. 읽은 값, 실패 -1 */
int xfer(int write, int fn, uint32_t addr, uint32_t *buf, int len);	/* CMD53: 자료. 0 이면 됨 */
void bus_drop(int later);	/* 받는 칸에 남은 낱말 하나를 버린다. later 면 다음 자료가 온 때에 */
int bus_fd(void);		/* 칩이 부르면 읽을 수 있게 되는 파일 번호. 인터럽트를 못 쓰면 -1 */
void bus_arm(void);		/* 다음 부름을 받게 연다. 할 말이 남아 있으면 바로 또 부른다 */
void bus_take(void);		/* 온 부름을 치운다 */
double now(void);		/* ms */

extern int chatty;		/* 1 이면 하는 일을 낱낱이 찍는다(wl). chip.c 에 있다 */
#define say(...)	do { if (chatty) printf(__VA_ARGS__); } while (0)

/* 조건이 될 때까지 ms 동안만 기다린다. 64바이트가 오가는 데 0.02ms 쯤이라 처음 0.2ms 는 자지 않고 본다. 자면 묶음마다 0.1ms 넘게 늦는다 */
#define WAIT(ms, cond) ({ double t_ = now(), n_; int ok_; while (!(ok_ = !!(cond)) && (n_ = now()) < t_ + (ms)) if (n_ > t_ + 0.2) usleep(50); ok_ || (cond); })

#endif
