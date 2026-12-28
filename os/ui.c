// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---- 글꼴: mkfont.py 가 만든 글자 그림 묶음 ---- */
struct glyph { uint32_t cp, off; int16_t ox, oy; uint16_t w, h; int32_t adv; };	/* adv 는 1/64 픽셀 */
struct face { uint32_t count, glyphs; };
static const uint8_t *font;
static const struct face *faces;

int ui_font_load(const char *path)
{
	struct stat st;
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0 || fstat(fd, &st) || st.st_size < 64)
		return -1;
	font = mmap(NULL, st.st_size, PROT_READ, MAP_SHARED, fd, 0);
	close(fd);
	if (font == MAP_FAILED || memcmp(font, "3GF1", 4)) {
		font = NULL;
		return -1;
	}
	faces = (const struct face *)(font + 8);
	return 0;
}

static const struct glyph *find(int face, uint32_t cp)
{
	const struct glyph *g = (const struct glyph *)(font + faces[face].glyphs);
	int lo = 0, hi = (int)faces[face].count - 1;

	while (lo <= hi) {
		int mid = (lo + hi) / 2;

		if (g[mid].cp == cp)
			return &g[mid];
		if (g[mid].cp < cp)
			lo = mid + 1;
		else
			hi = mid - 1;
	}
	return NULL;
}

static uint32_t utf8(const char **p)
{
	const unsigned char *s = (const unsigned char *)*p;
	uint32_t c = *s++;
	int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;

	if (n)
		c &= 0x3F >> n;
	while (n-- && (*s & 0xC0) == 0x80)
		c = c << 6 | (*s++ & 0x3F);
	*p = (const char *)s;
	return c;
}

/* ---- 그리기 ---- */
static inline uint32_t mix(uint32_t d, Color c, uint32_t a)	/* a 0~256 */
{
	uint32_t rb = d & 0xFF00FF, g = d & 0x00FF00;

	rb += (((c & 0xFF00FF) - rb) * a) >> 8;
	g += (((c & 0x00FF00) - g) * a) >> 8;
	return 0xFF000000 | (rb & 0xFF00FF) | (g & 0x00FF00);
}

static inline void dot(Surf *s, int x, int y, Color c, float cov)
{
	if (cov <= 0 || x < 0 || y < 0 || x >= s->w || y >= s->h)
		return;
	if (cov > 1)
		cov = 1;
	uint32_t *p = &s->px[y * s->w + x];
	*p = mix(*p, c, (uint32_t)(cov * (c >> 24) * (256.0f / 255.0f)));
}

void ui_fill(Surf *s, int x, int y, int w, int h, Color c)
{
	int x1 = x + w, y1 = y + h;

	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x1 > s->w) x1 = s->w;
	if (y1 > s->h) y1 = s->h;
	uint32_t a = (c >> 24) + ((c >> 24) >> 7);
	for (; y < y1; y++) {
		uint32_t *p = &s->px[y * s->w];

		if (a == 256)
			for (int i = x; i < x1; i++) p[i] = c;
		else
			for (int i = x; i < x1; i++) p[i] = mix(p[i], c, a);
	}
}

void ui_rrect(Surf *s, int x, int y, int w, int h, int r, Color c)
{
	if (r > w / 2) r = w / 2;
	if (r > h / 2) r = h / 2;
	ui_fill(s, x, y + r, w, h - 2 * r, c);
	ui_fill(s, x + r, y, w - 2 * r, r, c);
	ui_fill(s, x + r, y + h - r, w - 2 * r, r, c);
	for (int j = 0; j < r; j++)
		for (int i = 0; i < r; i++) {
			float dx = r - i - 0.5f, dy = r - j - 0.5f;
			float cov = r + 0.5f - sqrtf(dx * dx + dy * dy);

			if (cov <= 0)
				continue;
			dot(s, x + i, y + j, c, cov);
			dot(s, x + w - 1 - i, y + j, c, cov);
			dot(s, x + i, y + h - 1 - j, c, cov);
			dot(s, x + w - 1 - i, y + h - 1 - j, c, cov);
		}
}

void ui_line(Surf *s, float x0, float y0, float x1, float y1, float width, Color c)
{
	float hw = width / 2, dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
	int ax = floorf(fminf(x0, x1) - hw - 1), bx = ceilf(fmaxf(x0, x1) + hw + 1);
	int ay = floorf(fminf(y0, y1) - hw - 1), by = ceilf(fmaxf(y0, y1) + hw + 1);

	for (int y = ay; y <= by; y++)
		for (int x = ax; x <= bx; x++) {
			float px = x + 0.5f - x0, py = y + 0.5f - y0;
			float t = len2 > 0 ? (px * dx + py * dy) / len2 : 0;

			t = t < 0 ? 0 : t > 1 ? 1 : t;
			px -= t * dx;
			py -= t * dy;
			float d2 = px * px + py * py;
			if (d2 < (hw + 1) * (hw + 1))
				dot(s, x, y, c, hw + 0.5f - sqrtf(d2));
		}
}

