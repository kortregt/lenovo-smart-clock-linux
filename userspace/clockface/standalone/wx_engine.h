/*
 * wx_engine.h - weather particles behind ANY clock face, without LVGL invalidations.
 *
 * Why not LVGL objects: LV_INV_BUF_SIZE is 32. A 33rd dirty area in one frame makes lv_inv_area()
 * drop the list and redraw the whole 800x480 screen, so ~16 moving objects already means full-screen
 * software rendering on every frame.
 *
 * How it works:
 *   bg[]   pre-rendered, dithered sky. LVGL shows it as an lv_image under the face.
 *   comp[] what LVGL last flushed: sky + face, no particles.
 *   occ[]  1 where comp != bg, i.e. where the face is. Computed in flush_cb, so particles
 *          pass BEHIND every face with no per-face code.
 *   work[] comp + particles. Only small old/new sprite boxes are touched and pushed to the panel.
 * RAM: 3 x 1.5 MB + 0.4 MB.
 */
#pragma once
#include "paint.h"
enum wx_scene { WX_NONE, WX_SNOW, WX_RAIN, WX_STARS, WX_SUN };
#define WX_MAX 128
#define WX_SPR 14
struct wx_spr {
	int w, h;
	uint8_t *a;
};
struct wx_p {
	float x, y, vx, vy, ph, life;
	uint8_t spr, base, a, on, kind;
	int16_t bx, by, bw, bh;
};
static uint32_t wx_bg[PW * PH], wx_comp[PW * PH], wx_work[PW * PH];
static uint8_t wx_occ[PW * PH];
static int16_t wx_ledge[PW]; /* top edge of the digits per column, -1 = none */
static struct wx_spr wx_spr[WX_SPR];
static struct wx_p wx_p[WX_MAX];
static int wx_n;
static enum wx_scene wx_scene;
static uint32_t wx_rs = 1;
static float wx_t, wx_dim = 1;
static rgb_t wx_col;
static struct {
	uint64_t restored, blended, pushed, frames;
	int rects;
} wx_stat;
typedef void (*wx_push_t)(int x1, int y1, int x2, int y2); /* copy work[] -> /dev/fb0, rotated */

