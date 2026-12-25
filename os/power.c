// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 전원 돌보기. 화면 관리자와 따로 돌며 2초마다 본다(os/run 이 띄운다).
 *
 * 0) 케이블이 꽂혔는지 화면 관리자에 알린다. CPU 가 절반 속도이면 컴퓨터가 폰을 알아보지 못해서, 속도가 오른 뒤에만 USB 를 켠다.
 * 1) 케이블을 뽑으면 USB 연결을 끊고(커널이 신호 회로를 꺼서 11mA 가 준다), 꽂으면 다시 붙인다.
 *    화면까지 꺼져 있으면 CPU 전압을 가장 낮은 단계로 내린다(3mA). USB 신호 회로를 켜기 전에 꼭 되돌린다.
 *    꽂혀 있는데 6초 동안 컴퓨터가 폰을 받아들이지 않으면 벽 충전기인지 보고, 아니면 연결을 껐다 켠다.
 * 2) 다시 꽂으면 전원 칩이 USB 한도를 100mA 로 낮춰 배터리가 닳는다. 컴퓨터가 폰을 받아들였거나 벽 충전기일 때만 450mA 로 올린다.
 *    배터리가 너무 차거나 뜨겁거나 값을 읽지 못하면 다시 100mA 로 낮춘다. 100mA 로는 폰이 쓰는 만큼도 안 되어 충전되지 않는다.
 *    주는 쪽이 힘에 부쳐 칩이 한도를 떨어뜨리면 되는 데까지만 받고, 다시 꽂을 때까지 더 올리지 않는다.
 * 3) 전원 칩은 덜 찼는데도 "다 참"으로 멈출 때가 있다(켠 직후 95%). 그대로 두면 꽂혀 있어도 계속 닳는다.
 *    iOS 처럼 잔량이 95% 아래로 내려가면 충전을 새로 시작시킨다. 세 번 해도 충전이 안 되면 다시 꽂을 때까지 그만둔다.
 * 4) 막 켜져 시계가 1970년이면 전원 칩의 시계로 맞춘다. 컴퓨터가 없어도 된다.
 * 5) 시작할 때 통신 칩을 끈다. 켜 둘 까닭이 없는데 배터리에서 늘 46mA 를 쓴다. 안 쓰는 회로의 클럭도 끈다(5~6mA).
 */
#include "battery.h"
#include "touch.h"
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define UDC "/sys/class/udc/86100000.usb/"
enum { COLD = 50, HOT = 400, BACK = 30 };	/* 0.1도. 벗어나면 낮추고, BACK 만큼 안으로 들어와야 다시 올린다 */

#define say(...) (fprintf(stderr, "%ld ", up()), fprintf(stderr, __VA_ARGS__))	/* 켜진 초를 앞에 붙여 적는다 */
static long up(void)
{
	struct timespec t;

	clock_gettime(CLOCK_BOOTTIME, &t);
	return t.tv_sec;
}

static volatile sig_atomic_t stop;
static void bye(int s) { (void)s; stop = 1; }

static void put(const char *v)
{
	FILE *f = fopen(UDC "soft_connect", "w");

	if (f) {
		fputs(v, f);
		fclose(f);
	}
}

/* 이미 맞춰진 시계는 건드리지 않는다. 배터리가 다 닳아 전원 칩이 처음으로 돌아갔으면 말이 안 되는 시각이 나오니 쓰지 않는다 */
static void set_clock(void)
{
	const uint32_t y2026 = 1767225600;
	struct timespec t = { 0 };
	uint32_t s;

	if (time(NULL) >= (time_t)y2026)
		return;
	s = touch_clock();
	if (s < y2026 || s > INT32_MAX) {
		say("전원 칩의 시계를 쓸 수 없다(%u)\n", s);
		return;
	}
	t.tv_sec = s;
	say("시계를 %s %u\n", clock_settime(CLOCK_REALTIME, &t) ? "맞추지 못했다" : "맞췄다", s);
}

/* 속도는 화면 관리자가 쥐고 있으니 케이블이 어떤지 알려 준다. 꽂혀 있으면 화면이 꺼져도 보통 속도로 둔다 */
static void cable(int on)
{
	int fd = open("/tmp/wm.cmd", O_WRONLY | O_NONBLOCK | O_CLOEXEC);

	if (fd < 0)
		return;
	if (write(fd, on ? "cable on\n" : "cable off\n", on ? 9 : 10) < 0)
		say("화면 관리자에 알리지 못했다\n");
	close(fd);
}

/* CPU 가 절반 속도이면 컴퓨터가 폰을 알아보지 못한다(2026-12-25, 보통 속도 2/2, 절반 속도 0/2). 올라간 것을 보고 붙인다 */
static void join(void)
{
	cable(1);
	for (int i = 0; i < 20 && touch_half(); i++)
		usleep(50000);
	if (touch_half())
		say("CPU 가 절반 속도인 채 USB 를 켠다\n");
	put("connect");
}

