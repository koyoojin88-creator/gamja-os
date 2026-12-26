/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * 감자 OS 의 와이파이. 칩을 켜서 공유기에 붙이고, 앱이 쓰는 네트워크 장치 wlan0 을 만들어 둘 사이로 자료를 나른다.
 *
 *   wifi 펌웨어 설정 열쇠 [주소 받는 스크립트]
 *
 * 감자 OS 에서는 화면 관리자가 띄운다(os/net.c). 지금 무엇을 하는지는 /tmp/wifi.state 에 여덟 글자로 적는다.
 * 끊기면 1초, 2초, 4초로 늘려 1분까지 쉬었다가 스스로 다시 붙는다. 오래 쉴 때는 칩과 통신 칩을 끈다.
 * 신호(TERM·INT·HUP)를 받으면 끊고, 칩을 끄고 끝낸다. 끝 코드: 0 시켜서 끝냄, 1 못 켬, 2 파일이 잘못됨, 3 나라를 못 바꿈, 4 열쇠가 안 맞음.
 * 인터넷 주소는 udhcpc 가 받는다. 스크립트(udhcpc.sh)를 주면 붙을 때마다 udhcpc 를 띄우거나 다시 물어보게 한다. 설계는 docs/wifi.md.
 * 기록에는 공유기의 이름과 주소, 이 폰의 무선 주소, 열쇠를 찍지 않는다.
 */
#include "chip.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>

#ifndef SECOND
#define SECOND	1000	/* 다시 붙기 전에 쉬는 1초. 시험은 줄여서 짓는다 */
#endif
#define MANY	16	/* 한쪽만 바쁠 때 다른 쪽이 밀리지 않게, 한 번에 나르는 글의 수 */
#define LOOK	10000	/* 한가할 때 이 ms 마다 신호 세기를 묻는다. 칩이 살아 있는지도 이것으로 안다 */
#define STUCK	5000	/* ms 동안 보낼 차례가 안 나도 물어본다. 여섯 번이면 칩이 멈춘 것으로 본다 */

enum { STOP, BROKEN, LOST, NO_AP, REFUSED, NO_COUNTRY };
static const char *const why[] = { "그만", "칩과 말이 끊김", "공유기와 끊김", "공유기를 못 찾음", "열쇠가 안 맞음", "나라를 못 바꿈" };

static int tap = -1, stop = -1;
static int fresh;	/* 칩을 막 켰다. 나라와 붙을 채비를 아직 안 했다 */
static uint8_t key[68];
static double drop;	/* WIFI_DROP 초. 시험용: 붙은 지 이만큼 지나면 스스로 끊는다. 0 이면 안 함 */
static unsigned long sent, unsent;	/* wlan0 에서 칩으로 보낸 글, 너무 길거나 짧아 버린 글 */

