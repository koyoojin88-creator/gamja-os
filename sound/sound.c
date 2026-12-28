// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 감자 OS 의 소리 프로그램(/os/sound). 화면 관리자가 소리를 낼 때마다 띄우고, 다 내면 회로를 끄고 끝난다(docs/sound.md).
 *
 *   sound bell [크기]   "딩동" 한 번
 *   sound - [크기]      표준 입력으로 받은 소리(44100Hz, 16비트, 좌우)를 끝날 때까지
 *   sound music         /tmp/music.play 에 적힌 MP3. 크기는 /tmp/music.vol 을 보며 도중에도 바꾼다
 *   sound off           죽은 프로그램이 남긴 회로를 끈다
 * 크기는 -60~0(dB)이고 없으면 0 이다. 0 이어도 자료를 FENCE 만큼 줄여 내보낸다.
 * 음악은 자료를 10분의 1 로만 줄이고 나머지는 소리 칩에서 줄인다. 작은 소리까지 덜 거칠다. 합쳐서 줄이는 양은 같다.
 * SIGTERM 을 받으면 바로 막고 끈다. 끝 코드: 0 다 냄·그만둠, 1 소리를 내지 못함, 2 쓰는 법이 틀림.
 *
 * DMA 는 1.5초짜리 고리를 스스로 끝없이 돈다. 여기서는 앞으로 나갈 LEAD 만큼만 채우고 지나간 자리는 지운다.
 * 그래서 1초쯤 늦어도 앞의 소리가 되풀이되지 않고 조용해진다. 더 늦으면 채워 둔 0.5초가 되풀이된다.
 * 죽으면 고리가 그대로 도니, 띄운 쪽이 sound off 를 불러 꺼야 한다.
 */
#include "hw.h"
#include "mp3.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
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

/* ---- 음악 ----
 * /tmp/music.play  앱이 적는다. "번호 시작할 자리(ms)" 다음 줄에 파일 이름
 * /tmp/music.vol   앱이 적는다. 소리 칩의 크기 -60 ~ -20
 * /tmp/music.state 여기서 적는다. "번호 상태 자리 길이 적은 때"(뒤의 셋은 ms). 상태는 play, done(끝까지), cut(그만둠), bad(풀 수 없음), fail(소리를 못 냄) */
#define PLAY "/tmp/music.play"
#define VOL "/tmp/music.vol"
#define STATE "/tmp/music.state"
enum { MUSIC_DIV = 10, MUSIC_TOP = -20, MUSIC_DB = -40 };	/* 10분의 1(-20dB)과 칩의 -20dB 를 더하면 FENCE 와 같다 */
static struct { int on, id, from; long long got; struct mp3 *mp3; pid_t kid; } mu;
static int div_ = FENCE;

static int music_db(void)
{
	char b[16] = "";
	int fd = open(VOL, O_RDONLY | O_CLOEXEC), n = fd < 0 ? 0 : read(fd, b, sizeof(b) - 1), db;

	if (fd >= 0)
		close(fd);
	if (n <= 0 || sscanf(b, "%d", &db) != 1)
		return MUSIC_DB;
	return db > MUSIC_TOP ? MUSIC_TOP : db < -60 ? -60 : db;
}

