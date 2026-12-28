// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 화면 관리자. 앱을 따로 도는 프로그램으로 띄우고, 앱마다 그림판을 하나 주고, 앞에 있는 앱의 그림을 화면에 낸다.
 *
 * 터치: 앞에 있는 앱에 그대로 넘긴다. 칩을 켜고 읽는 일은 따로 도는 스레드가 한다(touch.c).
 * 버튼(GPIO): 홈 = 홈으로(홈 화면에서는 고른 앱 열기), 볼륨 위/아래 = 앞/뒤로 고르기, 전원 = 화면 끄고 켜기(불, 화면 회로, 터치 칩까지).
 * 맥에서는 /tmp/wm.cmd 파이프에 한 줄씩 쓴다: key prev|next|home|power, launch 이름, touch down|move|up x y(화면 자리), shot 경로, quit,
 *   cable on|off(전원 돌보기가 알려 준다. 꽂혀 있으면 화면을 꺼도 CPU 를 늦추지 않는다),
 *   wifi on|off(열쇠가 있으면 켜진 채로 시작한다. 화면을 끄면 저절로 쉬고 켜면 다시 붙는다),
 *   sound bell(이어폰으로 딩동), sound stop,
 *   deep on|off(화면이 꺼지고 케이블이 빠져 있으면 깊은 잠. 켤 수 있으면 기본이 on), deep try(케이블과 상관없이 한 번 해 보고 버튼으로 깬 것처럼 켠다).
 * 소켓을 쓰지 않고 파일 번호를 물려주는 것으로 앱과 잇는다(처음에는 커널의 네트워크가 꺼져 있었다).
 */
#include "ui.h"
#include "battery.h"
#include "cpu.h"
#include "lcd.h"
#include "net.h"
#include "sleep.h"
#include "sound.h"
#include "touch.h"
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_APPS 8
#define CMD_FIFO "/tmp/wm.cmd"

struct app {
	char name[20], title[32];
	pid_t pid;
	int ev, msg, stay;	/* stay: 깊은 잠에 들지 말아 달라고 했다 */
	time_t wake;		/* 이때 깨워 달라고 했다. 0 이면 없다 */
	long long born;
	uint32_t *surf;
};
static struct app apps[MAX_APPS], *front;
static Surf scr = { NULL, SCR_W, SCR_H };
static int drm = -1, fb_id, headless, running = 1;
static volatile int screen_off;	/* 터치 스레드도 본다 */
static char toast[96];
static long long toast_until;
static volatile uint32_t *gpio;
static int keys = -1;	/* 버튼이 눌리면 깨우는 커널 입력 장치. 없으면(옛 커널) 핀을 20ms 마다 본다 */
static sem_t awake;	/* 화면이 꺼진 동안 터치 스레드가 여기서 잔다 */
static int chips;	/* 전원 칩과 터치 칩에 말을 걸 수 있다 */
static int panel;	/* 화면 회로를 끄고 켤 수 있다 */
static int speed;	/* CPU 속도를 바꿀 수 있다 */
static int volt;	/* CPU 전압도 바꿀 수 있다 */
static int cabled = 1;	/* 케이블이 꽂혀 있다. 절반 속도에서는 컴퓨터가 폰을 알아보지 못한다(power.c) */

/* ---- 화면(DRM) ---- */
static int io(unsigned long req, void *arg)
{
	int r;

	do r = ioctl(drm, req, arg); while (r < 0 && errno == EINTR);
	return r;
}

