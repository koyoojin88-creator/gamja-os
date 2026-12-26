// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 책상 전광판. 컴퓨터가 /tmp/board.txt 에 넣어 주는 값을 읽어 그린다(보기: board-demo.sh).
 * 시계와 버스 남은 시간은 폰이 스스로 계산한다. 카드는 12초마다 넘어가고 쓸어넘기거나 누르거나 볼륨 버튼으로도 넘긴다.
 *
 * 와이파이로도 받는다. /tmp/board.url 에 주소(http://…)를 한 줄 넣어 두면, 이 앱이 앞에 있고 와이파이가 이어진 동안 1분마다 같은 글을 받아 온다.
 *
 * 줄 형식은 탭으로 나눈 칸이다. 카드 하나는 CARD 줄과 그 뒤에 오는 줄들이다.
 *   TIME 보낸시각(초) / WX 하늘 최저 최고 비% 회사08시 회사18시 / HOME 온도 습도 잰시각(초) / FOOT 바닥글
 *   CARD 제목 / BUS 이름 시각들(빈칸으로) 내일첫차 / BIG ok|bad 글 / P 글(접어서) / SUB 작은 글(접어서)
 *   EV 때 글 / Q 이름 값 변화 up|down|flat
 */
#include "../../net.h"
#include "../../ui.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SRC "/tmp/board.txt"
#define URL "/tmp/board.url"
#define NEW "/tmp/board.new"	/* 받는 중인 글. 다 받은 뒤에 SRC 로 바꿔 끼운다 */
#define EVERY 60		/* 값이 이 초보다 묵으면 받아 온다 */
#define AGAIN 10000		/* 못 받았으면 이 밀리초 뒤에 다시 */
#define GIVEUP 15000		/* 이 밀리초 안에 못 받으면 그만둔다 */
#define TURN 12000		/* 카드 넘김 간격(밀리초) */
#define STALE 900		/* 컴퓨터가 5분마다 보내므로 15분 넘게 안 오면 묵은 값이다 */
#define C_UP  0xFFFF6B6B
#define C_DN  0xFF5AB0FF
#define C_OK  0xFF7FE0A8

#define MAXL 160
static char text[16384], *f[MAXL][8];	/* 줄마다 탭으로 나눈 칸 */
static int lines, card[32], cards, cur;
static long sent;
static long long turn_at;
static char *wx[8], *home[8], *foot;
static const char *const DAY[] = { "일", "월", "화", "수", "목", "금", "토" };

static void load(void)
{
	static struct timespec seen;
	struct stat st;
	char *p = text, title[64] = "";

	if (stat(SRC, &st) || (st.st_mtim.tv_sec == seen.tv_sec && st.st_mtim.tv_nsec == seen.tv_nsec))
		return;
	seen = st.st_mtim;
	if (cards)
		snprintf(title, sizeof(title), "%s", f[card[cur]][1]);
	ui_read_file(SRC, text, sizeof(text));
	lines = cards = 0;
	sent = 0;
	foot = NULL;
	memset(wx, 0, sizeof(wx));
	memset(home, 0, sizeof(home));
	while (*p && lines < MAXL) {
		char *end = strchr(p, '\n');
		char **c = f[lines];

		if (end)
			*end = 0;
		for (int i = 0; i < 8; i++) {	/* 모자란 칸은 빈 글로 채워 둔다 */
			c[i] = p ? p : "";
			if (p && (p = strchr(p, '\t')))
				*p++ = 0;
		}
		if (!strcmp(c[0], "TIME"))
			sent = atol(c[1]);
		else if (!strcmp(c[0], "WX"))
			memcpy(wx, c, sizeof(wx));
		else if (!strcmp(c[0], "HOME"))
			memcpy(home, c, sizeof(home));
		else if (!strcmp(c[0], "FOOT"))
			foot = c[1];
		else {
			if (!strcmp(c[0], "CARD") && cards < 32)
				card[cards++] = lines;
			lines++;
		}
		if (!end)
			break;
		p = end + 1;
	}
	/* 새 값이 와도 보던 카드를 이어서 보인다 */
	for (int i = 0; i < cards; i++)
		if (!strcmp(f[card[i]][1], title) && (i == cur || cur >= cards))
			return;
	for (int i = 0; i < cards; i++)
		if (!strcmp(f[card[i]][1], title)) {
			cur = i;
			return;
		}
	cur = 0;
}

/* 받은 글이 온전하면 바꿔 끼우고, 폰 시계가 3초 넘게 어긋났으면 맞춘다 */
static void take(void)
{
	static char b[sizeof(text)];
	struct timespec t = { 0 };
	long off;
	int n = ui_read_file(NEW, b, sizeof(b));

	if (n <= 0 || b[n - 1] != '\n' || sscanf(b, "TIME\t%ld", &off) != 1 || rename(NEW, SRC))
		return;
	t.tv_sec = off;
	off -= time(NULL);
	if (off > 3 || off < -3)
		clock_settime(CLOCK_REALTIME, &t);
}

static void fetch(void)
{
	static pid_t pid;
	static long long at;		/* 도는 중이면 띄운 때, 아니면 다시 해 볼 때 */
	char url[256];
	long age = time(NULL) - sent;
	Net net;
	int st;

	if (pid > 0) {
		if (!waitpid(pid, &st, WNOHANG)) {
			if (ui_ms() - at > GIVEUP)
				kill(pid, SIGKILL);
			return;
		}
		pid = 0;
		at = ui_ms() + AGAIN;
		if (WIFEXITED(st) && !WEXITSTATUS(st))
			take();
		return;
	}
	if ((age >= 0 && age < EVERY) || ui_ms() < at || ui_read_file(URL, url, sizeof(url)) <= 0)
		return;
	url[strcspn(url, "\r\n")] = 0;
	net_look(&net);
	if (net.state != NET_ON || strncmp(url, "http://", 7))
		return;
	at = ui_ms();
	pid = fork();
	if (pid)
		return;
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	execlp("wget", "wget", "-q", "-T", "5", "-O", NEW, url, NULL);
	_exit(127);
}

static void tick(void)
{
	fetch();
	load();
	if (cards && ui_ms() > turn_at) {
		if (turn_at)
			cur = (cur + 1) % cards;
		turn_at = ui_ms() + TURN;
	}
}

static const char *ago(long sec, char *b, int n)
{
	if (sec < 3600)
		snprintf(b, n, "%ld분 전", sec / 60);
	else if (sec < 86400)
		snprintf(b, n, "%ld시간 전", sec / 3600);
	else
		snprintf(b, n, "%ld일 전", sec / 86400);
	return b;
}

static int bus(Surf *s, int y, const char *label, const char *times, const char *tomorrow, int now)
{
	char b[64], rest[200] = "";
	int next = -1, h, m, n, any = 0;

	for (const char *p = times; sscanf(p, "%d:%d%n", &h, &m, &n) == 2; p += n) {
		int t = h * 60 + m;

		any = 1;
		if (t < now)
			continue;
		if (next < 0)
			next = t;
		else if (strlen(rest) < 180)
			snprintf(rest + strlen(rest), sizeof(rest) - strlen(rest), "%s%d:%02d", rest[0] ? "  " : "", h, m);
	}
	ui_text(s, 24, y + 22, F_S, C_DIM, label);
	if (next < 0) {
		if (tomorrow[0]) {
			ui_text(s, 70, y + 34, F_N, C_DIM, tomorrow);
			ui_text_r(s, 296, y + 30, F_M, C_TEXT, "내일 첫차");
		}
		ui_text(s, 70, y + (tomorrow[0] ? 60 : 24), tomorrow[0] ? F_S : F_M, C_DIM, any ? "오늘 운행은 끝났어요" : "오늘은 운행이 없어요");
		return y + 96;
	}
	snprintf(b, sizeof(b), "%d:%02d", next / 60, next % 60);
	ui_text(s, 70, y + 34, F_N, C_HOT, b);
	int left = next - now;
	if (left >= 60)
		snprintf(b, sizeof(b), "%d시간 %d분 뒤", left / 60, left % 60);
	else
		snprintf(b, sizeof(b), left ? "%d분 뒤" : "지금", left);
	ui_text_r(s, 296, y + 30, F_M, left <= 10 ? C_WARN : C_TEXT, b);
	ui_para(s, 70, y + 60, 226, F_S, C_DIM, rest[0] ? rest : "마지막 차예요", 2, 18);
	return y + 96;
}

static void draw_card(Surf *s, int top, int bottom, int now)
{
	int i = card[cur], y = top + 40, first = 1;

	ui_text(s, 24, top + 26, F_S, C_ACCENT, f[i][1]);
	for (i++; i < lines && strcmp(f[i][0], "CARD") && y < bottom - 12; i++) {
		char **c = f[i];

		if (!strcmp(c[0], "BUS")) {
			y = bus(s, y, c[1], c[2], c[3], now);
		} else if (!strcmp(c[0], "BIG")) {
			ui_text(s, 24, y + 26, F_L, strcmp(c[1], "ok") ? C_UP : C_OK, c[2]);
			y += 46;
		} else if (!strcmp(c[0], "P") || !strcmp(c[0], "SUB")) {
			int big = c[0][0] == 'P', lh = big ? 22 : 19, room = (bottom - 4 - y) / lh;

			if (!first)
				y += 8, room = (bottom - 4 - y) / lh;
			/* 한 카드에 글이 하나뿐이면 있는 만큼, 여럿이면 세 줄까지 */
			int alone = i + 1 >= lines || (first && strcmp(f[i + 1][0], "P"));
			int max = alone ? room : room < 3 ? room : 3;
			if (max > 0)
				y = ui_para(s, 24, y + lh - 5, 272, big ? F_M : F_S, big ? C_TEXT : C_DIM, c[1], max, lh) + 5;
		} else if (!strcmp(c[0], "EV")) {
			int x = ui_text(s, 24, y + 18, F_S, C_HOT, c[1]);

			ui_para(s, x < 104 ? 112 : x + 10, y + 19, x < 104 ? 184 : 286 - x, F_M, C_TEXT, c[2], 1, 22);
			y += 31;
		} else if (!strcmp(c[0], "Q")) {
			Color col = !strcmp(c[4], "up") ? C_UP : !strcmp(c[4], "down") ? C_DN : C_DIM;

			ui_text_r(s, 296, y + 22, F_M, col, c[3]);
			ui_text_r(s, 232, y + 22, F_M, C_TEXT, c[2]);
			ui_para(s, 24, y + 22, 200 - ui_text_w(F_M, c[2]), F_M, C_TEXT, c[1], 1, 22);
			y += 40;
			ui_fill(s, 24, y - 6, 272, 1, C_LINE);
		}
		first = 0;
	}
}

static void draw(Surf *s)
{
	time_t t = time(NULL);
	struct tm tm;
	char b[96], a[32];
	int cx = s->w / 2;

	localtime_r(&t, &tm);
	ui_fill(s, 0, 0, s->w, s->h, C_BG);
	if (tm.tm_year <= 120 || !cards) {
		ui_text_c(s, cx, 210, F_M, C_TEXT, "컴퓨터가 보내는 값을 기다려요");
		ui_text_c(s, cx, 238, F_S, C_DIM, "board.txt 를 보내면 여기에 떠요");
		return;
	}
	snprintf(b, sizeof(b), "%02d:%02d", tm.tm_hour, tm.tm_min);
	ui_text_c(s, cx, 78, F_XL, C_TEXT, b);
	snprintf(b, sizeof(b), "%d월 %d일 %s요일", tm.tm_mon + 1, tm.tm_mday, DAY[tm.tm_wday]);
	ui_text_c(s, cx, 108, F_M, C_DIM, b);

	ui_rrect(s, 12, 120, 144, 54, 12, C_CARD);
	if (wx[0]) {
		snprintf(b, sizeof(b), "%s %s/%s°", wx[1], wx[2], wx[3]);
		ui_para(s, 24, 143, 130, F_M, C_TEXT, b, 1, 20);
		snprintf(b, sizeof(b), "비 %s%%  회사 %s→%s°", wx[4], wx[5], wx[6]);
		ui_para(s, 24, 163, 126, F_S, C_DIM, b, 1, 16);
	} else {
		ui_text(s, 24, 152, F_S, C_DIM, "날씨 자료가 없어요");
	}
	ui_rrect(s, 164, 120, 144, 54, 12, C_CARD);
	if (home[0]) {
		long age = t - atol(home[3]);

		snprintf(b, sizeof(b), "집 %s° %s%%", home[1], home[2]);
		ui_text(s, 176, 143, F_M, age > 1800 ? C_DIM : C_OK, b);
		snprintf(b, sizeof(b), age > 1800 ? "%s 값이에요" : "방금 잰 값이에요", ago(age, a, sizeof(a)));
		ui_text(s, 176, 163, F_S, age > 1800 ? C_WARN : C_DIM, b);
	} else {
		ui_text(s, 176, 152, F_S, C_DIM, "집 온습도를 못 받았어요");
	}

	ui_rrect(s, 12, 182, 296, 244, 14, C_CARD);
	draw_card(s, 182, 426, tm.tm_hour * 60 + tm.tm_min);

	/* 바닥: 카드 위치 점과 자료 이름. 값이 묵었으면 그 사실을 먼저 알린다 */
	for (int i = 0; i < cards; i++)
		ui_rrect(s, 12 + i * 9, 439, i == cur ? 7 : 5, 5, 2, i == cur ? C_ACCENT : C_LINE);
	if (sent && t - sent > STALE) {
		snprintf(b, sizeof(b), "컴퓨터에서 %s에 받은 값이에요", ago(t - sent, a, sizeof(a)));
		ui_text_r(s, 308, 446, F_S, C_WARN, b);
	} else if (foot) {
		ui_text_r(s, 308, 446, F_S, C_DIM, foot);
	}
}

static void key(int k)
{
	if (!cards || (k != KEY_NEXT && k != KEY_PREV))
		return;
	cur = (cur + (k == KEY_NEXT ? 1 : cards - 1)) % cards;
	turn_at = ui_ms() + TURN * 2;	/* 손으로 넘겼으면 조금 더 둔다 */
}

static void tap(int x, int y) { key(x < SCR_W / 3 ? KEY_PREV : KEY_NEXT); }

int main(void)
{
	static const App a = { .interval = 500, .tick = tick, .draw = draw, .key = key, .tap = tap };

	return app_run(&a);
}
