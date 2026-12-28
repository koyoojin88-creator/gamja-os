// SPDX-License-Identifier: GPL-3.0-or-later
/* 앱과 화면 관리자가 함께 쓰는 그리기 함수와 앱 실행 틀. */
#ifndef UI_H
#define UI_H
#include <stdint.h>

#define OS_NAME "감자 OS"
#define OS_NAME_EN "Gamja OS"
#define OS_VER "1.0 프렌치 프라이"	/* 버전마다 감자 요리 이름을 붙인다 */
/* 이름은 여기 한 곳과 port/rootfs/os-release 에 있다 */
#define LOGO 168			/* /os/logo 한 변(ARGB) */

#define SCR_W 320
#define SCR_H 480
#define BAR_H 24			/* 화면 관리자가 그리는 위쪽 줄 */
#define APP_H (SCR_H - BAR_H)		/* 앱이 받는 그림판 높이 */

/* 화면 관리자가 앱을 띄울 때 물려주는 파일 번호 */
#define FD_SURF 3	/* 그림판(memfd, SCR_W x APP_H x 4바이트) */
#define FD_EV   4	/* 화면 관리자 → 앱: struct ev */
#define FD_MSG  5	/* 앱 → 화면 관리자: struct msg */

enum { EV_FOCUS = 1, EV_KEY, EV_TOUCH, EV_WAKE };	/* EV_FOCUS: code 1 앞으로, 0 뒤로. EV_TOUCH: code 는 아래, x·y 는 그림판 자리. EV_WAKE: 폰이 깊은 잠에서 깼다. 자는 동안에는 앱의 시간(ui_ms)이 멈춰 있었다 */
enum { KEY_PREV = 1, KEY_NEXT, KEY_HOME, KEY_POWER };
enum { T_DOWN = 1, T_MOVE, T_UP };
struct ev { uint32_t type, code; int32_t x, y; };

enum { MSG_DAMAGE = 1, MSG_LAUNCH, MSG_WIFI, MSG_SOUND, MSG_STAY, MSG_ALERT, MSG_WAKE };	/* DAMAGE: y0~y1 줄이 바뀜, LAUNCH: name 앱을 띄워 달라, WIFI: y0 이 1 이면 켜고 0 이면 꺼 달라, SOUND: name 소리를 내 달라. 비었으면 그만.
 * STAY: y0 이 1 이면 깊은 잠에 들지 말아 달라, ALERT: y0 이 1 이면 화면을 켜고 앞으로 보내 달라, 0 이면 다 알렸다, WAKE: y0 이 깨워 달라는 시각(1970년부터의 초), 0 이면 없다 */
struct msg { uint32_t type; int32_t y0, y1; char name[20]; };

typedef uint32_t Color;				/* 0xAARRGGBB */
typedef struct { uint32_t *px; int w, h; } Surf;

enum { F_S, F_M, F_L, F_N, F_XL, F_COUNT };	/* 13, 17, 26, 숫자 44, 숫자 96 */

#define C_BG     0xFF0B0E14
#define C_CARD   0xFF181D28
#define C_LINE   0xFF2A3140
#define C_TEXT   0xFFF2F5FA
#define C_DIM    0xFF8E98AB
#define C_ACCENT 0xFF4FB3FF
#define C_WARN   0xFFFF8A5B
#define C_HOT    0xFFFFD36B
#define C_POTATO 0xFFDDA963	/* 로고 색 */

int  ui_font_load(const char *path);
void ui_fill(Surf *s, int x, int y, int w, int h, Color c);
void ui_rrect(Surf *s, int x, int y, int w, int h, int r, Color c);
void ui_line(Surf *s, float x0, float y0, float x1, float y1, float width, Color c);
void ui_arc(Surf *s, float cx, float cy, float r, float width, float from, float to, Color c); /* 0~1, 12시부터 시계 방향 */
int  ui_text(Surf *s, int x, int base, int face, Color c, const char *t);	/* 끝 x 를 돌려준다 */
int  ui_text_w(int face, const char *t);
void ui_text_c(Surf *s, int cx, int base, int face, Color c, const char *t);
void ui_text_r(Surf *s, int right, int base, int face, Color c, const char *t);
int  ui_para(Surf *s, int x, int base, int w, int face, Color c, const char *t, int max, int lh); /* 폭에 맞춰 max 줄까지 접고, 넘치면 …. 마지막 줄 기준선 */
void ui_image(Surf *s, int x, int y, const uint32_t *argb, int w, int h);
void ui_wifi(Surf *s, int cx, int base, int u, int bars, Color c, Color dim);	/* 와이파이 부채꼴. u 는 줄 하나의 굵기, bars 개까지 c 로 그린다 */
long long ui_ms(void);				/* 켜진 뒤 밀리초 */
int  ui_read_file(const char *path, char *buf, int size);

typedef struct {
	int interval;				/* 앞에 있을 때 다시 그리는 간격(밀리초) */
	int bg_interval;			/* 뒤에 있을 때 tick 간격, 0 이면 쉰다. 도는 중에 바꿔도 된다 */
	void (*tick)(void);
	void (*draw)(Surf *s);
	void (*key)(int key);
	void (*tap)(int x, int y);		/* 한 자리를 눌렀다 뗌 */
	void (*touch)(int what, int x, int y);	/* T_DOWN·T_MOVE·T_UP 그대로. 있으면 tap 과 쓸어넘기기를 만들지 않는다 */
} App;
int  app_run(const App *a);			/* 왼쪽으로 쓸면 KEY_NEXT, 오른쪽으로 쓸면 KEY_PREV 로 알린다 */
void app_launch(const char *name);
void app_wifi(int on);
void app_sound(const char *name);	/* "bell" 은 딩동, "music" 은 /tmp/music.play 에 적은 MP3(sound/sound.c), "" 는 그만. 뒤에 있는 앱도 부를 수 있다. 이어폰으로만 나고 0.4초쯤 늦게 시작한다 */
void app_stay(int on);			/* 1 이면 화면이 꺼져도 깊은 잠에 들지 않게 한다. 깊은 잠에서는 앱도 멈춘다. 전기를 많이 쓰니 끝나면 꼭 0 */
void app_wake(long long at);		/* 이 시각(1970년부터의 초)에 깊은 잠이면 깨워 달라. 0 이면 거둔다. 그때 앱이 죽어 있지도 않게 한다. 깨면 tick 이 불린다 */
void app_alert(int on);			/* 1 이면 화면을 켜고 이 앱을 앞으로 보낸다. 그동안 버튼을 누르면 KEY_POWER 가 온다. 0 이면 이 때문에 켠 화면을 도로 끈다 */
#endif
