// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 켜져 있는 감자 OS 에서 새 커널로 바로 넘어간다(DFU 없이). 맥에서는 os/kexec.sh 가 부른다.
 *   kexec -l 3gs-linux.bin   메모리에 올려만 본다
 *   kexec -u                 올린 것을 버린다
 *   kexec -e                 올려 둔 커널로 넘어간다. 돌아오지 않는다
 * 부팅 묶음은 port/loader/pack.py 가 만든 그대로다. 로더는 쓰지 않고 장치 트리와 zImage 를 DFU 로 켤 때와 같은 주소에 둔다.
 * 캐시를 비우고 MMU 를 끄는 일은 커널의 soft_restart 가 한다. 저장장치에는 아무것도 쓰지 않는다.
 */
#include <errno.h>
#include <linux/kexec.h>
#include <linux/reboot.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#define LOAD	0x41000000UL
#define DTB	0x10000UL
#define ZIMAGE	0x20000UL
#define MAX	(16 << 20)
#define PAGE(n)	(((n) + 4095UL) & ~4095UL)

static int load(const char *path)
{
	unsigned char *b = malloc(MAX);
	FILE *f = fopen(path, "rb");
	size_t n;
	uint32_t magic, start, end, dt;

	if (!b || !f) {
		perror(path);
		return 1;
	}
	n = fread(b, 1, MAX, f);
	fclose(f);
	if (n < ZIMAGE + 64) {
		fprintf(stderr, "부팅 묶음이 너무 작다: %zuB\n", n);
		return 1;
	}
	memcpy(&magic, b + ZIMAGE + 0x24, 4);
	memcpy(&start, b + ZIMAGE + 0x28, 4);
	memcpy(&end, b + ZIMAGE + 0x2c, 4);
	dt = (uint32_t)b[DTB + 4] << 24 | b[DTB + 5] << 16 | b[DTB + 6] << 8 | b[DTB + 7];
	if (magic != 0x016f2818 || memcmp(b + DTB, "\xd0\x0d\xfe\xed", 4) || dt > ZIMAGE - DTB) {
		fprintf(stderr, "부팅 묶음이 아니다\n");
		return 1;
	}
	if (end - start != n - ZIMAGE) {			/* 받다 만 파일로 넘어가지 않는다 */
		fprintf(stderr, "zImage 크기가 다르다: 머리 %u, 파일 %zu\n", end - start, (size_t)(n - ZIMAGE));
		return 1;
	}
	struct kexec_segment s[2] = {
		{ b + DTB, dt, (void *)(LOAD + DTB), PAGE(dt) },
		{ b + ZIMAGE, n - ZIMAGE, (void *)(LOAD + ZIMAGE), PAGE(n - ZIMAGE) },
	};
	if (syscall(SYS_kexec_load, LOAD + ZIMAGE, 2UL, s, (unsigned long)KEXEC_ARCH_DEFAULT)) {
		perror("kexec_load");
		return 1;
	}
	printf("올렸다: 장치 트리 %uB, zImage %zuB\n", dt, (size_t)(n - ZIMAGE));
	return 0;
}

int main(int c, char **v)
{
	if (c == 3 && !strcmp(v[1], "-l"))
		return load(v[2]);
	if (c == 2 && !strcmp(v[1], "-u"))
		return syscall(SYS_kexec_load, 0UL, 0UL, NULL, 0UL) ? perror("kexec_load"), 1 : 0;
	if (c == 2 && !strcmp(v[1], "-e")) {
		sync();
		syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, LINUX_REBOOT_CMD_KEXEC, NULL);
		perror("reboot");				/* 여기 왔으면 못 넘어간 것이다 */
		return 1;
	}
	fprintf(stderr, "쓰는 법: kexec -l 부팅묶음 | -u | -e\n");
	return 2;
}
