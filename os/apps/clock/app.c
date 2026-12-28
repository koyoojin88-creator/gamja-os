// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 시계와 알람과 타이머. 아래 세 칸으로 바꾸고, 시계는 누르면 숫자판과 바늘판이 바뀐다. 볼륨 버튼과 쓸어넘기기는 넷을 차례로 넘긴다.
 *
 * 타이머는 앱이 뒤에 있거나 화면이 꺼져도 간다. 도는 동안에는 깊은 잠을 막는다. 화면 관리자가 다시 뜨면 돌던 타이머는 사라진다.
 * 알람은 하나이고 깊은 잠을 막지 않는다. 울릴 시각을 화면 관리자에 맡기면(app_wake) 전원 칩이 그때 폰을 깨운다.
 * 맞춘 것은 파일에 적어 두어 화면 관리자가 다시 떠도 남는다. /tmp 라 전원이 끊기거나 커널을 갈아타면 사라진다.
 * 둘 다 때가 되면 화면을 켜고 앞으로 나와 4초마다 종을 친다. 아무도 끄지 않으면 타이머는 1분, 알람은 5분 뒤 스스로 그만둔다.
 */
#include "../../ui.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

enum { DIGITAL, ANALOG, ALARM, TIMER, PAGES };
enum { SET, RUN, PAUSE };
enum { ONCE, DAILY, WEEKDAY };
enum { MAX_MIN = 99, RING_GAP = 4000, TAB_Y = 414, LATE = 600 };	/* 분, ms, 아래 세 칸의 위쪽 끝, 이만큼(초) 넘게 늦었으면 울리지 않는다 */
#define ALARM_FILE "/tmp/clock.alarm"
static int page, state, mins = 3, rings;
static int ring;			/* 지금 울리는 것. 0, ALARM, TIMER */
static int unit = 60000, most = 15, most_alarm = 75;	/* 1분은 몇 ms 인가, 종은 몇 번까지 치나. 시험에서만 줄인다(TIMER_TEST) */
static struct { int on, hour, min, rep, late; time_t at, last; } al = { .hour = 7 };	/* at: 다음에 울릴 때, last: 아무도 끄지 않은 지난 알람, late: 그것이 너무 늦어 울리지 않았다 */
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

static int known(time_t t)	/* 배터리로 가는 시계를 못 읽었으면 맥이 알려 주기 전에는 1970년이다 */
{
	struct tm d;

	localtime_r(&t, &d);
	return d.tm_year > 120;
}

/* 화면 관리자에 맡길 것을 맡기고, 뒤에 있을 때 다시 깰 때를 정한다. 무엇이든 바꾼 뒤에 부른다 */
static void plan(void)
{
	static int stay;
	static time_t wake;
	struct timeval tv;
	long long t = 0, a;

	if (stay != (state == RUN || ring)) {
		stay = !stay;
		app_stay(stay);
	}
	if (wake != (al.on ? al.at : 0)) {
		wake = al.on ? al.at : 0;
		app_wake(wake);
	}
	if (state == RUN)
		t = remain() + 1;
	if (al.on) {			/* 벽시계는 맥이 고쳐 줄 수 있어 30초마다는 다시 본다 */
		gettimeofday(&tv, NULL);
		a = (al.at - tv.tv_sec) * 1000LL - tv.tv_usec / 1000 + 1;
		a = a < 1 ? 1 : a > 30000 ? 30000 : a;
		t = !t || a < t ? a : t;
	}
	app.bg_interval = ring ? app.interval : t;
}

static void go(int to)
{
	long long t = remain();

	if (to == RUN)
		end = ui_ms() + t;
	left = t;
	state = to;
	plan();
}

static void start(int what)
{
	ring = page = what;
	rings = 0;
	ring_at = 0;
	app_alert(1);
}

static void hush(void)
{
	ring = 0;
	app_sound("");
	app_alert(0);
	plan();
}