/* 상태는 늘 여덟 바이트를 한 번에 덮어써서, 읽는 쪽이 반만 적힌 것을 보지 않는다 */
static void tell(const char *word, int n)
{
	static int fd = -1;
	char b[16];

	if (fd < 0)
		fd = open("/tmp/wifi.state", O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	snprintf(b, sizeof(b), n ? "%s %d" : "%s", word, n);
	snprintf(b + strlen(b), sizeof(b) - strlen(b), "%*s", 7 - (int)strlen(b), "");
	b[7] = '\n';
	if (pwrite(fd, b, 8, 0) != 8)
		perror("상태");
}

static const char *script;
static pid_t dhcp;

static void lease_stop(void)
{
	if (dhcp > 0) {
		kill(dhcp, SIGTERM);
		waitpid(dhcp, NULL, 0);
	}
	dhcp = 0;
}

/* 붙었다. 이미 도는 udhcpc 에게는 기간을 늘리라고 한다. 새로 띄우면 주소부터 지워서 열려 있던 연결이 끊긴다. udhcpc 의 말에는 주소가 있어 버린다 */
static void lease(void)
{
	sigset_t none;

	if (!script)
		return;
	if (dhcp > 0 && !waitpid(dhcp, NULL, WNOHANG)) {
		kill(dhcp, SIGUSR1);
		return;
	}
	dhcp = fork();
	if (dhcp)
		return;
	prctl(PR_SET_PDEATHSIG, SIGTERM);
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	signal(SIGPIPE, SIG_DFL);
	dup2(open("/dev/null", O_WRONLY | O_CLOEXEC), 2);
	execlp("udhcpc", "udhcpc", "-f", "-i", "wlan0", "-t", "5", "-T", "1", "-A", "3", "-s", script, NULL);
	_exit(127);
}

static void note(const char *f, ...)
{
	time_t t = time(NULL);
	struct tm m;
	va_list a;

	localtime_r(&t, &m);
	printf("%02d-%02d %02d:%02d:%02d ", m.tm_mon + 1, m.tm_mday, m.tm_hour, m.tm_min, m.tm_sec);
	va_start(a, f);
	vprintf(f, a);
	va_end(a);
	putchar('\n');
}

/* ms 동안, 또는 그만두라는 신호가 올 때까지 쉰다. 신호가 왔으면 1. 신호는 치우지 않아 다음에 물어도 1 이다 */
static int stopped(int ms)
{
	struct pollfd p = { stop, POLLIN, 0 };

	return poll(&p, 1, ms) == 1;
}

/* 칩에서 온 이더넷 글을 앱 쪽으로. wlan0 이 꺼져 있으면(EIO) 버린다 */
static void give(const uint8_t *frame, int len)
{
	if (tap >= 0 && write(tap, frame, len) != len)
		seen.bad++;
}

static void carrier(int on)
{
	if (tap >= 0 && ioctl(tap, TUNSETCARRIER, &on))
		perror("wlan0 의 이어짐 표시");
}

/* wlan0 을 만든다. 주소는 칩의 것을 쓴다. 프로그램이 끝나면 장치도 사라진다 */
static int tap_make(void)
{
	struct ifreq r = { .ifr_flags = IFF_TAP | IFF_NO_PI };
	union { uint32_t w[8]; uint8_t b[32]; } a;
	int s, bad;

	if (tap >= 0)
		return 0;
	if (ask_var("cur_etheraddr", &a, sizeof(a)) < 6 || a.b[0] & 1 || !(a.b[0] | a.b[1] | a.b[2] | a.b[3] | a.b[4] | a.b[5])) {
		note("칩의 무선 주소를 못 읽음");
		return -1;
	}
	lease_stop();		/* 사라진 장치를 보고 있던 것이다 */
	strcpy(r.ifr_name, "wlan0");
	tap = open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC);
	s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	bad = tap < 0 || s < 0 || ioctl(tap, TUNSETIFF, &r);
	if (!bad) {
		carrier(0);
		r.ifr_hwaddr.sa_family = ARPHRD_ETHER;
		memcpy(r.ifr_hwaddr.sa_data, a.b, 6);
		bad = ioctl(s, SIOCSIFHWADDR, &r) || ioctl(s, SIOCGIFFLAGS, &r);
	}
	if (!bad) {
		r.ifr_flags |= IFF_UP;
		bad = ioctl(s, SIOCSIFFLAGS, &r);
	}
	if (bad)
		perror("wlan0");
	if (s >= 0)
		close(s);
	if (bad && tap >= 0) {
		close(tap);
		tap = -1;
	}
	return bad ? -1 : 0;
}

/* 칩을 처음부터 켠다. 0 이면 됨 */
static int start(void)
{
	double t = now();

	tell("start", 0);
	if (bus_on() || chip_wake() || chip_run() || tap_make()) {
		bus_off();
		return -1;
	}
	fresh = 1;
	note("칩이 켜짐(%.1f초)", (now() - t) / 1000);
	return 0;
}

/*
 * 공유기에 붙는다. 붙었으면 -1, 아니면 까닭.
 * 끊긴 뒤에는 무선을 켜 둔 채 이름만 다시 준다. 무선을 내리고(명령 3) 나라와 채비부터 다시 하면 칩이 이름을 받고도 아무 알림을 주지 않았다(폰에서 세 번에 세 번).
 */
static int join(void)
{
	double t = now();
	int i;

	tell("join", 0);
	if (fresh && country())
		return broken ? BROKEN : NO_COUNTRY;
	if (fresh && join_ready(key))
		return BROKEN;
	fresh = 0;
	for (i = 0; i < 64 && chip_work(0) > 0; i++)	/* 쉬는 동안 온 지난 알림을 새 것으로 읽지 않게 먼저 치운다 */
		;
	if (broken || join_go(key))
		return BROKEN;
	while (now() - t < 12000 && !(net.linked && net.keyed == 6) && net.named <= 0 && !net.lost) {
		if (stopped(0))
			return STOP;
		if (chip_hear(100) < 0)
			return BROKEN;
	}
	if (net.linked && net.keyed == 6) {
		note("붙음(%.1f초)", (now() - t) / 1000);
		return -1;
	}
	note("못 붙음(이름 %d, 이어짐 %d, 열쇠 %d, 알림 %d 까닭 %d)", net.named, net.linked, net.keyed, net.by, net.why);
	/* 이름은 받아 줬는데 열쇠에서 막혔으면 비밀번호가 다른 것으로 본다 */
	return net.named == 0 && net.keyed != 6 ? REFUSED : NO_AP;
}