/* 컴퓨터가 폰을 받아들였나. suspended 는 붙은 채 쉬는 것이라 다시 붙이지 않는다 */
static int usb_state(void)
{
	char b[32] = "";
	FILE *f = fopen(UDC "state", "r");

	if (f) {
		if (!fgets(b, sizeof(b), f))
			b[0] = 0;
		fclose(f);
	}
	return !strncmp(b, "configured", 10) ? 2 : !strncmp(b, "suspended", 9) ? 1 : 0;
}

int main(void)
{
	int waited = 0, retry = 3, good = 0, temp_ok = 0, fails = 0, beat = 0, limit = 0, tries = 0, wait = 0, wall = 0, top = 450, again = 0, joined = 0, gone = 0, off = 0;

	signal(SIGTERM, bye);
	signal(SIGINT, bye);
	setvbuf(stderr, NULL, _IOLBF, 0);
	if (battery_open()) {
		say("전원 칩을 열지 못했다\n");
		sleep(60);
		return 1;
	}
	set_clock();
	if (battery_resume())				/* 지난번에 멈춘 채 죽었으면 되돌린다 */
		say("USB 입력을 되돌리지 못했다\n");
	say("통신 칩을 %s\n", touch_modem_off() ? "끄지 못했다" : "껐다");
	say("안 쓰는 클럭을 %s\n", touch_clocks_off() ? "끄지 못했다" : "껐다");
	touch_rest(0);
	while (!stop) {
		int on = battery_power(), usb = usb_state();

		gone = on == 0 ? gone + 1 : 0;
		if (gone == 2) {				/* 한 번 잘못 읽은 것에 끊지 않는다 */
			say("케이블이 빠져 USB 를 끈다\n");
			put("disconnect");
			cable(0);
			off = 1;
		} else if (on == 1 && off) {			/* 벽 충전기를 가릴 때도 신호 회로가 있어야 한다 */
			if (touch_rest(0)) {			/* 전압을 올린 뒤에만 켠다 */
				say("CPU 전압을 되돌리지 못했다\n");
				sleep(2);
				continue;
			}
			say("케이블이 꽂혀 USB 를 켠다\n");
			join();
			off = 0;
		}
		if (off && on != 1)
			touch_rest(1);				/* 화면이 켜져 있으면 아무것도 하지 않는다 */
		if (wall && limit > 100 && battery_limit() != limit) {	/* 칩이 한도를 낮췄으면 그새 다른 데 꽂았을 수 있다 */
			say("칩이 한도를 낮췄다(%dmA 였다)\n", limit);
			waited = wall = limit = 0;
			retry = 3;
		}
		if (on != 1) {
			waited = good = tries = wait = wall = again = joined = limit = 0;
			top = 450;
			retry = 3;
		} else if (usb) {
			if (!joined)
				top = 450, again = 0;
			joined = 1;
			waited = wall = 0;
			retry = 3;
			good = usb == 2 ? good + 1 : 0;
		} else {
			good = joined = 0;
			if (++waited >= retry) {		/* 처음은 6초, 다음부터 30초 간격 */
				int was = wall;

				wall = battery_charger();
				if (wall != was)
					say("%s\n", wall ? "벽 충전기다" : "벽 충전기가 아니다");
				if (!wall) {
					say("USB 를 다시 붙인다\n");
					put("disconnect");
					sleep(1);
					join();
				}
				waited = 0;
				retry = 15;
			}
		}
		if (on != 1)
			beat = fails = 0;			/* 온도는 충전할 때만 쓴다. 한 번 읽는 데 170번쯤 깨어난다 */
		else if (beat++ % 5 == 0) {			/* 10초마다 배터리 온도 */
			Battery b;

			if (battery_read(&b)) {
				if (++fails >= 2)
					temp_ok = 0;
			} else {
				int in = temp_ok ? 0 : BACK;

				fails = 0;
				temp_ok = b.temp >= COLD + in && b.temp <= HOT - in;
				if (b.state == BAT_CHARGING)
					tries = 0;
				if (wait)
					wait--;
				else if (on == 1 && (good >= 2 || wall) && b.state == BAT_DONE && limit > 100 && temp_ok && tries < 3 && b.mah * 100 < b.full_mah * 95) {
					int e = battery_restart();

					say("충전을 새로 시작한다 %d/%dmAh%s\n", b.mah, b.full_mah, e ? " 실패" : "");
					tries++;
					wait = 30;		/* 5분은 기다려 본다 */
				}
			}
		}
		if (again && --again == 0)
			top = 450;
		int want = on == 1 && (good >= 2 || wall) && temp_ok ? top : 100;

		if (on == 1 && battery_limit() != want) {
			int got = battery_set_limit(want);

			if (got != limit || got != want)
				say("USB 한도 %dmA%s (%s)\n", got, got != want ? " 까지만 된다" : "", battery_steps);
			if (got > 0 && got < want)
				top = got;			/* 주는 쪽이 여기까지다. 다시 꽂을 때까지 더 올리지 않는다 */
			if (got == 100 && want > 100)
				again = 150;			/* 100mA 로는 닳으니 5분 뒤 다시 해 본다 */
			limit = got;
		}
		sleep(2);
	}
	touch_rest(0);
	if (off)
		join();
	battery_set_limit(100);					/* 돌보는 프로그램이 없으면 낮춰 둔다 */
	return 0;
}