static int display_open(void)
{
	uint32_t conn, crtc;
	struct drm_mode_card_res res = { 0 };
	struct drm_mode_modeinfo mode;
	struct drm_mode_create_dumb d = { .width = SCR_W, .height = SCR_H, .bpp = 32 };

	if (headless) {
		scr.px = calloc(SCR_W * SCR_H, 4);
		return 0;
	}
	drm = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
	if (drm < 0)
		return -1;
	res.connector_id_ptr = (uintptr_t)&conn;
	res.crtc_id_ptr = (uintptr_t)&crtc;
	res.count_connectors = res.count_crtcs = 1;
	if (io(DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_connectors || !res.count_crtcs)
		return -2;
	struct drm_mode_get_connector c = { .connector_id = conn, .modes_ptr = (uintptr_t)&mode, .count_modes = 1 };
	if (io(DRM_IOCTL_MODE_GETCONNECTOR, &c) || !c.count_modes)
		return -3;
	if (io(DRM_IOCTL_MODE_CREATE_DUMB, &d) || d.pitch != SCR_W * 4)
		return -4;
	struct drm_mode_fb_cmd fb = { .width = SCR_W, .height = SCR_H, .pitch = d.pitch, .bpp = 32, .depth = 24, .handle = d.handle };
	struct drm_mode_map_dumb map = { .handle = d.handle };
	if (io(DRM_IOCTL_MODE_ADDFB, &fb) || io(DRM_IOCTL_MODE_MAP_DUMB, &map))
		return -5;
	fb_id = fb.fb_id;
	scr.px = mmap(NULL, d.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm, map.offset);
	if (scr.px == MAP_FAILED)
		return -6;
	struct drm_mode_crtc set = { .crtc_id = crtc, .fb_id = fb_id, .set_connectors_ptr = (uintptr_t)&conn,
				     .count_connectors = 1, .mode = mode, .mode_valid = 1 };
	return io(DRM_IOCTL_MODE_SETCRTC, &set) ? -7 : 0;
}

static void present(int y0, int y1)
{
	struct drm_clip_rect r = { 0, y0, SCR_W, y1 };
	struct drm_mode_fb_dirty_cmd cmd = { .fb_id = fb_id, .num_clips = 1, .clips_ptr = (uintptr_t)&r };

	if (drm >= 0)
		io(DRM_IOCTL_MODE_DIRTYFB, &cmd);
}

/* ---- 그리기 ---- */
static int draw_bar(int force)
{
	static char last[64];
	char now[64], usb[24] = "";
	time_t t = time(NULL);
	struct tm tm;
	Net net;

	localtime_r(&t, &tm);
	ui_read_file("/sys/class/udc/86100000.usb/state", usb, sizeof(usb));
	net_look(&net);
	snprintf(now, sizeof(now), "%s|%02d:%02d|%d|%d%d", front ? front->title : "", tm.tm_hour, tm.tm_min, usb[0] == 'c', net.state, net.bars);
	if (!force && !strcmp(now, last))
		return 0;
	strcpy(last, now);
	ui_fill(&scr, 0, 0, SCR_W, BAR_H, C_BG);
	ui_text(&scr, 12, 17, F_S, C_TEXT, front ? front->title : "");
	char hm[8] = "--:--";
	if (tm.tm_year > 120)
		snprintf(hm, sizeof(hm), "%02d:%02d", tm.tm_hour, tm.tm_min);
	ui_text_r(&scr, SCR_W - 12, 17, F_S, C_TEXT, hm);
	ui_text_r(&scr, SCR_W - 60, 17, F_S, usb[0] == 'c' ? C_ACCENT : C_LINE, "USB");
	ui_wifi(&scr, SCR_W - 106, 20, 2, net.state == NET_ON ? net.bars : 3, net.state == NET_ON ? C_ACCENT : net.state <= NET_FAIL ? C_LINE : C_DIM, C_LINE);
	return 1;
}

static void draw_toast(void)
{
	if (!toast[0])
		return;
	int w = ui_text_w(F_S, toast) + 32;

	ui_rrect(&scr, (SCR_W - w) / 2, SCR_H - 92, w, 34, 17, 0xF0323A4A);
	ui_text_c(&scr, SCR_W / 2, SCR_H - 70, F_S, C_TEXT, toast);
}

static void compose(int y0, int y1)	/* 앱 그림판의 y0~y1 줄 */
{
	if (screen_off)
		return;
	if (front)
		memcpy(scr.px + (BAR_H + y0) * SCR_W, front->surf + y0 * SCR_W, (y1 - y0) * SCR_W * 4);
	if (toast[0]) {
		draw_toast();
		y1 = APP_H;
	}
	present(BAR_H + y0, BAR_H + y1);
}

static void redraw(void)
{
	if (screen_off) {
		memset(scr.px, 0, SCR_W * SCR_H * 4);
	} else {
		draw_bar(1);
		compose(0, APP_H);
	}
	present(0, SCR_H);
}

static void show_toast(const char *t)
{
	snprintf(toast, sizeof(toast), "%s", t);
	toast_until = ui_ms() + 3000;
}

/* 새 앱이 오른쪽에서(홈으로 갈 때는 왼쪽에서) 밀고 들어온다 */
static void slide(struct app *from, struct app *to, int dir)
{
	const int ms = 200;
	long long t0 = ui_ms();

	for (;;) {
		int t = ui_ms() - t0;

		if (t >= ms)
			break;
		float k = 1 - (float)t / ms;
		int off = SCR_W * k * k;	/* 새 앱이 아직 못 들어온 폭 */

		for (int y = 0; y < APP_H; y++) {
			uint32_t *d = scr.px + (BAR_H + y) * SCR_W;
			uint32_t *a = from->surf + y * SCR_W, *b = to->surf + y * SCR_W;

			if (dir > 0) {
				memcpy(d, a + SCR_W - off, off * 4);
				memcpy(d + off, b, (SCR_W - off) * 4);
			} else {
				memcpy(d, b + off, (SCR_W - off) * 4);
				memcpy(d + SCR_W - off, a, off * 4);
			}
		}
		present(BAR_H, SCR_H);
		if (headless)
			usleep(10000);
	}
}

/* ---- 앱 ---- */
static void tell_at(struct app *a, int type, int code, int x, int y)
{
	struct ev e = { type, code, x, y };

	if (a && a->pid && write(a->ev, &e, sizeof(e)) < 0)
		fprintf(stderr, "%s 에 알리지 못함: %s\n", a->name, strerror(errno));
}

static void tell(struct app *a, int type, int code) { tell_at(a, type, code, 0, 0); }

static struct app *app_find(const char *name)
{
	for (int i = 0; i < MAX_APPS; i++)
		if (apps[i].pid && !strcmp(apps[i].name, name))
			return &apps[i];
	return NULL;
}

static struct app *app_start(const char *name)
{
	struct app *a = NULL;
	char dir[64], bin[80], path[80];
	int ev[2], msg[2], surf;

	if (strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789-") != strlen(name) || !*name)
		return NULL;
	for (int i = 0; i < MAX_APPS && !a; i++)
		if (!apps[i].pid)
			a = &apps[i];
	snprintf(dir, sizeof(dir), "/os/apps/%s", name);
	snprintf(bin, sizeof(bin), "%s/app", dir);
	snprintf(path, sizeof(path), "%s/name", dir);
	if (!a || access(bin, X_OK))
		return NULL;

	memset(a, 0, sizeof(*a));
	snprintf(a->name, sizeof(a->name), "%s", name);
	if (ui_read_file(path, a->title, sizeof(a->title)) <= 0)
		snprintf(a->title, sizeof(a->title), "%s", name);
	a->title[strcspn(a->title, "\n")] = 0;

	surf = memfd_create(name, MFD_CLOEXEC);
	if (surf < 0 || ftruncate(surf, SCR_W * APP_H * 4) || pipe2(ev, O_CLOEXEC) || pipe2(msg, O_CLOEXEC))
		return NULL;
	a->surf = mmap(NULL, SCR_W * APP_H * 4, PROT_READ | PROT_WRITE, MAP_SHARED, surf, 0);
	a->pid = fork();
	if (a->pid == 0) {
		/* 3~5 번과 겹치지 않게 먼저 높은 번호로 옮긴 뒤 제자리에 놓는다(dup2 는 CLOEXEC 를 벗긴다) */
		int s = fcntl(surf, F_DUPFD_CLOEXEC, 20), e = fcntl(ev[0], F_DUPFD_CLOEXEC, 20), m = fcntl(msg[1], F_DUPFD_CLOEXEC, 20);

		signal(SIGPIPE, SIG_DFL);
		dup2(s, FD_SURF);
		dup2(e, FD_EV);
		dup2(m, FD_MSG);
		execl(bin, name, NULL);
		_exit(127);
	}
	close(surf);
	close(ev[0]);
	close(msg[1]);
	a->ev = ev[1];
	a->msg = msg[0];
	a->born = ui_ms();
	fcntl(a->ev, F_SETFL, O_NONBLOCK);
	fcntl(a->msg, F_SETFL, O_NONBLOCK);
	return a;
}

static struct app *ringer;		/* 지금 알리고 있는 앱 */
static void app_free(struct app *a)
{
	if (ringer == a)
		ringer = NULL;
	close(a->ev);
	close(a->msg);
	munmap(a->surf, SCR_W * APP_H * 4);
	a->pid = 0;
}

static void cpu_up(void), cpu_down(void), key(int k);
static void play(const char *name)
{
	if (name[0])
		cpu_up();		/* 화면이 꺼져 있었으면 낮춘 속도와 전압부터 되돌린다. 소리가 끝나면 reap 이 다시 낮춘다 */
	if (sound_play(name))
		fprintf(stderr, "모르는 소리 %s\n", name);
	cpu_down();		/* 낼 소리가 없으면 도로 낮춘다 */
}

/* ---- 알림 ----
 * 앱이 app_alert 로 부르면 화면을 켜고 그 앱을 앞으로 보낸다. 아무도 만지지 않은 채 끝나면 화면을 도로 끈다 */
static int ringer_lit;			/* 알리느라 화면을 켰고 아직 아무도 만지지 않았다 */
static void switch_to(struct app *a, int dir);

static void alert(struct app *a, int on)
{
	if (on && ringer != a) {
		ringer = a;
		ringer_lit = screen_off;
		if (screen_off)
			cpu_up();
		switch_to(a, 1);
		if (screen_off)
			key(KEY_POWER);
	} else if (!on && ringer == a) {
		ringer = NULL;
		if (ringer_lit && !screen_off)
			key(KEY_POWER);
	}
}

/* 사람이 버튼을 눌렀다. 알리는 중이면 어느 버튼이든 알림부터 끝낸다 */
static void press(int k)
{
	struct app *a = ringer;

	ringer = NULL;
	if (a)
		tell(a, EV_KEY, KEY_POWER);
	if (!a || k == KEY_HOME || k == KEY_POWER)
		key(k);
}

static int staying(void)
{
	for (int i = 0; i < MAX_APPS; i++)
		if (apps[i].pid && apps[i].stay)
			return 1;
	return 0;
}

/* ---- 정한 때에 깨우기 ----
 * 앱이 app_wake 로 맡긴 시각에 폰이 깊이 자고 있으면 전원 칩의 알람으로 깨운다. 맡긴 앱의 이름은 파일에도 적어, 화면 관리자가
 * 다시 뜨면 그 앱을 뒤에서 도로 띄운다(시각은 앱이 스스로 기억했다가 다시 맡긴다). /tmp 라 전원이 끊기거나 커널을 갈아타면 사라진다 */
#define WAKE_FILE "/tmp/wm.wake"
enum { WAKE_NEAR = 30 };	/* 이보다 가까우면 자지 않고 기다린다. 잠드는 사이에 때가 지나면 깨울 것이 없다 */

static time_t wake_next(void)
{
	time_t t = 0;

	for (int i = 0; i < MAX_APPS; i++)
		if (apps[i].pid && apps[i].wake && (!t || apps[i].wake < t))
			t = apps[i].wake;
	return t;
}

static void wake_save(void)
{
	FILE *f = fopen(WAKE_FILE ".new", "w");

	if (!f)
		return;
	for (int i = 0; i < MAX_APPS; i++)
		if (apps[i].pid && apps[i].wake)
			fprintf(f, "%s\n", apps[i].name);
	if (!fclose(f))
		rename(WAKE_FILE ".new", WAKE_FILE);
}

static void wake_load(void)
{
	char b[MAX_APPS * 20], *save, *n;

	if (ui_read_file(WAKE_FILE, b, sizeof(b)) <= 0)
		return;
	for (n = strtok_r(b, "\n", &save); n; n = strtok_r(NULL, "\n", &save))
		if (!app_find(n) && !app_start(n))
			fprintf(stderr, "깨울 때를 맡긴 앱 %s 을 띄우지 못함\n", n);
}

static void wake_set(struct app *a, time_t t)
{
	if (a->wake == t)
		return;
	a->wake = t;
	fprintf(stderr, t ? "%s: %lld초 뒤에 깨우기\n" : "%s: 깨우기 없음\n", a->name, (long long)(t - time(NULL)));
	wake_save();
}

static void pump(struct app *a)
{
	struct msg m;
	int ring = -1, snd = 0;
	char tone[20];
	char want[20] = "";
	int y0 = APP_H, y1 = 0;

	while (read(a->msg, &m, sizeof(m)) == sizeof(m)) {
		if (m.type == MSG_DAMAGE && m.y0 >= 0 && m.y1 <= APP_H && m.y0 < m.y1) {
			if (m.y0 < y0) y0 = m.y0;
			if (m.y1 > y1) y1 = m.y1;
		} else if (m.type == MSG_LAUNCH) {
			m.name[sizeof(m.name) - 1] = 0;
			strcpy(want, m.name);
		} else if (m.type == MSG_WIFI && a == front) {
			net_want(m.y0 == 1);
		} else if (m.type == MSG_SOUND) {
			m.name[sizeof(m.name) - 1] = 0;
			strcpy(tone, m.name);
			snd = 1;
		} else if (m.type == MSG_STAY) {
			if (a->stay != (m.y0 == 1))
				fprintf(stderr, "%s: 깊은 잠 %s\n", a->name, a->stay ? "막지 않음" : "막음");
			a->stay = m.y0 == 1;
		} else if (m.type == MSG_WAKE) {
			wake_set(a, m.y0 > 0 ? m.y0 : 0);
		} else if (m.type == MSG_ALERT) {
			ring = m.y0 == 1;
		}
	}
	if (a == front && y0 < y1)
		compose(y0, y1);
	if (want[0] && a == front) {
		extern void launch(const char *);
		launch(want);
	}
	if (ring >= 0)
		alert(a, ring);
	if (snd)		/* 화면을 켜는 것이 먼저다(sound_hold) */
		play(tone);
}

static void switch_to(struct app *a, int dir)
{
	struct app *old = front;

	if (!a || a == front)
		return;
	tell(old, EV_FOCUS, 0);
	tell(a, EV_FOCUS, 1);
	/* 첫 그림이 올 때까지 잠깐 기다린다. 느린 앱이면 그냥 넘어간다 */
	struct pollfd p = { .fd = a->msg, .events = POLLIN };
	poll(&p, 1, 300);
	front = a;
	draw_bar(1);
	present(0, BAR_H);
	if (old && old->pid && !screen_off)
		slide(old, a, dir);
	redraw();
}

void launch(const char *name)
{
	struct app *a = app_find(name);

	if (!a)
		a = app_start(name);
	if (a)
		switch_to(a, 1);
	else {
		show_toast("앱을 열지 못했어요");
		redraw();
	}
}

static void reap(void)
{
	int st;
	pid_t pid;

	while ((pid = waitpid(-1, &st, WNOHANG)) > 0) {
		int r = sound_reap(pid, st) ? 1 : net_reap(pid, st);

		if (r == 2 && chips && touch_modem_off())	/* 통신 칩을 켜 둔 채 죽었다 */
			fprintf(stderr, "통신 칩을 끄지 못함\n");
		if (r)
			cpu_down();
		for (int i = 0; !r && i < MAX_APPS; i++) {
			struct app *a = &apps[i];

			if (a->pid != pid)
				continue;
			fprintf(stderr, "%s 끝남 (코드 %d, 신호 %d)\n", a->name, WEXITSTATUS(st), WIFSIGNALED(st) ? WTERMSIG(st) : 0);
			if (st) {
				char t[96];

				snprintf(t, sizeof(t), "%s 앱이 멈췄어요", a->title);
				show_toast(t);
			}
			int was_front = a == front, was_home = !strcmp(a->name, "home");
			int owed = a->wake && ui_ms() - a->born > 10000;	/* 띄우자마자 죽는 것을 되풀이하지는 않는다 */
			char name[sizeof(a->name)];	/* app_start 가 같은 칸을 다시 쓴다 */

			strcpy(name, a->name);
			app_free(a);
			if (owed && !app_start(name))
				fprintf(stderr, "%s 을 다시 띄우지 못함\n", name);
			if (was_home)
				app_start("home");
			if (was_front) {
				front = NULL;
				switch_to(app_find("home"), -1);
			}
			redraw();
		}
	}
}

/* ---- 입력 ---- */
/* 켤 때는 전압과 속도를 먼저 되돌리고, 화면 회로와 불은 따로 도는 스레드가 켠다. 패널이 깨어나는 데 0.2초가 걸리는데
 * 그동안 터치 칩도 켜지고(touch_thread) 앱도 새 그림을 그린다. 끌 때는 불, 회로, 속도, 전압 순으로 거꾸로 간다 */
static pthread_t lit_t;
static int lit_run;			/* 스레드를 띄웠고 아직 거두지 않았다 */
static volatile int dark;		/* 깨어나는 중이고 화면이 아직 까맣다 */
static volatile long long wake_at;
static volatile int renew;		/* 터치 칩도 꺼졌다 켜졌으니 펌웨어부터 다시 넣으라 */

static void cpu_up(void)
{
	for (int i = 0, r = -1; speed && i < 3 && r; i++)	/* 전압이 돌아온 다음에만 속도를 올린다 */
		if ((r = (volt && touch_core(0)) || cpu_slow(0)))
			fprintf(stderr, "CPU 속도를 되돌리지 못함\n");
}

static void cpu_down(void)	/* 화면이나 와이파이나 소리가 도는 동안에는 낮추지 않는다 */
{
	if (speed && panel && !cabled && screen_off && !net_busy() && !sound_busy() && !lcd_is_on() && (cpu_slow(1) || (volt && touch_core(1))))
		fprintf(stderr, "CPU 속도나 전압을 낮추지 못함\n");
}

static void *lit_up(void *arg)
{
	(void)arg;
	for (int i = 0; panel && i < 3 && lcd_on(); i++)
		fprintf(stderr, "화면 회로를 켜지 못함: %s\n", lcd_why);
	if (chips && touch_light(1))
		fprintf(stderr, "화면 불을 켜지 못함\n");
	dark = 0;
	if (wake_at)
		fprintf(stderr, "화면 켜짐(버튼 뒤 %lldms)\n", ui_ms() - wake_at);
	return NULL;
}

static void lit_wait(void)
{
	if (lit_run)
		pthread_join(lit_t, NULL);
	lit_run = 0;
}

static void light_off(void)
{
	lit_wait();
	if (chips && touch_light(0))
		fprintf(stderr, "화면 불을 끄지 못함\n");
	if (panel && lcd_off())
		fprintf(stderr, "화면 회로를 끄지 못함: %s\n", lcd_why);
	else
		cpu_down();
}

/* 화면을 켠 채 깊은 잠에 들었다 깨면 화면 회로와 터치 칩이 꺼져 있다. 켜 둔 줄 아는데 꺼져 있으면 잤다 깬 것으로 보고 다시 켠다 */
static void lit_check(void)
{
	if (!panel || screen_off || dark || lcd_is_on())
		return;
	fprintf(stderr, "화면 회로가 꺼져 있어 다시 켠다\n");
	lit_wait();
	wake_at = ui_ms();
	cpu_up();
	dark = renew = 1;
	redraw();
	if (!(lit_run = !pthread_create(&lit_t, NULL, lit_up, NULL)))
		lit_up(NULL);
}

static void key(int k)
{
	if (screen_off) {			/* 꺼져 있을 때는 아무 버튼이나 켠다 */
		wake_at = ui_ms();
		cpu_up();
		dark = 1;
		screen_off = 0;
		sound_hold(600);
		sem_post(&awake);		/* 여기서 터치 스레드도 칩을 켜기 시작한다 */
		tell(front, EV_FOCUS, 1);
		redraw();
		if (!(lit_run = !pthread_create(&lit_t, NULL, lit_up, NULL)))
			lit_up(NULL);
		net_screen(1);
		return;
	}
	if (k == KEY_POWER) {
		screen_off = 1;
		net_screen(0);
		tell(front, EV_FOCUS, 0);
		light_off();
		redraw();
		return;
	}
	struct app *home = app_find("home");
	if (k == KEY_HOME && front != home)
		switch_to(home, -1);
	else
		tell(front, EV_KEY, k);
}

/* 핀은 Trognon 이 기기에서 눌러 찾은 값(포트.핀). 볼륨은 누르면 0, 홈·전원은 누르면 1 이다(2026-12-13 평소 값 확인) */
static const struct { int pin, key, pressed; const char *name; int code; } BTN[] = {	/* code 는 장치 트리에 적은 리눅스 번호 */
	{ 0x16 * 8 + 0, KEY_PREV, 0, "prev", 115 }, { 0x16 * 8 + 1, KEY_NEXT, 0, "next", 114 },
	{ 0x16 * 8 + 6, KEY_HOME, 1, "home", 172 }, { 0x16 * 8 + 7, KEY_POWER, 1, "power", 116 },
};
static long long deaf;	/* 이때까지 눌린 버튼은 버린다. 깨우느라 누른 버튼이 화면을 도로 끄면 안 된다 */
static void pressed(int i)
{
	if (ui_ms() < deaf)
		return;
	fprintf(stderr, "버튼 %s\n", BTN[i].name);
	press(BTN[i].key);
}

/* linux/input.h 는 KEY_HOME 같은 이름이 우리 것과 겹쳐서 필요한 것만 적는다 */
struct input { uint32_t sec, usec; uint16_t type, code; int32_t value; };
#define GRAB _IOW('E', 0x90, int)	/* 글자 콘솔에는 가지 않게 혼자 받는다 */

static void read_keys(void)
{
	struct input e;

	while (read(keys, &e, sizeof(e)) == sizeof(e))
		for (int i = 0; i < 4; i++)
			if (e.type == 1 && e.value == 1 && e.code == BTN[i].code)
				pressed(i);
}

static void buttons(void)
{
	static int held[4], seen[4];

	for (int i = 0; i < 4; i++) {
		int down = (int)(gpio[BTN[i].pin] & 1) == BTN[i].pressed;

		if (down == seen[i] && down != held[i]) {	/* 두 번 연속 같아야 인정한다 */
			held[i] = down;
			if (down)
				pressed(i);
		}
		seen[i] = down;
	}
}

/* ---- 깊은 잠 ----
 * 화면이 꺼지고 케이블이 빠진 것을 5초 간격으로 두 번 보면 잠든다. 그사이 전원 돌보기가 USB 를 끊는다.
 * 버튼으로 깨면 화면을 켜고, 케이블이 꽂혔거나 앱이 맡긴 때가 되어 깼으면 화면은 끈 채 둔다(알릴 앱은 스스로 켠다). 잠들지 못하면 화면을 다시 켤 때까지 그만둔다 */
enum { DEEP_GAP = 5000 };
static int deep_on, deep_gone;
static long long deep_at;	/* 다음에 볼 때. 0 이면 보지 않는다 */

static int deep_can(void)
{
	return chips && panel && speed && volt && deep_ready();
}

static void deep_set(int on)
{
	deep_on = on && keys >= 0 && deep_can();
	deep_at = -deep_on;
	if (on)
		fprintf(stderr, "깊은 잠 %s\n", deep_on ? "켬" : "켤 수 없음");
}

static void deep(int try)
{
	time_t at = wake_next(), left = at ? at - time(NULL) : 0;
	double s = 0;
	int r, rang;

	lit_wait();
	cpu_up();
	if (touch_alarm(left > 0 ? left : 0)) {		/* 못 깨울 바에는 자지 않는다. 다음에 다시 해 본다 */
		fprintf(stderr, "전원 칩에 알람을 걸지 못함\n");
		if (at) {
			cpu_down();
			deep_gone = 0;
			return;
		}
	}
	r = cpu_is_slow() ? -1 : deep_sleep(&s);
	touch_alarm(0);
	cabled = battery_power() == 1;
	rang = !r && at && time(NULL) >= at - 5;	/* 두 시계가 1~2초 어긋날 수 있다 */
	fprintf(stderr, r ? "깊은 잠에 들지 못함(%d)\n" : "깊은 잠에서 깨어남\n", r);
	if (!r)
		fprintf(stderr, "잔 시간 %.0f초, 깨운 것 %s\n", s, rang ? "알람" : cabled && !try ? "케이블" : "버튼");
	for (int i = 0; !r && i < MAX_APPS; i++)	/* 자는 동안 앱의 시간이 멈춰 있었다. 바로 다시 보게 한다 */
		if (apps[i].pid && apps[i].wake)
			tell(&apps[i], EV_WAKE, 0);
	deep_gone = 0;
	deep_at = r ? 0 : ui_ms() + DEEP_GAP;
	if (try || (!r && !cabled && !rang)) {
		deaf = ui_ms() + 700;
		key(KEY_POWER);
	} else {
		cpu_down();
	}
}

static void deep_check(void)
{
	if (!screen_off) {
		deep_at = deep_gone = 0;
		if (deep_on)
			deep_at = -1;		/* 꺼지면 그때부터 센다 */
		return;
	}
	if (!deep_on || !deep_at)
		return;
	time_t at = wake_next();

	if (net_busy() || sound_busy() || staying() || (at && at - time(NULL) < WAKE_NEAR)) {	/* 다 끝나면 처음부터 센다. 지난 시각을 두면 큰 고리가 쉬지 않고 돈다 */
		deep_at = -1;
		deep_gone = 0;
		return;
	}
	if (deep_at < 0)
		deep_at = ui_ms() + DEEP_GAP;
	if (ui_ms() < deep_at)
		return;
	deep_at = ui_ms() + DEEP_GAP;
	deep_gone = battery_power() == 0 ? deep_gone + 1 : 0;	/* 못 읽었으면(-1) 처음부터 */
	if (deep_gone >= 2)
		deep(0);
}

/* 손가락을 댄 앱이 뗄 때까지 받는다. 도중에 앱이 바뀌면 새 앱에는 다음 손가락부터 간다.
 * 화면이 아직 까맣게 깨어나는 중에 댄 손가락은 버린다. 보이지 않는 아이콘이 눌리면 안 된다 */
static void touched(int what, int x, int y)
{
	static pid_t owner;

	ringer_lit = 0;
	if (what == T_DOWN)
		owner = front && !screen_off && !dark && y >= BAR_H ? front->pid : 0;
	if (front && owner && front->pid == owner && !screen_off)
		tell_at(front, EV_TOUCH, what, x, y - BAR_H);
	if (what == T_UP)
		owner = 0;
}

static int touch_on(void)
{
	long long t = ui_ms();

	if (touch_boot("/os/touch") && touch_boot("/tmp/touch"))
		return 0;
	fprintf(stderr, "터치 켜짐 %lldms(%lldms 걸림, 버튼 뒤 %lldms)\n", ui_ms(), ui_ms() - t, wake_at ? ui_ms() - wake_at : 0);
	return 1;
}

/* 칩을 켜고 손가락 하나를 골라 화면 자리로 바꿔 파이프에 쓴다. 화면이 꺼지면 칩 전원을 끄고, 켜지면 펌웨어부터 다시 넣는다 */
static void *touch_thread(void *arg)
{
	int out = *(int *)arg, id = -1, on = 0, tries = 0;
	struct ev e = { .type = EV_TOUCH };
	long long at = 0;

	while (tries++ < 3 && !(on = touch_on()))	/* 갈아탄 직후의 첫 번은 실패할 때가 있다 */
		usleep(50000);
	if (!on) {
		fprintf(stderr, "터치 없이 간다(펌웨어가 없거나 칩이 답하지 않는다)\n");
		return NULL;
	}
	tries = 0;
	for (;;) {
		Finger f[10];
		int n, i;

		if (screen_off || renew) {
			renew = 0;
			if (on) {
				if (id >= 0) {
					id = -1;
					e.code = T_UP;
					(void)!write(out, &e, sizeof(e));
				}
				fprintf(stderr, "터치 %s\n", touch_power(0) ? "끄지 못함" : "꺼짐");
			}
			on = tries = 0;
			while (screen_off)
				sem_wait(&awake);
			continue;
		}
		if (!on) {
			if (tries < 3 && !(on = touch_on()) && ++tries == 3)
				fprintf(stderr, "터치를 다시 켜지 못함\n");
			if (!on)
				usleep(50000);
			continue;
		}
		if (!touch_ready()) {
			if (id >= 0 && ui_ms() - at > 500) {	/* 떼었다는 소식을 놓쳤다 */
				id = -1;
				e.code = T_UP;
				(void)!write(out, &e, sizeof(e));
			}
			usleep(4000);
			continue;
		}
		n = touch_read(f, 10);
		if (n < 0)
			continue;
		at = ui_ms();
		for (i = 0; i < n && (id < 0 ? !FINGER_ON(f[i]) : f[i].id != id); i++) ;
		if (i < n && FINGER_ON(f[i])) {
			e.code = id < 0 ? T_DOWN : T_MOVE;
			id = f[i].id;
			e.x = f[i].x * SCR_W / FINGER_W;
			e.y = SCR_H - 1 - f[i].y * SCR_H / FINGER_H;
			e.x = e.x < 0 ? 0 : e.x >= SCR_W ? SCR_W - 1 : e.x;
			e.y = e.y < 0 ? 0 : e.y >= SCR_H ? SCR_H - 1 : e.y;
			if (e.code == T_DOWN)
				fprintf(stderr, "손가락 %d,%d\n", e.x, e.y);
		} else if (id >= 0) {
			id = -1;
			e.code = T_UP;
		} else {
			continue;
		}
		if (write(out, &e, sizeof(e)) < 0)
			return NULL;
	}
}

static void shot(const char *path)
{
	FILE *f = fopen(path, "wb");

	if (!f)
		return;
	fprintf(f, "P6\n%d %d\n255\n", SCR_W, SCR_H);
	for (int i = 0; i < SCR_W * SCR_H; i++) {
		uint8_t c[3] = { scr.px[i] >> 16, scr.px[i] >> 8, scr.px[i] };

		fwrite(c, 3, 1, f);
	}
	fclose(f);
}

static void command(char *s)
{
	if (!strncmp(s, "key ", 4)) {
		for (int i = 0; i < 4; i++)
			if (!strcmp(s + 4, BTN[i].name))
				press(BTN[i].key);
	} else if (!strncmp(s, "launch ", 7)) {
		launch(s + 7);
	} else if (!strncmp(s, "touch ", 6)) {
		char w[8] = "";
		int x = 0, y = 0;

		if (sscanf(s + 6, "%7s %d %d", w, &x, &y) == 3)
			touched(w[0] == 'd' ? T_DOWN : w[0] == 'm' ? T_MOVE : T_UP, x, y);
	} else if (!strncmp(s, "shot ", 5)) {
		shot(s + 5);
	} else if (!strcmp(s, "cable on")) {
		cabled = 1;
		cpu_up();
	} else if (!strcmp(s, "cable off")) {
		cabled = 0;
		cpu_down();
	} else if (!strcmp(s, "wifi on")) {
		net_want(1);
	} else if (!strcmp(s, "wifi off")) {
		net_want(0);
	} else if (!strncmp(s, "sound ", 6)) {
		play(strcmp(s + 6, "stop") ? s + 6 : "");
	} else if (!strcmp(s, "deep on")) {
		deep_set(1);
	} else if (!strcmp(s, "deep off")) {
		deep_set(0);
	} else if (!strcmp(s, "deep try")) {
		if (screen_off && deep_can() && !net_busy() && !sound_busy() && !staying())
			deep(1);
		else
			fprintf(stderr, "깊은 잠을 해 볼 수 없음\n");
	} else if (!strcmp(s, "quit")) {
		running = 0;
	}
}

/* 시작 화면. 홈 앱이 뜨는 동안 로고와 이름을 보인다 */
static void splash(void)
{
	static uint32_t pic[SCR_W * SCR_H], logo[LOGO * LOGO];
	const int y0 = 98, y1 = 372, in = 350, hold = 1300;
	Surf s = { pic, SCR_W, SCR_H };
	struct utsname u;
	char b[96];
	FILE *f = fopen("/os/logo", "rb");

	ui_fill(&s, 0, 0, SCR_W, SCR_H, C_BG);
	if (f) {
		if (fread(logo, 4, LOGO * LOGO, f) == LOGO * LOGO)
			ui_image(&s, (SCR_W - LOGO) / 2, y0, logo, LOGO, LOGO);
		fclose(f);
	}
	ui_text_c(&s, SCR_W / 2, y0 + LOGO + 42, F_L, C_TEXT, OS_NAME);
	ui_text_c(&s, SCR_W / 2, y0 + LOGO + 70, F_M, C_POTATO, OS_NAME_EN " " OS_VER);
	uname(&u);
	snprintf(b, sizeof(b), "iPhone 3GS · Linux %s", u.release);
	ui_text_c(&s, SCR_W / 2, y0 + LOGO + 94, F_S, C_DIM, b);

	ui_fill(&scr, 0, 0, SCR_W, SCR_H, C_BG);
	present(0, SCR_H);
	for (long long t0 = ui_ms(), t = 0; t < in; ) {
		t = ui_ms() - t0;
		uint32_t k = t < in ? t * 256 / in : 256;

		for (int i = y0 * SCR_W; i < y1 * SCR_W; i++) {	/* 바탕색에서 그림으로 서서히 */
			uint32_t rb = (C_BG & 0xFF00FF) * (256 - k) + (pic[i] & 0xFF00FF) * k;
			uint32_t g = (C_BG & 0xFF00) * (256 - k) + (pic[i] & 0xFF00) * k;

			scr.px[i] = 0xFF000000 | (rb >> 8 & 0xFF00FF) | (g >> 8 & 0xFF00);
		}
		present(y0, y1);
		if (headless)
			usleep(10000);
	}
	if (getenv("WM_SPLASH_SHOT"))
		shot(getenv("WM_SPLASH_SHOT"));
	usleep((hold - in) * 1000);
}

static void on_chld(int sig) { (void)sig; }

int main(void)
{
	int cmd, r, tp[2] = { -1, -1 };

	setvbuf(stderr, NULL, _IOLBF, 0);
	headless = getenv("WM_HEADLESS") != NULL;
	setenv("TZ", "KST-9", 0);
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa = { .sa_handler = on_chld };	/* poll 을 깨우려고 SA_RESTART 를 주지 않는다 */
	sigaction(SIGCHLD, &sa, NULL);

	if (ui_font_load("/os/font.bin")) {
		fprintf(stderr, "/os/font.bin 을 읽지 못함\n");
		return 1;
	}
	if ((r = display_open())) {
		fprintf(stderr, "화면을 열지 못함 (%d, %s)\n", r, strerror(errno));
		return 1;
	}
	sem_init(&awake, 0, 0);
	if (!headless) {
		int mem = open("/dev/mem", O_RDONLY | O_SYNC | O_CLOEXEC);
		void *p = mmap(NULL, 4096, PROT_READ, MAP_SHARED, mem, 0x83000000);

		keys = open("/dev/input/event0", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (keys >= 0)
			ioctl(keys, GRAB, 1);
		gpio = p == MAP_FAILED ? NULL : p;
		if (keys < 0)
			fprintf(stderr, "버튼 장치가 없어 20ms 마다 본다\n");
		if (keys < 0 && !gpio)
			fprintf(stderr, "버튼을 읽지 못함: %s\n", strerror(errno));
		pthread_t t;
		if (!(chips = !touch_map()))
			fprintf(stderr, "전원 칩과 터치 칩의 자리를 열지 못함\n");
		panel = !lcd_open();
		speed = !cpu_open();
		volt = speed && chips && cpu_core_1300();
		cabled = !chips || battery_power() != 0;
		cpu_up();			/* 화면을 끈 채 다시 떴을 수도 있다 */
		lit_up(NULL);
		deep_set(1);
		if (chips && !pipe2(tp, O_CLOEXEC | O_NONBLOCK))
			pthread_create(&t, NULL, touch_thread, &tp[1]);
	}
	unlink(CMD_FIFO);
	mkfifo(CMD_FIFO, 0600);
	net_first();
	cmd = open(CMD_FIFO, O_RDWR | O_NONBLOCK | O_CLOEXEC);	/* RDWR 이면 쓰는 쪽이 닫아도 끝으로 읽히지 않는다 */

	struct app *home = app_start("home");
	splash();
	wake_load();
	switch_to(home, 1);
	if (!front) {
		fprintf(stderr, "홈 앱을 띄우지 못함\n");
		return 1;
	}
	long long bar_at = 0;
	while (running) {
		struct pollfd p[MAX_APPS + 5] = { { .fd = cmd, .events = POLLIN } };
		struct ev e;
		long long now = ui_ms(), until = now + 10000;	/* 앱이 죽은 신호를 놓쳐도 이만큼 뒤에는 안다 */

		if (!screen_off && bar_at < until)
			until = bar_at;
		if (screen_off && deep_on && deep_at > 0 && deep_at < until)
			until = deep_at;
		if (net_due() && net_due() < until)
			until = net_due();
		if (sound_due() && sound_due() < until)
			until = sound_due();
		if (toast[0] && toast_until + 1 < until)
			until = toast_until + 1;
		if (keys < 0 && gpio)
			until = now + 20;
		for (int i = 0; i < MAX_APPS; i++)
			p[i + 1] = (struct pollfd){ .fd = apps[i].pid ? apps[i].msg : -1, .events = POLLIN };
		p[MAX_APPS + 1] = (struct pollfd){ .fd = tp[0], .events = POLLIN };
		p[MAX_APPS + 2] = (struct pollfd){ .fd = keys, .events = POLLIN };
		p[MAX_APPS + 3] = (struct pollfd){ .fd = net_fd(), .events = POLLIN };
		p[MAX_APPS + 4] = (struct pollfd){ .fd = sound_fd(), .events = POLLIN };
		poll(p, MAX_APPS + 5, until > now ? until - now : 0);
		reap();
		net_tick();
		sound_tick();
		lit_check();
		if (keys >= 0)
			read_keys();
		else if (gpio)
			buttons();
		while (tp[0] >= 0 && read(tp[0], &e, sizeof(e)) == sizeof(e))
			touched(e.code, e.x, e.y);
		if (p[0].revents & POLLIN) {
			char buf[256], *save, *l;
			int n = read(cmd, buf, sizeof(buf) - 1);

			buf[n > 0 ? n : 0] = 0;
			for (l = strtok_r(buf, "\n", &save); l; l = strtok_r(NULL, "\n", &save))
				command(l);
		}
		for (int i = 0; i < MAX_APPS; i++)
			if (apps[i].pid)
				pump(&apps[i]);
		deep_check();
		if (toast[0] && ui_ms() > toast_until) {
			toast[0] = 0;
			redraw();
		}
		if (!screen_off && ui_ms() >= bar_at) {
			bar_at = ui_ms() + 500;
			if (draw_bar(0))
				present(0, BAR_H);
		}
	}
	for (int i = 0; i < MAX_APPS; i++)
		if (apps[i].pid)
			kill(apps[i].pid, SIGTERM);
	net_want(0);
	sound_play("");
	for (int i = 0, st; (net_busy() || sound_busy()) && i < 200; i++) {	/* 와이파이와 소리가 칩을 끄고 끝나기를 10초까지 기다린다 */
		pid_t p = waitpid(-1, &st, WNOHANG);

		sound_tick();
		if (p <= 0 || (!sound_reap(p, st) && !net_reap(p, st)))
			usleep(50000);
	}
	lit_wait();
	if (screen_off && !headless) {		/* 새 커널은 화면 회로를 켤 줄 모른다(os/kexec.sh) */
		cpu_up();
		lit_up(NULL);
	}
	return 0;
}
