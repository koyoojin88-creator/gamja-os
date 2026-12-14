// SPDX-License-Identifier: GPL-3.0-or-later
/* 그림판. 손가락으로 그린다. 아래 줄에서 색을 고르고 지운다. */
#include "../../ui.h"
#include <stdlib.h>
#include <string.h>

#define PAD_H (APP_H - 60)	/* 그리는 자리 높이. 그 아래가 색 고르는 줄이다 */
#define COLORS 5
static const Color INK[COLORS] = { C_TEXT, C_POTATO, C_ACCENT, C_WARN, 0xFF7FE0A8 };
static uint32_t px[SCR_W * PAD_H];
static Surf pad = { px, SCR_W, PAD_H };
static int ink = 1, lx, ly, on, empty = 1;

static void clear(void)
{
	ui_fill(&pad, 0, 0, SCR_W, PAD_H, C_CARD);
	empty = 1;
}

static void touch(int what, int x, int y)
{
	if (what == T_DOWN) {
		on = y < PAD_H;
		if (!on) {
			int i = x / (SCR_W / (COLORS + 1));

			if (i < COLORS)
				ink = i;
			else
				clear();
			return;
		}
		lx = x;
		ly = y;
	}
	if (!on || what == T_UP)
		return;
	ui_line(&pad, lx, ly, x, y, 5, INK[ink]);
	lx = x;
	ly = y;
	empty = 0;
}

static void draw(Surf *s)
{
	const int w = SCR_W / (COLORS + 1), cy = PAD_H + 30;

	memcpy(s->px, px, sizeof(px));
	ui_fill(s, 0, PAD_H, SCR_W, APP_H - PAD_H, C_BG);
	for (int i = 0; i < COLORS; i++) {
		if (i == ink)
			ui_arc(s, i * w + w / 2, cy, 19, 2, 0, 1, C_DIM);
		ui_arc(s, i * w + w / 2, cy, 7, 14, 0, 1, INK[i]);
	}
	ui_text_c(s, COLORS * w + w / 2, cy + 5, F_S, C_TEXT, "지우기");
	if (empty)
		ui_text_c(s, SCR_W / 2, PAD_H / 2, F_M, C_DIM, "손가락으로 그려 보세요");
}

int main(void)
{
	static const App a = { .draw = draw, .touch = touch };

	clear();
	return app_run(&a);
}
