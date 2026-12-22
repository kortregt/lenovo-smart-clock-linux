#pragma once
#include "paint.h"
struct sky {
	struct stop s[6];
	int n;
	uint32_t glow, ridge[3], water, waterlo;
	float glow_a, stars;
};
static const struct sky SKY_DUSK = {
    {{0, 0x1a1440}, {.30f, 0x45265f}, {.55f, 0x9c3a66}, {.75f, 0xe2614e}, {.90f, 0xf89a4a}, {1, 0xffc766}},
    6,
    0xffa04a,
    {0x8a3a5c, 0x54264f, 0x2a1738},
    0x7c3557,
    0x140c28,
    .95f,
    .25f};
static const struct sky SKY_NIGHT = {
    {{0, 0x02040c}, {.35f, 0x050b1d}, {.70f, 0x0b1730}, {.90f, 0x12233f}, {1, 0x1a2f4c}},
    5,
    0x6f8fc8,
    {0x101f38, 0x0a1528, 0x060c18},
    0x0c1a30,
    0x02050c,
    .30f,
    1};
static const struct sky SKY_DAWN = {
    {{0, 0x14305e}, {.35f, 0x3f6796}, {.62f, 0x9a93ae}, {.82f, 0xeeb09a}, {1, 0xffd9a0}},
    5,
    0xffd9a0,
    {0x8d86a8, 0x54597f, 0x283152},
    0x6f7497,
    0x141d38,
    .9f,
    .12f};
#define HZ 352
static void face_horizon(uint32_t *out, const struct sky *k, float frac, int moon, float phase, float shade)
{
	float an = M_PI * (1 - frac), sx = 400 + 356 * cosf(an), sy = 344 - 296 * sinf(an);
	for (int y = 0; y < HZ; y++)
		for (int x = 0; x < PW; x++) {
			rgb_t c = grad(k->s, k->n, (float)y / HZ);
			PB[y][x][0] = c.r;
			PB[y][x][1] = c.g;
			PB[y][x][2] = c.b;
		}
	for (int i = 0; i < 260; i++) {
		float x = h2(i, 1) * PW, y = powf(h2(i, 2), 1.3f) * 290, m = powf(h2(i, 3), 5);
		float a = k->stars * (.25f + .75f * m) * (1 - y / 330);
		p_halo(x, y, .45f + .7f * m, hx(h2(i, 4) > .7f ? 0xffe2c0 : 0xd6e4ff), a * 1.6f);
	}
	if (!moon) {
		p_halo(sx, sy, 190, hx(k->glow), .38f * k->glow_a);
		p_halo(sx, sy, 62, hx(0xffd08a), .55f * k->glow_a);
	} else
		p_halo(sx, sy, 90, hx(k->glow), .20f);
	for (int y = 40; y < HZ; y++)
		for (int x = 0; x < PW; x++) { /* cloud bands lit from below */
			float n = fbm(x * .0055f + 3, y * .032f + 11, 5),
			      m = smooth(.54f, .76f, n) * smooth(60, 190, y) *
				  (1 - smooth(300, 350, y) * .5f),
			      l = smooth(-.01f, .05f, n - fbm(x * .0055f + 3, y * .032f + 11.25f, 5));
			p_over(x, y, mixc(mulc(hx(k->s[1].c), .9f), hx(k->glow), l * (moon ? .22f : .75f)),
			       m * (moon ? .35f : .55f));
		}
	for (int q = 0; q <= 60; q++) {
		float a = M_PI * (1 - q / 60.f), x = 400 + 356 * cosf(a), y = 344 - 296 * sinf(a);
		int done = q / 60.f <= frac;
		if (hypotf(x - sx, y - sy) < 34)
			continue;
		p_disc(x, y, done ? 2.6f : 1.8f, hx(0xffffff), done ? .85f : .32f);
	}
	if (moon)
		p_moon(sx, sy, 27, phase, 1);
	else {
		p_disc(sx, sy, 24, hx(0xfff3d6), 1);
		p_halo(sx, sy, 16, hx(0xffe9b0), .8f);
	}
	for (int l = 0; l < 3; l++)
		for (int x = 0; x < PW; x++) {
			float hgt = (float[]){66, 46, 27}[l] *
					fbm(x * (float[]){.0085f, .013f, .021f}[l] + l * 31 + 2, l * 7, 5) *
					1.5f -
				    (float[]){16, 14, 10}[l];
			float top = HZ - fmaxf(hgt, 1);
			for (int y = floorf(top); y < HZ; y++) {
				float hz = smooth(HZ - 60, HZ, y);
				p_over(x, y,
				       mixc(hx(k->ridge[l]), hx(k->glow), .22f * hz * (l < 2) * k->glow_a),
				       clampf(y - top + 1, 0, 1));
			}
		}
	for (int y = HZ; y < PH; y++)
		for (int x = 0; x < PW; x++) { /* water: darkened mirror + ripples + glitter path */
			float d = (y - HZ) / 128.f, rip = vnoise(x * .018f, y * (.62f - .34f * d)) - .5f;
			int my = clampf(HZ - 1 - (y - HZ) * 2.1f + rip * 26 * (.3f + d), 0, HZ - 1),
			    mx = clampf(x + rip * 18 * d, 0, PW - 1);
			float *s = PB[my][mx];
			rgb_t c =
			    mixc((rgb_t){s[0], s[1], s[2]},
				 mixc(hx(k->water), hx(k->waterlo), smooth(0, .85f, d)), .50f + .38f * d);
			PB[y][x][0] = c.r;
			PB[y][x][1] = c.g;
			PB[y][x][2] = c.b;
			float w = 14 + 60 * d, col = expf(-powf((x - sx) / w, 2)),
			      gl = smooth(.50f, .72f, vnoise(x * .045f + 5, y * .55f));
			p_glow(x, y, hx(moon ? 0xcfdcf6 : 0xffc27a),
			       col * gl * (moon ? .42f : .85f) * (1 - d * .75f));
		}
	for (int x = 0; x < PW; x++)
		p_glow(x, HZ, hx(k->glow), .35f * k->glow_a);
	if (shade > 0)
		for (int y = 0; y < HZ; y++)
			for (int x = 0; x < PW; x++)
				p_over(x, y, mulc(hx(k->s[1].c), .55f),
				       fminf(shade, smooth(95, 160, y) * (1 - smooth(296, 344, y)) * shade));
	paint_flush(out);
}