static void music_tell(const char *what, long long ahead)	/* ahead: 채웠지만 아직 안 나간 표본 */
{
	long long at = mu.from + (mu.got - (ahead > 0 ? ahead < mu.got ? ahead : mu.got : 0)) * 1000 / HZ;
	int total = mu.mp3 ? mu.mp3->total : 0, fd = open(STATE, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	char b[80];

	snprintf(b, sizeof(b), "%d %s %lld %d %lld", mu.id, what, total && at > total ? total : at, total, hw_us() / 1000);
	snprintf(b + strlen(b), sizeof(b) - strlen(b), "%*s", 63 - (int)strlen(b), "");
	b[63] = '\n';	/* 늘 64바이트를 한 번에 덮어써서, 읽는 쪽이 반만 적힌 것을 보지 않는다 */
	if (fd < 0 || pwrite(fd, b, 64, 0) != 64)
		perror(STATE);
	if (fd >= 0)
		close(fd);
}

/* 푸는 쪽을 띄우고 첫 소리가 올 때까지 기다린다. 풀 것이 없으면 회로를 켜지 않는다 */
static int music_open(void)
{
	char b[600] = "", name[512];
	int fd = open(PLAY, O_RDONLY | O_CLOEXEC), n = fd < 0 ? 0 : read(fd, b, sizeof(b) - 1);
	struct pollfd p = { .events = POLLIN };

	if (fd >= 0)
		close(fd);
	if (n <= 0 || sscanf(b, "%d %d\n%511[^\n]", &mu.id, &mu.from, name) != 3 || mu.from < 0)
		return puts("무엇을 낼지 적혀 있지 않다"), 1;
	p.fd = mp3_open(name, mu.from, &mu.mp3, &mu.kid);
	if (p.fd < 0)
		return music_tell("bad", 0), 1;
	while (!quit && poll(&p, 1, 5000) < 0)
		;
	if (quit)
		return music_tell("cut", 0), 1;
	if (!(p.revents & POLLIN)) {
		music_tell(mu.mp3->total && mu.from >= mu.mp3->total ? "done" : "bad", 0);
		return 1;
	}
	dup2(p.fd, 0);
	close(p.fd);
	return 0;
}

static int16_t less(int v)	/* 자료를 줄인다. 반올림해야 아주 작은 소리에서 덜 거칠다 */
{
	int m = 32768 / div_, r = (v + (v < 0 ? -div_ : div_) / 2) / div_;

	return r > m ? m : r < -m ? -m : r;
}

static int open_;	/* 이어폰 길을 건드렸다. 끝낼 때 막아야 한다 */
static long long ahead;
static int play(int (*more)(int16_t *, int), int db)
{
	static int16_t b[2 * LEAD];
	long long out = 0, in = 0, wiped = 0, end = -1, seen = hw_us(), moved = seen;	/* 처음부터 센 표본. 나간 것, 채운 것, 지운 것, 끝 */
	int late = 0, fed = 0, turn = 0;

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
			mu.got += n;
			for (int i = 0; i < n; i++, in++)
				hw_ring[in % FRAMES] = (uint16_t)less(b[2 * i]) | (uint32_t)(uint16_t)less(b[2 * i + 1]) << 16;
			__sync_synchronize();
		}
		if (mu.on) {
			int want = music_db();

			if (want != db && !hw_level(db = want))
				return 1;
			if (turn++ % 4 == 0)
				music_tell("play", (end < 0 ? in : end) - out);
			ahead = (end < 0 ? in : end) - out;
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
	int (*more)(int16_t *, int) = !strcmp(what, "bell") ? bell : !strcmp(what, "-") || !strcmp(what, "music") ? from_stdin : NULL;
	struct sigaction sa = { .sa_handler = on_term };
	int db = 0, r;
	char *e;

	setvbuf(stdout, NULL, _IOLBF, 0);
	mu.on = !strcmp(what, "music");
	if (mu.on && c > 2)
		more = NULL;
	if (c > 2) {
		db = strtol(a[2], &e, 10);
		if (e == a[2] || *e || db < -60 || db > 0)
			more = NULL;
	}
	if (!more && strcmp(what, "off"))
		return puts("쓰는 법: sound bell|-|music|off [크기 -60~0]"), 2;
	sigaction(SIGTERM, &sa, NULL);		/* SA_RESTART 를 주지 않아 쉬다가 바로 깬다 */
	sigaction(SIGINT, &sa, NULL);
	signal(SIGHUP, SIG_IGN);
	if (mu.on) {
		if (music_open())
			return quit || mu.mp3 ? 0 : 1;	/* 풀 수 없는 곡은 잘못이 아니다. 회로는 건드리지 않았다 */
		div_ = MUSIC_DIV;
		db = music_db();
	}
	if (hw_open()) {
		if (mu.on)
			music_tell("fail", 0);
		return 1;
	}
	hw_off();	/* 앞에서 죽은 것이 남겼을 수 있다 */
	hw_stop();
	if (!more)
		return 0;
	r = play(more, db);
	if (open_)
		hw_mute();
	hw_off();
	hw_stop();
	if (mu.on) {	/* 푸는 쪽이 죽었으면 앞부분만 나갔다 */
		int st = 0;

		if (r || quit)
			kill(mu.kid, SIGKILL);
		waitpid(mu.kid, &st, 0);
		music_tell(r ? "fail" : quit ? "cut" : st ? "bad" : "done", quit ? ahead : 0);
	}
	return r;
}
