// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 감자 OS 의 소리 프로그램(/os/sound). 화면 관리자가 소리를 낼 때마다 띄우고, 다 내면 회로를 끄고 끝난다(docs/sound.md).
 *
 *   sound bell [크기]   "딩동" 한 번
 *   sound - [크기]      표준 입력으로 받은 소리(44100Hz, 16비트, 좌우)를 끝날 때까지
 *   sound off           죽은 프로그램이 남긴 회로를 끈다
 * 크기는 -60~0(dB)이고 없으면 0 이다. 0 이어도 자료를 FENCE 만큼 줄여 내보낸다.
 * SIGTERM 을 받으면 바로 막고 끈다. 끝 코드: 0 다 냄·그만둠, 1 소리를 내지 못함, 2 쓰는 법이 틀림.
 *
 * DMA 는 1.5초짜리 고리를 스스로 끝없이 돈다. 여기서는 앞으로 나갈 LEAD 만큼만 채우고 지나간 자리는 지운다.
 * 그래서 1초쯤 늦어도 앞의 소리가 되풀이되지 않고 조용해진다. 더 늦으면 채워 둔 0.5초가 되풀이된다.
 * 죽으면 고리가 그대로 도니, 띄운 쪽이 sound off 를 불러 꺼야 한다.
 */
#include "hw.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { LEAD = HZ / 2, NEAR = HZ / 50, NAP = 100000 };	/* 0.5초 앞까지 채운다. 20ms 안쪽은 이미 읽혔을 수 있어 건드리지 않는다. 0.1초마다 깬다 */

static volatile sig_atomic_t quit;
static void on_term(int s) { (void)s; quit = 1; }

/* ---- 소리 거리. 표본 n 쌍까지 채우고 채운 수를 돌려준다. -1 이면 끝 ---- */
static int bell(int16_t *b, int n)
{
	static int at;
	const int second = HZ * 35 / 100, end = HZ * 5 / 4;

	if (at >= end)
		return -1;
	n = n < end - at ? n : end - at;
	for (int i = 0; i < n; i++, at++) {
		double v = 0, fade = at > end - HZ / 20 ? (end - at) / (HZ / 20.0) : 1;

		for (int k = 0; k < 2; k++) {	/* 미, 도 */
			double t = (at - k * second) / (double)HZ;

			if (t >= 0)
				v += 0.45 * exp(-5 * t) * fmin(1, t / 0.005) * sin(2 * M_PI * (k ? 1046.5 : 1318.5) * t);
		}
		b[2 * i] = b[2 * i + 1] = lrint(32767 * fade * v);
	}
	return n;
}

static int from_stdin(int16_t *b, int n)
{
	static union { char c[4]; } rest;	/* 표본 하나가 잘려 온 나머지 */
	static int left;
	struct pollfd p = { .fd = 0, .events = POLLIN };
	int got = left, r;

	memcpy(b, rest.c, left);
	while (got < 4 * n && poll(&p, 1, 0) > 0) {
		r = read(0, (char *)b + got, 4 * n - got);
		if (r < 0 && (errno == EINTR || errno == EAGAIN))
			break;
		if (r <= 0) {
			left = 0;
			return got >= 4 ? got / 4 : -1;
		}
		got += r;
	}
	left = got % 4;
	memcpy(rest.c, (char *)b + got - left, left);
	return got / 4;
}

static int open_;	/* 이어폰 길을 건드렸다. 끝낼 때 막아야 한다 */
static int play(int (*more)(int16_t *, int), int db)
{
	static int16_t b[2 * LEAD];
	long long out = 0, in = 0, wiped = 0, end = -1, seen = hw_us(), moved = seen;	/* 처음부터 센 표본. 나간 것, 채운 것, 지운 것, 끝 */
	int late = 0, fed = 0;

	for (int i = 0; i < FRAMES; i++)
		hw_ring[i] = 0;
	if (hw_on())
		return 1;
	if (hw_start(HZ))
		return 1;
	while (!quit) {
		int at = hw_pos(), step;
		long long now = hw_us();

		if (at < 0)
			return 1;
		step = (at - (int)(out % FRAMES) + FRAMES) % FRAMES;
		if (now - seen > 1000000) {		/* 한 바퀴를 놓쳤을 수 있다. 남은 것을 버리고 다시 센다 */
			for (int i = 0; i < FRAMES; i++)
				hw_ring[i] = 0;
			late += fed;
			fed = 0;
			in = 0;
		}
		seen = now;
		if (step)
			moved = now;
		else if (now - moved > 300000)
			return puts("자료가 나아가지 않는다"), 1;
		out += step;
		if (!open_) {	/* 쉬는 자료가 나가는 동안 연다. 순서와 쉬는 시간은 귀로 확인한 것과 같다 */
			if (out >= NEAR) {
				open_ = 1;
				if (!hw_ready(db))
					return 1;
				usleep(50000);
				if (!hw_unmute())
					return 1;
			} else {
				usleep(2000);
			}
			continue;
		}
		if (end >= 0 && out >= end + NEAR)
			break;
		for (; wiped < out - 64; wiped++)	/* 막 읽히는 자리는 조금 남긴다 */
			hw_ring[wiped % FRAMES] = 0;
		if (in < out + NEAR) {
			late += fed && end < 0;
			fed = 0;
			in = out + NEAR;
		}
		while (end < 0 && in < out + LEAD) {
			int n = more(b, out + LEAD - in);

			if (n <= 0) {
				if (n < 0)
					end = in;
				break;
			}
			fed = 1;
			for (int i = 0; i < n; i++, in++)
				hw_ring[in % FRAMES] = (uint16_t)(b[2 * i] / FENCE) | (uint32_t)(uint16_t)(b[2 * i + 1] / FENCE) << 16;
			__sync_synchronize();
		}
		if (end < 0 || end + NEAR - out > (long long)HZ * NAP / 1000000)
			usleep(NAP);
		else
			usleep((end + NEAR - out) * 1000000 / HZ + 1000);
	}
	if (late)
		printf("늦어서 끊긴 곳 %d\n", late);
	return 0;
}

int main(int c, char **a)
{
	const char *what = c > 1 ? a[1] : "";
	int (*more)(int16_t *, int) = !strcmp(what, "bell") ? bell : !strcmp(what, "-") ? from_stdin : NULL;
	struct sigaction sa = { .sa_handler = on_term };
	int db = 0, r;
	char *e;

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (c > 2) {
		db = strtol(a[2], &e, 10);
		if (e == a[2] || *e || db < -60 || db > 0)
			more = NULL;
	}
	if (!more && strcmp(what, "off"))
		return puts("쓰는 법: sound bell|-|off [크기 -60~0]"), 2;
	sigaction(SIGTERM, &sa, NULL);		/* SA_RESTART 를 주지 않아 쉬다가 바로 깬다 */
	sigaction(SIGINT, &sa, NULL);
	signal(SIGHUP, SIG_IGN);
	if (hw_open())
		return 1;
	hw_off();	/* 앞에서 죽은 것이 남겼을 수 있다 */
	hw_stop();
	if (!more)
		return 0;
	r = play(more, db);
	if (open_)
		hw_mute();
	hw_off();
	hw_stop();
	return r;
}
