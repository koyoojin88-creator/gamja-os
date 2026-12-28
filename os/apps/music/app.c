// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 음악. /tmp/music 에 있는 MP3 를 이름 차례로 낸다. 곡은 맥에서 넣고(sound/send_music.py) 전원이 끊기면 사라진다.
 *
 * 소리는 화면 관리자가 띄우는 /os/sound 가 낸다. 무엇을 낼지는 /tmp/music.play, 크기는 /tmp/music.vol 에 적고
 * 어디까지 나갔는지는 /tmp/music.state 를 읽는다(sound/sound.c). 앱이 뒤에 있거나 화면이 꺼져도 다음 곡으로 넘어간다.
 * 알람이나 타이머의 종이 울리면 노래는 잠깐 멈춘 것이 된다. 볼륨 버튼은 소리 크기를 바꾼다.
 */
#include "../../ui.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DIR_ "/tmp/music"
enum { MAX = 300, NAME = 201 };
enum { BAR_Y = 104, PLAY_Y = 168, VOL_Y = 224, LIST_Y = 252, ROW = 41 };
enum { VOL_MIN = -60, VOL_STEP = 4, VOLS = 10, LOST = 8000 };	/* 소리 칩 -60 ~ -20dB 를 열 칸으로. LOST: 이만큼(ms) 소식이 없으면 끊긴 것으로 본다 */
static char songs[MAX][NAME], now[NAME];	/* now: 고른 곡 */
static int n, on, id, vol = 5, scroll;
static int pos, total;				/* ms */
static long long seen;				/* 마지막 소식(ui_ms) */
static const char *why;				/* 못 낸 까닭 */
static App app;

static int by_name(const void *a, const void *b) { return strcmp(a, b); }
static int find(void) { for (int i = 0; i < n; i++) if (!strcmp(songs[i], now)) return i; return -1; }

static void put(const char *path, const char *text)
{
	char t[64];
	FILE *f;

	snprintf(t, sizeof(t), "%s.new", path);
	f = fopen(t, "w");
	if (!f)
		return;
	fputs(text, f);
	if (!fclose(f))
		rename(t, path);
}

static void scan(void)
{
	DIR *d = opendir(DIR_);
	struct dirent *e;

	n = 0;
	while (d && (e = readdir(d)) && n < MAX) {
		size_t l = strlen(e->d_name);

		if (e->d_name[0] != '.' && l > 4 && l < NAME && !strcmp(e->d_name + l - 4, ".mp3") && !strchr(e->d_name, '\n'))
			strcpy(songs[n++], e->d_name);
	}
	if (d)
		closedir(d);
	qsort(songs, n, NAME, by_name);
}

static void playing(int want)
{
	if (on != want)
		app_stay(want);
	on = want;
	app.bg_interval = on ? 500 : 0;
}

static void set_vol(int v)
{
	char b[16];

	vol = v < 0 ? 0 : v > VOLS ? VOLS : v;
	snprintf(b, sizeof(b), "%d\n", VOL_MIN + vol * VOL_STEP);
	put("/tmp/music.vol", b);
}

static void play(const char *name, int from)
{
	char b[NAME + 64];

	if (name != now)
		snprintf(now, sizeof(now), "%s", name);
	if (from == 0)
		total = 0;
	pos = from;
	id = (ui_ms() & 0x3FFFFFFF) | 1;
	snprintf(b, sizeof(b), "%d %d\n" DIR_ "/%s\n", id, from, now);
	put("/tmp/music.play", b);
	set_vol(vol);
	seen = ui_ms();
	why = NULL;
	app_sound("music");
	playing(1);
}

static void stop(void)
{
	playing(0);
	app_sound("");
}

static void step(int by)	/* 앞뒤 곡으로. 끝에 닿으면 멈춘다 */
{
	int i = find() + by, was = on;

	if (i >= 0 && i < n) {
		play(songs[i], 0);
	} else {
		pos = 0;
		playing(0);
		if (was)
			app_sound("");
	}
}

static int heard(int *who, char *what, int *p, int *t, long long *at)
{
	char b[80];

	return ui_read_file("/tmp/music.state", b, sizeof(b)) > 0 && sscanf(b, "%d %7s %d %d %lld", who, what, p, t, at) == 5;
}

