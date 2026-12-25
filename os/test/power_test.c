// SPDX-License-Identifier: GPL-3.0-or-later
/* 전원 돌보기(os/power.c)를 꾸민 배터리로 돌려 본다. 시간은 건너뛰고, USB 한도가 언제 바뀌는지만 본다. */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static unsigned fake_sleep(unsigned s);
#define main power_main
#define sleep fake_sleep
#define fopen fake_fopen
#define time fake_time
#define clock_settime fake_settime
static time_t fake_time(time_t *t);
static int fake_settime(clockid_t c, const struct timespec *t);
static FILE *fake_fopen(const char *p, const char *m);
static void harvest(void);
#include "../power.c"
#undef main
#undef sleep
#undef fopen
#undef time
#undef clock_settime

static int now, plugged = 1, temp = 330, broken, limit_ma = 100, joined = 1, resets, bad;
static int pulled, blind, rest, early, looked, hasty;
static char wrote[32];
static int state = BAT_CHARGING, mah = 900, restarts, works = 1, charger, supply = 450, raises;

static time_t wall;
static uint32_t chip;
static time_t fake_time(time_t *t) { (void)t; return wall; }
static int fake_settime(clockid_t c, const struct timespec *t) { (void)c; wall = t->tv_sec; return 0; }
uint32_t touch_clock(void) { return chip; }

static void clock_is(const char *what, time_t from, uint32_t c, time_t to)
{
	wall = from;
	chip = c;
	set_clock();
	printf("시계, %s: %lld %s\n", what, (long long)wall, wall == to ? "맞음" : "틀림");
	bad |= wall != to;
}

int battery_open(void) { return 0; }
int battery_power(void) { return plugged; }
int battery_limit(void) { return limit_ma; }
char battery_steps[96];
int battery_set_limit(int ma) { raises += ma > 100; limit_ma = ma < supply ? ma : supply; return limit_ma; }
int battery_charger(void) { blind |= pulled; return charger; }	/* USB 를 끈 채 물으면 안 된다 */
int touch_rest(int on) { harvest(); if (on && !pulled) early = 1; rest = on; return 0; }	/* USB 를 끈 뒤에만 낮춰야 한다 */
int touch_half(void) { looked = 1; return 0; }
int touch_modem_off(void) { return 0; }
int touch_clocks_off(void) { return 0; }
int battery_resume(void) { return 0; }
int battery_restart(void) { restarts++; if (works) state = BAT_CHARGING; return 0; }
int battery_read(Battery *b) { memset(b, 0, sizeof(*b)); b->temp = temp; b->state = state; b->mah = mah; b->full_mah = 989; return broken ? -1 : 0; }

/* soft_connect 에 쓴 말. 끊은 횟수를 센다 */
static void harvest(void)
{
	if (!strncmp(wrote, "disc", 4))
		pulled = 1, resets++;
	else if (!strncmp(wrote, "conn", 4))
		early |= rest, hasty |= !looked, pulled = looked = 0;	/* 전압을 올리고 속도를 본 뒤에만 켜야 한다 */
	wrote[0] = 0;
}

static FILE *fake_fopen(const char *p, const char *m)
{
	FILE *f;

	harvest();
	if (strstr(p, "soft_connect"))
		return fmemopen(wrote, sizeof(wrote), "w");
	f = tmpfile();
	if (*m == 'r') {
		fputs(joined && plugged && !pulled ? "configured\n" : "not attached\n", f);
		rewind(f);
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

static void usb(const char *what, int off)
{
	harvest();
	printf("%3d초 %s: USB %s, 전압 %s %s\n", now, what, pulled ? "끔" : "켬", rest ? "가장 낮음" : "보통", pulled == off && rest == off ? "맞음" : "틀림");
	bad |= pulled != off || rest != off;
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
	if (AT(3010)) { usb("뽑음", 1); plugged = 1; temp = 450; }
	if (AT(3014)) usb("꽂음", 0);
	if (AT(3030)) plugged = 0;
	if (AT(3032)) plugged = 1;
	if (AT(3034)) usb("한 번만 빠진 것으로 읽힘", 0);
	if (AT(3100)) { times("다시 꽂았지만 뜨거우면", 0); temp = 330; works = 1; }
	if (AT(3200)) { times("식으면", 1); plugged = 0; }
	if (AT(3210)) { plugged = charger = 1; joined = 0; limit_ma = 100; resets = 0; }
	if (AT(3230)) { want("벽 충전기", 450); temp = 405; }
	if (AT(3250)) { want("벽 충전기, 40.5도", 100); temp = 330; }
	if (AT(3350)) { want("벽 충전기, 식음", 450); printf("%d초 벽 충전기에서 USB 다시 붙이기 %d번 %s\n", now, resets, resets ? "틀림" : "맞음"); bad |= resets; charger = 0; }
	if (AT(3390)) { want("더는 충전기가 아님", 100); charger = 1; }
	if (AT(3430)) { want("다시 충전기", 450); charger = 0; joined = 1; limit_ma = 100; }
	if (AT(3440)) { want("컴퓨터로 옮김", 450); joined = 0; charger = 1; }
	if (AT(3480)) { want("또 충전기", 450); charger = 0; limit_ma = 100; }
	if (AT(3484)) { want("켜지 않은 컴퓨터로 빨리 옮김", 100); plugged = 0; }
	if (AT(3490)) { plugged = charger = 1; supply = 350; limit_ma = 100; raises = 0; }
	if (AT(3600)) { want("350mA 까지만 주는 충전기", 350); printf("%d초 올리기 %d번 %s\n", now, raises, raises == 1 ? "맞음" : "틀림"); bad |= raises != 1; plugged = 0; }
	if (AT(3610)) { plugged = 1; supply = 100; raises = 0; }
	if (AT(3800)) { want("100mA 뿐인 충전기", 100); printf("%d초 올리기 %d번 %s\n", now, raises, raises == 1 ? "맞음" : "틀림"); bad |= raises != 1; supply = 450; }
	if (AT(3980)) { want("5분 뒤 다시 해 봄", 450); plugged = 0; }
	if (AT(3990)) { usb("다시 뽑음", 1); stop = 1; }
	return 0;
}

int main(void)
{
	clock_is("막 켜짐", 3, 1798208809, 1798208809);
	clock_is("이미 맞음", 1798208000, 1798209999, 1798208000);
	clock_is("칩을 못 읽음", 3, 0, 3);
	clock_is("칩이 처음으로 돌아감", 3, 120, 3);
	clock_is("너무 먼 미래", 3, 0xFFFFFFF0u, 3);
	power_main();
	want("돌보기가 끝남", 100);
	usb("돌보기가 끝남", 0);
	printf("USB 를 끈 채 충전기를 가린 적 %s\n", blind ? "있음 틀림" : "없음 맞음");
	printf("USB 가 켜진 채 전압이 가장 낮았던 적 %s\n", early ? "있음 틀림" : "없음 맞음");
	printf("속도를 보지 않고 USB 를 켠 적 %s\n", hasty ? "있음 틀림" : "없음 맞음");
	bad |= blind || early || hasty;
	return bad;
}
