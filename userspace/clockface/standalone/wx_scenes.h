/* wx_scenes.h - pre-rendered skies for the weather engine (paint once, on condition / day-night change) */
#pragma once
#include "paint.h"
static void sc_snow(uint32_t *o)
{
	static const struct stop s[] = {{0, 0x070e1c}, {.5f, 0x122038}, {.82f, 0x22395a}, {1, 0x35507a}};
	for (int y = 0; y < PH; y++)
		for (int x = 0; x < PW; x++) {
			rgb_t c = grad(s, 4, y / 410.f);
			PB[y][x][0] = c.r;
			PB[y][x][1] = c.g;
			PB[y][x][2] = c.b;
		}
	for (int y = 0; y < 400; y++)
		for (int x = 0; x < PW; x++)
			p_glow(x, y, hx(0x5f7ba8),
			       .22f * smooth(.45f, .8f, fbm(x * .004f, y * .011f + 4, 5)));
	for (int l = 0; l < 3; l++) {
		rgb_t c = hx((uint32_t[]){0x233a5b, 0x162842, 0x0c182b}[l]);
		float gy = (float[]){366, 380, 398}[l]; /* three depths of pines */
		for (int i = 0; i < 46; i++) {
			float cx = h2(i, l + 40) * 860 - 30,
			      hh = ((float[]){44, 70, 104}[l]) * (.6f + .6f * h2(i, l + 50)), w = hh * .27f;
			if (l == 2 && cx > 150 && cx < 650)
				continue;
			for (int y = gy - hh; y < gy + 16; y++) {
				float v = (y - gy + hh) / hh, st = fmodf(v * 5.2f, 1),
				      ww = w * clampf(v, 0, 1) * (.62f + .38f * st);
				for (int x = cx - w - 1; x <= cx + w + 1; x++) {
					float e = clampf(ww - fabsf(x - cx) + .5f, 0, 1);
					p_over(x, y, c, e);
					if (l && st < .20f)
						p_over(x, y, hx(0x8fa8cc), e * .22f * (l == 1 ? .7f : 1));
				}
			}
		}
	}
	for (int x = 0; x < PW; x++) {
		float g1 = 374 + 12 * sinf(x * .008f + 1), g2 = 398 + 14 * sinf(x * .0065f + 3.6f);
		for (int y = 350; y < PH; y++) {
			p_over(x, y, mixc(hx(0x4a648c), hx(0x2a4062), smooth(g1, g1 + 40, y)),
			       clampf(y - g1, 0, 1));
			p_over(x, y, mixc(hx(0x38517a), hx(0x101d33), smooth(g2, PH, y)),
			       clampf((y - g2) * .7f, 0, 1));
		}
	}
	paint_flush(o);
}
static void bolt(float x, float y, float dir, float len, float w, int depth, int seed)
{
	int n = len / 13;
	for (int i = 0; i < n; i++) {
		float a = M_PI / 2 + dir + (h2(seed, i) - .5f) * 1.5f + (depth == 2 ? (x - 184) * .055f : 0),
		      nx = x + cosf(a) * 14, ny = y + sinf(a) * 14;
		for (int k = 0; k <= 14; k++) {
			float t = k / 14.f, X = mixf(x, nx, t), Y = mixf(y, ny, t);
			p_disc(X, Y, w, hx(0xf4f1ff), .9f);
		}
		if (depth && h2(seed, i + 90) > .74f)
			bolt(nx, ny, (h2(seed, i + 70) > .5f ? .75f : -.75f), len * .34f, w * .5f, depth - 1,
			     seed + i + 7);
		x = nx;
		y = ny;
		w *= .985f;
	}
}
static void sc_rain(uint32_t *o, int flash)
{
	static const struct stop s[] = {{0, 0x0a0f18}, {.45f, 0x18222f}, {.8f, 0x2b3a4b}, {1, 0x3b4d60}};
	const float bx = 184, by = 70; /* production: pick the widest digit-free column from occ[] */
	for (int y = 0; y < PH; y++)
		for (int x = 0; x < PW; x++) {
			rgb_t c = grad(s, 4, y / 400.f);
			PB[y][x][0] = c.r;
			PB[y][x][1] = c.g;
			PB[y][x][2] = c.b;
		}
	if (flash) {
		for (int y = 0; y < 420; y++)
			for (int x = 0; x < 420; x++)
				p_glow(x, y, hx(0xa99cff),
				       .55f * expf(-hypotf((x - bx) * .7f, y - by) / 120) *
					   (1 - smooth(320, 420, x)));
		bolt(bx, by, 0, 350, 2.9f, 2, 23);
	}
	for (int y = 0; y < 300; y++)
		for (int x = 0; x < PW; x++) {
			float n = fbm(x * .0044f + 1, y * .0105f, 4),
			      n2 = fbm(x * .0044f + 1.05f, y * .0105f + .16f, 4),
			      m = smooth(.30f, .66f, n + .14f - y / 900.f) * (1 - smooth(130, 280, y));
			rgb_t c = mixc(hx(0x0c121b), hx(0x303d4d), smooth(-.10f, .12f, n - n2));
			if (flash)
				c = mixc(c, hx(0xb9aefc),
					 .72f * expf(-hypotf((x - bx) * .75f, (y - 78) * 1.2f) / 90) *
					     (1 - smooth(320, 420, x)) * smooth(.2f, .6f, n));
			p_over(x, y, c, m * .92f);
		}
	for (int l = 0; l < 2; l++)
		for (int x = 0; x < PW; x++) {
			float t =
			    (l ? 404 : 380) - (l ? 40 : 56) * fbm(x * (l ? .012f : .007f) + l * 9, 3, 4);
			for (int y = t; y < PH; y++)
				p_over(x, y,
				       mixc(hx(l ? 0x0b1119 : 0x1b2733), hx(0x070b11), smooth(t, PH, y)),
				       clampf(y - t, 0, 1));
		}
	paint_flush(o);
}
static void sc_stars(uint32_t *o)
{
	static const struct stop s[] = {{0, 0x010308}, {.45f, 0x040a1a}, {.82f, 0x0a1a33}, {1, 0x16304a}};
	for (int y = 0; y < PH; y++)
		for (int x = 0; x < PW; x++) {
			rgb_t c = grad(s, 4, y / 430.f);
			PB[y][x][0] = c.r;
			PB[y][x][1] = c.g;
			PB[y][x][2] = c.b;
			float a = -.62f, u = (x - 520) * cosf(a) - (y - 170) * sinf(a),
			      v = (x - 520) * sinf(a) + (y - 170) * cosf(a),
			      n = fbm(u * .009f + 3, v * .013f + 8, 6), band = expf(-powf(v / 74, 2)),
			      dust = smooth(.42f, .62f, fbm(u * .007f + 30, v * .026f + 4, 5)) *
				     expf(-powf((v + 6) / 34, 2));
			p_glow(x, y, mixc(hx(0x5a6fb8), hx(0xc79bb8), expf(-powf(v / 34, 2))),
			       band * (.10f + .42f * smooth(.35f, .78f, n)) * (1 - .8f * dust));
			if (h2(x * 3 + 1, y * 7) > .9965f - .010f * band)
				p_glow(x, y, hx(0xd6e2ff), .16f + .4f * h2(x, y + 9));
		}
	for (int i = 0; i < 150; i++) {
		float m = powf(h2(i, 3), 6);
		p_halo(h2(i, 11) * PW, powf(h2(i, 12), 1.15f) * 400, .5f + 1.0f * m,
		       hx(h2(i, 14) > .8f   ? 0xffd9b0
			  : h2(i, 15) > .6f ? 0xb8d0ff
					    : 0xffffff),
		       .4f + .9f * m);
	}
	for (int l = 0; l < 2; l++)
		for (int x = 0; x < PW; x++) {
			float t =
			    (l ? 452 : 430) - (l ? 34 : 56) * fbm(x * (l ? .014f : .008f) + l * 9 + 3, 3, 5);
			for (int y = t; y < PH; y++)
				p_over(x, y, hx(l ? 0x02040a : 0x071022), clampf(y - t, 0, 1));
		}
	paint_flush(o);
}
static void sc_sun(uint32_t *o)
{
	static const struct stop s[] = {{0, 0xc95a22}, {.3f, 0xb84a28}, {.62f, 0x8f3632}, {1, 0x5e2436}};
	const float cx = 352, cy = -64; /* just off the top edge: light, never a disc behind digits */
	for (int y = 0; y < PH; y++)
		for (int x = 0; x < PW; x++) {
			float d = hypotf(x - cx, y - cy);
			rgb_t c = grad(s, 4, clampf(d / 760, 0, 1));
			PB[y][x][0] = c.r;
			PB[y][x][1] = c.g;
			PB[y][x][2] = c.b;
			p_glow(x, y, hx(0xffb84a), .62f * expf(-d / 125));
			p_glow(x, y, hx(0xffe6a0), .95f * expf(-d / 58));
			float a = atan2f(y - cy, x - cx), ray = smooth(.42f, .82f, vnoise(a * 7.5f + 40, 1));
			p_glow(x, y, hx(0xffcf7a), ray * .17f * expf(-d / 420) * smooth(50, 170, d));
		}
	for (int l = 0; l < 3; l++)
		for (int x = 0; x < PW; x++) {
			float t = (float[]){404, 430, 456}[l] -
				  (float[]){70, 58, 44}[l] *
				      fbm(x * (float[]){.0045f, .006f, .009f}[l] + l * 13 + 1, 2, 4);
			for (int y = t; y < PH; y++)
				p_over(x, y,
				       mixc(hx((uint32_t[]){0xa8483a, 0x7c3338, 0x4c2030}[l]), hx(0x3a1828),
					    smooth(t, t + 90, y)),
				       clampf(y - t, 0, 1));
		}
	paint_flush(o);
}