static void listen(void)
{
	char what[8];
	int who, p, t;
	long long at;

	if (heard(&who, what, &p, &t, &at) && who == id) {
		int run = !strcmp(what, "play");

		if (run && on && ui_ms() - at < 3000)
			seen = at;
		pos = p + (run && on && ui_ms() - at < 1000 ? ui_ms() - at : 0);
		total = t;
		if (total && pos > total)
			pos = total;
		if (on && !run) {
			if (!strcmp(what, "done"))
				step(1);
			else if (!strcmp(what, "bad")) {
				step(1);
				why = "풀 수 없는 곡이 있었어요";
			} else {	/* 종이 울렸거나 소리를 못 냈다 */
				playing(0);
				why = !strcmp(what, "fail") ? "소리를 내지 못했어요" : NULL;
			}
		}
	}
	if (on && ui_ms() - seen > LOST) {
		stop();
		why = "소리를 내지 못했어요";
	}
}

static void tick(void)
{
	static long long next;

	if (ui_ms() >= next) {
		scan();
		next = ui_ms() + 2000;
	}
	listen();
}

static void toggle(void)
{
	if (on)
		stop();
	else if (find() >= 0)
		play(now, total && pos >= total ? 0 : pos);
	else if (n)
		play(songs[0], 0);
}

/* ---- 그리기 ---- */
static void tri(Surf *s, int x, int cy, int w, Color c)	/* w 가 음수면 왼쪽을 본다 */
{
	int h = abs(w);

	for (int y = -h * 5 / 8; y <= h * 5 / 8; y++) {
		int l = h - abs(y) * 8 / 5;

		ui_fill(s, w > 0 ? x : x - l, cy + y, l, 1, c);
	}
}

static void title(char *b, int size, const char *name)
{
	snprintf(b, size, "%.*s", (int)strlen(name) - 4, name);
}

static void clock_(char *b, int size, int ms) { snprintf(b, size, "%d:%02d", ms / 60000, ms / 1000 % 60); }

static void limit(void)
{
	int most = n * ROW - (APP_H - LIST_Y);

	if (scroll > most)
		scroll = most;
	if (scroll < 0)
		scroll = 0;
}

static void draw(Surf *s)
{
	static char shown[600];
	char sig[600], b[NAME], l[16], r[16];
	const int cx = s->w / 2, w = s->w - 32, i0 = find();
	const Color key = n ? C_TEXT : C_DIM;
	unsigned sum = n;

	limit();
	for (int i = 0; i < n; i++)
		for (const char *p = songs[i]; *p; p++)
			sum = sum * 31 + (unsigned char)*p;
	clock_(l, sizeof(l), pos);
	clock_(r, sizeof(r), total);
	snprintf(sig, sizeof(sig), "%d %d %d %u %s %s %s %s", on, vol, scroll, sum, l, r, now, why ? why : "");
	if (!strcmp(sig, shown))
		return;
	strcpy(shown, sig);

	ui_fill(s, 0, 0, s->w, s->h, C_BG);
	for (int i = scroll / ROW; i < n && i * ROW - scroll < s->h - LIST_Y; i++) {	/* 목록을 먼저 그리고 위쪽을 덮는다 */
		int y = LIST_Y + i * ROW - scroll;

		title(b, sizeof(b), songs[i]);
		ui_para(s, 16, y + 26, w, F_M, i == i0 ? C_ACCENT : C_TEXT, b, 1, 0);
		ui_fill(s, 16, y + ROW - 1, w, 1, C_CARD);
	}
	ui_fill(s, 0, 0, s->w, LIST_Y, C_BG);
	ui_fill(s, 0, LIST_Y - 2, s->w, 1, C_LINE);
	if (!n) {
		ui_text_c(s, cx, LIST_Y + 76, F_M, C_TEXT, "아직 노래가 없어요");
		ui_text_c(s, cx, LIST_Y + 104, F_S, C_DIM, "맥에서 넣으면 여기에 보여요");
	}
	ui_text_c(s, cx, 26, F_S, why ? C_WARN : C_DIM, why ? why : on ? "지금 나와요" : now[0] && pos ? "잠깐 멈췄어요" : "소리는 이어폰으로만 나요");
	if (now[0]) {
		title(b, sizeof(b), now);
		if (ui_text_w(F_M, b) <= w)
			ui_text_c(s, cx, 64, F_M, C_TEXT, b);
		else
			ui_para(s, 16, 54, w, F_M, C_TEXT, b, 2, 24);
	} else {
		ui_text_c(s, cx, 64, F_M, C_DIM, n ? "노래를 골라 주세요" : "음악");
	}
	ui_rrect(s, 16, BAR_Y - 3, w, 6, 3, C_CARD);
	if (total && pos * (long long)w / total >= 6)
		ui_rrect(s, 16, BAR_Y - 3, pos * (long long)w / total, 6, 3, C_ACCENT);
	if (total) {
		ui_text(s, 16, BAR_Y + 23, F_S, C_DIM, l);
		ui_text_r(s, 16 + w, BAR_Y + 23, F_S, C_DIM, r);
	}
	tri(s, 78, PLAY_Y, -20, key);
	ui_fill(s, 55, PLAY_Y - 12, 3, 25, key);
	tri(s, s->w - 78, PLAY_Y, 20, key);
	ui_fill(s, s->w - 58, PLAY_Y - 12, 3, 25, key);
	ui_rrect(s, cx - 30, PLAY_Y - 30, 60, 60, 30, n ? C_ACCENT : C_CARD);
	if (on) {
		ui_rrect(s, cx - 11, PLAY_Y - 12, 8, 24, 2, C_BG);
		ui_rrect(s, cx + 3, PLAY_Y - 12, 8, 24, 2, C_BG);
	} else {
		tri(s, cx - 8, PLAY_Y, 22, C_BG);
	}
	ui_fill(s, 24, VOL_Y - 1, 14, 3, C_TEXT);
	ui_fill(s, s->w - 38, VOL_Y - 1, 14, 3, C_TEXT);
	ui_fill(s, s->w - 32, VOL_Y - 7, 3, 14, C_TEXT);
	for (int i = 0; i < VOLS; i++)
		ui_rrect(s, 62 + i * 20, VOL_Y - 4, 16, 8, 3, i < vol ? C_ACCENT : C_CARD);
}

