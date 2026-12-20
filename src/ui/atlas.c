#include "atlas.h"

#include <math.h>
#include <string.h>

#define CC_FONT_DATA_IMPLEMENTATION
#include "font_data.h"

// Transparent texels are white with alpha 0, so bilinear filtering at a glyph or icon's edge blends
// toward white-transparent instead of darkening (the texture is straight alpha).
#define CLEAR_TEXEL 0x00FFFFFFu

enum {
	SPRITE_Y = (CC_FONT_ATLAS_H + 7) & ~7,
	ICON_Y = SPRITE_Y + 104,
	ICON_COLUMNS = CC_ATLAS_W / CC_ICON_CELL,
	SS = 4, // supersampling per axis for the icon rasteriser
};

_Static_assert(ICON_Y + ((CC_ICON_COUNT + ICON_COLUMNS - 1) / ICON_COLUMNS) * CC_ICON_CELL <= CC_ATLAS_H,
	"atlas overflow");

static uint32_t g_pixels[CC_ATLAS_W * CC_ATLAS_H];
static bool g_built;

static const cc_atlas_rect_t k_sprites[CC_SPRITE_COUNT] = {
	[CC_SPRITE_WHITE] = { 0, SPRITE_Y, 8, 8 },
	[CC_SPRITE_BLOB] = { 16, SPRITE_Y, 64, 64 },
	[CC_SPRITE_GLOWSQ] = { 88, SPRITE_Y, CC_GLOWSQ_SIZE, CC_GLOWSQ_SIZE },
	[CC_SPRITE_ORB] = { 160, SPRITE_Y, 96, 96 },
	[CC_SPRITE_SHEEN] = { 264, SPRITE_Y, 64, 64 },
};

const uint32_t *cc_atlas_pixels(void)
{
	return g_pixels;
}

cc_atlas_rect_t cc_atlas_sprite(cc_sprite_t sprite)
{
	return k_sprites[(unsigned)sprite < CC_SPRITE_COUNT ? sprite : 0];
}

cc_atlas_rect_t cc_atlas_icon(cc_icon_t icon)
{
	const uint32_t i = (unsigned)icon < CC_ICON_COUNT ? (uint32_t)icon : 0;
	const cc_atlas_rect_t r = { (uint16_t)(i % ICON_COLUMNS * CC_ICON_CELL),
		(uint16_t)(ICON_Y + i / ICON_COLUMNS * CC_ICON_CELL), CC_ICON_CELL, CC_ICON_CELL };
	return r;
}

static inline uint32_t argb(float a, float r, float g, float b)
{
	const float c[4] = { a, r, g, b };
	uint32_t out = 0;
	for (int i = 0; i < 4; i++) {
		float v = c[i] < 0.0f ? 0.0f : c[i] > 1.0f ? 1.0f : c[i];
		out = out << 8 | (uint32_t)(v * 255.0f + 0.5f);
	}
	return out;
}

static inline void put_alpha(uint32_t x, uint32_t y, float a)
{
	g_pixels[y * CC_ATLAS_W + x] = argb(a, 1.0f, 1.0f, 1.0f);
}

// --- Fonts ------------------------------------------------------------------------------------------

static void unpack_fonts(void)
{
	uint32_t o = 0;
	const uint32_t total = CC_FONT_ATLAS_W * CC_FONT_ATLAS_H;
	for (uint32_t i = 0; i < CC_FONT_RLE_BYTES && o < total; i++) {
		const uint8_t b = cc_font_rle[i];
		if (b == 0) {
			o += cc_font_rle[++i]; // zero run: already CLEAR_TEXEL
			continue;
		}
		g_pixels[(o / CC_FONT_ATLAS_W) * CC_ATLAS_W + o % CC_FONT_ATLAS_W] = (uint32_t)b << 24 | 0x00FFFFFFu;
		o++;
	}
}

// --- Glow sprites -------------------------------------------------------------------------------------

