// SPDX-License-Identifier: GPL-3.0-or-later
/* 홈. /os/apps 에 있는 앱을 아이콘으로 늘어놓는다. 누르면 열린다. 볼륨 버튼으로 고르고 홈 버튼으로 열어도 된다. */
#include "../../ui.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ICON 64
#define MAX 12
static struct { char id[20], name[32]; uint32_t icon[ICON * ICON]; } items[MAX];
static int n, sel;

static int by_id(const void *a, const void *b) { return strcmp(a, b); }

static void scan(void)
{
	char keep[20] = "";
	DIR *d = opendir("/os/apps");
	struct dirent *e;

	if (n)
		strcpy(keep, items[sel].id);
	n = 0;
	while (d && (e = readdir(d)) && n < MAX) {
		char p[300];
		FILE *f;

		if (e->d_name[0] == '.' || !strcmp(e->d_name, "home") || strlen(e->d_name) >= sizeof(items[0].id))
			continue;
		snprintf(p, sizeof(p), "/os/apps/%s/name", e->d_name);
		if (ui_read_file(p, items[n].name, sizeof(items[n].name)) <= 0)
			continue;
		items[n].name[strcspn(items[n].name, "\n")] = 0;
		strcpy(items[n].id, e->d_name);
		memset(items[n].icon, 0, sizeof(items[n].icon));
		snprintf(p, sizeof(p), "/os/apps/%s/icon", e->d_name);
		if ((f = fopen(p, "rb"))) {
			if (fread(items[n].icon, 4, ICON * ICON, f) != ICON * ICON)
				memset(items[n].icon, 0, sizeof(items[n].icon));
			fclose(f);
		}
		n++;
	}
	if (d)
		closedir(d);
	qsort(items, n, sizeof(items[0]), by_id);
	sel = 0;
	for (int i = 0; i < n; i++)
		if (!strcmp(items[i].id, keep))
			sel = i;
}

#define CX(i) (60 + (i) % 3 * 100)
#define CY(i) (28 + (i) / 3 * 112)

static void draw(Surf *s)
{
	ui_fill(s, 0, 0, s->w, s->h, C_BG);
	for (int i = 0; i < n; i++) {
		int cx = CX(i), y = CY(i);

		if (i == sel) {
			ui_rrect(s, cx - ICON / 2 - 6, y - 6, ICON + 12, ICON + 12, 20, C_ACCENT);
			ui_rrect(s, cx - ICON / 2 - 3, y - 3, ICON + 6, ICON + 6, 17, C_BG);
		}
		ui_rrect(s, cx - ICON / 2, y, ICON, ICON, 14, C_CARD);	/* 아이콘이 없는 앱도 자리는 보이게 */
		ui_image(s, cx - ICON / 2, y, items[i].icon, ICON, ICON);
		ui_text_c(s, cx, y + ICON + 24, F_S, i == sel ? C_TEXT : C_DIM, items[i].name);
	}
	ui_text_c(s, s->w / 2, s->h - 20, F_S, C_DIM, "눌러서 열고, 홈 버튼으로 돌아와요");
}

static void key(int k)
{
	if (!n)
		return;
	if (k == KEY_NEXT)
		sel = (sel + 1) % n;
	else if (k == KEY_PREV)
		sel = (sel + n - 1) % n;
	else if (k == KEY_HOME)
		app_launch(items[sel].id);
}

static void tap(int x, int y)
{
	for (int i = 0; i < n; i++)
		if (abs(x - CX(i)) <= 50 && y >= CY(i) - 14 && y < CY(i) + 98) {
			sel = i;
			app_launch(items[i].id);
			return;
		}
}

int main(void)
{
	static const App a = { .interval = 5000, .tick = scan, .draw = draw, .key = key, .tap = tap };

	scan();
	return app_run(&a);
}
