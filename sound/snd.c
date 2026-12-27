// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 소리 칩(CS42L61, i2c0 의 0x4A)을 하나씩 확인하는 시험 도구. 감자 OS 가 쓰는 프로그램은 sound.c 다. 값과 순서는 docs/hardware.md '소리' 절에 있다.
 *
 *   snd show        지금 값만 읽는다(리셋 핀, 자료 핀, 클럭 스위치, 켜져 있으면 PWM)
 *   snd id [횟수]   리셋을 풀고 칩 번호 세 바이트를 읽은 뒤 리셋 핀을 처음 값으로 되돌린다. 클럭은 켜지 않는다
 *   snd held        리셋을 풀지 않고 불러 본다. 답이 없어야 맞다(핀은 건드리지 않는다)
 *   snd mclk        6MHz(PWM 2번)를 잠깐 켜고 어느 핀이 흔들리는지 찾는다. 칩은 리셋에 묶어 둔다
 *   snd on          칩을 iOS 순서대로 켠다. 스피커와 수화기는 끄고 이어폰은 음소거한 채라 소리가 나지 않는다
 *   snd dump        칩의 레지스터 0x00~0x7F
 *   snd dma         소리 통로의 상태를 읽기만 한다
 *   snd flow [초] [표본 속도]  무음 자료를 고리로 이어 I2S 0번으로 내보내며 속도를 잰다. 칩이 켜져 있든 묶여 있든 음소거는 건드리지 않는다
 *   snd tone 크기 [L|R|N|B]  on 뒤에. 이어폰으로 1000Hz 를 1초쯤 낸다. 왼쪽만(L) 한 번, 오른쪽만(R) 두 번, 좌우를 뒤집어(N) 세 번 끊어 울린다. 없거나 B 면 양쪽에 이어서 1초다.
 *                   크기는 -60~0(dB)이고 자료는 최대의 100분의 1 이다. 끝나면 스스로 음소거한다
 *   snd off         칩을 리셋에 묶고 6MHz 를 멈추고 클럭 스위치를 끈다. on 뒤에는 꼭 부른다
 */
#include "regs.h"
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PINS 368
static void moves(int *n)
{
	for (int p = 0; p < PINS; p++) {
		int a = pin(p);

		n[p] = 0;
		for (int i = 0; i < 1500; i++) {
			int b = pin(p);

			n[p] += a != b;
			a = b;
		}
	}
}

static int findclk(void)
{
	static int before[PINS], during[PINS], after[PINS];

	moves(before);
	mclk(1);
	spin(1000);
	moves(during);
	mclk(0);
	moves(after);
	for (int p = 0; p < PINS; p++)
		if (before[p] || during[p] || after[p])
			printf("핀 %x.%d (%08x): 끔 %d, 켬 %d, 끔 %d\n", p >> 3, p & 7, gpio[p], before[p], during[p], after[p]);
	return 0;
}

static int on(void)
{
	int bad;

	if (gpio[RST] & 1) {
		puts("칩이 이미 풀려 있다. off 부터 부른다");
		return 1;
	}
	bad = hw_on();
	if (bad < 0)
		return 1;
	printf("켬. 다른 칸 %d, 05 = %02x\n", bad, get(0x05));
	return 0;
}

static void dump(void)
{
	for (int r = 0; r < 128; r++)
		printf("%02x%s", get(r) & 0xFF, r % 16 == 15 ? "\n" : " ");
}

static void show(void)
{
	uint8_t v = 0;
	int a = rd(PMU, 0x06, &v, 1);

	printf("리셋 핀 14.6 = %08x, 자료 핀 17.3 = %08x\n", gpio[RST], gpio[DOUT]);
	printf("클럭 스위치: I2S0 04=%08x, 소리 18=%08x, PWM 2D=%08x\n", clk[GATE(4)], clk[GATE(0x18)], clk[GATE(0x2D)]);
	if ((clk[GATE(0x2D)] & 0xF) == 0xF)
		printf("PWM: %08x %08x / %08x %08x, 제어 %08x %08x %08x\n", pwm[0], pwm[1], pwm[4], pwm[5], pwm[6], pwm[7], pwm[8]);
	printf("전원 칩 06 = %d차례 답, %02x\n", a, v);
}

static int id(void)
{
	uint32_t rst = gpio[RST];
	uint8_t b[3] = { 0 }, v = 0;
	int a, q;

	pin_out(RST, 0);
	spin(10000);
	pin_out(RST, 1);
	spin(1000);
	a = rd(CODEC, 0x81, b, 3);
	gpio[RST] = rst;
	q = rd(PMU, 0x06, &v, 1);
	printf("%d차례 답, %02x %02x %02x %s | 전원 칩 %d차례 답, %02x | 리셋 핀 %08x\n", a, b[0], b[1], b[2],
	       a == 3 && b[0] == 0x42 && b[1] == 0xA6 && b[2] >> 4 == 1 ? "맞음" : "아님", q, v, gpio[RST]);
	return a == 3;
}