/* 끊길 때까지 자료를 나른다 */
static int carry(void)
{
	uint8_t frame[2048];
	double asked = 0, full = 0, cut = drop ? now() + drop * 1000 : 0;
	int called = 0, tries = 0;

	for (;;) {
		struct pollfd p[3] = { { bus_fd(), POLLIN, 0 }, { stop, POLLIN, 0 }, { tap, POLLIN, 0 } };
		int in, out, n, r = 0, ms;

		for (in = 0; in < MANY && (r = chip_work(called)) > 0; in++)
			called = 0;
		if (r < 0)
			return BROKEN;
		if (!net.linked || net.lost)	/* 방금 온 알림이 끊김이면 기다리지 않는다 */
			break;
		for (out = 0; out < MANY && chip_room() && (n = read(tap, frame, sizeof(frame))) > 0; out++) {
			if (n < 14 || n > FRAME) {
				unsent++;
				continue;
			}
			if (chip_send(frame, n))
				return BROKEN;
			sent++;
		}
		if (chip_room())
			full = tries = 0;
		else if (!full)
			full = now();
		if (full ? now() - full > STUCK : !in && !out && now() - asked > LOOK) {	/* 답은 하는데 끝내 자료를 안 받아 주면 다시 켠다 */
			int32_t rssi = 0;

			ask("신호 세기", 127, &rssi, 4);
			if (broken || (full && ++tries == 6))
				return BROKEN;
			if (rssi < 0)
				tell("on", rssi);
			asked = now();
			full = full ? now() : 0;
			continue;
		}
		if (cut && now() > cut) {
			note("시험: 일부러 끊는다");
			if (set("끊기", 52, 0))
				return BROKEN;
			cut = 0;
			continue;
		}
		ms = in == MANY || out == MANY ? 0 : cut ? 200 : full ? STUCK : LOOK;
		if (p[0].fd < 0)
			ms = ms ? 2 : 0;
		else
			bus_arm();
		/* 보낼 차례가 없으면 wlan0 은 보지 않는다. 앱의 글은 커널에 쌓여 기다린다 */
		if (poll(p, full ? 2 : 3, ms) < 0 && errno != EINTR)
			return BROKEN;
		if (p[1].revents)
			return STOP;
		if ((p[0].revents | p[2].revents) & (POLLERR | POLLNVAL | POLLHUP)) {	/* 장치가 사라졌다. 새로 만들어야 한다 */
			close(tap);
			tap = -1;
			return BROKEN;
		}
		called = p[0].revents & POLLIN;
		if (called)
			bus_take();
	}
	return LOST;
}

int main(int argc, char **argv)
{
	int on = 0, wait = 1, refused = 0, worked = 0, r;
	sigset_t s;
	double t;

	setvbuf(stdout, NULL, _IOLBF, 0);
	chatty = getenv("WIFI_SAY") != NULL;	/* 하는 일을 낱낱이 찍는다. 펌웨어의 기록에 이 폰의 주소가 들 수 있으니 까닭을 찾을 때만 쓴다 */
	drop = getenv("WIFI_DROP") ? atof(getenv("WIFI_DROP")) : 0;
	if (argc != 4 && argc != 5) {
		fprintf(stderr, "쓰는 법: wifi 펌웨어 설정 열쇠 [주소 받는 스크립트]\n");
		return 2;
	}
	chip_files(argv[1], argv[2]);
	key_file(argv[3], key);
	script = argv[4];
	sigemptyset(&s);
	sigaddset(&s, SIGTERM);
	sigaddset(&s, SIGINT);
	sigaddset(&s, SIGHUP);
	sigprocmask(SIG_BLOCK, &s, NULL);
	signal(SIGPIPE, SIG_IGN);
	stop = signalfd(-1, &s, SFD_CLOEXEC);
	if (stop < 0 || chip_lock() || bus_init())
		return 1;
	on_data = give;

	for (;;) {
		r = stopped(0) ? STOP : on || !start() ? join() : BROKEN;
		on = r != BROKEN;
		if (r < 0) {
			worked = 1;
			refused = 0;
			t = now();
			carrier(1);
			lease();
			r = carry();
			carrier(0);
			note("끊김: %s(알림 %d 까닭 %d). 보낸 글 %lu, 받은 글 %d, 버린 글 %lu", why[r], net.by, net.why, sent, seen.data, unsent + seen.bad);
			if (now() - t > 60000)
				wait = 1;
			on = r != BROKEN;
		}
		if (r == STOP || r == NO_COUNTRY || (r == REFUSED && !worked && ++refused == 2))
			break;
		on = r == LOST && wait < 8;
		if (!on)	/* 못 붙었으면 칩을 의심해 처음부터 켠다. 칩과 통신 칩이 전기를 쓰니 오래 쉴 때도 끈다 */
			bus_off();
		note("%s. %d초 뒤 다시", why[r], wait);
		tell("wait", r);
		if (stopped(wait * SECOND)) {
			r = STOP;
			break;
		}
		wait = wait < 32 ? wait * 2 : 60;
	}
	if (on && !broken && net.linked)
		set("끊기", 52, 0);
	lease_stop();
	bus_off();
	explicit_bzero(key, sizeof(key));
	note("끝: %s", why[r]);
	return r == NO_COUNTRY ? 3 : r == REFUSED ? 4 : 0;
}
