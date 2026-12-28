// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * MP3 를 푼다. 푸는 코드는 minimp3.h(CC0, github.com/lieff/minimp3 43ca0d8)를 고치지 않고 쓴다.
 *
 * 파일은 어디서 온 것인지 모른다. 깨진 파일이 푸는 코드를 죽여도 소리 회로를 쥔 쪽은 제대로 막고 끝나도록
 * 프로세스를 나누고, 파일을 연 뒤 root 를 내려놓는다. 회로를 열기 전에 갈라져서 회로의 자리도 물려받지 않는다.
 */
#include "mp3.h"
#include <fcntl.h>
#include <grp.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_ONLY_MP3
#include "minimp3.h"

enum { OUT = 44100, BACK = 10, BIGGEST = 200 << 20, NOBODY = 65534 };	/* BACK: 앞 프레임에 자료를 걸쳐 두는 곡이 있어 이만큼 앞에서부터 푼다 */

static int put(int fd, const void *p, int n)
{
	for (const char *b = p; n > 0; ) {
		int r = write(fd, b, n);

		if (r <= 0)
			return 1;
		b += r;
		n -= r;
	}
	return 0;
}

/* 표본 속도를 44100 으로 맞춘다. 이웃한 넷을 지나는 3차 곡선으로 사이를 채운다. n 쌍을 받아 o 에 채운 수를 돌려준다 */
static int convert(const int16_t *in, int n, int ch, int hz, int16_t *o)
{
	static float h[4][2];
	static double at;	/* h[1] 과 h[2] 사이의 자리 */
	int m = 0;

	for (int i = 0; i < n; i++) {
		memmove(h[0], h[1], sizeof(h[0]) * 3);
		h[3][0] = in[i * ch];
		h[3][1] = in[i * ch + ch - 1];
		if (hz == OUT) {
			o[2 * m] = in[i * ch];
			o[2 * m++ + 1] = in[i * ch + ch - 1];
			continue;
		}
		for (; at < 1; at += (double)hz / OUT, m++)
			for (int k = 0; k < 2; k++) {
				float t = at, a = h[0][k], b = h[1][k], c = h[2][k], d = h[3][k];
				float v = b + 0.5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));

				o[2 * m + k] = lrintf(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
			}
		at -= 1;
	}
	return m;
}

static void run(const uint8_t *d, int size, int from, int fd, struct mp3 *info)
{
	static mp3dec_t dec;
	static int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME], out[2 * (1152 * 6 + 8)];	/* 8000Hz 까지 늘어난다 */
	mp3dec_frame_info_t f;
	int start = 0, back[BACK] = { 0 }, n;
	double t = 0, when[BACK] = { 0 }, now = 0;
	long k = 0;

	while (size > 10 && !memcmp(d, "ID3", 3)) {	/* 앞에 붙은 제목과 그림. 그 안에 프레임처럼 생긴 글자가 있을 수 있어 건너뛴다 */
		n = 10 + ((d[6] & 127) << 21 | (d[7] & 127) << 14 | (d[8] & 127) << 7 | (d[9] & 127)) + (d[5] & 16 ? 10 : 0);
		if (n >= size)
			return;
		d += n;
		size -= n;
	}
	/* 프레임 머리만 훑어 길이와 시작할 자리를 찾는다 */
	mp3dec_init(&dec);
	for (int at = 0; at < size; at += f.frame_bytes) {
		memset(&f, 0, sizeof(f));	/* 프레임을 못 찾으면 자리만 적힌다 */
		n = mp3dec_decode_frame(&dec, d + at, size - at, NULL, &f);
		if (!f.frame_bytes)
			break;
		if (!n || f.hz < 8000)
			continue;
		if (t <= from) {
			back[k % BACK] = at;
			when[k++ % BACK] = t;
		}
		t += n * 1000.0 / f.hz;
	}
	if (t < 1 || from >= t) {
		info->total = t;
		return;
	}
	if (k > BACK) {
		start = back[k % BACK];
		now = when[k % BACK];
	}
	info->total = t < 1e9 ? t : 1e9;
	mp3dec_init(&dec);
	for (int at = start; at < size; at += f.frame_bytes) {
		memset(&f, 0, sizeof(f));
		n = mp3dec_decode_frame(&dec, d + at, size - at, pcm, &f);
		if (!f.frame_bytes)
			return;
		if (f.hz < 8000 || f.channels < 1)
			continue;
		if (!n) {	/* 앞자락을 버린 프레임. 시간은 흐른다 */
			if (f.layer == 3)
				now += (f.hz >= 32000 ? 1152 : 576) * 1000.0 / f.hz;
			continue;
		}
		now += n * 1000.0 / f.hz;
		if (now > from && put(fd, out, 4 * convert(pcm, n, f.channels, f.hz, out)))
			return;
	}
}

int mp3_open(const char *path, int from, struct mp3 **info, pid_t *pid)
{
	struct stat st;
	int p[2], fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	const uint8_t *d;

	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 100 || st.st_size > BIGGEST)
		return puts("파일을 읽을 수 없다"), -1;
	d = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	*info = mmap(NULL, sizeof(**info), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	close(fd);
	if (d == MAP_FAILED || *info == MAP_FAILED || pipe2(p, O_CLOEXEC))
		return puts("자리가 모자란다"), -1;
	fcntl(p[1], F_SETPIPE_SZ, 1 << 18);	/* 1.5초어치. 안 되면 처음 크기(0.4초)로 쓴다 */
	*pid = fork();
	if (*pid == 0) {
		signal(SIGTERM, SIG_DFL);
		signal(SIGINT, SIG_DFL);
		signal(SIGPIPE, SIG_DFL);
		if (getuid() == 0 && (setgroups(0, NULL) || setgid(NOBODY) || setuid(NOBODY)))
			_exit(3);
		prctl(PR_SET_PDEATHSIG, SIGKILL);	/* setuid 가 지우므로 그 뒤에 */
		prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
		close(p[0]);
		run(d, st.st_size, from, p[1], *info);
		_exit(0);
	}
	close(p[1]);
	munmap((void *)d, st.st_size);
	return *pid > 0 ? p[0] : -1;
}
