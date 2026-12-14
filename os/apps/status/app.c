// SPDX-License-Identifier: GPL-3.0-or-later
/* 기기 상태. 배터리, CPU 사용률 1분 그래프, 메모리, USB, 켜진 시간. 배터리는 칩에 묻고 나머지는 /proc 과 /sys 에서 읽는다. */
#include "../../battery.h"
#include "../../ui.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>

static int hist[60], filled, procs;
static long mem_total, mem_used;
static char buf[4096];
static Battery bat;
static int bat_ok;

static long field(const char *key)
{
	const char *p = strstr(buf, key);

	return p ? atol(p + strlen(key)) : 0;
}

static void tick(void)
{
	static unsigned long long last_all, last_idle;
	static long long bat_at;
	unsigned long long v[8] = { 0 }, all = 0;

	if (!bat_at || ui_ms() - bat_at >= 5000) {
		bat_at = ui_ms();
		bat_ok = !battery_read(&bat);
	}

	ui_read_file("/proc/stat", buf, sizeof(buf));
	sscanf(buf, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7);
	for (int i = 0; i < 8; i++)
		all += v[i];
	unsigned long long idle = v[3] + v[4];
	if (last_all && all > last_all) {
		memmove(hist, hist + 1, sizeof(hist) - sizeof(hist[0]));
		hist[59] = 100 - (int)((idle - last_idle) * 100 / (all - last_all));
		if (filled < 60)
			filled++;
	}
	last_all = all;
	last_idle = idle;

	ui_read_file("/proc/meminfo", buf, sizeof(buf));
	mem_total = field("MemTotal:");
	mem_used = mem_total - field("MemAvailable:");

	DIR *d = opendir("/proc");
	struct dirent *e;
	procs = 0;
	while (d && (e = readdir(d)))
		if (e->d_name[0] >= '1' && e->d_name[0] <= '9') {
			char p[300];

			/* 커널 스레드는 cmdline 이 비어 있다 */
			snprintf(p, sizeof(p), "/proc/%s/cmdline", e->d_name);
			if (ui_read_file(p, buf, 8) > 0)
				procs++;
		}
	if (d)
		closedir(d);
}

static void row(Surf *s, int y, const char *k, const char *v)
{
	ui_text(s, 28, y, F_S, C_DIM, k);
	ui_text_r(s, 292, y, F_S, C_TEXT, v);
}

static void draw(Surf *s)
{
	char b[96];
	struct utsname u;

	ui_fill(s, 0, 0, s->w, s->h, C_BG);

	/* 배터리 */
	static const char *state[] = { "배터리로 쓰는 중", "충전 안 함", "충전 중", "충전 끝남", "충전이 멈췄어요", "전기가 모자라요", "온도 때문에 멈췄어요" };
	Color c = !bat_ok ? C_LINE : bat.state == BAT_CHARGING || bat.state == BAT_DONE ? C_POTATO : bat.percent <= 15 || bat.state >= BAT_TIMEOUT ? C_WARN : C_ACCENT;

	ui_rrect(s, 12, 8, 296, 98, 14, C_CARD);
	ui_text(s, 28, 34, F_S, C_DIM, "배터리");
	if (bat_ok) {
		snprintf(b, sizeof(b), "%d%%", bat.percent);
		ui_text_r(s, 292, 42, F_L, C_TEXT, b);
		ui_text(s, 28, 92, F_S, c, state[bat.state]);
		snprintf(b, sizeof(b), "%d.%02dV · %+dmA · %d.%d도", (bat.mv + 5) / 1000, (bat.mv + 5) % 1000 / 10, bat.ma, bat.temp / 10, bat.temp % 10);
		ui_text_r(s, 292, 92, F_S, C_TEXT, b);
	} else {
		ui_text_r(s, 292, 34, F_S, C_DIM, "읽지 못했어요");
	}
	ui_rrect(s, 28, 54, 264, 14, 7, C_LINE);
	if (bat_ok) {
		int w = 264 * bat.percent / 100;

		ui_rrect(s, 28, 54, w < 14 ? 14 : w, 14, 7, c);
	}

	ui_rrect(s, 12, 114, 296, 96, 14, C_CARD);
	ui_text(s, 28, 138, F_S, C_DIM, "CPU");
	snprintf(b, sizeof(b), "%d%%", hist[59]);
	ui_text_r(s, 292, 138, F_M, C_TEXT, filled ? b : "");
	ui_fill(s, 28, 198, 264, 1, C_LINE);
	for (int i = 60 - filled; i < 60; i++) {
		float x = 28 + i * 264 / 59.0f, y = 198 - hist[i] * 48 / 100.0f;

		ui_fill(s, x - 2, y, 5, 198 - y, 0x304FB3FF);
		if (i > 60 - filled)
			ui_line(s, 28 + (i - 1) * 264 / 59.0f, 198 - hist[i - 1] * 48 / 100.0f, x, y, 2, C_ACCENT);
	}

	ui_rrect(s, 12, 218, 296, 60, 14, C_CARD);
	ui_text(s, 28, 241, F_S, C_DIM, "메모리");
	snprintf(b, sizeof(b), "%.1fMB / %ldMB", mem_used / 1024.0, mem_total / 1024);
	ui_text_r(s, 292, 241, F_S, C_TEXT, b);
	ui_rrect(s, 28, 254, 264, 10, 5, C_LINE);
	if (mem_total) {
		int w = 264 * mem_used / mem_total;

		ui_rrect(s, 28, 254, w < 10 ? 10 : w, 10, 5, C_ACCENT);
	}

	ui_rrect(s, 12, 286, 296, 162, 14, C_CARD);
	ui_read_file("/proc/uptime", buf, sizeof(buf));
	long up = atol(buf);
	snprintf(b, sizeof(b), "%ld시간 %ld분 %ld초", up / 3600, up / 60 % 60, up % 60);
	row(s, 311, "시스템", OS_NAME " " OS_VER);
	row(s, 336, "켜진 시간", b);
	ui_read_file("/sys/class/udc/86100000.usb/state", buf, 32);
	row(s, 361, "USB", !strncmp(buf, "configured", 10) ? "맥과 연결됨" : "연결 안 됨");
	snprintf(b, sizeof(b), "%d개", procs);
	row(s, 386, "도는 프로그램", b);
	row(s, 411, "칩", "S5L8920 (Cortex-A8)");
	uname(&u);
	snprintf(b, sizeof(b), "Linux %s", u.release);
	row(s, 436, "커널", b);
}

int main(void)
{
	static const App a = { .interval = 1000, .bg_interval = 1000, .tick = tick, .draw = draw };

	tick();
	return app_run(&a);
}