static float wx_rnd(void)
{
	wx_rs = wx_rs * 1664525u + 1013904223u;
	return (wx_rs >> 8) / 16777216.f;
}
static void wx_mkdot(int i, float r, float soft)
{
	int w = ceilf(r * 2 + soft * 2) + 1;
	struct wx_spr *s = &wx_spr[i];
	free(s->a);
	s->w = s->h = w;
	s->a = malloc(w * w);
	for (int y = 0; y < w; y++)
		for (int x = 0; x < w; x++) {
			float d = hypotf(x - (w - 1) / 2.f, y - (w - 1) / 2.f);
			s->a[y * w + x] = 255 * (1 - smooth(r - soft, r + soft, d));
		}
}
static void wx_mkstreak(int i, int len, float thick, float slant)
{
	struct wx_spr *s = &wx_spr[i];
	int w = ceilf(thick + fabsf(slant) * len) + 2;
	free(s->a);
	s->w = w;
	s->h = len;
	s->a = malloc(w * len);
	for (int y = 0; y < len; y++)
		for (int x = 0; x < w; x++) {
			float cx = 1 + thick / 2 + slant * (len - y), d = fabsf(x - cx);
			s->a[y * w + x] =
			    255 * clampf(thick / 2 + .5f - d, 0, 1) * powf((y + 1.f) / len, 1.4f);
		}
}
static void wx_mksplash(int i, int k) /* crown of 5 droplets, 3 growth steps */
{
	struct wx_spr *s = &wx_spr[i];
	int w = 26, h = 16;
	free(s->a);
	s->w = w;
	s->h = h;
	s->a = calloc(w, h);
	for (int d = 0; d < 5; d++) {
		float an = (-155 + d * 32.5f) * M_PI / 180, r = 4 + k * 4.2f, cx = 13 + cosf(an) * r,
		      cy = 15 + sinf(an) * r * (1.f - k * .12f), rr = 1.9f - k * .35f;
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				float v = clampf(rr + .5f - hypotf(x - cx, y - cy), 0, 1) * (1 - k * .25f);
				if (v * 255 > s->a[y * w + x])
					s->a[y * w + x] = v * 255;
			}
	}
}
static void wx_reset(struct wx_p *p, int first)
{
	int k = p->kind;
	p->on = 1;
	p->life = 0;
	p->ph = wx_rnd() * 6.28f;
	if (wx_scene == WX_SNOW) {
		p->x = wx_rnd() * (PW + 60) - 30;
		p->y = first ? wx_rnd() * PH : -30;
		p->vy = (float[]){24, 44, 78}[k] * (.8f + .4f * wx_rnd());
		p->vx = (float[]){5, 9, 16}[k];
		p->spr = k == 0 ? (wx_rnd() > .5f) : k == 1 ? 2 + (wx_rnd() > .5f) : 4;
		p->base = (int[]){120, 215, 74}[k];
	} else if (wx_scene == WX_RAIN) {
		p->x = wx_rnd() * (PW + 120) - 20;
		p->y = first ? wx_rnd() * PH : -60 - wx_rnd() * 90;
		p->vy = k ? 980 : 640;
		p->vx = -p->vy * .14f;
		p->spr = k;
		p->base = k ? 120 : 62;
	} else if (wx_scene == WX_STARS) {
		p->x = 10 + wx_rnd() * 780;
		p->y = 8 + powf(wx_rnd(), 1.25f) * 330;
		p->vx = p->vy = 0;
		p->spr = wx_rnd() > .68f;
		p->base = 225;
	} else {
		p->x = wx_rnd() * PW;
		p->y = first ? wx_rnd() * PH : PH + 40;
		p->vy = -(5 + wx_rnd() * 11);
		p->vx = 3 + wx_rnd() * 5;
		p->spr = k;
		p->base = (int[]){150, 70, 34}[k];
	}
}
static void wx_init(enum wx_scene s, float dim)
{
	static const int cnt[5][3] = {{0}, {46, 26, 7}, {60, 26, 0}, {26, 0, 0}, {16, 8, 5}};
	wx_scene = s;
	wx_n = 0;
	wx_t = 0;
	wx_dim = dim;
	wx_rs = 77 + s;
	memset(wx_p, 0, sizeof wx_p);
	memset(&wx_stat, 0, sizeof wx_stat);
	if (s == WX_SNOW) {
		wx_mkdot(0, 1.3f, .7f);
		wx_mkdot(1, 1.9f, .8f);
		wx_mkdot(2, 3.0f, 1.1f);
		wx_mkdot(3, 4.0f, 1.4f);
		wx_mkdot(4, 11, 7);
		wx_col = hx(0xeef5ff);
	}
	if (s == WX_RAIN) {
		wx_mkstreak(0, 24, 1.5f, .14f);
		wx_mkstreak(1, 50, 2.3f, .14f);
		for (int i = 0; i < 3; i++)
			wx_mksplash(5 + i, i);
		wx_col = hx(0xb9d4f2);
	}
	if (s == WX_STARS) {
		wx_mkdot(0, 1.5f, 1.0f);
		wx_mkdot(1, 2.3f, 1.6f);
		wx_mkstreak(2, 1, 1, 0);
		wx_col = hx(0xffffff);
	}
	if (s == WX_SUN) {
		wx_mkdot(0, 2.4f, 1.6f);
		wx_mkdot(1, 11, 4);
		wx_mkdot(2, 26, 9);
		wx_col = hx(0xffe9b8);
	}
	for (int k = 0; k < 3; k++)
		for (int i = 0; i < cnt[s][k]; i++) {
			wx_p[wx_n].kind = k;
			wx_reset(&wx_p[wx_n++], 1);
		}
	if (s == WX_RAIN)
		for (int i = 0; i < 16; i++) {
			wx_p[wx_n].kind = 9;
			wx_p[wx_n++].on = 0;
		} /* splash pool */
}
/* call from flush_cb with the area LVGL just rendered (comp[] already updated) */
static void wx_on_flush(int x1, int y1, int x2, int y2, const lv_area_t *digits)
{
	for (int y = y1; y <= y2; y++)
		for (int x = x1; x <= x2; x++) {
			int i = y * PW + x;
			wx_occ[i] = wx_scene && ((wx_comp[i] ^ wx_bg[i]) & 0xffffff) ? 255 : 0;
			wx_work[i] = wx_comp[i];
		}
	for (int x = 0; x < PW; x++) {
		wx_ledge[x] = -1;
		if (digits && x >= digits->x1 && x <= digits->x2)
			for (int y = digits->y1; y <= digits->y2; y++)
				if (wx_occ[y * PW + x]) {
					wx_ledge[x] = y;
					break;
				}
	}
}
static void wx_splash(float x, float y)
{
	for (int i = 0; i < wx_n; i++)
		if (wx_p[i].kind == 9 && !wx_p[i].on) {
			wx_p[i].on = 1;
			wx_p[i].life = 0;
			wx_p[i].x = x - 13;
			wx_p[i].y = y - 15;
			wx_p[i].base = 210;
			return;
		}
}
static void wx_blend(struct wx_p *p)
{
	const struct wx_spr *s = &wx_spr[p->spr];
	int X = lroundf(p->x), Y = lroundf(p->y), al = p->a * wx_dim;
	int x1 = X < 0 ? 0 : X, y1 = Y < 0 ? 0 : Y, x2 = X + s->w > PW ? PW : X + s->w,
	    y2 = Y + s->h > PH ? PH : Y + s->h;
	p->bx = x1;
	p->by = y1;
	p->bw = x2 - x1;
	p->bh = y2 - y1;
	if (p->bw <= 0 || p->bh <= 0) {
		p->bw = p->bh = 0;
		return;
	}
	int cr = wx_col.r, cg = wx_col.g, cb = wx_col.b;
	wx_stat.blended += p->bw * p->bh;
	for (int y = y1; y < y2; y++) {
		const uint8_t *m = s->a + (y - Y) * s->w;
		uint32_t *d = wx_work + y * PW;
		const uint8_t *o = wx_occ + y * PW;
		for (int x = x1; x < x2; x++) {
			if (o[x] || !m[x - X])
				continue;
			int a = (m[x - X] * al) >> 8;
			uint32_t v = d[x];
			int r = v >> 16 & 255, g = v >> 8 & 255, b = v & 255;
			r += ((cr - r) * a) >> 8;
			g += ((cg - g) * a) >> 8;
			b += ((cb - b) * a) >> 8;
			d[x] = 0xff000000u | r << 16 | g << 8 | b;
		}
	}
}
/* one animation frame: restore old boxes, move, blend, push old|new boxes */
static void wx_step(float dt, wx_push_t push)
{
	int16_t ob[WX_MAX][4];
	wx_t += dt;
	wx_stat.frames++;
	wx_stat.rects = 0;
	for (int i = 0; i < wx_n; i++) {
		struct wx_p *p = &wx_p[i];
		ob[i][0] = p->bx;
		ob[i][1] = p->by;
		ob[i][2] = p->bw;
		ob[i][3] = p->bh;
		for (int y = p->by; y < p->by + p->bh; y++)
			memcpy(&wx_work[y * PW + p->bx], &wx_comp[y * PW + p->bx], p->bw * 4);
		wx_stat.restored += p->bw * p->bh;
		p->bw = p->bh = 0;
	}
	for (int i = 0; i < wx_n; i++) {
		struct wx_p *p = &wx_p[i];
		if (!p->on)
			continue;
		float py = p->y;
		p->life += dt;
		if (p->kind == 9) {
			int f = p->life / .075f;
			if (f > 2) {
				p->on = 0;
				continue;
			}
			p->spr = 5 + f;
			p->a = p->base;
		} else {
			p->x += p->vx * dt;
			p->y += p->vy * dt;
			p->a = p->base;
			if (wx_scene == WX_SNOW)
				p->x += sinf(wx_t * .9f + p->ph) * (6 + 6 * p->kind) * dt;
			if (wx_scene == WX_STARS) {
				float s = .55f + .45f * sinf(wx_t * (1.1f + p->ph * .28f) + p->ph);
				p->a = p->base * s;
			}
			if (wx_scene == WX_SUN)
				p->a = p->base * (.6f + .4f * sinf(wx_t * .5f + p->ph));
			if (wx_scene == WX_RAIN && p->kind == 1) {
				int cx = p->x + 4, len = 50;
				if (cx >= 0 && cx < PW && wx_ledge[cx] > 0 && py + len < wx_ledge[cx] &&
				    p->y + len >= wx_ledge[cx]) {
					wx_splash(cx, wx_ledge[cx]);
					wx_reset(p, 0);
				}
			}
			if (p->y > PH + 40 || (p->y < -50 && p->vy < 0) || p->x < -60 || p->x > PW + 60)
				wx_reset(p, 0);
		}
		wx_blend(p);
	}
	for (int i = 0; i < wx_n; i++) {
		struct wx_p *p = &wx_p[i];
		int a = ob[i][2] > 0, b = p->bw > 0;
		if (!a && !b)
			continue;
		if (wx_scene == WX_STARS && a && b && ob[i][0] == p->bx)
			a = 0;
		int ux1 = a && b ? LV_MIN(ob[i][0], p->bx)
			  : a	 ? ob[i][0]
				 : p->bx,
		    uy1 = a && b ? LV_MIN(ob[i][1], p->by)
			  : a	 ? ob[i][1]
				 : p->by,
		    ux2 = LV_MAX(a ? ob[i][0] + ob[i][2] : 0, b ? p->bx + p->bw : 0),
		    uy2 = LV_MAX(a ? ob[i][1] + ob[i][3] : 0, b ? p->by + p->bh : 0);
		int un = (ux2 - ux1) * (uy2 - uy1),
		    se = (a ? ob[i][2] * ob[i][3] : 0) + (b ? p->bw * p->bh : 0);
		if (un <= se + 64) {
			push(ux1, uy1, ux2 - 1, uy2 - 1);
			wx_stat.pushed += un;
			wx_stat.rects++;
		} else {
			push(ob[i][0], ob[i][1], ob[i][0] + ob[i][2] - 1, ob[i][1] + ob[i][3] - 1);
			push(p->bx, p->by, p->bx + p->bw - 1, p->by + p->bh - 1);
			wx_stat.pushed += se;
			wx_stat.rects += 2;
		}
	}
}
