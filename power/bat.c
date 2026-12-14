// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 배터리 시험 도구(폰의 리눅스에서 root 로 돈다). 읽기만 한다.
 *   bat            한 줄: 켜진 초, %, mV, mA, 남은 mAh, 가득 mAh, 온도, 상태, 전원 칩 5~8, 0x27
 *   bat log 초     그 간격으로 계속
 *   bat raw 번호…  잔량계 값을 날것으로
 *   bat pmu 처음 끝   전원 칩 레지스터. 1~4 는 읽으면 지워지니 건너뛴다
 */
#include "../os/battery.h"
#include "../os/touch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

int main(int c, char **v)
{
	static const char *T[] = { "USB 없음", "충전 안 함", "충전 중", "다 참", "시간 초과", "모자람", "온도" };
	int every = c > 2 && !strcmp(v[1], "log") ? atoi(v[2]) : 0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (battery_open()) {
		puts("레지스터를 못 열었거나 클럭이 꺼져 있다");
		return 1;
	}
	if (c > 2 && !strcmp(v[1], "raw")) {
		b_verbose = 1;
		for (int i = 2; i < c; i++)
			printf("[%s] = %d\n", v[i], battery_reg(strtol(v[i], NULL, 16)));
		return 0;
	}
	if (c > 3 && !strcmp(v[1], "pmu")) {
		for (int r = strtol(v[2], NULL, 16), e = strtol(v[3], NULL, 16); r <= e; r++)
			if (r < 1 || r > 4)
				printf("%02x: %02x\n", r, touch_pmu(r) & 0xFF);
		return 0;
	}
	do {
		Battery b;
		struct timespec t;

		clock_gettime(CLOCK_MONOTONIC, &t);
		if (battery_read(&b))
			printf("%ld 답 없음\n", (long)t.tv_sec);
		else
			printf("%ld %d%% %dmV %dmA %d/%dmAh %.1f도 %s [%02x %02x %02x %02x] 한도 %02x\n", (long)t.tv_sec, b.percent, b.mv, b.ma, b.mah,
			       b.full_mah, b.temp / 10.0, T[b.state], touch_pmu(5), touch_pmu(6), touch_pmu(7), touch_pmu(8), touch_pmu(0x27));
		sleep(every);
	} while (every);
	return 0;
}