static void make_blob(void)
{
	const cc_atlas_rect_t r = k_sprites[CC_SPRITE_BLOB];
	for (uint32_t y = 0; y < r.h; y++) {
		for (uint32_t x = 0; x < r.w; x++) {
			const float dx = ((float)x + 0.5f) / (float)r.w * 2.0f - 1.0f;
			const float dy = ((float)y + 0.5f) / (float)r.h * 2.0f - 1.0f;
			const float d2 = dx * dx + dy * dy;
			// Gaussian, ~1% at the rim, forced to 0 beyond it so the quad's edge never shows.
			float a = expf(-4.6f * d2);
			a = d2 >= 1.0f ? 0.0f : (a - 0.01f) / 0.99f;
			put_alpha(r.x + x, r.y + y, a);
		}
	}
	// The white block.
	const cc_atlas_rect_t w = k_sprites[CC_SPRITE_WHITE];
	for (uint32_t y = 0; y < w.h; y++)
		for (uint32_t x = 0; x < w.w; x++)
			g_pixels[(w.y + y) * CC_ATLAS_W + w.x + x] = 0xFFFFFFFFu;
}

// A rounded square (core CC_GLOWSQ_FALLOFF..SIZE-FALLOFF, radius CC_GLOWSQ_RADIUS) blurred by a
// Gaussian that reaches ~0 at the sprite's edge. The renderer 9-slices it (5x5 cells) so the falloff
// band maps to the glow's spread and the core corner to the target's corner radius.
static void make_glow_square(void)
{
	enum { N = CC_GLOWSQ_SIZE };
	static float src[N][N], tmp[N][N];
	const float lo = CC_GLOWSQ_FALLOFF, hi = N - CC_GLOWSQ_FALLOFF, rad = CC_GLOWSQ_RADIUS;
	for (int y = 0; y < N; y++) {
		for (int x = 0; x < N; x++) {
			int hit = 0;
			for (int sy = 0; sy < SS; sy++) {
				for (int sx = 0; sx < SS; sx++) {
					const float px = (float)x + ((float)sx + 0.5f) / SS, py = (float)y + ((float)sy + 0.5f) / SS;
					const float cx = px < lo + rad ? lo + rad : px > hi - rad ? hi - rad : px;
					const float cy = py < lo + rad ? lo + rad : py > hi - rad ? hi - rad : py;
					const float dx = px - cx, dy = py - cy;
					hit += px >= lo && px <= hi && py >= lo && py <= hi && dx * dx + dy * dy <= rad * rad;
				}
			}
			src[y][x] = (float)hit / (SS * SS);
		}
	}
	// Separable Gaussian, sigma 4.2 texels (the falloff band is ~3.8 sigma wide).
	float k[25], ks = 0.0f;
	for (int i = -12; i <= 12; i++) {
		k[i + 12] = expf(-(float)(i * i) / (2.0f * 4.2f * 4.2f));
		ks += k[i + 12];
	}
	for (int y = 0; y < N; y++)
		for (int x = 0; x < N; x++) {
			float s = 0.0f;
			for (int i = -12; i <= 12; i++) {
				const int xx = x + i;
				if (xx >= 0 && xx < N)
					s += src[y][xx] * k[i + 12];
			}
			tmp[y][x] = s / ks;
		}
	const cc_atlas_rect_t r = k_sprites[CC_SPRITE_GLOWSQ];
	float peak = 0.0f;
	for (int y = 0; y < N; y++)
		for (int x = 0; x < N; x++) {
			float s = 0.0f;
			for (int i = -12; i <= 12; i++) {
				const int yy = y + i;
				if (yy >= 0 && yy < N)
					s += tmp[yy][x] * k[i + 12];
			}
			src[y][x] = s / ks;
			if (src[y][x] > peak)
				peak = src[y][x];
		}
	for (int y = 0; y < N; y++)
		for (int x = 0; x < N; x++) {
			// Edge texels to exactly 0 so stretched edge cells never show a seam.
			float a = src[y][x] / peak;
			if (x == 0 || y == 0 || x == N - 1 || y == N - 1)
				a = 0.0f;
			put_alpha(r.x + (uint32_t)x, r.y + (uint32_t)y, a);
		}
}

static void make_sheen(void)
{
	const cc_atlas_rect_t r = k_sprites[CC_SPRITE_SHEEN];
	for (uint32_t y = 0; y < r.h; y++)
		for (uint32_t x = 0; x < r.w; x++) {
			const float u = ((float)x + 0.5f) / (float)r.w, v = ((float)y + 0.5f) / (float)r.h;
			const float d = (u - 0.5f) * 3.2f;
			const float edge = sinf(v * 3.14159265f);
			put_alpha(r.x + x, r.y + y, expf(-d * d * 2.0f) * edge * edge);
		}
}

