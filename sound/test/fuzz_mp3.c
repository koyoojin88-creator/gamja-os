// SPDX-License-Identifier: GPL-3.0-or-later
/* MP3 를 여기저기 망가뜨려 푼다. 푸는 쪽이 죽거나 끝나지 않으면 실패다. 인자: 원본 임시파일 횟수 씨앗 */
#include "../mp3.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int c, char **a)
{
	static unsigned char src[100000], b[100000], x[65536];
	FILE *f = fopen(c > 4 ? a[1] : "", "rb");
	int size = f ? fread(src, 1, sizeof(src), f) : 0, bad = 0;
	long long sum = 0;

	if (size < 1000)
		return 2;
	srand(atoi(a[4]));
	for (int i = 0; i < atoi(a[3]); i++) {
		struct mp3 *m;
		pid_t kid;
		int st = 0, n = size, fd, r, hits = rand() % 40;

		for (int k = 0; k < size; k++)
			b[k] = src[k];
		for (int k = 0; k < hits; k++)
			b[rand() % (k % 3 ? size : 400)] = rand();
		if (i % 4 == 0)
			n = 100 + rand() % (size - 100);
		f = fopen(a[2], "wb");
		fwrite(b, 1, n, f);
		fclose(f);
		fd = mp3_open(a[2], i % 3 ? 0 : rand() % 2000, &m, &kid);
		if (fd < 0)
			return 2;
		alarm(20);
		while ((r = read(fd, x, sizeof(x))) > 0)
			sum += r;
		close(fd);
		waitpid(kid, &st, 0);
		if (st)
			printf("%d 번째: 푸는 쪽이 %x 로 끝남\n", i, st), bad = 1;
	}
	printf("망가뜨린 파일 %s개, 나온 소리 %lld초\n", a[3], sum / 176400);
	return bad;
}
