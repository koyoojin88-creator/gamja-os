/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * 와이파이 칩(브로드컴 BCM4325)을 켜서 다루는 시험 도구. 감자 OS 가 쓰는 프로그램은 wifi.c 이고,
 * 이것은 칩을 하나씩 확인할 때 쓴다. 칩까지 가는 길은 bus.c, 주고받는 말은 chip.c 에 있다.
 *
 *   wl id     칩을 깨워 번호를 읽고, 쓴 것을 모두 되돌린다
 *   wl ram    칩 안의 램 전체에 무늬를 쓰고 되읽어 견준다. 칩의 CPU 는 세워 둔 채이고 펌웨어는 넣지 않는다
 *   wl fw 펌웨어 설정   둘(fetch_ios.sh 가 만든 fw.bin 과 nvram.bin)을 칩의 램에 넣고 CPU 를 풀어 돌기 시작하는지 본다.
 *             끝나면 칩을 다시 리셋에 묶으니 펌웨어는 사라진다. 전파를 내는 명령은 보내지 않는다
 *   wl ask 펌웨어 설정   fw 에 이어 펌웨어에 판·칩 정보·무선 주소를 묻는다. 주소는 설정의 것과 같은지만 찍는다.
 *             이어서 같은 물음을 500번 되풀이하고 3초를 가만히 기다려, 칩의 부름(인터럽트)을 놓치거나 헛울리는지 센다
 *   wl scan 펌웨어 설정  무선을 켜고 주변 공유기를 찾는다. 공유기가 스스로 알리는 신호를 듣기만 하고 묻는 신호는 보내지 않는다.
 *             이웃의 것도 들어 있으니 이름과 주소는 찍지 않고 채널별 개수와 세기만 찍는다
 *   wl country 펌웨어 설정  나라를 한국으로 바꾸고 되읽는다. 무선은 켜지 않는다
 *   wl join 펌웨어 설정 열쇠  공유기에 붙어 열쇠까지 맞춘 뒤 바로 끊는다. 신호를 보낸다. 자료는 보내지 않는다.
 *             열쇠는 key.py 가 만든다. 공유기의 이름과 주소는 찍지 않는다
 *
 * 칩 정보에는 이 폰만의 무선 주소가 들 수 있어, 제조사·제품·판 이름 말고는 종류와 길이만 찍는다.
 */
#include "chip.h"
#include <signal.h>
#include <string.h>
#include <sys/resource.h>

enum { ID, RAM, FW, ASK, SCAN, COUNTRY, JOIN };

static void info(void)
{
	uint32_t p = 0;
	int i, j, t, n, v;

	for (i = 0; i < 3; i++) {
		if ((v = rw(0, 0, 9 + i, 0)) < 0)
			return;
		p |= (uint32_t)v << 8 * i;
	}
	printf("칩 정보 자리 %05x\n", p);
	for (i = 0; i < 64; i++) {
		uint8_t b[256];

		if ((t = rw(0, 0, p++, 0)) < 0 || t == 0xFF)
			return;
		if (!t)
			continue;
		if ((n = rw(0, 0, p++, 0)) < 0)
			return;
		if (t == 0x20 && n == 4) {
			for (j = 0; j < 4; j++)
				b[j] = rw(0, 0, p + j, 0);
			printf("  제조사 %04x 제품 %04x\n", b[0] | b[1] << 8, b[2] | b[3] << 8);
		} else if (t == 0x15) {
			for (j = 0; j < n; j++) {
				v = rw(0, 0, p + j, 0);
				b[j] = v >= 32 && v < 127 ? v : '|';
			}
			printf("  이름 %.*s\n", n > 2 ? n - 2 : 0, b + 2);
		} else {
			printf("  종류 %02x 길이 %d\n", t, n);
		}
		p += n;
	}
}

static int ram(void)
{
	static uint32_t buf[4096], got[4096];
	const uint32_t size = RAMSIZE;
	uint32_t v, at;
	int i, pass, bad = 0;
	double t;

	if (chip_ready())
		return 1;
	for (pass = 0; pass < 2; pass++) {	/* 자리마다 다른 값, 둘째 바퀴는 뒤집어서 */
#define PAT(a)	(((a) * 0x9E3779B1u ^ (a) >> 7) ^ (pass ? ~0u : 0))
		t = now();
		for (at = 0; at < size; at += sizeof(buf)) {
			for (i = 0; i < 4096; i++)
				buf[i] = PAT(at + i * 4);
			if (chip_move(1, at, buf, sizeof(buf)))
				return 1;
		}
		printf("쓰기 %.0fms", now() - t);
		t = now();
		for (at = 0; at < size; at += sizeof(buf)) {
			if (chip_move(0, at, got, sizeof(got)))
				return 1;
			for (i = 0; i < 4096; i++)
				if (got[i] != PAT(at + i * 4) && bad++ < 8)
					printf("\n  %05x: 쓴 값 %08x 읽은 값 %08x", at + i * 4, PAT(at + i * 4), got[i]);
		}
		printf(", 읽기 %.0fms, 다른 낱말 %d\n", now() - t, bad);
	}
	if (rd(CPU_STATE, &v))
		return 1;
	printf("끝난 뒤 칩의 CPU 상태 %08x\n", v);
	return bad || !(v & 1);
}

