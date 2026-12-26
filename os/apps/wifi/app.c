// SPDX-License-Identifier: GPL-3.0-or-later
/* 와이파이. 켜고 끄는 단추와 지금 상태. 공유기 이름과 주소는 보이지 않는다. 켜고 끄는 일은 화면 관리자가 한다(os/net.c). 볼륨 버튼으로도 켜고 끈다. */
#include "../../net.h"
#include "../../ui.h"
#include <stdio.h>
#include <string.h>

static Net net, shown = { .state = -1 };	/* shown, pressed: 마지막에 그린 것 */
static int inside, pressed;	/* 단추 안에서 손가락을 댔다 */

enum { BX = 60, BY = 292, BW = 200, BH = 56 };

static int is_on(void) { return net.state > NET_FAIL; }

static void draw(Surf *s)
{
	const char *t = "", *d = "";
	char b[64];
	Color c = net.state == NET_ON ? C_ACCENT : net.state <= NET_FAIL ? C_LINE : C_DIM;

	if (!memcmp(&net, &shown, sizeof(net)) && inside == pressed)
		return;			/* 달라진 것이 없으면 그리지 않는다. 0.25초마다 그리면 CPU 를 9% 썼다 */
	shown = net;
	pressed = inside;
	switch (net.state) {
	case NET_OFF:	 t = "꺼져 있어요"; break;
	case NET_NO_KEY: t = "공유기 열쇠가 없어요"; d = "맥에서 wifi/send_key.sh 를 돌려 주세요"; break;
	case NET_FAIL:
		t = net.n == 4 ? "비밀번호가 안 맞아요" : net.n == 3 ? "나라를 한국으로 바꾸지 못했어요" : "와이파이 파일이 없어요";
		d = net.n == 4 ? "맥에서 열쇠를 다시 만들어 주세요" : net.n == 3 ? "신호를 보내지 않고 껐어요" : "펌웨어를 넣고 다시 지어 주세요";
		break;
	case NET_START:	 t = "칩을 켜고 있어요"; break;
	case NET_JOIN:	 t = "공유기에 붙고 있어요"; break;
	case NET_ADDR:	 t = "주소를 받고 있어요"; break;
	case NET_WAIT:
		t = net.n == 3 ? "공유기를 못 찾았어요" : net.n == 4 ? "공유기가 받아 주지 않아요" : net.n == 2 ? "공유기와 끊겼어요" : "칩이 답하지 않아요";
		d = "잠시 뒤에 다시 붙어 볼게요";
		break;
	case NET_ON:
		t = "이어졌어요";
		snprintf(b, sizeof(b), "신호 %s (%ddBm)", net.bars == 3 ? "좋음" : net.bars == 2 ? "보통" : "약함", net.n);
		d = b;
		break;
	}
	ui_fill(s, 0, 0, s->w, s->h, C_BG);
	ui_rrect(s, 12, 12, 296, 256, 14, C_CARD);
	ui_wifi(s, 160, 146, 7, net.state == NET_ON ? net.bars : 3, c, C_LINE);
	ui_text_c(s, 160, 202, F_M, C_TEXT, t);
	ui_text_c(s, 160, 232, F_S, net.state == NET_NO_KEY || net.state == NET_FAIL ? C_WARN : C_DIM, d);
	ui_rrect(s, BX, BY, BW, BH, BH / 2, inside ? C_LINE : is_on() ? C_CARD : C_ACCENT);
	ui_text_c(s, 160, BY + 35, F_M, is_on() || inside ? C_TEXT : C_BG, is_on() ? "끄기" : "켜기");
	ui_text_c(s, 160, 394, F_S, C_DIM, "화면을 끄면 와이파이도 쉬어요");
	ui_text_c(s, 160, 416, F_S, C_DIM, "다시 켜면 저절로 붙어요");
}

static void tick(void) { net_look(&net); }

static void key(int k)
{
	if (k == KEY_PREV || k == KEY_NEXT)
		app_wifi(!is_on());
}

static void touch(int what, int x, int y)
{
	int in = x >= BX && x < BX + BW && y >= BY && y < BY + BH;

	if (what == T_DOWN)
		inside = in;
	else if (!in)
		inside = 0;
	if (what == T_UP && inside) {
		inside = 0;
		app_wifi(!is_on());
	}
}

int main(void)
{
	static const App a = { .interval = 250, .tick = tick, .draw = draw, .key = key, .touch = touch };

	tick();
	return app_run(&a);
}
