// SPDX-License-Identifier: GPL-3.0-or-later
/* USB 한도 올리기(os/battery.c 의 battery_set_limit)를 흉내 낸 전원 칩으로 돌려 본다. 칩은 fall 칸에 이르면 3 으로 떨어뜨린다. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int fake_usleep(unsigned n) { (void)n; return 0; }
/* 정의는 bo_void(void), 부르는 곳은 bo_() 가 된다 */
#define battery_open(...) bo_##__VA_ARGS__(__VA_ARGS__)
static int bo_(void) { return 0; }
#define usleep fake_usleep
#include "../battery.c"
#undef battery_open
#undef usleep

static int reg = 0x83, fall = 99, late, left, worst, bad;

int touch_map(void) { return 0; }
int touch_pmu(int r)
{
	if (r != 0x27)
		return -1;
	if (left && --left == 0)
		reg = 0x83;
	return reg;
}
int touch_pmu_wr(int r, int v)
{
	if (r != 0x27)
		bad = 1;
	if ((v & 15) > worst)
		worst = v & 15;
	if ((v & 15) >= fall && !late)
		v = 0x83;
	else if ((v & 15) >= fall)
		left = late;
	reg = v;
	return 1;
}

static void want(const char *what, int start, int fell, int when, int ma, int got_want)
{
	int got;

	reg = start;
	fall = fell;
	late = when;
	left = worst = 0;
	got = battery_set_limit(ma);
	int ok = got == got_want && worst <= 8 && (got < 0 || battery_limit() == got);

	printf("%s: %dmA%s %s\n", what, got, battery_steps, ok ? "맞음" : "틀림");
	bad |= !ok;
}

int main(void)
{
	want("넉넉한 전원", 0x83, 99, 0, 450, 450);
	want("막 꽂음(맨 윗자리 0)", 0x08, 99, 0, 450, 450);
	want("8 에서 바로 떨어짐", 0x83, 8, 0, 450, 350);
	want("8 에서 조금 뒤 떨어짐", 0x83, 8, 5, 450, 350);
	want("6 에서 떨어짐", 0x83, 6, 0, 450, 100);
	want("350 까지만", 0x83, 99, 0, 350, 350);
	want("450 에서 100 으로", 0x88, 99, 0, 100, 100);
	want("이미 450", 0x88, 99, 0, 450, 450);
	want("모르는 값이면 안 씀", 0xC3, 99, 0, 450, -1);
	want("450 보다 위는 안 씀", 0x83, 99, 0, 500, -1);
	return bad;
}