void ui_arc(Surf *s, float cx, float cy, float r, float width, float from, float to, Color c)
{
	float hw = width / 2, out = r + hw + 1, in = r - hw - 1;
	int full = to - from >= 1;

	for (int y = floorf(cy - out); y <= ceilf(cy + out); y++)
		for (int x = floorf(cx - out); x <= ceilf(cx + out); x++) {
			float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d2 = dx * dx + dy * dy;

			if (d2 > out * out || (in > 0 && d2 < in * in))
				continue;
			if (!full) {
				float a = atan2f(dx, -dy) / (2 * (float)M_PI);

				if (a < 0) a += 1;
				if (a < from || a > to)
					continue;
			}
			dot(s, x, y, c, hw + 0.5f - fabsf(sqrtf(d2) - r));
		}
}

int ui_text_w(int face, const char *t)
{
	int x = 0;

	while (font && *t) {
		const struct glyph *g = find(face, utf8(&t));

		if (g)
			x += g->adv;
	}
	return (x + 32) >> 6;
}

int ui_text(Surf *s, int x, int base, int face, Color c, const char *t)
{
	int pen = x << 6;

	while (font && *t) {
		const struct glyph *g = find(face, utf8(&t));

		if (!g && !(g = find(face, 0x25A1)))	/* 글꼴에 없는 글자는 □ 로 보인다 */
			continue;
		const uint8_t *m = font + g->off;
		int gx = ((pen + 32) >> 6) + g->ox, gy = base + g->oy;
		uint32_t ca = (c >> 24) + 1;

		for (int j = 0; j < g->h; j++, m += g->w) {
			int y = gy + j;

			if (y < 0 || y >= s->h)
				continue;
			uint32_t *p = &s->px[y * s->w];
			for (int i = 0; i < g->w; i++) {
				int px = gx + i;

				if (m[i] && px >= 0 && px < s->w)
					p[px] = mix(p[px], c, (m[i] + (m[i] >> 7)) * ca >> 8);
			}
		}
		pen += g->adv;
	}
	return (pen + 32) >> 6;
}

void ui_text_c(Surf *s, int cx, int base, int face, Color c, const char *t)
{
	ui_text(s, cx - ui_text_w(face, t) / 2, base, face, c, t);
}

void ui_text_r(Surf *s, int right, int base, int face, Color c, const char *t)
{
	ui_text(s, right - ui_text_w(face, t), base, face, c, t);
}

/* 폭 w 안에 들어가는 만큼의 바이트 수. 띄어쓰기에서 끊고, 낱말 하나가 너무 길면 글자에서 끊는다 */
static int fit(int face, const char *t, int w)
{
	const char *p = t, *space = NULL;
	int x = 0;

	while (*p) {
		const char *q = p;
		uint32_t cp = utf8(&q);
		const struct glyph *g = find(face, cp);

		x += g ? g->adv : 0;
		if (x > w << 6)
			return cp != ' ' && space ? space - t : p > t ? p - t : q - t;
		if (cp == ' ')
			space = p;
		p = q;
	}
	return p - t;
}

int ui_para(Surf *s, int x, int base, int w, int face, Color c, const char *t, int max, int lh)
{
	char b[512];

	for (int i = 0; font && i < max && *t; i++, base += lh) {
		int n = fit(face, t, w);

		if (i == max - 1 && t[n]) {	/* 마지막 줄인데 남았으면 … 자리를 빼고 글자에서 끊는다 */
			const char *p = t;
			int room = (w - ui_text_w(face, "…")) << 6, used = 0;

			for (;;) {
				const char *q = p;
				const struct glyph *g = find(face, utf8(&q));

				used += g ? g->adv : 0;
				if (used > room || !*p)
					break;
				p = q;
			}
			n = p - t;
			while (n > 0 && t[n - 1] == ' ')
				n--;
			snprintf(b, sizeof(b), "%.*s…", n > 500 ? 500 : n, t);
			ui_text(s, x, base, face, c, b);
			return base;
		}
		snprintf(b, sizeof(b), "%.*s", n > 500 ? 500 : n, t);
		ui_text(s, x, base, face, c, b);
		t += n;
		while (*t == ' ')
			t++;
	}
	return base - lh;
}

void ui_image(Surf *s, int x, int y, const uint32_t *argb, int w, int h)
{
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++) {
			uint32_t c = argb[j * w + i], a = c >> 24;

			if (a && x + i >= 0 && x + i < s->w && y + j >= 0 && y + j < s->h) {
				uint32_t *p = &s->px[(y + j) * s->w + x + i];
				*p = mix(*p, c, a + (a >> 7));
			}
		}
}

