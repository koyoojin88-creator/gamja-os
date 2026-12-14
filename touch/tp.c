// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 3GS 터치 시험 도구(폰의 리눅스에서 root 로 돈다). 드라이버는 os/touch.c.
 *
 *   tp info            읽기만: SPI·GPIO·전원 칩 값
 *   tp on | off        전원·클럭 켜고 리셋 놓기 / 끄기
 *   tp xfer 16진수들   그대로 보내고 받은 것을 찍는다
 *   tp boot [폴더]     펌웨어를 넣고 칩 정보를 찍는다(기본 /tmp/touch)
 *   tp watch [초]      손가락 프레임을 찍는다
 * 환경 변수: V=1 자세히, MODE=0|3 SPI 모드, FAST·SLOW 는 24MHz 를 나누는 수
 */
#include "touch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int num(const char *k, int d) { return getenv(k) ? atoi(getenv(k)) : d; }

int main(int c, char **v)
{
	const char *cmd = c > 1 ? v[1] : "info";
	uint8_t a[1024], b[1024];
	int e = 0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	t_verbose = num("V", 1);
	t_mode = num("MODE", t_mode);
	t_fast = num("FAST", t_fast);
	t_slow = num("SLOW", t_slow);
	if (touch_map()) {
		puts("레지스터를 못 열었거나 SPI1 클럭이 꺼져 있다");
		return 1;
	}
	if (!strcmp(cmd, "info")) {
		touch_regs("SPI1");
		printf("PMU [10]=%02x [11]=%02x [50]=%02x\n", touch_pmu(0x10), touch_pmu(0x11), touch_pmu(0x50));
	} else if (!strcmp(cmd, "on")) {
		e = touch_power(1);
		touch_reset();
		printf("켬 %d, ATN %d\n", e, !touch_ready());
	} else if (!strcmp(cmd, "off")) {
		printf("끔 %d\n", e = touch_power(0));
	} else if (!strcmp(cmd, "xfer")) {
		int n = 0;

		for (int i = 2; i < c && n < (int)sizeof(a); i++)
			a[n++] = strtol(v[i], NULL, 16);
		e = touch_talk(a, b, n, t_slow);
		for (int i = 0; i < n; i++)
			printf("%02X ", b[i]);
		printf("(%d) ATN %d\n", e, !touch_ready());
	} else if (!strcmp(cmd, "boot")) {
		static const struct { int id; const char *t; } q[] = { { 0xD1, "종류" }, { 0xD3, "센서" }, { 0xD9, "크기" }, { 0xD0, "구역" } };

		e = touch_boot(c > 2 ? v[2] : "/tmp/touch");
		printf("결과 %d\n", e);
		for (int i = 0; !e && i < 4; i++) {
			int n = touch_report(q[i].id, b, sizeof(b));

			printf("%s(%d):", q[i].t, n);
			for (int k = 0; k < n; k++)
				printf(" %02x", b[k]);
			puts("");
		}
	} else if (!strcmp(cmd, "watch")) {
		time_t end = time(NULL) + (c > 2 ? atoi(v[2]) : 10);
		int frames = 0;

		while (time(NULL) < end) {
			Finger f[10];
			int n;

			if (!touch_ready()) {
				usleep(2000);
				continue;
			}
			n = touch_read(f, 10);
			frames++;
			for (int i = 0; i < n; i++)
				printf("%d: 손가락 %d 상태 %d x %d y %d\n", frames, f[i].id, f[i].state, f[i].x, f[i].y);
		}
		printf("프레임 %d개\n", frames);
	}
	return e != 0;
}