// A generic chrome sphere with a lime orbital band: the badge the reference renders put beside the
// logo (never Microsoft's orb or logo). Simple environment mapping: bright sky above the horizon,
// a dark band at it, a cool floor below, plus a specular highlight.
static void make_orb(void)
{
	const cc_atlas_rect_t r = k_sprites[CC_SPRITE_ORB];
	const float R = (float)r.w * 0.5f - 1.0f;
	for (uint32_t y = 0; y < r.h; y++) {
		for (uint32_t x = 0; x < r.w; x++) {
			float acc[4] = { 0, 0, 0, 0 };
			for (int sy = 0; sy < SS; sy++) {
				for (int sx = 0; sx < SS; sx++) {
					const float px = ((float)x + ((float)sx + 0.5f) / SS - (float)r.w * 0.5f) / R;
					const float py = ((float)y + ((float)sy + 0.5f) / SS - (float)r.h * 0.5f) / R;
					const float d2 = px * px + py * py;
					if (d2 > 1.0f)
						continue;
					const float nz = sqrtf(1.0f - d2);
					// Reflected view vector's vertical component: +1 straight up.
					const float ry = -(2.0f * nz * -py);
					float cr, cg, cb;
					if (ry > 0.08f) { // sky
						const float t = ry > 1.0f ? 1.0f : ry;
						cr = 0.78f + 0.2f * t;
						cg = 0.82f + 0.17f * t;
						cb = 0.86f + 0.13f * t;
					} else if (ry > -0.12f) { // horizon band
						const float t = (ry + 0.12f) / 0.2f;
						cr = 0.20f + 0.45f * t;
						cg = 0.24f + 0.47f * t;
						cb = 0.28f + 0.50f * t;
					} else { // floor
						const float t = -ry > 1.0f ? 1.0f : -ry;
						cr = 0.36f + 0.30f * t;
						cg = 0.42f + 0.30f * t;
						cb = 0.46f + 0.32f * t;
					}
					// Lime band: a tilted great circle.
					const float band = px * 0.42f + py * 0.9f;
					const float bw = fabsf(band) - 0.0f;
					if (bw < 0.16f) {
						const float t = 1.0f - bw / 0.16f;
						const float glow = t * t;
						cr = cr * (1.0f - glow) + 0.55f * glow;
						cg = cg * (1.0f - glow) + 0.86f * glow;
						cb = cb * (1.0f - glow) + 0.12f * glow;
					}
					// Specular hot spot top-left, rim darkening.
					const float sx2 = px + 0.38f, sy2 = py + 0.42f;
					const float spec = expf(-(sx2 * sx2 + sy2 * sy2) * 18.0f);
					const float rim = 0.75f + 0.25f * nz;
					acc[0] += 1.0f;
					acc[1] += (cr * rim + spec * 0.9f);
					acc[2] += (cg * rim + spec * 0.9f);
					acc[3] += (cb * rim + spec * 0.9f);
				}
			}
			const float n = SS * SS;
			if (acc[0] <= 0.0f) {
				g_pixels[(r.y + y) * CC_ATLAS_W + r.x + x] = 0x00C8CED6u;
				continue;
			}
			g_pixels[(r.y + y) * CC_ATLAS_W + r.x + x] =
				argb(acc[0] / n, acc[1] / acc[0], acc[2] / acc[0], acc[3] / acc[0]);
		}
	}
}

// --- Icons: point-inside predicates in a 32x32 design space -------------------------------------------

static inline bool in_circle(float x, float y, float cx, float cy, float r)
{
	return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
}

static inline bool in_ellipse(float x, float y, float cx, float cy, float rx, float ry)
{
	const float dx = (x - cx) / rx, dy = (y - cy) / ry;
	return dx * dx + dy * dy <= 1.0f;
}

static inline bool in_ring(float x, float y, float cx, float cy, float r0, float r1)
{
	const float d = (x - cx) * (x - cx) + (y - cy) * (y - cy);
	return d >= r0 * r0 && d <= r1 * r1;
}

static inline bool in_box(float x, float y, float x0, float y0, float x1, float y1)
{
	return x >= x0 && x <= x1 && y >= y0 && y <= y1;
}