void ui_wifi(Surf *s, int cx, int base, int u, int bars, Color c, Color dim)
{
	float y = base - u;

	ui_arc(s, cx, y, u / 2.0f, u, 0, 1, bars > 0 ? c : dim);
	for (int i = 1; i <= 2; i++) {
		Color k = bars > i ? c : dim;

		ui_arc(s, cx, y, u * 2 * i + u * 0.6f, u, 0, 0.125f, k);
		ui_arc(s, cx, y, u * 2 * i + u * 0.6f, u, 0.875f, 1, k);
	}
}

long long ui_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

int ui_read_file(const char *path, char *buf, int size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC), n;

	buf[0] = 0;
	if (fd < 0)
		return -1;
	n = read(fd, buf, size - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	return n;
}

/* ---- 앱 실행 틀 ---- */
static void post(struct msg *m)
{
	if (write(FD_MSG, m, sizeof(*m)) < 0 && errno == EPIPE)
		exit(0);	/* 화면 관리자가 없어졌다 */
}

void app_launch(const char *name)
{
	struct msg m = { .type = MSG_LAUNCH };

	snprintf(m.name, sizeof(m.name), "%s", name);
	post(&m);
}

void app_wifi(int on)
{
	struct msg m = { .type = MSG_WIFI, .y0 = on };

	post(&m);
}

void app_stay(int on)
{
	struct msg m = { .type = MSG_STAY, .y0 = on };

	post(&m);
}

void app_alert(int on)
{
	struct msg m = { .type = MSG_ALERT, .y0 = on };

	post(&m);
}

void app_wake(long long at)
{
	struct msg m = { .type = MSG_WAKE, .y0 = at };

	post(&m);
}

void app_sound(const char *name)
{
	struct msg m = { .type = MSG_SOUND };

	snprintf(m.name, sizeof(m.name), "%s", name);
	post(&m);
}

/* 손가락 하나의 움직임을 누르기와 쓸어넘기기로 바꾼다 */
static void finger(const App *a, const struct ev *e)
{
	static int x0, y0, far;
	int dx = e->x - x0, dy = e->y - y0;

	if (a->touch) {
		a->touch(e->code, e->x, e->y);
		return;
	}
	if (e->code == T_DOWN) {
		x0 = e->x;
		y0 = e->y;
		far = 0;
		return;
	}
	far |= abs(dx) > 14 || abs(dy) > 14;
	if (e->code != T_UP)
		return;
	if (!far && a->tap)
		a->tap(x0, y0);
	else if (abs(dx) > 50 && abs(dx) > 2 * abs(dy) && a->key)
		a->key(dx < 0 ? KEY_NEXT : KEY_PREV);
}

int app_run(const App *a)
{
	const size_t row = SCR_W * 4;
	uint32_t *shared = mmap(NULL, row * APP_H, PROT_READ | PROT_WRITE, MAP_SHARED, FD_SURF, 0);
	Surf back = { calloc(APP_H, row), SCR_W, APP_H };
	int focus = 0;
	long long next = ui_ms();

	if (shared == MAP_FAILED || !back.px || ui_font_load("/os/font.bin")) {
		fprintf(stderr, "화면 관리자가 띄운 앱이 아니거나 글꼴이 없다\n");
		return 1;
	}
	for (;;) {
		struct pollfd p = { .fd = FD_EV, .events = POLLIN };
		int gap = focus ? a->interval : a->bg_interval;
		int wait = gap ? (int)(next - ui_ms()) : -1;

		if (gap && wait < 0)
			wait = 0;
		if (poll(&p, 1, wait) > 0) {
			struct ev e;

			do {	/* 밀린 것을 다 받고 한 번만 그린다 */
				if (read(FD_EV, &e, sizeof(e)) != sizeof(e))
					return 0;	/* 화면 관리자가 끝냈다 */
				if (e.type == EV_FOCUS) {
					focus = e.code;
					if (focus)
						next = ui_ms();	/* 뒤에서 길게 쉬던 중일 수 있다 */
				}
				else if (e.type == EV_WAKE)
					next = ui_ms();
				else if (e.type == EV_KEY && a->key)
					a->key(e.code);
				else if (e.type == EV_TOUCH)
					finger(a, &e);
			} while (poll(&p, 1, 0) > 0);
		} else {
			if (a->tick)
				a->tick();
			gap = focus ? a->interval : a->bg_interval;	/* tick 이 바꿨을 수 있다 */
			next = ui_ms() + (gap ? gap : 1000);
		}
		if (!focus)
			continue;
		a->draw(&back);

		/* 바뀐 줄만 공유 그림판에 옮기고 그 범위만 알린다 */
		int y0 = -1, y1 = -1;
		for (int y = 0; y < APP_H; y++) {
			uint32_t *b = back.px + y * SCR_W, *f = shared + y * SCR_W;

			if (memcmp(b, f, row)) {
				memcpy(f, b, row);
				if (y0 < 0) y0 = y;
				y1 = y + 1;
			}
		}
		if (y0 >= 0) {
			struct msg m = { .type = MSG_DAMAGE, .y0 = y0, .y1 = y1 };
			post(&m);
		}
	}
}