static double cpu(void)
{
	struct rusage u;

	getrusage(RUSAGE_SELF, &u);
	return (u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1e3 + (u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e3;
}

/* 물어볼 것이 없을 때 3초를 기다리며 CPU 를 얼마나 쓰는지 본다 */
static int quiet(void)
{
	double t = now(), c = cpu();
	int look = seen.look, got = 0, n;

	while (now() - t < 3000) {
		if ((n = get(3000 - (int)(now() - t))) < 0)
			return 1;
		got += n > 0;
	}
	printf("가만히 %.0fms: 들여다보기 %d번, 온 글 %d개, CPU %.1fms\n", now() - t, seen.look - look, got, cpu() - c);
	return 0;
}

/* 같은 물음을 500번 되풀이해 부름을 놓치는 때가 있는지 본다. 무선과 상관없는 '명령 규약의 판'이다 */
static int many(void)
{
	double t, d, sum = 0, max = 0, c = cpu();
	int i, irq = seen.irq, bad = 0;
	uint32_t v;

	for (i = 0; i < 500; i++) {
		v = 0;
		while (waiting && get(0) > 0)	/* 받을 것을 비워, 다음 답은 반드시 부름을 기다리게 한다 */
			;
		t = now();
		bad += ask("되풀이", 1, &v, 4) != 4 || v != 1;
		d = now() - t;
		sum += d;
		max = d > max ? d : max;
	}
	printf("되풀이 %d번: 틀림 %d, 평균 %.2fms, 가장 늦은 것 %.2fms, 인터럽트 %d번, CPU %.0fms\n", i, bad, sum / i, max, seen.irq - irq, cpu() - c);
	return bad;
}

/* 칩이 세는 횟수. 앞의 두 칸(판, 길이) 뒤에 보낸 글, 보낸 바이트, 다시 보냄, 보내기 오류, 보낸 관리 글 차례로 온다 */
static int counters(uint32_t *w, int len)
{
	int n = ask_var("counters", w, len);

	if (n < 24)
		return -1;
	printf("  판 %u 길이 %u, 보낸 글 %u 바이트 %u 다시 %u 오류 %u 관리 글 %u\n", w[0] & 0xFFFF, w[0] >> 16, w[1], w[2], w[3],
	       w[4], w[5]);
	return n;
}

/*
 * 주변 공유기 찾기. 차례와 꼴은 iOS 드라이버(iscan)와 같고, 종류를 1(듣기만)로 한다.
 * 결과가 답 하나에 다 안 들어가면 펌웨어가 멈추고 1 을 준다. 그러면 이어서 하라고(2) 다시 시킨다.
 */
static int scan(void)
{
	static union { uint32_t w[512]; char s[2048]; uint8_t b[2048]; } a;
	static uint32_t c0[256], c1[256];
	static uint8_t seen[256][6], b26[16];
	struct { uint32_t version; uint16_t action, zero; uint32_t ssid_len; uint8_t ssid[32], bssid[6], bss_type, scan_type;
		 int32_t nprobes, active, passive, home; uint32_t channels; } q;
	int num[256] = { 0 }, best[256], i, j, k, n, off, len, ch, rssi, count = 0, hidden = 0, bad = 0, status = -1, n0, n1;

	memset(&a, 0, sizeof(a));
	if (ask("나라", 83, &a, 4) > 0)
		printf("  = %.3s\n", a.s);
	b26[26 / 8] = 1 << 26 % 8;	/* 찾기가 끝났다는 알림 */
	if (set_var("event_msgs", b26, 16) || set("듣기만 하기", 49, 1) || set_var("scan_passive_time", &(int){ 110 }, 4))
		return 1;
	if (set("켜기", 2, 0) || set("라디오 풀기", 38, 0x10000))
		return 1;
	memset(&a, 0, sizeof(a));
	if (ask("라디오가 막혀 있나", 37, &a, 4) > 0)
		printf("  = %x\n", a.w[0]);
	memset(&a, 0, sizeof(a));
	a.w[0] = 32;
	if (ask("쓸 수 있는 채널", 217, &a, 132) > 0) {
		printf("  =");
		for (i = 0; i < (int)a.w[0] && i < 32; i++)
			printf(" %u", a.w[1 + i]);
		printf("\n");
	}
	n0 = counters(c0, sizeof(c0));

	memset(&q, 0, sizeof(q));
	q.version = 1;
	q.action = 1;
	memset(q.bssid, 0xFF, 6);
	q.bss_type = 2;		/* 아무 종류나 */
	q.scan_type = 1;	/* 듣기만 */
	q.nprobes = q.active = q.passive = q.home = -1;
	for (i = 0; i < 20 && status; i++) {
		if (status != 2 && set_var("iscan", &q, sizeof(q)))
			return 1;
		usleep(i ? 1000000 : 3000000);
		/* 물을 때는 이름 뒤에 빈자리의 크기를 준다: 상태, 크기, 판, 개수 */
		memset(&a, 0, sizeof(a));
		strcpy(a.s, "iscanresults");
		memcpy(a.s + sizeof("iscanresults") + 4, &(uint32_t){ sizeof(a) - 4 }, 4);
		n = ask("iscanresults", 262, &a, sizeof(a));
		if (n < 16)
			return 1;
		status = a.w[0];
		printf("  상태 %d 크기 %u 판 %u 개수 %u\n", status, a.w[1], a.w[2], a.w[3]);
		if (status < 0 || status > 2)
			return 1;
		q.action = 2;
		if (status == 2)
			continue;
		for (off = 16, j = 0; j < (int)a.w[3]; j++, off += len) {
			if (off + 124 > n || (memcpy(&len, a.b + off + 4, 4), len < 124) || len > n - off) {
				printf("  %d번째 결과의 길이가 이상함\n", j + 1);
				bad = 1;
				break;
			}
			for (k = 0; k < count && memcmp(seen[k], a.b + off + 8, 6); k++)
				;
			if (k < count || count == 256)
				continue;
			memcpy(seen[count++], a.b + off + 8, 6);
			ch = a.b[off + 72];
			rssi = (int16_t)(a.b[off + 78] | a.b[off + 79] << 8);
			hidden += !a.b[off + 18] || !a.b[off + 19];
			if (!num[ch]++ || rssi > best[ch])
				best[ch] = rssi;
		}
	}
	printf("찾은 공유기 %d개(이름을 숨긴 것 %d개)\n", count, hidden);
	for (ch = 0; ch < 256; ch++)
		if (num[ch])
			printf("  채널 %d: %d개, 가장 센 신호 %ddBm\n", ch, num[ch], best[ch]);
	n1 = counters(c1, sizeof(c1));
	printf("그사이 달라진 칸:");
	for (i = 1; i < n0 / 4 && i < n1 / 4; i++)
		if (c0[i] != c1[i])
			printf(" %d:%d", i, (int)(c1[i] - c0[i]));
	printf("\n");
	bad |= set("끄기", 3, 0);
	return bad || status || !count;
}

/* ms 동안, 또는 다 됐거나 틀어질 때까지 칩의 알림을 듣는다. 자료 글은 세기만 하고 버린다 */
static void listen_for(int ms, int joining)
{
	double end = now() + ms;
	int data = seen.data;

	while (now() < end) {
		if (joining ? (net.linked && net.keyed == 6) || net.named > 0 || net.lost : !net.linked || net.lost)
			break;
		if (chip_hear(100) < 0)
			break;
	}
	printf("  버린 자료 글 %d개\n", seen.data - data);
}

static uint8_t key[68];

static int join(void)
{
	static uint32_t c0[256], c1[256];
	int32_t rssi = 0;
	double t;
	int bad, joined;

	if (country() || join_ready(key)) {
		set("끄기", 3, 0);
		return 1;
	}
	counters(c0, sizeof(c0));
	t = now();
	bad = join_go(key);
	if (!bad)
		listen_for(12000, 1);
	joined = net.linked && net.keyed == 6;
	printf("%.1f초: %s (이름 %d, 이어짐 %d, 열쇠 %d)\n", (now() - t) / 1000, joined ? "붙었다" : "못 붙었다",
	       net.named, net.linked, net.keyed);
	if (joined && ask("신호 세기", 127, &rssi, 4) > 0)
		printf("  = %ddBm\n", rssi);
	counters(c1, sizeof(c1));
	if (net.linked) {
		bad |= set("끊기", 52, 0);
		listen_for(2000, 0);
		printf("  %s\n", net.linked && !net.lost ? "끊겼다는 알림이 안 옴" : "끊겼다");
	}
	bad |= set("끄기", 3, 0);
	return bad || !joined;
}

static int questions(void)
{
	union { uint32_t w[64]; char s[256]; uint8_t b[256]; } a;
	unsigned int m[6];
	int i, n, bad = 0;
	char *p, *end = (char *)nv + nv_len;

	if (ask("약속된 숫자", 0, memset(&a, 0, sizeof(a)), 4) == 4)
		printf("  = %08x\n", a.w[0]);
	else
		return 1;
	if (ask("명령 규약의 판", 1, memset(&a, 0, sizeof(a)), 4) == 4)
		printf("  = %u\n", a.w[0]);
	else
		bad++;
	if (ask_var("ver", &a, 256) > 0)
		printf("  = %.255s\n", a.s);
	else
		bad++;
	if ((n = ask("칩 정보", 98, memset(&a, 0, sizeof(a)), 64)) > 0) {
		printf("  =");
		for (i = 0; i < n / 4; i++)
			printf(" %x", a.w[i]);
		printf("\n");
	} else {
		bad++;
	}
	if (ask("무선이 켜져 있나", 162, memset(&a, 0, sizeof(a)), 4) == 4)
		printf("  = %u\n", a.w[0]);
	else
		bad++;
	if (ask_var("cur_etheraddr", &a, 32) >= 6) {
		for (p = (char *)nv; p < end && strncmp(p, "macaddr=", 8); p += strlen(p) + 1)
			;
		if (p < end && sscanf(p + 8, "%x:%x:%x:%x:%x:%x", m, m + 1, m + 2, m + 3, m + 4, m + 5) == 6) {
			for (i = 0; i < 6 && m[i] == a.b[i]; i++)
				;
			printf("  = 설정에 넣은 주소와 %s\n", i == 6 ? "같다" : "다르다");
			bad += i != 6;
		} else {
			printf("  설정에 주소가 없다\n");
			bad++;
		}
	} else {
		bad++;
	}
	for (i = 0; i < 2; i++) {	/* 처음 값과, 끈 뒤의 값 */
		if (i && unglue())
			bad++;
		if (ask_var("bus:txglom", &a, 32) >= 4)
			printf("  = %u\n", a.w[0]);
		else
			bad++;
	}
	bad += a.w[0] != 0;
	printf("못 받은 답 %d\n", bad);
	return !!bad;
}

static int talk(int mode)
{
	uint32_t v, mail;
	double t;
	int i, bad;

	if (bus_on())
		return 1;
	printf("SDIO 판 %02x 능력 %02x\n", rw(0, 0, 0, 0), rw(0, 0, 8, 0));
	info();
	if (chip_wake())
		return 1;
	if (mode == ID)
		return 0;
	if (mode == RAM)
		return ram();
	if (chip_run())
		return 1;
	if (mode == SCAN)
		return scan();
	if (mode == COUNTRY)
		return country();
	if (mode == JOIN)
		return join();
	if (mode == ASK) {
		t = now();
		bad = questions();
		printf("물음 %.0fms\n", now() - t);
		bad = many() || quiet() || bad;
		chip_log();
		return bad;
	}
	for (i = 0; i < 3; i++) {
		if (rd(SDIOD + 0x20, &v) || rd(SDIOD + 0x4C, &mail))
			return 1;
		printf("인터럽트 %08x 펌웨어가 보낸 쪽지 %08x\n", v, mail);
		usleep(100000);
	}
	chip_log();
	return 0;
}

int main(int argc, char **argv)
{
	int bad, mode;

	setvbuf(stdout, NULL, _IOLBF, 0);
	mode = argc == 2 && !strcmp(argv[1], "id") ? ID : argc == 2 && !strcmp(argv[1], "ram") ? RAM :
	       argc == 4 && !strcmp(argv[1], "fw") ? FW :
	       argc == 4 && !strcmp(argv[1], "ask") ? ASK :
	       argc == 4 && !strcmp(argv[1], "scan") ? SCAN :
	       argc == 4 && !strcmp(argv[1], "country") ? COUNTRY :
	       argc == 5 && !strcmp(argv[1], "join") ? JOIN : -1;
	if (mode < 0) {
		fprintf(stderr, "쓰는 법: wl id | wl ram | wl fw|ask|scan|country 펌웨어 설정 | wl join 펌웨어 설정 열쇠\n");
		return 2;
	}
	if (mode >= FW)
		chip_files(argv[2], argv[3]);
	if (mode == JOIN)
		key_file(argv[4], key);
	chatty = 1;
	if (chip_lock() || bus_init())
		return 1;
	/* 켠 채로 죽으면 통신 칩이 배터리를 계속 쓴다. 셸이 끊겨도 끝까지 가서 끈다 */
	signal(SIGHUP, SIG_IGN);
	signal(SIGINT, SIG_IGN);
	signal(SIGTERM, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	bad = talk(mode);
	if (mode >= ASK)
		printf("인터럽트 %d번(%s), 헛울림 %d번, 안 불렀는데 할 말이 있던 때 %d번\n", seen.irq, bus_fd() < 0 ? "쓰지 않음" : "씀", seen.idle, seen.missed);
	bus_off();
	return bad;
}
