// SPDX-License-Identifier: GPL-3.0-or-later
/* 전원 돌보기(os/power.c)를 꾸민 배터리로 돌려 본다. 시간은 건너뛰고, USB 한도가 언제 바뀌는지만 본다. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static unsigned fake_sleep(unsigned s);
#define main power_main
#define sleep fake_sleep
#define fopen fake_fopen
static FILE *fake_fopen(const char *p, const char *m);
#include "../power.c"
#undef main
#undef sleep
#undef fopen

static int now, plugged = 1, temp = 330, broken, limit_ma = 100, joined = 1, resets, bad;
static int state = BAT_CHARGING, mah = 900, restarts, works = 1;

int battery_open(void) { return 0; }
int battery_power(void) { return plugged; }
int battery_limit(void) { return limit_ma; }
int battery_set_limit(int ma) { limit_ma = ma; return 0; }
int battery_resume(void) { return 0; }
int battery_restart(void) { restarts++; if (works) state = BAT_CHARGING; return 0; }
int battery_read(Battery *b) { memset(b, 0, sizeof(*b)); b->temp = temp; b->state = state; b->mah = mah; b->full_mah = 989; return broken ? -1 : 0; }

static FILE *fake_fopen(const char *p, const char *m)
{
	FILE *f = tmpfile();

	if (*m == 'r') {
		fputs(joined ? "configured\n" : "not attached\n", f);
		rewind(f);
	} else if (strstr(p, "soft_connect")) {
		resets++;
	}
	return f;
}

static void want(const char *what, int ma)
{
	int ok = limit_ma == ma;

	printf("%3d초 %s: %dmA %s\n", now, what, limit_ma, ok ? "맞음" : "틀림");
	bad |= !ok;
}

static void times(const char *what, int n)
{
	int ok = restarts == n;

	printf("%3d초 %s: 새로 시작 %d번 %s\n", now, what, restarts, ok ? "맞음" : "틀림");
	bad |= !ok;
	restarts = 0;
}

static unsigned fake_sleep(unsigned s)
{
	int was = now;

	now += s;
#define AT(t) (was < (t) && now >= (t))
	if (AT(20)) { want("붙어 있고 33도", 450); temp = 405; }
	if (AT(40)) { want("40.5도", 100); temp = 385; }
	if (AT(60)) { want("38.5도(아직 덜 식음)", 100); temp = 360; }
	if (AT(80)) { want("36도", 450); temp = 40; }
	if (AT(100)) { want("4도", 100); temp = 330; }
	if (AT(120)) { want("다시 33도", 450); broken = 1; }
	if (AT(150)) { want("값을 못 읽음", 100); broken = 0; }
	if (AT(170)) { want("다시 읽힘", 450); joined = 0; resets = 0; }
	if (AT(176)) want("컴퓨터가 폰을 놓침", 100);
	if (AT(200)) { printf("%3d초 USB 다시 붙이기 %d번 %s\n", now, resets, resets ? "맞음" : "틀림"); bad |= !resets; joined = 1; }
	if (AT(220)) { want("다시 붙음", 450); times("충전 중에는", 0); state = BAT_DONE; mah = 940; }
	if (AT(300)) { times("다 참, 95.0%", 0); mah = 939; }
	if (AT(400)) { times("다 참, 94.9%", 1); works = 0; state = BAT_DONE; }
	if (AT(3000)) { times("해도 안 되면", 3); plugged = 0; }
	if (AT(3010)) { plugged = 1; temp = 450; }
	if (AT(3100)) { times("다시 꽂았지만 뜨거우면", 0); temp = 330; works = 1; }
	if (AT(3200)) { times("식으면", 1); stop = 1; }
	return 0;
}

int main(void)
{
	power_main();
	want("돌보기가 끝남", 100);
	return bad;
}
