// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * 소리 프로그램(/os/sound)을 띄우고 거둔다. 한 번에 하나만 낸다. 회로를 켜고 끄는 일은 그 프로그램이 한다(docs/sound.md).
 * 소리가 나가는 고리는 프로그램이 죽어도 혼자 돈다. 신호로 죽었거나 실패했으면 sound off 를 띄워 회로를 끈다.
 */
#include "sound.h"
#include "ui.h"
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/pidfd.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#define PROG "/os/sound"
#define LOG "/tmp/sound.log"
enum { PATIENCE = 2000 };	/* ms. 그만두라고 한 뒤 이만큼 안 끝나면 죽인다 */

static pid_t pid;
static int end = -1, cleaning;	/* cleaning: 지금 도는 것이 sound off 다 */
static char next[8];		/* 지금 것이 끝나면 낼 소리 */
static long long kill_at, hold;	/* hold 까지는 띄우지 않는다 */

static void begin(const char *what)
{
	cleaning = !strcmp(what, "off");
	kill_at = cleaning ? ui_ms() + PATIENCE : 0;
	pid = fork();
	if (pid == 0) {
		int fd = open(LOG, O_WRONLY | O_CREAT | O_TRUNC, 0600), in = open("/dev/null", O_RDONLY);

		prctl(PR_SET_PDEATHSIG, SIGTERM);	/* 화면 관리자가 죽으면 끄고 끝나게 */
		signal(SIGPIPE, SIG_DFL);
		dup2(in, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		execl(PROG, "sound", what, NULL);
		_exit(2);
	}
	if (pid < 0) {
		pid = 0;
		kill_at = 0;
		fprintf(stderr, "소리 프로그램을 띄우지 못함\n");
		return;
	}
	end = pidfd_open(pid, 0);
}

static void start(void)
{
	char n[sizeof(next)];

	if (pid || !next[0] || ui_ms() < hold)
		return;
	strcpy(n, next);
	next[0] = 0;
	begin(n);
}

/* 화면을 막 켰다. 소리 칩을 켜는 0.4초 동안은 CPU 를 쉬지 않고 써서, 그때 터치 칩에 펌웨어를 넣으면 실패할 수 있다(2026-12-27 폰에서 터치가 0.8초 늦었다) */
void sound_hold(int ms) { hold = ui_ms() + ms; }

int sound_play(const char *name)
{
	if (strcmp(name, "bell") && strcmp(name, "music") && name[0])
		return -1;
	snprintf(next, sizeof(next), "%s", name);
	if (pid && !kill_at) {
		kill(pid, SIGTERM);
		kill_at = ui_ms() + PATIENCE;
	} else {
		start();
	}
	return 0;
}

int sound_busy(void) { return pid > 0 || next[0]; }
int sound_fd(void) { return end; }

int sound_reap(pid_t p, int st)
{
	int was = cleaning;

	if (!pid || p != pid)
		return 0;
	pid = 0;
	kill_at = 0;
	if (end >= 0)
		close(end);
	end = -1;
	if (st)
		fprintf(stderr, "소리 프로그램이 끝남(코드 %d, 신호 %d)%s\n", WIFEXITED(st) ? WEXITSTATUS(st) : -1, WIFSIGNALED(st) ? WTERMSIG(st) : 0, was ? ". 회로를 끄지 못함" : "");
	if (st && !was)
		begin("off");
	else
		start();
	return 1;
}

long long sound_due(void) { return kill_at ? kill_at : !pid && next[0] ? hold : 0; }

void sound_tick(void)
{
	if (kill_at && ui_ms() >= kill_at) {
		kill(pid, SIGKILL);
		kill_at = ui_ms() + PATIENCE;
	}
	start();
}