static bool in_rbox(float x, float y, float x0, float y0, float x1, float y1, float r)
{
	if (!in_box(x, y, x0, y0, x1, y1))
		return false;
	const float cx = x < x0 + r ? x0 + r : x > x1 - r ? x1 - r : x;
	const float cy = y < y0 + r ? y0 + r : y > y1 - r ? y1 - r : y;
	return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
}

// Rounded-box outline of thickness t.
static bool in_rbox_line(float x, float y, float x0, float y0, float x1, float y1, float r, float t)
{
	return in_rbox(x, y, x0, y0, x1, y1, r) && !in_rbox(x, y, x0 + t, y0 + t, x1 - t, y1 - t, r > t ? r - t : 0.0f);
}

// Capsule along a segment.
static bool in_seg(float x, float y, float x0, float y0, float x1, float y1, float w)
{
	const float dx = x1 - x0, dy = y1 - y0;
	float t = ((x - x0) * dx + (y - y0) * dy) / (dx * dx + dy * dy);
	t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
	const float px = x0 + dx * t - x, py = y0 + dy * t - y;
	return px * px + py * py <= w * w * 0.25f;
}

// Even-odd polygon test (works for the non-convex star).
static bool in_poly(float x, float y, const float *p, int n)
{
	bool in = false;
	for (int i = 0, j = n - 1; i < n; j = i++) {
		const float xi = p[2 * i], yi = p[2 * i + 1], xj = p[2 * j], yj = p[2 * j + 1];
		if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi)
			in = !in;
	}
	return in;
}

// Ring arc between angles (radians, 0 = +x, increasing clockwise on screen).
static bool in_arc(float x, float y, float cx, float cy, float r0, float r1, float a0, float a1)
{
	if (!in_ring(x, y, cx, cy, r0, r1))
		return false;
	float a = atan2f(y - cy, x - cx);
	while (a < a0)
		a += 6.2831853f;
	return a <= a1;
}

static void star_points(float *p, float cx, float cy, float ro, float ri)
{
	for (int i = 0; i < 10; i++) {
		const float a = -1.5707963f + (float)i * 0.6283185f;
		const float r = (i & 1) ? ri : ro;
		p[2 * i] = cx + cosf(a) * r;
		p[2 * i + 1] = cy + sinf(a) * r;
	}
}

