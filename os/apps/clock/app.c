// SPDX-License-Identifier: GPL-3.0-or-later
/* 시계. 누르거나 볼륨 버튼으로 숫자판과 바늘판을 바꾼다. */
#include "../../ui.h"
#include <math.h>
#include <stdio.h>
#include <sys/time.h>
#include <time.h>

static int analog;
static const char *const DAY[] = { "일요일", "월요일", "화요일", "수요일", "목요일", "금요일", "토요일" };

static void hand(Surf *s, int cx, int cy, float turn, float len, float back, float w, Color c)
{
	float a = turn * 2 * (float)M_PI, dx = sinf(a), dy = -cosf(a);

	ui_line(s, cx - dx * back, cy - dy * back, cx + dx * len, cy + dy * len, w, c);
}

static void draw(Surf *s)
{
	struct timeval tv;
	struct tm t;
	char b[64];
	int cx = s->w / 2, cy = 196;

	gettimeofday(&tv, NULL);
	localtime_r(&tv.tv_sec, &t);
	ui_fill(s, 0, 0, s->w, s->h, C_BG);
	if (t.tm_year <= 120) {		/* 배터리로 가는 시계를 아직 못 읽어, 맥이 알려 주기 전에는 1970년이다 */
		ui_text_c(s, cx, 210, F_M, C_TEXT, "아직 시간을 몰라요");
		ui_text_c(s, cx, 240, F_S, C_DIM, "맥과 연결하면 맞춰져요");
		return;
	}
	if (analog) {
		for (int i = 0; i < 60; i++) {
			float a = i / 60.0f * 2 * (float)M_PI, dx = sinf(a), dy = -cosf(a);
			int big = i % 5 == 0;

			ui_line(s, cx + dx * (big ? 112 : 120), cy + dy * (big ? 112 : 120), cx + dx * 126, cy + dy * 126,
				big ? 3 : 1.2f, big ? C_TEXT : C_DIM);
		}
		float sec = t.tm_sec, min = t.tm_min + sec / 60, hr = t.tm_hour % 12 + min / 60;
		hand(s, cx, cy, hr / 12, 66, 12, 7, C_TEXT);
		hand(s, cx, cy, min / 60, 100, 12, 5, C_TEXT);
		hand(s, cx, cy, sec / 60, 112, 22, 2, C_WARN);
		ui_arc(s, cx, cy, 3, 6, 0, 1, C_WARN);
	} else {
		ui_arc(s, cx, cy, 136, 5, 0, 1, C_CARD);
		ui_arc(s, cx, cy, 136, 5, 0, t.tm_sec / 60.0f, C_ACCENT);
		snprintf(b, sizeof(b), "%d:%02d", t.tm_hour % 12 ? t.tm_hour % 12 : 12, t.tm_min);
		ui_text_c(s, cx, cy + 30, F_XL, C_TEXT, b);
		ui_text_c(s, cx, cy - 58, F_M, C_DIM, t.tm_hour < 12 ? "오전" : "오후");
		snprintf(b, sizeof(b), "%02d", t.tm_sec);
		ui_text_c(s, cx, cy + 92, F_L, C_ACCENT, b);
	}
	snprintf(b, sizeof(b), "%d월 %d일 %s", t.tm_mon + 1, t.tm_mday, DAY[t.tm_wday]);
	ui_text_c(s, cx, 388, F_L, C_TEXT, b);
	snprintf(b, sizeof(b), "%d년", t.tm_year + 1900);
	ui_text_c(s, cx, 416, F_S, C_DIM, b);
}

static void key(int k)
{
	if (k == KEY_NEXT || k == KEY_PREV)
		analog = !analog;
}

static void tap(int x, int y) { analog = !analog; }

int main(void)
{
	static const App a = { .interval = 250, .draw = draw, .key = key, .tap = tap };

	return app_run(&a);
}
