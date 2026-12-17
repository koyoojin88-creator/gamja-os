// SPDX-License-Identifier: GPL-2.0
/*
 * test-cpuidle.sh 의 init. 시작 코드로 뛰었다 돌아올 때마다 메모리와 NEON 값이 그대로인지 본다.
 * 폰에서는 셸에서 'test-cpuidle off 횟수' 로 돌린다. CPU 전원을 실제로 끊고, 쉬기 설정과 전원은 건드리지 않는다.
 */
#include <arm_neon.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <time.h>
#include <unistd.h>

#define TRY "/sys/kernel/debug/s5l8920-cpuidle/try"
#define WORDS (8 << 18)			/* 8MB */

static unsigned int field(int fd, const char *name)
{
	char s[256] = "", *p;

	if (pread(fd, s, sizeof(s) - 1, 0) <= 0)
		return ~0u;
	p = strstr(s, name);
	return p ? strtoul(p + strlen(name), NULL, 10) : ~0u;
}

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

/* NEON 레지스터에 값을 넣고, 시스템 콜로 뛰었다 온 뒤 그대로인지 본다 */
static int jump(int fd, const char *cmd, uint32_t seed, long *ret)
{
	uint32_t in[16], out[16];
	const long len = strlen(cmd);	/* 아래 레지스터를 정하기 전에 부른다 */
	register long r0 asm("r0") = fd;
	register const char *r1 asm("r1") = cmd;
	register long r2 asm("r2") = len;
	register long r7 asm("r7") = 4;		/* write */

	for (int i = 0; i < 16; i++)
		in[i] = seed * 2654435761u + i;
	asm volatile("vldmia %[in], {d8-d15}\n svc #0\n vstmia %[out], {d8-d15}\n"
		     : "+r" (r0) : [in] "r" (in), [out] "r" (out), "r" (r1), "r" (r2), "r" (r7)
		     : "memory", "cc", "d8", "d9", "d10", "d11", "d12", "d13", "d14", "d15");
	*ret = r0;
	return memcmp(in, out, sizeof(in));
}

int main(int argc, char **argv)
{
	static uint32_t mem[WORDS];
	char s[256] = "";
	const int init = getpid() == 1;
	const char *cmd = !init && argc > 1 ? argv[1] : "jump";
	long r, n = !init && argc > 2 ? atol(argv[2]) : 2000, bad = 0, vbad = 0, mbad = 0;
	unsigned int v0;
	double t;
	int fd;

	if (init) {
		mount("sysfs", "/sys", "sysfs", 0, NULL);
		mount("debugfs", "/sys/kernel/debug", "debugfs", 0, NULL);
	}
	setbuf(stdout, NULL);
	fd = open(TRY, O_RDWR);
	if (fd < 0) {
		perror(TRY);
		if (init)
			reboot(RB_AUTOBOOT);
		return 1;
	}
	v0 = field(fd, "vector ");
	for (int i = 0; i < WORDS; i++)
		mem[i] = i * 2654435761u;
	t = now();
	for (long k = 0; k < n; k++) {
		vbad += !!jump(fd, cmd, k, &r);
		bad += r != (long)strlen(cmd);
		if (k % 100 == 0)
			usleep(1000);
	}
	t = now() - t;
	for (int i = 0; i < WORDS; i++)
		mbad += mem[i] != i * 2654435761u;
	if (pread(fd, s, sizeof(s) - 1, 0) <= 0)
		bad++;
	printf("%s %ld번 %.2f초, 실패 %ld, NEON 틀림 %ld, 메모리 틀림 %ld\n%s", cmd, n, t, bad, vbad, mbad, s);
	/* 벡터 횟수가 뛴 횟수와 같아야 시작 코드를 거친 것이다 */
	bad += field(fd, "vector ") - v0 != n;
	if (!init) {
		printf(!bad && !vbad && !mbad ? "모두 맞음\n" : "틀림\n");
		return bad || vbad || mbad;
	}

	/* 쉴 때 저절로 쓰게 하고 1초 쉰다. 전원이 끊기지 않으니 refused 만 늘어야 한다 */
	r = open("/sys/devices/system/cpu/cpu0/cpuidle/state1/disable", O_WRONLY);
	if (r < 0 || write(r, "0", 1) != 1) { perror("state1"); bad++; }
	t = now();
	for (int i = 0; i < 10; i++)
		usleep(100000);
	t = now() - t;
	printf("저절로 쉬기 %.3f초, refused %u\n", t, field(fd, "refused "));
	bad += field(fd, "refused ") < 10 || field(fd, " off ") != 0 || t < 1.0 || t > 1.2;
	printf(!bad && !vbad && !mbad ? "모두 맞음\n" : "틀림\n");
	reboot(RB_AUTOBOOT);
}