static bool icon_inside(cc_icon_t icon, float x, float y)
{
	switch (icon) {
	case CC_ICON_NOTE: {
		const float beam[8] = { 11, 7, 27, 3, 27, 8, 11, 12 };
		return in_ellipse(x, y, 8.5f, 24.5f, 4.6f, 3.6f) || in_ellipse(x, y, 24.5f, 21.0f, 4.6f, 3.6f) ||
			in_box(x, y, 11.0f, 8.0f, 13.2f, 24.5f) || in_box(x, y, 27.0f, 4.0f, 29.2f, 21.0f) || in_poly(x, y, beam, 4);
	}
	case CC_ICON_GRID:
		for (int i = 0; i < 3; i++)
			for (int j = 0; j < 3; j++)
				if (in_rbox(x, y, 4.0f + 8.6f * (float)i, 4.0f + 8.6f * (float)j, 10.6f + 8.6f * (float)i,
					10.6f + 8.6f * (float)j, 1.2f))
					return true;
		return false;
	case CC_ICON_DRUM:
		if (in_seg(x, y, 7, 3, 15, 11, 2.2f) || in_seg(x, y, 25, 3, 17, 11, 2.2f))
			return true;
		if (in_ellipse(x, y, 16, 14, 12, 4.5f))
			return !in_ellipse(x, y, 16, 14, 10, 3.0f) || in_ellipse(x, y, 16, 13.4f, 9.2f, 2.4f);
		return in_box(x, y, 4, 14, 28, 26) || in_ellipse(x, y, 16, 26, 12, 4.5f);
	case CC_ICON_CRATE: {
		const float hex[12] = { 16, 3, 28, 9, 28, 23, 16, 29, 4, 23, 4, 9 };
		if (!in_poly(x, y, hex, 6))
			return false;
		return !(in_seg(x, y, 4, 9, 16, 15, 1.6f) || in_seg(x, y, 28, 9, 16, 15, 1.6f) ||
			in_seg(x, y, 16, 15, 16, 29, 1.6f));
	}
	case CC_ICON_LIST:
		return in_rbox(x, y, 3, 6, 17, 8.6f, 1) || in_rbox(x, y, 3, 12, 17, 14.6f, 1) ||
			in_rbox(x, y, 3, 18, 13, 20.6f, 1) || in_rbox(x, y, 3, 24, 13, 26.6f, 1) ||
			in_ellipse(x, y, 20.5f, 25.0f, 4.0f, 3.2f) || in_box(x, y, 23.0f, 9.0f, 25.0f, 25.0f) ||
			in_seg(x, y, 24.0f, 10.0f, 29.0f, 13.0f, 2.2f);
	case CC_ICON_PEOPLE:
		return in_circle(x, y, 16, 10, 4.6f) || (in_ellipse(x, y, 16, 25, 8.5f, 8.0f) && y < 26.5f) ||
			in_circle(x, y, 7, 12.5f, 3.4f) || (in_ellipse(x, y, 7, 25, 6.2f, 7.0f) && y < 26.5f && x < 10.5f) ||
			in_circle(x, y, 25, 12.5f, 3.4f) || (in_ellipse(x, y, 25, 25, 6.2f, 7.0f) && y < 26.5f && x > 21.5f);
	case CC_ICON_UNDO:
	case CC_ICON_REDO: {
		if (icon == CC_ICON_REDO)
			x = 32.0f - x;
		const float head[6] = { 3, 11, 12, 3, 12, 19 };
		return in_poly(x, y, head, 3) || in_arc(x, y, 17, 19, 5.5f, 9.5f, -1.5708f, 1.5708f) ||
			in_box(x, y, 10, 9.5f, 17.2f, 13.5f) || in_box(x, y, 8, 24.5f, 17.2f, 28.5f);
	}
	case CC_ICON_COPY:
		return in_rbox_line(x, y, 4, 3, 20, 23, 2, 2.4f) ||
			(in_rbox_line(x, y, 11, 9, 28, 29, 2, 2.4f) && !in_rbox(x, y, 6.4f, 5.4f, 17.6f, 20.6f, 1)) ||
			(in_box(x, y, 15, 15, 24, 17) || in_box(x, y, 15, 20, 24, 22));
	case CC_ICON_PASTE:
		return (in_rbox_line(x, y, 5, 5, 27, 30, 2.5f, 2.4f)) || in_rbox(x, y, 10, 2, 22, 8.5f, 2) ||
			in_box(x, y, 10, 14, 22, 16) || in_box(x, y, 10, 19, 22, 21) || in_box(x, y, 10, 24, 18, 26);
	case CC_ICON_SAVE: {
		const float body[10] = { 3, 3, 24, 3, 29, 8, 29, 29, 3, 29 };
		if (!in_poly(x, y, body, 5))
			return false;
		if (in_box(x, y, 8, 5.5f, 21, 12))
			return in_box(x, y, 17, 6.5f, 19.5f, 11);
		return !in_rbox(x, y, 7, 17, 25, 27, 1);
	}
	case CC_ICON_RESET: {
		const float head[6] = { 21, 2, 29, 9.5f, 20, 13 };
		return in_arc(x, y, 16, 17, 8.5f, 12.0f, -0.9f, 4.4f) || in_poly(x, y, head, 3);
	}
	case CC_ICON_WARNING: {
		const float tri[6] = { 16, 2, 30.5f, 28, 1.5f, 28 };
		if (!in_poly(x, y, tri, 3))
			return false;
		return !(in_rbox(x, y, 14.5f, 10, 17.5f, 20, 1.2f) || in_circle(x, y, 16, 23.8f, 1.8f));
	}
	case CC_ICON_FOLDER:
		return in_rbox(x, y, 2, 6, 13, 11, 1.5f) || in_rbox(x, y, 2, 9, 30, 27, 2);
	case CC_ICON_FILE: {
		const float page[10] = { 6, 2, 19, 2, 27, 10, 27, 30, 6, 30 };
		const float inner[10] = { 8.2f, 4.2f, 17.5f, 4.2f, 24.8f, 11.4f, 24.8f, 27.8f, 8.2f, 27.8f };
		return (in_poly(x, y, page, 5) && !in_poly(x, y, inner, 5)) || in_seg(x, y, 18, 3, 18, 11, 2.0f) ||
			in_seg(x, y, 18, 10.5f, 26, 10.5f, 2.0f);
	}
	case CC_ICON_WAVE: {
		static const float h[9] = { 3, 7, 12, 5, 9, 13, 6, 10, 4 };
		for (int i = 0; i < 9; i++) {
			const float cx = 4.0f + 3.0f * (float)i;
			if (in_rbox(x, y, cx - 0.9f, 16.0f - h[i], cx + 0.9f, 16.0f + h[i], 0.9f))
				return true;
		}
		return false;
	}
	case CC_ICON_DISC:
		return in_ring(x, y, 16, 16, 4.2f, 14) && !in_arc(x, y, 16, 16, 7.5f, 11.5f, 3.6f, 4.4f);
	case CC_ICON_CALENDAR:
		if (in_rbox(x, y, 9, 1.5f, 11.5f, 7, 1) || in_rbox(x, y, 20.5f, 1.5f, 23, 7, 1))
			return true;
		if (!in_rbox(x, y, 3, 4, 29, 29, 2.5f))
			return false;
		if (y < 11)
			return true;
		if (in_rbox(x, y, 5.4f, 12.5f, 26.6f, 26.6f, 1)) {
			for (int i = 0; i < 4; i++)
				for (int j = 0; j < 3; j++)
					if (in_box(x, y, 7.5f + 5.0f * (float)i, 14.0f + 4.4f * (float)j, 10.2f + 5.0f * (float)i,
						16.4f + 4.4f * (float)j))
						return true;
			return false;
		}
		return true;
	case CC_ICON_GLOBE:
		return in_ring(x, y, 16, 16, 11.8f, 14) || (in_circle(x, y, 16, 16, 13) &&
			(in_ring(x, y, 16, 16, 0, 0) || fabsf(y - 16) < 1.1f || fabsf(x - 16) < 1.1f ||
				(in_ellipse(x, y, 16, 16, 6.5f, 13) && !in_ellipse(x, y, 16, 16, 4.4f, 12)) ||
				fabsf(y - 9.5f) < 0.9f || fabsf(y - 22.5f) < 0.9f));
	case CC_ICON_PLAY: {
		const float tri[6] = { 8, 4, 28, 16, 8, 28 };
		return in_poly(x, y, tri, 3);
	}
	case CC_ICON_STOP:
		return in_rbox(x, y, 6, 6, 26, 26, 2);
	case CC_ICON_PAUSE:
		return in_rbox(x, y, 7, 5, 13, 27, 1.5f) || in_rbox(x, y, 19, 5, 25, 27, 1.5f);
	case CC_ICON_GAMEPAD: {
		const bool body = in_rbox(x, y, 4, 9, 28, 21, 6) || in_ellipse(x, y, 8, 20, 5, 7.5f) ||
			in_ellipse(x, y, 24, 20, 5, 7.5f);
		if (!body)
			return false;
		const bool dpad = in_box(x, y, 6.2f, 14, 12.8f, 16.2f) || in_box(x, y, 8.4f, 11.8f, 10.6f, 18.4f);
		const bool btns = in_circle(x, y, 22, 12.8f, 1.5f) || in_circle(x, y, 22, 17.6f, 1.5f) ||
			in_circle(x, y, 19.6f, 15.2f, 1.5f) || in_circle(x, y, 24.4f, 15.2f, 1.5f);
		return !(dpad || btns);
	}
	case CC_ICON_GEAR: {
		if (in_circle(x, y, 16, 16, 4.6f))
			return false;
		if (in_circle(x, y, 16, 16, 10.5f))
			return true;
		const float a = atan2f(y - 16, x - 16);
		const float tooth = fmodf(a + 6.2831853f + 0.19635f, 0.785398f);
		return in_circle(x, y, 16, 16, 14.0f) && tooth < 0.40f;
	}
	case CC_ICON_SKULL: {
		const bool head = in_ellipse(x, y, 16, 13, 12, 11) || in_rbox(x, y, 9, 18, 23, 29, 2.5f);
		if (!head)
			return false;
		const float nose[6] = { 16, 18, 18.2f, 21.6f, 13.8f, 21.6f };
		return !(in_ellipse(x, y, 11, 14.5f, 3.4f, 3.8f) || in_ellipse(x, y, 21, 14.5f, 3.4f, 3.8f) ||
			in_poly(x, y, nose, 3) || in_box(x, y, 12.6f, 24.5f, 13.8f, 29) || in_box(x, y, 15.4f, 24.5f, 16.6f, 29) ||
			in_box(x, y, 18.2f, 24.5f, 19.4f, 29));
	}
	case CC_ICON_HELMET: {
		const bool shell = in_ellipse(x, y, 16, 15, 12, 13) || in_rbox(x, y, 6, 15, 26, 29, 4);
		if (!shell)
			return false;
		const float visor[8] = { 7.5f, 12, 24.5f, 12, 23, 20, 9, 20 };
		return !in_poly(x, y, visor, 4) || (y < 14.5f && in_ellipse(x, y, 12, 14.5f, 3, 1.6f));
	}
	case CC_ICON_STAR: {
		float p[20];
		star_points(p, 16, 17, 14.5f, 6.0f);
		return in_poly(x, y, p, 10);
	}
	case CC_ICON_STAR_OUTLINE:
	case CC_ICON_STAR_HALF: {
		float p[20], q[20];
		star_points(p, 16, 17, 14.5f, 6.0f);
		star_points(q, 16, 17.6f, 10.6f, 4.2f);
		if (!in_poly(x, y, p, 10))
			return false;
		return !in_poly(x, y, q, 10) || (icon == CC_ICON_STAR_HALF && x <= 16.0f);
	}
	case CC_ICON_CHECKBOX_X:
		return in_rbox_line(x, y, 3, 3, 29, 29, 2, 2.4f) || in_seg(x, y, 9, 9, 23, 23, 2.6f) ||
			in_seg(x, y, 23, 9, 9, 23, 2.6f);
	case CC_ICON_CHEVRON:
		return in_seg(x, y, 11, 7, 21, 16, 3.2f) || in_seg(x, y, 21, 16, 11, 25, 3.2f);
	case CC_ICON_TURNTABLE:
		if (in_seg(x, y, 27, 4, 27, 20, 2.0f) || in_seg(x, y, 27, 20, 20, 25, 2.0f) || in_circle(x, y, 27, 4.5f, 2.6f))
			return true;
		return in_circle(x, y, 13, 17, 11.5f) && !in_ring(x, y, 13, 17, 4.5f, 6.0f) && !in_ring(x, y, 13, 17, 8.4f, 9.4f);
	case CC_ICON_DOT:
		return in_circle(x, y, 16, 16, 12.5f);
	case CC_ICON_RING:
		return in_ring(x, y, 16, 16, 10.0f, 13.5f);
	case CC_ICON_SIGNAL:
		for (int i = 0; i < 4; i++)
			if (in_box(x, y, 4.0f + 7.0f * (float)i, 24.0f - 5.0f * (float)i, 8.5f + 7.0f * (float)i, 28.0f))
				return true;
		return false;
	case CC_ICON_COUNT:
		break;
	}
	return false;
}

