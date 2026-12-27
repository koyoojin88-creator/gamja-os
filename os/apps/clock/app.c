// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 시계와 타이머. 아래 두 칸으로 바꾸고, 시계는 누르면 숫자판과 바늘판이 바뀐다. 볼륨 버튼과 쓸어넘기기는 셋을 차례로 넘긴다.
 *
 * 타이머는 앱이 뒤에 있거나 화면이 꺼져도 간다. 도는 동안에는 깊은 잠을 막는다. 끝나면 화면을 켜고 앞으로 나와
 * 4초마다 종을 치고, 1분 동안 아무도 끄지 않으면 스스로 그만둔다. 화면 관리자가 다시 뜨면 돌던 타이머는 사라진다.
 */
#include "../../ui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

enum { DIGITAL, ANALOG, TIMER, PAGES };
enum { SET, RUN, PAUSE, RING };
enum { MAX_MIN = 99, RING_GAP = 4000, TAB_Y = 414 };	/* 분, ms, 아래 두 칸의 위쪽 끝 */
static int page, state, mins = 3, rings;
static int unit = 60000, most = 15;	/* 1분은 몇 ms 인가, 종은 몇 번까지 치나. 시험에서만 줄인다(TIMER_TEST) */
static long long end, left, ring_at;	/* 끝나는 때, 멈췄을 때 남은 것, 다음 종(ui_ms) */
static time_t ended;			/* 아무도 끄지 않은 채 끝난 때 */
static App app;
static const char *const DAY[] = { "일요일", "월요일", "화요일", "수요일", "목요일", "금요일", "토요일" };

static void hand(Surf *s, int cx, int cy, float turn, float len, float back, float w, Color c)
{
	float a = turn * 2 * (float)M_PI, dx = sinf(a), dy = -cosf(a);

	ui_line(s, cx - dx * back, cy - dy * back, cx + dx * len, cy + dy * len, w, c);
}

/* ---- 타이머 ---- */
static long long remain(void)
{
	long long t = state == RUN ? end - ui_ms() : state == PAUSE ? left : state == SET ? (long long)mins * unit : 0;

	return t > 0 ? t : 0;
}

static void go(int to)
{
	long long t = remain();

	if (to == RUN)
		end = ui_ms() + t;
	left = t;
	state = to;
	app_stay(to == RUN || to == RING);
	app.bg_interval = to == RUN ? (t > 0 ? t : 1) : to == RING ? app.interval : 0;	/* 뒤에서는 끝날 때 한 번만 깬다 */
}

static void hush(void)
{
	go(SET);
	app_sound("");
	app_alert(0);
}

static void tick(void)
{
	if (state == RUN && !remain()) {
		go(RING);
		page = TIMER;
		rings = 0;
		ring_at = 0;
		ended = time(NULL);
		app_alert(1);
	}
	if (state == RING && ui_ms() >= ring_at) {
		if (rings++ == most) {
			hush();
		} else {
			app_sound("bell");
			ring_at = ui_ms() + RING_GAP;
		}
	}
	if (state == RUN)
		app.bg_interval = remain() + 1;
}

static void clock_text(char *b, int n, time_t at, const char *tail)
{
	struct tm t;

	localtime_r(&at, &t);
	b[0] = 0;
	if (t.tm_year > 120)
		snprintf(b, n, "%s %d:%02d%s", t.tm_hour < 12 ? "오전" : "오후", t.tm_hour % 12 ? t.tm_hour % 12 : 12, t.tm_min, tail);
}

static void left_text(char *b, int n)
{
	int sec = (remain() + 999) / 1000;

	snprintf(b, n, "%d:%02d", sec / 60, sec % 60);
}

static void button(Surf *s, int x, int y, int w, int h, Color c, Color t, const char *text)
{
	ui_rrect(s, x, y, w, h, h / 2, c);
	ui_text_c(s, x + w / 2, y + h / 2 + 6, F_M, t, text);
}

static const struct { const char *t; int add; } ADD[] = { { "지우기", 0 }, { "+1분", 1 }, { "+5분", 5 }, { "+10분", 10 } };
enum { ADD_Y = 304, ADD_W = 68, ADD_GAP = 76, ADD_H = 40, GO_Y = 354, GO_H = 48 };

