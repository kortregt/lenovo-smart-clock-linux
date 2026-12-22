/*
 * paint.h - small float-RGB painter for pre-rendered full-screen art (skies, tubes, rings).
 * Everything here runs ONCE per scene / minute change, never per frame.
 * paint_flush() dithers, which LVGL's own gradients do not: no banding on dark skies.
 */
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define PW 800
#define PH 480
typedef struct {
	float r, g, b;
} rgb_t;
static float PB[PH][PW][3];

static inline float clampf(float v, float a, float b)
{
	return v < a ? a : v > b ? b : v;
}
static inline float mixf(float a, float b, float t)
{
	return a + (b - a) * t;
}
static inline float smooth(float a, float b, float x)
{
	x = clampf((x - a) / (b - a), 0, 1);
	return x * x * (3 - 2 * x);
}
static inline rgb_t hx(uint32_t h)
{
	return (rgb_t){(h >> 16) & 255, (h >> 8) & 255, h & 255};
}
static inline rgb_t mixc(rgb_t a, rgb_t b, float t)
{
	return (rgb_t){mixf(a.r, b.r, t), mixf(a.g, b.g, t), mixf(a.b, b.b, t)};
}
static inline rgb_t mulc(rgb_t a, float k)
{
	return (rgb_t){a.r * k, a.g * k, a.b * k};
}
static inline void p_over(int x, int y, rgb_t c, float a)
{
	if (x < 0 || y < 0 || x >= PW || y >= PH || a <= 0)
		return;
	if (a > 1)
		a = 1;
	float *p = PB[y][x];
	p[0] += (c.r - p[0]) * a;
	p[1] += (c.g - p[1]) * a;
	p[2] += (c.b - p[2]) * a;
}
/* "screen" blend: light adds up but never clips hard */
static inline void p_glow(int x, int y, rgb_t c, float a)
{
	if (x < 0 || y < 0 || x >= PW || y >= PH || a <= 0)
		return;
	float *p = PB[y][x];
	p[0] = 255 - (255 - p[0]) * (1 - clampf(a * c.r / 255, 0, 1));
	p[1] = 255 - (255 - p[1]) * (1 - clampf(a * c.g / 255, 0, 1));
	p[2] = 255 - (255 - p[2]) * (1 - clampf(a * c.b / 255, 0, 1));
}
static inline void p_mul(int x, int y, float k)
{
	if (x >= 0 && y >= 0 && x < PW && y < PH) {
		PB[y][x][0] *= k;
		PB[y][x][1] *= k;
		PB[y][x][2] *= k;
	}
}
static inline void p_fill(rgb_t c)
{
	for (int y = 0; y < PH; y++)
		for (int x = 0; x < PW; x++) {
			PB[y][x][0] = c.r;
			PB[y][x][1] = c.g;
			PB[y][x][2] = c.b;
		}
}

struct stop {
	float t;
	uint32_t c;
};
static inline rgb_t grad(const struct stop *s, int n, float t)
{
	if (t <= s[0].t)
		return hx(s[0].c);
	for (int i = 1; i < n; i++)
		if (t <= s[i].t)
			return mixc(hx(s[i - 1].c), hx(s[i].c),
				    smooth(0, 1, (t - s[i - 1].t) / (s[i].t - s[i - 1].t)) * .5f +
					(t - s[i - 1].t) / (s[i].t - s[i - 1].t) * .5f);
	return hx(s[n - 1].c);
}
static inline uint32_t h32(uint32_t x)
{
	x ^= x >> 16;
	x *= 0x7feb352d;
	x ^= x >> 15;
	x *= 0x846ca68b;
	x ^= x >> 16;
	return x;
}
static inline float h2(int x, int y)
{
	return h32((uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u) / 4294967296.f;
}
static float vnoise(float x, float y)
{
	int xi = floorf(x), yi = floorf(y);
	float fx = x - xi, fy = y - yi;
	fx = fx * fx * (3 - 2 * fx);
	fy = fy * fy * (3 - 2 * fy);
	return mixf(mixf(h2(xi, yi), h2(xi + 1, yi), fx), mixf(h2(xi, yi + 1), h2(xi + 1, yi + 1), fx), fy);
}
static inline float fbm(float x, float y, int o)
{
	float s = 0, a = .5f, n = 0;
	for (; o--; a *= .5f, x = x * 2.03f + 17, y = y * 2.03f + 9) {
		s += a * vnoise(x, y);
		n += a;
	}
	return s / n;
}
static inline float sd_rr(float x, float y, float cx, float cy, float hw, float hh, float r)
{
	float qx = fabsf(x - cx) - hw + r, qy = fabsf(y - cy) - hh + r;
	return fminf(fmaxf(qx, qy), 0) + hypotf(fmaxf(qx, 0), fmaxf(qy, 0)) - r;
}
/* soft filled disc with glow */
static inline void p_disc(float cx, float cy, float r, rgb_t c, float a)
{
	for (int y = cy - r - 2; y <= cy + r + 2; y++)
		for (int x = cx - r - 2; x <= cx + r + 2; x++)
			p_over(x, y, c, a * clampf(r - hypotf(x - cx, y - cy) + .5f, 0, 1));
}
static inline void p_halo(float cx, float cy, float s, rgb_t c, float a)
{
	int R = s * 4.5f;
	for (int y = cy - R; y <= cy + R; y++)
		for (int x = cx - R; x <= cx + R; x++)
			p_glow(x, y, c, a * (expf(-hypotf(x - cx, y - cy) / s) - .011f));
}
static inline void paint_flush(uint32_t *out)
{
	for (int y = 0; y < PH; y++)
		for (int x = 0; x < PW; x++) {
			float d = fmodf(52.9829189f * fmodf(.06711056f * x + .00583715f * y, 1),
					1); /* interleaved gradient noise */
			int c[3];
			for (int k = 0; k < 3; k++)
				c[k] = clampf(PB[y][x][k] + d, 0, 255);
			out[y * PW + x] = 0xff000000u | c[0] << 16 | c[1] << 8 | c[2];
		}
}
/* moon with a real phase. phase 0=new .5=full */
static inline void p_moon(float cx, float cy, float r, float phase, float dim)
{
	p_halo(cx, cy, r * 1.5f, hx(0x9fb8e8), .30f * dim);
	float k = cosf(phase * 2 * M_PI);
	for (int y = cy - r - 1; y <= cy + r + 1; y++)
		for (int x = cx - r - 1; x <= cx + r + 1; x++) {
			float dx = (x - cx) / r, dy = (y - cy) / r, d = hypotf(dx, dy);
			if (d > 1.06f)
				continue;
			float half = sqrtf(fmaxf(0, 1 - dy * dy)), term = k * half,
			      lit = phase < .5f ? smooth(-.06f, .06f, dx - term)
						: smooth(-.06f, .06f, -dx - term);
			float mar = fbm(dx * 2.1f + 5, dy * 2.1f + 8, 3),
			      br = (.87f + .13f * smooth(.36f, .66f, mar)) * (1 - .22f * d * d);
			p_over(x, y, mixc(hx(0x1a2234), mulc(hx(0xf6f1e4), br), lit),
			       clampf((1 - d) * r + .5f, 0, 1) * (lit > .5f ? 1 : .55f + .45f * lit) * dim);
		}
}