/* ---- 알람 ---- */
static time_t alarm_next(time_t from)
{
	struct tm t, d;
	time_t r = 0;

	localtime_r(&from, &t);
	for (int i = 0; i < 8; i++) {
		d = t;
		d.tm_mday += i;
		d.tm_hour = al.hour;
		d.tm_min = al.min;
		d.tm_sec = 0;
		d.tm_isdst = -1;
		r = mktime(&d);
		if (r > from && !(al.rep == WEEKDAY && (d.tm_wday == 0 || d.tm_wday == 6)))
			break;
	}
	return r;
}

static void alarm_save(void)
{
	FILE *f = fopen(ALARM_FILE ".new", "w");

	if (!f)
		return;
	fprintf(f, "%d %d %d %d %lld\n", al.on, al.hour, al.min, al.rep, (long long)al.at);
	if (!fclose(f))
		rename(ALARM_FILE ".new", ALARM_FILE);
}

static void alarm_load(void)
{
	char b[64];
	int on, h, m, r;
	long long at;

	if (ui_read_file(ALARM_FILE, b, sizeof(b)) <= 0 || sscanf(b, "%d %d %d %d %lld", &on, &h, &m, &r, &at) != 5 ||
	    h < 0 || h > 23 || m < 0 || m > 59 || r < ONCE || r > WEEKDAY || at < 0)
		return;
	al.on = on == 1;
	al.hour = h;
	al.min = m;
	al.rep = r;
	al.at = at;
}

static void alarm_set(int on)
{
	time_t now = time(NULL);

	al.on = on && known(now);
	al.at = al.on ? alarm_next(now) : 0;
	al.last = 0;
	alarm_save();
	plan();
}

static void alarm_tick(void)
{
	static time_t fired;
	time_t now = time(NULL), n;

	if (!al.on || !known(now))
		return;
	n = alarm_next(now > fired + 60 ? now : fired + 60);	/* 시계가 조금 되돌아가도 같은 알람이 두 번 울리지 않는다 */
	if (n < al.at) {		/* 시계가 되돌아가 더 이른 차례가 생겼다 */
		al.at = n;
		alarm_save();
	}
	if (now < al.at)
		return;
	fired = al.last = al.at;
	al.on = al.rep != ONCE;
	al.at = al.on ? alarm_next(now) : 0;
	alarm_save();
	al.late = now - fired >= LATE;
	if (!al.late)
		start(ALARM);
}

static void tick(void)
{
	alarm_tick();
	if (state == RUN && !remain()) {
		ended = time(NULL);
		state = SET;
		start(TIMER);
	}
	if (ring && ui_ms() >= ring_at) {
		if (rings++ == (ring == ALARM ? most_alarm : most)) {
			hush();
		} else {
			app_sound("bell");
			ring_at = ui_ms() + RING_GAP;
		}
	}
	plan();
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
	if (ring)
		ui_arc(s, cx, cy, 130, 6, 0, 1, C_WARN);
	else if (remain() > 0)
		ui_arc(s, cx, cy, 130, 6, 0, (float)remain() / ((float)mins * unit), state == PAUSE ? C_DIM : C_ACCENT);
	left_text(b, sizeof(b));
	if (ring)
		strcpy(b, "0:00");
	ui_text_c(s, cx, cy + 30, F_XL, state == PAUSE ? C_DIM : C_TEXT, b);
	snprintf(b, sizeof(b), "%d분 타이머", mins);
	ui_text_c(s, cx, cy - 58, F_M, ring ? C_WARN : C_DIM, ring ? "시간이 다 됐어요" : state == PAUSE ? "잠깐 멈췄어요" : state == RUN ? b : "타이머");
	b[0] = 0;
	if (state == RUN)
		clock_text(b, sizeof(b), time(NULL) + (remain() + 500) / 1000, "에 끝나요");
	else if (state == SET && !ring && ended)
		clock_text(b, sizeof(b), ended, "에 끝났어요");
	ui_text_c(s, cx, cy + 72, F_S, state == SET ? C_WARN : C_DIM, b);
	if (state == SET && !ring)
		for (int i = 0; i < 4; i++)
			button(s, 12 + i * ADD_GAP, ADD_Y, ADD_W, ADD_H, C_CARD, C_TEXT, ADD[i].t);
	else
		ui_text_c(s, cx, ADD_Y + 26, F_S, C_DIM, ring ? "아무 버튼이나 눌러도 꺼져요" : "소리는 이어폰으로만 나요");
	if (ring)
		button(s, 12, GO_Y, 296, GO_H, C_WARN, C_BG, "끄기");
	else if (state == SET)
		button(s, 12, GO_Y, 296, GO_H, mins ? C_ACCENT : C_CARD, mins ? C_BG : C_DIM, "시작");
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
		if (state == SET ? mins > 0 : x >= 160)
			go(state == RUN ? PAUSE : RUN);
		else if (state != SET)
			go(SET);
	}
}

