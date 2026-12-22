#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define LV_MAX(a, b) ((a) > (b) ? (a) : (b))
#define LV_MIN(a, b) ((a) < (b) ? (a) : (b))
#include "paint.h"
struct path {
	int n;
	float p[160][2];
};
static struct path NX[10];
static void nl(struct path *q, float x, float y)
{
	q->p[q->n][0] = x;
	q->p[q->n++][1] = y;
}
static void na(struct path *q, float cx, float cy, float rx, float ry, float a0, float a1)
{
	int n = fabsf(a1 - a0) / 7 + 1;
	for (int i = 0; i <= n; i++) {
		float a = (a0 + (a1 - a0) * i / n) * M_PI / 180;
		nl(q, cx + cosf(a) * rx, cy + sinf(a) * ry);
	}
}
static void nx_init(void)
{
	struct path *q;
	memset(NX, 0, sizeof NX);
	q = &NX[0];
	na(q, 0, .28f, .27f, .28f, 180, 360);
	na(q, 0, .72f, .27f, .28f, 0, 180);
	nl(q, -.27f, .28f);
	q = &NX[1];
	nl(q, 0, 0);
	nl(q, 0, 1);
	q = &NX[2];
	na(q, 0, .27f, .26f, .27f, 195, 380);
	nl(q, -.27f, 1);
	nl(q, .27f, 1);
	q = &NX[3];
	nl(q, -.25f, 0);
	nl(q, .24f, 0);
	nl(q, -.02f, .40f);
	na(q, -.01f, .70f, .27f, .30f, -90, 152);
	q = &NX[4];
	nl(q, .13f, 1);
	nl(q, .13f, 0);
	nl(q, -.28f, .70f);
	nl(q, .28f, .70f);
	q = &NX[5];
	nl(q, .23f, 0);
	nl(q, -.19f, 0);
	nl(q, -.24f, .45f);
	na(q, -.01f, .68f, .27f, .32f, -140, 145);
	q = &NX[6];
	nl(q, .14f, 0);
	na(q, .06f, .70f, .33f, .42f, 232, 180);
	na(q, 0, .70f, .27f, .30f, 180, -180);
	q = &NX[7];
	nl(q, -.27f, 0);
	nl(q, .27f, 0);
	nl(q, -.07f, 1);
	q = &NX[8];
	na(q, 0, .24f, .215f, .24f, 90, -270);
	na(q, 0, .74f, .27f, .26f, -90, 270);
	q = &NX[9];
	nl(q, -.14f, 1);
	na(q, -.06f, .30f, .33f, .42f, 52, 0);
	na(q, 0, .30f, .27f, .30f, 0, -360);
}
static float nx_dist(int d, float x, float y, float cx, float top, float S)
{
	struct path *q = &NX[d];
	float b = 1e9f;
	for (int i = 0; i + 1 < q->n; i++) {
		float ax = cx + q->p[i][0] * S, ay = top + q->p[i][1] * S;
		float bx = cx + q->p[i + 1][0] * S, by = top + q->p[i + 1][1] * S;
		float vx = bx - ax, vy = by - ay, l = vx * vx + vy * vy;
		float t = l > 0 ? clampf(((x - ax) * vx + (y - ay) * vy) / l, 0, 1) : 0;
		float e = hypotf(x - ax - vx * t, y - ay - vy * t);
		if (e < b)
			b = e;
	}
	return b;
}
int main(int argc, char **argv)
{
	if (argc != 2)
		return 2;
	const char *outdir = argv[1];
	static uint32_t out[PW * PH];
	const float cx = 112, top = 26, hw = 78, base = 372, S = 244, dt = 92;
	nx_init();
	for (int dg = 0; dg < 10; dg++) {
		for (int y = 0; y < PH; y++)
			for (int x = 0; x < PW; x++) {
				rgb_t c = y < base + 18
					      ? mixc(hx(0x050302), hx(0x0d0704), y / 390.f)
					      : mixc(hx(0x1a0e07), hx(0x060302), smooth(base + 18, PH, y));
				PB[y][x][0] = c.r;
				PB[y][x][1] = c.g;
				PB[y][x][2] = c.b;
			}
		p_halo(cx, 215, 74, hx(0xff5a12), .20f);
		for (int y = 4; y < PH; y++)
			for (int x = (int)cx - 88; x < (int)cx + 88; x++) {
				float X = x + .5f, Y = y + .5f;
				float sd =
				    sd_rr(X, Y, cx, (top + base + 90) / 2, hw, (base + 90 - top) / 2, 74);
				float in = clampf(.5f - sd, 0, 1) * (Y < base), u = (X - cx) / hw;
				if (in > 0) {
					p_over(x, y, hx(0x170b05), in * .55f);
					float mx = fmodf(X * .1155f + 1000, 1), my = Y / 15.f,
					      od = fmodf(floorf(my), 2) * .5f;
					mx = fmodf(mx + od, 1);
					my = my - floorf(my);
					float hexd = fminf(fabsf(mx - .5f) * 2, 1),
					      me = smooth(.86f, 1, fmaxf(hexd, fabsf(my - .5f) * 2 * .98f));
					p_glow(x, y, hx(0xff8a40),
					       me * .055f * in * smooth(70, 110, Y) *
						   (1 - smooth(330, 356, Y)));
					for (int g = 1; g < 4; g++) {
						int od2 = (dg + g * 3) % 10;
						float e = nx_dist(od2, X, Y, cx + (g - 2) * 1.5f,
								  dt + (g - 2) * 2, S);
						p_over(x, y, hx(0x5a2d16),
						       in * .30f * clampf(2.2f - e, 0, 1));
					}
				}
				float e = nx_dist(dg, X, Y, cx, dt, S);
				if (Y < base + 4) {
					p_glow(x, y, hx(0xff4a08),
					       .95f * expf(-fmaxf(e - 3, 0) / 9.5f) * (sd < 6));
					p_glow(x, y, hx(0xff7a20),
					       .40f * expf(-e / 26) * (sd < 0 ? 1 : expf(-sd / 5)));
					p_over(x, y, mixc(hx(0xfff0cf), hx(0xff9a3c), smooth(1.2f, 5.6f, e)),
					       clampf(5.9f - e, 0, 1));
				}
				if (in > 0) {
					float rim = smooth(-7, 0, sd);
					p_glow(x, y, hx(0xffb98a), rim * .26f * in);
					p_glow(x, y, hx(0xdfe6ff),
					       in * .13f * expf(-powf((u + .74f) / .075f, 2)) *
						   smooth(60, 120, Y) * (1 - smooth(280, 350, Y)));
					p_glow(x, y, hx(0xffd2a8),
					       in * .10f * expf(-powf((u - .80f) / .05f, 2)) *
						   smooth(80, 150, Y) * (1 - smooth(260, 340, Y)));
					float dome =
					    expf(-powf((Y - 50) / 13, 2)) * expf(-powf((u + .12f) / .42f, 2));
					p_glow(x, y, hx(0xe8d8d0), in * .22f * dome);
				}
			}
		for (int y = 6; y < 34; y++)
			for (int x = (int)cx - 12; x < (int)cx + 12; x++) {
				float w = 3 + 7 * smooth(8, 34, y), e = fabsf(x + .5f - cx);
				p_glow(x, y, hx(0xffc49a),
				       .20f * clampf(w - e, 0, 1) * smooth(6, 12, y) * (y < 28));
			}
		for (int y = (int)base - 14; y < (int)base + 24; y++)
			for (int x = (int)cx - 90; x < (int)cx + 90; x++) {
				float sd = sd_rr(x + .5f, y + .5f, cx, base + 5, 84, 18, 7),
				      v = (y - base + 14) / 38.f, u = (x - cx) / 84;
				rgb_t c = mixc(hx(0x3a2317), hx(0x100906), v);
				c = mixc(c, hx(0xc88a4c),
					 .75f * expf(-powf((v - .20f) / .07f, 2)) *
					     (.35f + .65f * expf(-powf((u + .35f) / .35f, 2))));
				p_over(x, y, c, clampf(.5f - sd, 0, 1));
			}
		for (int y = (int)base + 24; y < PH; y++)
			for (int x = (int)cx - 90; x < (int)cx + 90; x++) {
				float q = (y - base - 24) / 84.f, u = (x - cx) / 90;
				p_glow(x, y, hx(0xff6a1c), .34f * expf(-q * 3.2f) * expf(-u * u * 2.6f));
			}
		paint_flush(out);
		/* Write cropped 176x420 XRGB raw tile (x=24..199, y=0..419) */
		char fn[256];
		snprintf(fn, sizeof fn, "%s/tube_%d.raw", outdir, dg);
		FILE *f = fopen(fn, "wb");
		if (!f)
			return 1;
		for (int y = 0; y < 420; y++)
			if (fwrite(&out[y * PW + 24], 4, 176, f) != 176)
				return 1;
		if (fclose(f))
			return 1;
	}
	return 0;
}