/* ==== ORBIT: three racetracks shaped like the screen ======================================= */
static void track(float hw, float hy, float v, uint32_t c0, uint32_t c1, float wd, int ticks)
{
	float L = hw - hy, P = 4 * L + 2 * M_PI * hy, hx_, hy_;
	{
		float s = v * P;
		if (s < L) {
			hx_ = s;
			hy_ = -hy;
		} else if (s < L + M_PI * hy) {
			float a = (s - L) / hy - M_PI / 2;
			hx_ = L + cosf(a) * hy;
			hy_ = sinf(a) * hy;
		} else if (s < 3 * L + M_PI * hy) {
			hx_ = L - (s - L - M_PI * hy);
			hy_ = hy;
		} else if (s < 3 * L + 2 * M_PI * hy) {
			float a = (s - 3 * L - M_PI * hy) / hy + M_PI / 2;
			hx_ = -L + cosf(a) * hy;
			hy_ = sinf(a) * hy;
		} else {
			hx_ = s - P;
			hy_ = -hy;
		}
	}
	for (int y = 0; y < PH; y++)
		for (int x = 0; x < PW; x++) {
			float dx = x + .5f - 400, dy = y + .5f - 240, s, d;
			if (dx > L) {
				d = hypotf(dx - L, dy);
				s = L + hy * (atan2f(dy, dx - L) + M_PI / 2);
			} else if (dx < -L) {
				d = hypotf(dx + L, dy);
				float a = atan2f(dy, dx + L);
				if (a < 0)
					a += 2 * M_PI;
				s = 3 * L + M_PI * hy + hy * (a - M_PI / 2);
			} else {
				d = fabsf(dy);
				s = dy < 0 ? (dx >= 0 ? dx : P + dx) : L + M_PI * hy + L - dx;
			}
			d = fabsf(d - hy);
			if (d > 60)
				continue;
			float f = s / P, body = clampf(wd / 2 - d + .5f, 0, 1);
			p_over(x, y, hx(0x14151d), body);
			if (ticks && d < wd / 2) {
				float q = f * ticks;
				q = fabsf(q - roundf(q)) * P / ticks;
				p_over(x, y, hx(0x3a3c4c), body * clampf(1.6f - q, 0, 1));
			}
			float cap = hypotf(dx - hx_, dy - hy_), cap0 = hypotf(dx, dy + hy),
			      dl = f <= v ? d : fminf(cap, cap0);
			rgb_t c = mixc(hx(c0), hx(c1), smooth(0, 1, f <= v ? f : (cap < cap0 ? v : 0)));
			p_glow(x, y, c, .30f * expf(-fmaxf(dl - wd / 2, 0) / 7) * (dl > wd / 2));
			p_over(x, y, mixc(c, hx(0xffffff), .28f * clampf(1 - dl / (wd / 2), 0, 1)),
			       clampf(wd / 2 - dl + .5f, 0, 1));
		}
	p_halo(400 + hx_, 240 + hy_, 13, hx(c1), .95f);
	p_disc(400 + hx_, 240 + hy_, wd / 2 - 3, hx(0xffffff), 1);
}
static void face_orbit(uint32_t *out, float h, float m)
{
	for (int y = 0; y < PH; y++)
		for (int x = 0; x < PW; x++) {
			rgb_t c = mixc(hx(0x0a0b14), hx(0x030308), smooth(0, 430, hypotf(x - 400, y - 240)));
			PB[y][x][0] = c.r;
			PB[y][x][1] = c.g;
			PB[y][x][2] = c.b;
		}
	track(348, 188, m, 0x5a2bff, 0xc48bff, 18, 0);
	track(318, 158, h, 0xff2d78, 0xff9a62, 18, 12);
	paint_flush(out);
}

