// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 깊은 잠: 메모리만 남기고 칩 전원을 끊는다. 순서와 값은 커널의 drivers/cpuidle-s5l8920.c 에 있고, 여기서는 시키기만 한다.
 * 깨어나려면 폰마다 다른 16바이트 잠 표시가 커널에 들어 있어야 한다. 없으면 잠들지 않는다(docs/sleep.md).
 * 전원을 끊으면 부트로더가 CPU 속도와 전압을 켤 때 값으로 되돌리므로, 잠들기 전에도 그 값(600MHz, 1300mV)이어야 한다.
 */
#include "sleep.h"
#include "touch.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int put(const char *path, const char *s)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC), r;

	if (fd < 0)
		return -errno;
	r = write(fd, s, strlen(s)) < 0 ? -errno : 0;
	close(fd);
	return r;
}

int deep_ready(void)
{
	char b[32] = "";
	int fd = open("/sys/kernel/debug/s5l8920-cpuidle/hib", O_RDONLY | O_CLOEXEC);

	if (fd < 0)
		return 0;
	if (read(fd, b, sizeof(b) - 1) < 0)
		b[0] = 0;
	close(fd);
	return !strncmp(b, "marker set", 10);
}

/* 켜진 뒤 흐른 시간에서 깨어 있던 시간을 뺀 것이 잔 시간이다 */
static double asleep(void)
{
	struct timespec a, b;

	clock_gettime(CLOCK_BOOTTIME, &a);
	clock_gettime(CLOCK_MONOTONIC, &b);
	return (a.tv_sec - b.tv_sec) + (a.tv_nsec - b.tv_nsec) / 1e9;
}

int deep_sleep(double *slept)
{
	double t = asleep();
	int r = put("/sys/power/mem_sleep", "deep");

	if (r)
		return r;
	touch_hold(1);
	r = put("/sys/power/state", "mem");
	touch_hold(0);
	*slept = asleep() - t;
	return r;
}
