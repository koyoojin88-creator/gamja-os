/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 와이파이 칩과 주고받는 말. 설명은 chip.c */
#ifndef CHIP_H
#define CHIP_H
#include "bus.h"

/* 칩 안 버스. 부품마다 0x1000 씩이고 이 칩은 여기서 멈춘다(SOCRAM 뒤는 읽으면 깨진다) */
#define BUS	0x18000000u
#define SDIOD	(BUS + 0x2000)
#define ARM	(BUS + 0x3000)
#define SOCRAM	(BUS + 0x4000)
#define CPU_STATE (ARM + 0xF98)	/* 비트 0 이 1 이면 칩의 CPU 가 리셋에 묶여 있다 */
#define RAMSIZE	0x60000u
#define FRAME	1518		/* 이더넷 글 하나의 가장 긴 길이 */

extern uint32_t fw[RAMSIZE / 4], nv[1024];	/* 펌웨어와 설정. 64 의 배수로 채워 둔다 */
extern int fw_len, nv_len;
extern uint32_t pkt[1024];	/* 방금 받은 글 */
extern int waiting;		/* 펌웨어가 보낼 글이 있다고 알렸다 */
extern int broken;		/* 칩과 말이 끊겼다. 처음부터 다시 켜야 한다 */
extern struct seen { int irq, look, missed, idle, data, bad; } seen;	/* 센 것: 인터럽트, 들여다봄, 놓침, 헛울림, 자료 글, 꼴이 달라 버린 글 */
extern struct net { int linked, named, keyed, lost, by, why; } net;	/* 붙은 상태. named 는 0, keyed 는 6 이 좋은 값이고 -1 은 아직. by 는 끊었다는 알림의 종류 */
extern void (*on_data)(const uint8_t *frame, int len);	/* 온 이더넷 글을 받을 곳 */

int chip_lock(void);		/* 두 프로그램이 칩을 같이 만지지 않게 잠근다. 0 이면 됨 */
void chip_files(const char *fw, const char *nv);	/* 두 파일을 읽는다. 안 되면 끝낸다 */
void key_file(const char *path, uint8_t *key);		/* 열쇠 68바이트를 읽는다. 안 되면 끝낸다 */
int rd(uint32_t addr, uint32_t *v);	/* 칩 안의 낱말. 0 이면 됨 */
int wr(uint32_t addr, uint32_t v);
int chip_move(int write, uint32_t addr, uint32_t *buf, int len);	/* 이어진 자리. 32KB 창을 넘지 않는다 */
int chip_wake(void);		/* bus_on 뒤에: 칩을 깨워 번호를 확인한다. 0 이면 됨 */
int chip_ready(void);		/* 부품을 확인하고 램을 켠다. 0 이면 됨 */
int chip_run(void);		/* 펌웨어를 넣어 돌린다. 0 이면 됨 */
void chip_log(void);		/* 펌웨어가 램에 남긴 기록을 찍는다 */

int get(int ms);		/* 글 하나를 pkt 에 받는다. 길이, ms 안에 안 오면 0, 깨졌으면 -1 */
int chip_hear(int ms);		/* get 과 같고, 받은 글을 제자리로 보낸다 */
int chip_work(int called);	/* 기다리지 않고 글 하나를 받아 제자리로 보낸다. 더 볼 것이 있으면 1, 없으면 0, 깨졌으면 -1 */
int chip_room(void);		/* 자료를 보내도 되나 */
int chip_send(const uint8_t *frame, int len);		/* 이더넷 글 하나. chip_room 이 1 일 때만 부른다. 0 이면 됨 */
int call(const char *what, uint32_t op, int set, void *buf, int len);
int ask(const char *what, uint32_t op, void *buf, int len);
int set(const char *what, uint32_t op, uint32_t v);
int ask_var(const char *name, void *buf, int len);
int set_var(const char *name, const void *v, int len);
int unglue(void);		/* 칩이 여러 글을 묶어 보내지 않게 한다. 0 이면 됨 */
int country(void);		/* 나라를 KR 로. 0 이 아니면 신호를 보내면 안 된다 */
int join_ready(const uint8_t *key);
int join_go(const uint8_t *key);

#endif
