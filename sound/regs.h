// SPDX-License-Identifier: GPL-3.0-or-later
/* 소리 회로의 레지스터. hw.c 와 시험 도구만 쓴다 */
#ifndef REGS_H
#define REGS_H
#include "hw.h"

typedef volatile uint32_t reg;
extern reg *gpio, *clk, *pwm, *cdma;	/* cdma 는 통로 CH 의 자리다 */

#define PIN(port, n) (8 * 0x##port + (n))
#define SCL PIN(04, 0)
#define SDA PIN(04, 1)
#define RST PIN(14, 6)		/* 0 이면 붙잡힘 */
#define DOUT PIN(17, 3)
#define GATE(n) (0x78 / 4 + (n))
#define CODEC 0x4A
#define PMU 0x74
#define CH 0x15
#define RING 0x4FE00000u	/* 화면 메모리 뒤, 커널이 비켜 둔 자리(장치 트리의 framebuffer_mem) */
#define DATA (RING + 0x1000)

void spin(int us);
void pin_in(int p);
void pin_out(int p, int v);
int  pin(int p);
int  rd(int chip, int r, uint8_t *b, int n);	/* 답한 차례 수. 3 이면 다 답했다 */
int  get(int r);				/* 소리 칩의 한 칸. 답이 없으면 -1 */
void mclk(int on);
int  dma_ok(void);
#endif