static void make_icons(void)
{
	for (uint32_t i = 0; i < CC_ICON_COUNT; i++) {
		const cc_atlas_rect_t r = cc_atlas_icon((cc_icon_t)i);
		for (uint32_t y = 0; y < CC_ICON_CELL; y++) {
			for (uint32_t x = 0; x < CC_ICON_CELL; x++) {
				int hit = 0;
				for (int sy = 0; sy < SS; sy++)
					for (int sx = 0; sx < SS; sx++)
						hit += icon_inside((cc_icon_t)i, (float)x + ((float)sx + 0.5f) / SS,
							(float)y + ((float)sy + 0.5f) / SS);
				// The cell's outer ring stays clear: bilinear taps at an icon's edge never reach a neighbour.
				if (x == 0 || y == 0 || x == CC_ICON_CELL - 1 || y == CC_ICON_CELL - 1)
					hit = 0;
				put_alpha(r.x + x, r.y + y, (float)hit / (SS * SS));
			}
		}
	}
}

void cc_atlas_build(void)
{
	if (g_built)
		return;
	for (uint32_t i = 0; i < CC_ATLAS_W * CC_ATLAS_H; i++)
		g_pixels[i] = CLEAR_TEXEL;
	unpack_fonts();
	make_blob();
	make_glow_square();
	make_sheen();
	make_orb();
	make_icons();
	g_built = true;
}