static void key(int k)
{
	if (k == KEY_PREV || k == KEY_NEXT)	/* 볼륨 위가 PREV 다 */
		set_vol(vol + (k == KEY_PREV ? 1 : -1));
}

static void tap(int x, int y)
{
	if (y >= LIST_Y) {
		int i = (y - LIST_Y + scroll) / ROW;

		if (i < n)
			play(songs[i], 0);
	} else if (y > VOL_Y - 22) {
		if (x < 56 || x > SCR_W - 56)
			set_vol(vol + (x < 56 ? -1 : 1));
	} else if (y > PLAY_Y - 34) {
		if (abs(x - SCR_W / 2) < 40)
			toggle();
		else if (find() >= 0)
			step(x < SCR_W / 2 && pos < 3000 && find() > 0 ? -1 : x < SCR_W / 2 ? 0 : 1);	/* 조금 들었으면 처음부터 */
	} else if (y > BAR_Y - 20 && total && find() >= 0) {
		int p = (x < 16 ? 0 : x > SCR_W - 16 ? SCR_W - 32 : x - 16) * (long long)total / (SCR_W - 32);

		if (on)
			play(now, p);
		else
			pos = p, id = 0;	/* 멈춘 채 자리만 옮긴다. 지난 소식이 되돌리지 않게 번호를 지운다 */
	}
}

static void touch(int what, int x, int y)
{
	static int x0, y0, s0, far;

	if (what == T_DOWN) {
		x0 = x;
		y0 = y;
		s0 = scroll;
		far = 0;
		return;
	}
	far |= abs(x - x0) > 14 || abs(y - y0) > 14;
	if (far && y0 >= LIST_Y) {
		scroll = s0 + y0 - y;
		limit();
	}
	if (what == T_UP && !far)
		tap(x0, y0);
}

static App app = { .interval = 250, .tick = tick, .draw = draw, .key = key, .touch = touch };

int main(void)
{
	char what[8], b[16];
	int who, p, t, db;
	long long at;

	/* 앞서 죽은 앱이 내던 노래는 그만둔다 */
	if (heard(&who, what, &p, &t, &at) && !strcmp(what, "play") && ui_ms() - at < 3000)
		app_sound("");
	if (ui_read_file("/tmp/music.vol", b, sizeof(b)) > 0 && sscanf(b, "%d", &db) == 1)
		set_vol((db - VOL_MIN) / VOL_STEP);
	scan();
	return app_run(&app);
}