static void draw_timer(Surf *s)
{
	int cx = s->w / 2, cy = 156;
	char b[64];

	ui_arc(s, cx, cy, 130, 6, 0, 1, C_CARD);
	if (state == RING)
		ui_arc(s, cx, cy, 130, 6, 0, 1, C_WARN);
	else if (remain() > 0)
		ui_arc(s, cx, cy, 130, 6, 0, (float)remain() / ((float)mins * unit), state == PAUSE ? C_DIM : C_ACCENT);
	left_text(b, sizeof(b));
	ui_text_c(s, cx, cy + 30, F_XL, state == PAUSE ? C_DIM : C_TEXT, b);
	snprintf(b, sizeof(b), "%d분 타이머", mins);
	ui_text_c(s, cx, cy - 58, F_M, state == RING ? C_WARN : C_DIM, state == RING ? "시간이 다 됐어요" : state == PAUSE ? "잠깐 멈췄어요" : state == RUN ? b : "타이머");
	b[0] = 0;
	if (state == RUN)
		clock_text(b, sizeof(b), time(NULL) + (remain() + 500) / 1000, "에 끝나요");
	else if (state == SET && ended)
		clock_text(b, sizeof(b), ended, "에 끝났어요");
	ui_text_c(s, cx, cy + 72, F_S, state == SET ? C_WARN : C_DIM, b);
	if (state == SET)
		for (int i = 0; i < 4; i++)
			button(s, 12 + i * ADD_GAP, ADD_Y, ADD_W, ADD_H, C_CARD, C_TEXT, ADD[i].t);
	else
		ui_text_c(s, cx, ADD_Y + 26, F_S, C_DIM, state == RING ? "아무 버튼이나 눌러도 꺼져요" : "소리는 이어폰으로만 나요");
	if (state == SET)
		button(s, 12, GO_Y, 296, GO_H, mins ? C_ACCENT : C_CARD, mins ? C_BG : C_DIM, "시작");
	else if (state == RING)
		button(s, 12, GO_Y, 296, GO_H, C_WARN, C_BG, "끄기");
	else {
		button(s, 12, GO_Y, 142, GO_H, C_CARD, C_TEXT, "그만");
		button(s, 166, GO_Y, 142, GO_H, state == RUN ? C_LINE : C_ACCENT, state == RUN ? C_TEXT : C_BG, state == RUN ? "잠깐 멈춤" : "계속");
	}
}

static void tap_timer(int x, int y)
{
	if (state == SET && y >= ADD_Y && y < ADD_Y + ADD_H && x >= 12 && (x - 12) % ADD_GAP < ADD_W) {
		int add = ADD[(x - 12) / ADD_GAP % 4].add;

		mins = add ? mins + add : 0;
		if (mins > MAX_MIN)
			mins = MAX_MIN;
		ended = 0;
	} else if (y >= GO_Y && y < GO_Y + GO_H) {
		ended = 0;
		if (state == RING)
			hush();
		else if (state == SET ? mins > 0 : x >= 160)
			go(state == RUN ? PAUSE : RUN);
		else if (state != SET)
			go(SET);
	}
}

/* ---- 시계 ---- */
static void draw_clock(Surf *s)
{
	struct timeval tv;
	struct tm t;
	char b[64];
	int cx = s->w / 2, cy = 178;

	gettimeofday(&tv, NULL);
	localtime_r(&tv.tv_sec, &t);
	if (t.tm_year <= 120) {		/* 배터리로 가는 시계를 아직 못 읽어, 맥이 알려 주기 전에는 1970년이다 */
		ui_text_c(s, cx, 210, F_M, C_TEXT, "아직 시간을 몰라요");
		ui_text_c(s, cx, 240, F_S, C_DIM, "맥과 연결하면 맞춰져요");
		return;
	}
	if (page == ANALOG) {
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
	ui_text_c(s, cx, 364, F_L, C_TEXT, b);
	snprintf(b, sizeof(b), "%d년", t.tm_year + 1900);
	ui_text_c(s, cx, 390, F_S, C_DIM, b);
}

static void draw(Surf *s)
{
	static char shown[96];
	char now[96], b[64], l[16];
	const int on = page == TIMER;

	/* 초가 바뀌거나 무엇을 눌렀을 때만 그린다 */
	left_text(l, sizeof(l));
	snprintf(now, sizeof(now), "%d %d %d %s %lld %d", page, state, mins, l, on && state != RUN ? 0LL : (long long)time(NULL), ended != 0);
	if (!strcmp(now, shown))
		return;
	strcpy(shown, now);
	ui_fill(s, 0, 0, s->w, s->h, C_BG);
	if (on)
		draw_timer(s);
	else
		draw_clock(s);
	snprintf(b, sizeof(b), on || state == SET ? "타이머" : "타이머 %s", l);
	ui_fill(s, 0, TAB_Y, s->w, 1, C_LINE);
	ui_fill(s, on ? 160 : 0, TAB_Y, 160, 2, C_ACCENT);
	ui_text_c(s, 80, TAB_Y + 27, F_M, on ? C_DIM : C_TEXT, "시계");
	ui_text_c(s, 240, TAB_Y + 27, F_M, on ? C_TEXT : state == RUN ? C_ACCENT : C_DIM, b);
}

static void key(int k)
{
	if (state == RING) {
		ended = 0;
		hush();
	} else if (k == KEY_NEXT || k == KEY_PREV) {
		page = (page + (k == KEY_NEXT ? 1 : PAGES - 1)) % PAGES;
	}
}

static void tap(int x, int y)
{
	static int face;	/* 타이머로 가기 전에 보던 시계 */

	if (page != TIMER)
		face = page;
	if (y >= TAB_Y)
		page = x < 160 ? face : TIMER;
	else if (page == TIMER)
		tap_timer(x, y);
	else
		page = page == DIGITAL ? ANALOG : DIGITAL;
}

static App app = { .interval = 250, .tick = tick, .draw = draw, .key = key, .tap = tap };

int main(void)
{
	if (getenv("TIMER_TEST"))
		sscanf(getenv("TIMER_TEST"), "%d %d", &unit, &most);
	return app_run(&app);
}