/* ---- 알람 화면 ---- */
enum { HOUR_Y = 196, MIN_Y = 244, REP_Y = 292, REP_W = 94, REP_GAP = 101 };
static const struct { const char *t; int x, y, w, add; } STEP[] = {
	{ "-1시간", 12, HOUR_Y, 142, -60 }, { "+1시간", 166, HOUR_Y, 142, 60 },
	{ "-10분", 12, MIN_Y, ADD_W, -10 }, { "-1분", 88, MIN_Y, ADD_W, -1 }, { "+1분", 164, MIN_Y, ADD_W, 1 }, { "+10분", 240, MIN_Y, ADD_W, 10 } };
static const char *const REP[] = { "한 번", "매일", "평일" };

static void alarm_text(char *b, int n)
{
	time_t now = time(NULL);
	int m = (al.at - now + 59) / 60;

	if (!known(now))
		snprintf(b, n, "아직 시간을 몰라요. 맥과 연결하면 맞춰져요");
	else if (ring)
		clock_text(b, n, now, "");
	else if (al.last)
		clock_text(b, n, al.last, al.late ? "에 울리지 못했어요" : "에 울렸어요");
	else if (!al.on)
		snprintf(b, n, "꺼져 있어요");
	else if (m >= 24 * 60)
		snprintf(b, n, "%d일 %d시간 뒤에 울려요", m / 1440, m / 60 % 24);
	else if (m >= 60)
		snprintf(b, n, "%d시간 %d분 뒤에 울려요", m / 60, m % 60);
	else
		snprintf(b, n, "%d분 뒤에 울려요", m);
}

static void draw_alarm(Surf *s)
{
	int cx = s->w / 2;
	char b[80];

	ui_text_c(s, cx, 46, F_M, ring ? C_WARN : C_DIM, ring ? "알람이 울려요" : al.hour < 12 ? "오전" : "오후");
	snprintf(b, sizeof(b), "%d:%02d", al.hour % 12 ? al.hour % 12 : 12, al.min);
	ui_text_c(s, cx, 134, F_XL, al.on || ring ? C_TEXT : C_DIM, b);
	alarm_text(b, sizeof(b));
	ui_text_c(s, cx, 172, F_S, al.last && !ring ? C_WARN : al.on ? C_ACCENT : C_DIM, b);
	if (ring) {
		ui_text_c(s, cx, ADD_Y + 26, F_S, C_DIM, "아무 버튼이나 눌러도 꺼져요");
		button(s, 12, GO_Y, 296, GO_H, C_WARN, C_BG, "끄기");
		return;
	}
	for (int i = 0; i < 6; i++)
		button(s, STEP[i].x, STEP[i].y, STEP[i].w, ADD_H, C_CARD, C_TEXT, STEP[i].t);
	for (int i = 0; i < 3; i++)
		button(s, 12 + i * REP_GAP, REP_Y, REP_W, ADD_H, i == al.rep ? C_LINE : C_CARD, i == al.rep ? C_ACCENT : C_DIM, REP[i]);
	ui_text_c(s, cx, 347, F_S, C_DIM, "소리는 이어폰으로만 나요");
	button(s, 12, GO_Y, 296, GO_H, al.on ? C_LINE : C_ACCENT, al.on ? C_TEXT : C_BG, al.on ? "알람 끄기" : "알람 켜기");
}

