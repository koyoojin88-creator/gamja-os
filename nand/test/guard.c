// SPDX-License-Identifier: GPL-3.0-or-later
/* 쓰기·지우기 명령이 나가는 길이 막혔는지 본다. 0~0xFFFF 를 다 넣어(인자 0~3 이 넷으로 나눈 몫) 넷과 0 만 지나가야 한다 */
#define main nand_main
#include "../nand.c"
#undef main
#include <sys/wait.h>

static int passes(int r, uint32_t v)
{
	int st;
	pid_t p = fork();

	if (!p) {
		freopen("/dev/null", "w", stdout);
		if (setup())
			_exit(8);
		wr(0, r, v);
		_exit(0);
	}
	waitpid(p, &st, 0);
	st = WIFEXITED(st) ? WEXITSTATUS(st) : 99;
	if (st != 0 && st != 3)
		printf("%x=%x: 뜻밖의 끝 코드 %d\n", r, v, st), exit(1);
	return !st;
}

int main(int ac, char **av)
{
	int n = 0, c = 0;

	for (uint32_t v = ac > 1 ? atoi(av[1]) : 0; v < 0x10000; v += 4)	/* 넷으로 나눠 함께 돌린다 */
		if (passes(CMD, v)) {
			n++;
			if (v != 0 && v != 0xFF && v != 0x90 && v != 0x70 && v != 0x3000)
				return printf("명령 %x 가 지나갔다\n", v), 1;
		}
	for (uint32_t v = 0; v < 64; v++)
		c += passes(CTRL, v) ? v == 3 ? 1 : 100 : 0;
	printf("지나간 명령 %d 방향 %d\n", n, c);
	return c == 1 ? 0 : 1;
}
