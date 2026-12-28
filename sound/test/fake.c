// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 흉내 소리 회로. hw.c 대신 넣는다. 고리를 제 속도로 읽어 나간 소리를 $FAKE/out 에 적고, 막혀 있는 동안은 0 을 적는다.
 * 부른 횟수만큼 $FAKE/runs 에 점을 찍고, 켜져 있는지는 $FAKE/state 에 남긴다. 죽은 프로그램이 켜 둔 것을 다음 프로그램이 보게 하려고 남긴다.
 * $FAKE_FREEZE 밀리초 동안 프로그램만 한 번 멈춘다. 회로는 계속 돈다.
 * $FAKE_BAD 에 적은 자리(on start pos ready unmute mute stuck)에서 실패한다. 규칙을 어기면 "위반:" 을 적는다.
 */
#include "../hw.h"
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

static volatile uint32_t ring[FRAMES];
volatile uint32_t *hw_ring = ring;
static volatile int on, run, ready, loud;
static volatile double level = 1;	/* 소리 칩에서 줄인 만큼. 1 이면 그대로 */
static volatile long long pos;
static long long t0;
static pthread_t th;
static FILE *out;

long long hw_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000LL + t.tv_nsec / 1000; }
static int bad(const char *w) { const char *b = getenv("FAKE_BAD"); return b && !strcmp(b, w) && puts("흉내: 실패"); }
static void rule(int ok, const char *w) { if (!ok) printf("위반: %s\n", w); }
static void path(char *b, const char *n) { snprintf(b, 200, "%s/%s", getenv("FAKE"), n); }
static void state(const char *s) { char b[200]; path(b, "state"); FILE *f = fopen(b, "w"); fputs(s, f); fclose(f); }

static void *dma(void *x)
{
	while (run) {
		long long to = (hw_us() - t0) * HZ / 1000000;

		for (; !bad("stuck") && pos < to; pos++) {
			uint32_t v = ring[pos % FRAMES];

			if (loud) {
				int l = (int16_t)v, r = (int16_t)(v >> 16);

				if (fmax(abs(l), abs(r)) * level > 32768.0 / FENCE + 0.01)
					rule(0, "소리가 울타리를 넘음"), v = 0;
			} else {
				v = 0;
			}
			fwrite(&v, 4, 1, out);
		}
		usleep(2000);
	}
	return x;
}

int hw_open(void)
{
	char b[200];
	int one;

	alarm(20);	/* 끝나지 않는 결함이 시험을 붙잡지 않게 */
	path(b, "lock");
	one = open(b, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (flock(one, LOCK_EX | LOCK_NB))
		return puts("다른 소리 프로그램이 쓰고 있다"), 1;
	path(b, "state");
	if (!access(b, F_OK) && strcmp(fgets(b, 100, fopen(b, "r")), "off"))
		puts("흉내: 켜진 채 남아 있음");
	path(b, "runs");
	out = fopen(b, "a");
	fputc('.', out);
	fclose(out);
	path(b, "out");
	out = fopen(b, "wb");
	for (int i = 0; i < FRAMES; i++)
		ring[i] = 0x7FFF7FFF;	/* 찌꺼기. 지우지 않고 시작하면 드러난다 */
	return 0;
}
int hw_on(void) { rule(!on, "켜진 것을 또 켬"); usleep(190000); if (bad("on")) return -1; on = 1; state("on"); return 0; }
int hw_start(int hz) { rule(on && hz == HZ && !run, "켜지 않고 시작"); if (bad("start")) return 1; run = 1; pos = 32; t0 = hw_us(); return pthread_create(&th, NULL, dma, NULL); }
int hw_pos(void)
{
	static int froze;
	const char *f = getenv("FAKE_FREEZE");

	if (f && !froze && pos > HZ * 3 / 2)
		froze = !usleep(atoi(f) * 1000);
	return bad("pos") && pos > HZ ? -1 : pos % FRAMES;
}
int hw_ready(int db) { rule(on && run && pos > 32, "박자가 돌기 전에 길을 잡음"); rule(db >= -60 && db <= 0, "크기"); printf("크기 %d\n", db); level = pow(10, db / 20.0); usleep(60000); return !bad("ready") && (ready = 1); }
int hw_level(int db) { rule(loud && db >= -60 && db <= 0, "열지 않고 크기를 바꿈"); printf("크기 %d\n", db); level = pow(10, db / 20.0); return !bad("level"); }
int hw_unmute(void) { rule(ready, "길을 잡지 않고 염"); usleep(30000); loud = 1; return !bad("unmute"); }
int hw_mute(void) { usleep(30000); loud = 0; ready = 0; if (bad("mute")) { hw_off(); return 0; } return 1; }
void hw_off(void) { rule(!loud || bad("mute"), "막지 않고 끔"); loud = 0; on = 0; if (!run) state("off"); }
void hw_stop(void) { rule(!on, "소리 칩보다 먼저 멈춤"); if (run) { run = 0; pthread_join(th, NULL); fclose(out); } state("off"); }