static void tap_alarm(int x, int y)
{
	for (int i = 0; i < 6; i++)
		if (x >= STEP[i].x && x < STEP[i].x + STEP[i].w && y >= STEP[i].y && y < STEP[i].y + ADD_H) {
			int m = al.hour * 60 + al.min + STEP[i].add;

			m = (m + 1440) % 1440;
			al.hour = m / 60;
			al.min = m % 60;
			alarm_set(al.on);
		}
	if (y >= REP_Y && y < REP_Y + ADD_H && x >= 12 && (x - 12) % REP_GAP < REP_W && (x - 12) / REP_GAP < 3) {
		al.rep = (x - 12) / REP_GAP;
		alarm_set(al.on);
	} else if (y >= GO_Y && y < GO_Y + GO_H) {
		alarm_set(!al.on);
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

static void tab(Surf *s, int i, int on, int busy, const char *text)
{
	int x = i * s->w / 3, w = s->w / 3;

	if (on)
		ui_fill(s, x, TAB_Y, w, 2, C_ACCENT);
	ui_text_c(s, x + w / 2, TAB_Y + 27, F_M, on ? C_TEXT : busy ? C_ACCENT : C_DIM, text);
}

static void draw(Surf *s)
{
	static char shown[192];
	char now[192], b[80], l[16];
	const int face = page < ALARM;

	/* 초가 바뀌거나 무엇을 눌렀을 때만 그린다 */
	left_text(l, sizeof(l));
	alarm_text(b, sizeof(b));
	snprintf(now, sizeof(now), "%d %d %d %d %s %lld %d %d %d %d %d %s", page, state, ring, mins, l, face || state == RUN ? (long long)time(NULL) : 0LL,
		 ended != 0, al.on, al.hour, al.min, al.rep, page == ALARM ? b : "");
	if (!strcmp(now, shown))
		return;
	strcpy(shown, now);
	ui_fill(s, 0, 0, s->w, s->h, C_BG);
	if (page == TIMER)
		draw_timer(s);
	else if (page == ALARM)
		draw_alarm(s);
	else
		draw_clock(s);
	ui_fill(s, 0, TAB_Y, s->w, 1, C_LINE);
	tab(s, 0, face, 0, "시계");
	snprintf(b, sizeof(b), al.on && page != ALARM ? "알람 %d:%02d" : "알람", al.hour % 12 ? al.hour % 12 : 12, al.min);
	tab(s, 1, page == ALARM, al.on, b);
	snprintf(b, sizeof(b), page == TIMER || state == SET ? "타이머" : "타이머 %s", l);
	tab(s, 2, page == TIMER, state == RUN, b);
}

static void quiet(void)	/* 사람이 껐다 */
{
	if (ring == TIMER)
		ended = 0;
	else
		al.last = 0;
	hush();
}

static void key(int k)
{
	if (ring)
		quiet();
	else if (k == KEY_NEXT || k == KEY_PREV)
		page = (page + (k == KEY_NEXT ? 1 : PAGES - 1)) % PAGES;
}

static void tap(int x, int y)
{
	static int face;	/* 다른 칸으로 가기 전에 보던 시계 */

	if (page < ALARM)
		face = page;
	if (ring) {
		if (y >= GO_Y && y < GO_Y + GO_H)
			quiet();
	} else if (y >= TAB_Y)
		page = x < SCR_W / 3 ? face : x < SCR_W * 2 / 3 ? ALARM : TIMER;
	else if (page == TIMER)
		tap_timer(x, y);
	else if (page == ALARM)
		tap_alarm(x, y);
	else
		page = page == DIGITAL ? ANALOG : DIGITAL;
}

static App app = { .interval = 250, .tick = tick, .draw = draw, .key = key, .tap = tap };

int main(void)
{
	if (getenv("TIMER_TEST"))
		sscanf(getenv("TIMER_TEST"), "%d %d %d", &unit, &most, &most_alarm);
	alarm_load();
	app.bg_interval = al.on;	/* 뒤에서 떴어도 한 번은 돌아 plan 까지 간다 */
	return app_run(&app);
}