/* 고리 한 바퀴 = 1.486초. 0.3초 쉬고 1초 울리고 나머지는 쉰다. 앞뒤 50ms 는 서서히 키우고 줄인다 */
#define T0 (HZ * 3 / 10)
#define T1 (T0 + HZ)
#define FADE (HZ / 20)
static uint32_t frame(int i, char side)
{
	/* 한 번 울리는 길이. 여러 번이면 0.2초 울리고 0.2초 쉰다 */
	int times = side == 'L' ? 1 : side == 'R' ? 2 : side == 'N' ? 3 : 0, len = times ? HZ / 5 : HZ, k = i - T0;
	double e = 1;
	int v;

	if (times)
		k = k < times * 2 * len ? (k < 0 ? k : k % (2 * len)) : -1;
	if (k < 0 || k >= len)
		return 0;
	if (k < FADE)
		e = 0.5 - 0.5 * cos(M_PI * k / FADE);
	else if (k >= len - FADE)
		e = 0.5 - 0.5 * cos(M_PI * (len - k) / FADE);
	v = lrint(32767.0 / FENCE * e * sin(2 * M_PI * 1000 * k / HZ));
	/* 아래 16비트가 왼쪽, 위가 오른쪽이다. 버퍼를 채우고 시작하는 판으로 열두 번 시작해 열두 번 맞았다(2026-12-27 01:42) */
	return (side == 'R' ? 0 : v & 0xFFFF) | (side == 'L' ? 0 : (uint32_t)(side == 'N' ? -v : v) << 16);
}

/* side 가 0 이면 무음, 아니면 L·R·N(뒤집힘)·B(둘 다). 울릴 때는 한 바퀴만 돈다 */
static int flow(int sec, int hz, char side, int db)
{
	long long t0, t1 = 0, total = 0;
	int err = 0, n = 0, open = 0, last = 0;

	for (int i = 0; i < FRAMES; i++)
		hw_ring[i] = side ? frame(i, side) : 0;
	if (hw_start(hz))
		return 1;
	t0 = hw_us();
	while (!err && hw_us() - t0 < sec * 1000000LL) {
		int at = hw_pos();

		if (at < 0) {
			err = 1;
		} else if (at != last) {
			total += (at - last + FRAMES) % FRAMES;
			last = at;
			t1 = hw_us();
			n++;
		} else if (hw_us() - (t1 ? t1 : t0) > 300000) {
			puts("자료가 나아가지 않는다");
			err = 1;
		}
		if (side && !open && total >= HZ / 50) {	/* 아직 쉬는 자료가 나가는 동안 연다 */
			open = 1;
			err = !hw_ready(db) || usleep(50000) || !hw_unmute();
			printf("%s(%lld us): 07=%02x 0d=%02x 1b=%02x 22=%02x 23=%02x 05=%02x\n", err ? "열지 못함" : "열림", hw_us() - t0, get(0x07), get(0x0D), get(0x1B), get(0x22), get(0x23), get(0x05));
		}
		if (side && total >= T1 + HZ / 50)
			break;
		usleep(2000);
	}
	if (side && hw_mute())
		printf("다시 음소거(%lld us)\n", hw_us() - t0);
	if (n > 1)
		printf("표본 %lld 쌍, %lld us, 1초에 %.1f 쌍\n", total, t1 - t0, total * 1e6 / (t1 - t0));
	hw_stop();
	return err;
}

int main(int c, char **a)
{
	int n = c > 2 ? atoi(a[2]) : 1, ok = 0;
	sigset_t all;

	if (c < 2 || hw_open())
		return 2;
	sigfillset(&all);
	sigprocmask(SIG_BLOCK, &all, NULL);	/* 핀을 바꿔 둔 채 끊기지 않게 한다 */
	if (!strcmp(a[1], "show"))
		return show(), 0;
	if (!strcmp(a[1], "held")) {
		uint8_t b[3];
		int k = rd(CODEC, 0x81, b, 3);

		printf("리셋 핀 %08x 인 채: %d차례 답, %02x %02x %02x\n", gpio[RST], k, b[0], b[1], b[2]);
		return 0;
	}
	if (!strcmp(a[1], "mclk"))
		return findclk();
	if (!strcmp(a[1], "on"))
		return on();
	if (!strcmp(a[1], "dump"))
		return dump(), 0;
	if (!strcmp(a[1], "dma"))
		return printf("통로 %02x: %08x %08x %08x %08x %08x %08x %08x\n", CH, cdma[0], cdma[1], cdma[2], cdma[3], cdma[4], cdma[5], cdma[6]), 0;
	if (!strcmp(a[1], "flow"))
		return flow(c > 2 ? n : 1, c > 3 ? atoi(a[3]) : HZ, 0, 0);
	if (!strcmp(a[1], "tone"))
		return flow(2, HZ, c > 3 && strchr("LRN", *a[3]) ? *a[3] : 'B', c > 2 && (n || !strcmp(a[2], "0")) ? n : 1);
	if (!strcmp(a[1], "off"))
		return hw_off(), show(), 0;
	if (strcmp(a[1], "id"))
		return 2;
	for (int i = 0; i < n; i++)
		ok += id();
	return ok != n;
}
