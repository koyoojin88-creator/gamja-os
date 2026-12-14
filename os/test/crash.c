// SPDX-License-Identifier: GPL-3.0-or-later
/* 시험용. 뜨자마자 한 번 그리고 죽는다. 화면 관리자가 살아남는지 본다. */
#include "../ui.h"
static void draw(Surf *s) { static int n; ui_fill(s, 0, 0, s->w, s->h, 0xFF802020); if (n++) __builtin_trap(); }
int main(void) { static const App a = { .interval = 100, .draw = draw }; return app_run(&a); }
