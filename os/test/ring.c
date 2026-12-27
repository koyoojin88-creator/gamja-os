// SPDX-License-Identifier: GPL-3.0-or-later
/* 뒤로 간 앱도 소리를 부를 수 있는지 보는 앱. 뒤로 간 뒤 0.5초마다 도는 tick 에서 한 번 낸다. */
#include "../ui.h"

static int drawn, rung;
static void draw(Surf *s) { ui_fill(s, 0, 0, s->w, s->h, C_BG); drawn = 1; }
static void tick(void) { if (drawn && !rung) rung = 1, app_sound("bell"); }

int main(void)
{
	static const App a = { .bg_interval = 500, .tick = tick, .draw = draw };

	return app_run(&a);
}
