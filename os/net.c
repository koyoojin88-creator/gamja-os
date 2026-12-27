// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 와이파이 프로그램(/os/wifi/wifi)을 화면에 맞춰 띄우고 끝낸다. 붙고 다시 붙고 주소를 받는 것은 그 프로그램이 한다(docs/wifi.md).
 *
 * 열쇠가 폰에 있으면 켜진 채로 시작한다. 사용자가 끄면 화면 관리자가 다시 뜰 때까지 꺼 둔다. 켜 두었고 화면이 켜져 있을 때만 돈다. 화면을 끄면 끝내라고 시키고, 끝날 때까지 net_busy 가 1 이다.
 * 붙어 있으려면 통신 칩이 켜져 있어야 해서, 화면을 끈 폰 전체보다 전기를 많이 쓴다.
 *
 * 상태는 /tmp/wifi.state 에 여덟 글자로 적는다. 프로그램이 도는 동안은 프로그램이, 아닐 때는 여기서 적는다:
 *   off, nokey, fail 끝코드, rest(화면이 꺼져 쉼), start, join, wait 까닭, on 세기
 */
#include "net.h"
#include "ui.h"
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/pidfd.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define DIR_ "/os/wifi/"
#define KEY DIR_ "key.bin"	/* 맥이 USB 로 올린다(wifi/send_key.sh). 전원이 끊기면 사라진다 */
#define LOG "/tmp/wifi.log"
#define STATE "/tmp/wifi.state"
enum { AFTER = 300 };		/* ms. 화면과 터치가 다 켜진 뒤에 띄운다. 함께 켜면 터치가 평균 17ms 늦었고(2026-12-26), 잠깐 보고 끌 때는 칩을 켜지 않아도 된다 */
enum { FIRST = 2000 };		/* ms. 화면 관리자가 뜰 때는 시작 화면(1.3초)과 터치가 끝난 뒤에 띄운다 */
enum { PATIENCE = 15000 };	/* ms. 끝내라고 한 뒤 이만큼 안 끝나면 죽인다. 칩을 켜는 도중이면 몇 초는 걸린다 */

static int want, lit = 1, pause_ = 2000;
static pid_t pid;
static int end = -1;			/* 끝난 것을 바로 알게 해 준다. 없으면 화면 관리자가 10초 뒤에야 안다 */
static long long retry_at, kill_at, hold;	/* hold 까지는 띄우지 않는다 */

static void put(const char *word, int n)
{
	char b[16];
	int fd = open(STATE, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);

	snprintf(b, sizeof(b), n ? "%s %d" : "%s", word, n);
	snprintf(b + strlen(b), sizeof(b) - strlen(b), "%*s", 7 - (int)strlen(b), "");
	b[7] = '\n';
	if (fd < 0)
		return;
	if (pwrite(fd, b, 8, 0) != 8)
		fprintf(stderr, "와이파이 상태를 적지 못함\n");
	close(fd);
}

static void begin(void)
{
	struct stat s;

	retry_at = 0;
	if (access(KEY, R_OK)) {
		want = 0;
		put("nokey", 0);
		return;
	}
	put("start", 0);
	pid = fork();
	if (pid == 0) {
		int fd = open(LOG, O_WRONLY | O_CREAT | O_APPEND | (!stat(LOG, &s) && s.st_size > 65536 ? O_TRUNC : 0), 0600);

		prctl(PR_SET_PDEATHSIG, SIGTERM);	/* 화면 관리자가 죽으면 칩을 끄고 끝나게 */
		signal(SIGPIPE, SIG_DFL);
		dup2(fd, 1);
		dup2(fd, 2);
		execl(DIR_ "wifi", "wifi", DIR_ "fw.bin", DIR_ "nvram.bin", KEY, DIR_ "udhcpc.sh", NULL);
		_exit(2);
	}
	if (pid < 0) {
		pid = 0;
		retry_at = ui_ms() + pause_;
		return;
	}
	end = pidfd_open(pid, 0);
}

/* 돌아야 하는데 안 돌면 띄우고, 돌면 안 되는데 돌면 끝내라고 한다. 끝나는 중이면 net_reap 이 다시 부른다 */
static void settle(void)
{
	if (want && lit && !pid && !retry_at) {
		if (ui_ms() >= hold) {
			begin();
		} else {
			put("start", 0);
			retry_at = hold;
		}
	} else if (!(want && lit) && pid && !kill_at) {
		kill(pid, SIGTERM);
		kill_at = ui_ms() + PATIENCE;
	}
	if (!(want && lit))
		retry_at = 0;
}

void net_want(int on)
{
	want = on;
	pause_ = 2000;
	if (on)
		retry_at = 0;
	if (!on || kill_at)	/* 끝나는 데 1초쯤 걸리니 화면에는 먼저 보인다 */
		put(on ? "start" : "off", 0);
	settle();
}

void net_first(void)
{
	hold = ui_ms() + FIRST;
	net_want(!access(KEY, R_OK));
}

void net_screen(int on)
{
	lit = on;
	if (on)
		hold = ui_ms() + AFTER;
	settle();
}

int net_busy(void) { return pid > 0; }
int net_fd(void) { return end; }

int net_reap(pid_t p, int st)
{
	int code = WIFEXITED(st) ? WEXITSTATUS(st) : -1, told = kill_at != 0;

	if (!pid || p != pid)
		return 0;
	pid = 0;
	kill_at = 0;
	if (end >= 0)
		close(end);
	end = -1;
	if (!want) {
		put("off", 0);
	} else if (code > 1) {		/* 파일, 나라, 열쇠. 다시 해도 같으니 사용자가 다시 켤 때까지 끈다 */
		want = 0;
		put("fail", code);
	} else if (!lit) {
		put("rest", 0);
	} else if (!told) {		/* 스스로 끝났다. 2초부터 1분까지 늘려 다시 띄운다 */
		put("wait", 1);
		retry_at = ui_ms() + pause_;
		pause_ = pause_ < 30000 ? pause_ * 2 : 60000;
	}
	if (code)
		fprintf(stderr, "와이파이 프로그램이 끝남(코드 %d, 신호 %d)\n", code, WIFSIGNALED(st) ? WTERMSIG(st) : 0);
	settle();
	return code < 0 ? 2 : 1;
}

long long net_due(void) { return kill_at ? kill_at : retry_at; }

void net_tick(void)
{
	long long t = net_due();

	if (!t || ui_ms() < t)
		return;
	if (kill_at) {
		kill(pid, SIGKILL);
		kill_at = ui_ms() + PATIENCE;
	} else {
		retry_at = 0;
		settle();
	}
}

/* 밖으로 나가는 길이 wlan0 으로 나 있나. udhcpc.sh 가 주소를 받으면 넣는다 */
static int route(void)
{
	char b[1024];

	return ui_read_file("/proc/net/route", b, sizeof(b)) > 0 && strstr(b, "\nwlan0\t00000000\t");
}

void net_look(Net *n)
{
	static const char *const words[] = { "off", "nokey", "fail", "rest", "start", "join", "wait", "on" };
	char b[16], w[8] = "";

	n->state = NET_OFF;
	n->n = n->bars = 0;
	if (ui_read_file(STATE, b, sizeof(b)) <= 0 || sscanf(b, "%7s %d", w, &n->n) < 1)
		return;
	for (int i = 0; i < 8; i++)
		if (!strcmp(w, words[i]))
			n->state = i;
	if (n->state != NET_ADDR)
		return;
	n->bars = n->n >= -60 ? 3 : n->n >= -75 ? 2 : 1;
	if (route())
		n->state = NET_ON;
}