/* ==== WORDS: 10 x 4 grid, rebuilt every minute, so letters stay huge ======================= */
static void words_grid(int h, int m, char g[4][11], uint8_t on[4][10])
{
	static const char *H[] = {"TWELVE", "ONE",   "TWO",   "THREE", "FOUR", "FIVE",
				  "SIX",    "SEVEN", "EIGHT", "NINE",  "TEN",  "ELEVEN"},
			  *T[] = {"TEN",     "ELEVEN",	"TWELVE",    "THIRTEEN", "FOURTEEN",
				  "FIFTEEN", "SIXTEEN", "SEVENTEEN", "EIGHTEEN", "NINETEEN"},
			  *Z[] = {"", "", "TWENTY", "THIRTY", "FORTY", "FIFTY"};
	const char *w[4] = {"", H[h % 12],
			    m == 0   ? "OCLOCK"
			    : m < 10 ? "OH"
			    : m < 20 ? T[m - 10]
				     : Z[m / 10],
			    m == 0 || (m >= 10 && m < 20) || m % 10 == 0 ? "" : H[m % 10]};
	strcpy(g[0], "ITLISKAMPM");
	strcpy(g[1], "NDRVSKEOLH");
	strcpy(g[2], "GAWLURNOBM");
	strcpy(g[3], "KTPSVRMAXE");
	memset(on, 0, 40);
	on[0][0] = on[0][1] = on[0][3] = on[0][4] = 1;
	on[0][h < 12 ? 6 : 8] = on[0][h < 12 ? 7 : 9] = 2;
	for (int r = 1; r < 4; r++) {
		int n = strlen(w[r]);
		if (!n)
			continue;
		int c = r == 1	 ? (h * 3 + 1) % (11 - n)
			: r == 2 ? 11 - n - 1 - (m / 10) % 2
				 : (m * 3 + 1) % (11 - n);
		if (c < 0)
			c = 0;
		memcpy(g[r] + c, w[r], n);
		memset(on[r] + c, 1, n);
	}
}
