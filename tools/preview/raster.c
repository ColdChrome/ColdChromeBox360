#include "raster.h"

#include <math.h>
#include <stdio.h>

#include "ui/atlas.h"

enum {
	W = CC_SCREEN_W,
	H = CC_SCREEN_H,
};

static float g_fb[H][W][3];

void raster_clear(uint32_t argb)
{
	const float r = (float)((argb >> 16) & 0xFF) / 255.0f, g = (float)((argb >> 8) & 0xFF) / 255.0f,
				b = (float)(argb & 0xFF) / 255.0f;
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			g_fb[y][x][0] = r;
			g_fb[y][x][1] = g;
			g_fb[y][x][2] = b;
		}
}

static inline float texel(const uint32_t *px, int x, int y, int ch)
{
	x = x < 0 ? 0 : x >= CC_ATLAS_W ? CC_ATLAS_W - 1 : x;
	y = y < 0 ? 0 : y >= CC_ATLAS_H ? CC_ATLAS_H - 1 : y;
	return (float)((px[y * CC_ATLAS_W + x] >> (24 - 8 * ch)) & 0xFF) / 255.0f;
}

// Bilinear, D3D texel centres at (k + 0.5) / size, clamped.
static void sample(float u, float v, float out[4])
{
	const uint32_t *px = cc_atlas_pixels();
	const float tx = u * CC_ATLAS_W - 0.5f, ty = v * CC_ATLAS_H - 0.5f;
	const int x0 = (int)floorf(tx), y0 = (int)floorf(ty);
	const float fx = tx - (float)x0, fy = ty - (float)y0;
	for (int ch = 0; ch < 4; ch++) {
		const float a = texel(px, x0, y0, ch) * (1 - fx) + texel(px, x0 + 1, y0, ch) * fx;
		const float b = texel(px, x0, y0 + 1, ch) * (1 - fx) + texel(px, x0 + 1, y0 + 1, ch) * fx;
		out[ch] = a * (1 - fy) + b * fy; // ch 0 = alpha, 1 = r, 2 = g, 3 = b
	}
}

void raster_triangles(const cc_vertex_t *v, uint32_t count, const float clip[4])
{
	const int cx0 = (int)ceilf(clip[0] - 0.5f), cy0 = (int)ceilf(clip[1] - 0.5f);
	const int cx1 = (int)ceilf(clip[2] - 0.5f), cy1 = (int)ceilf(clip[3] - 0.5f);
	for (uint32_t t = 0; t + 2 < count; t += 3) {
		const cc_vertex_t *a = &v[t], *b = &v[t + 1], *c = &v[t + 2];
		// Window coordinates: NDC -1 maps to pixel 0's centre (D3D9), so pixel i samples at i.
		const float ax = (a->x + 1.0f) * (W * 0.5f), ay = (1.0f - a->y) * (H * 0.5f);
		const float bx = (b->x + 1.0f) * (W * 0.5f), by = (1.0f - b->y) * (H * 0.5f);
		const float cxp = (c->x + 1.0f) * (W * 0.5f), cyp = (1.0f - c->y) * (H * 0.5f);
		const float area = (bx - ax) * (cyp - ay) - (by - ay) * (cxp - ax);
		if (fabsf(area) < 1e-8f)
			continue;
		if (a->a <= 0.0f && b->a <= 0.0f && c->a <= 0.0f)
			continue;
		int x0 = (int)ceilf(fminf(ax, fminf(bx, cxp))), x1 = (int)floorf(fmaxf(ax, fmaxf(bx, cxp)));
		int y0 = (int)ceilf(fminf(ay, fminf(by, cyp))), y1 = (int)floorf(fmaxf(ay, fmaxf(by, cyp)));
		x0 = x0 < cx0 ? cx0 : x0;
		y0 = y0 < cy0 ? cy0 : y0;
		x1 = x1 > cx1 - 1 ? cx1 - 1 : x1;
		y1 = y1 > cy1 - 1 ? cy1 - 1 : y1;
		x0 = x0 < 0 ? 0 : x0;
		y0 = y0 < 0 ? 0 : y0;
		x1 = x1 > W - 1 ? W - 1 : x1;
		y1 = y1 > H - 1 ? H - 1 : y1;
		const float ia = 1.0f / area;
		for (int y = y0; y <= y1; y++) {
			for (int x = x0; x <= x1; x++) {
				const float px = (float)x, py = (float)y;
				float w0 = ((bx - px) * (cyp - py) - (by - py) * (cxp - px)) * ia;
				float w1 = ((cxp - px) * (ay - py) - (cyp - py) * (ax - px)) * ia;
				float w2 = 1.0f - w0 - w1;
				// Top-left-ish rule: include edges with a tiny epsilon toward one side only.
				if (w0 < -1e-6f || w1 < -1e-6f || w2 < -1e-6f)
					continue;
				const float u = a->u * w0 + b->u * w1 + c->u * w2;
				const float vv = a->v * w0 + b->v * w1 + c->v * w2;
				float tex[4];
				sample(u, vv, tex);
				const float al = (a->a * w0 + b->a * w1 + c->a * w2) * tex[0];
				if (al <= 0.0f)
					continue;
				const float r = (a->r * w0 + b->r * w1 + c->r * w2) * tex[1];
				const float g = (a->g * w0 + b->g * w1 + c->g * w2) * tex[2];
				const float bb = (a->b * w0 + b->b * w1 + c->b * w2) * tex[3];
				const float k = al > 1.0f ? 1.0f : al;
				float *d = g_fb[y][x];
				d[0] = d[0] * (1.0f - k) + (r > 1 ? 1 : r < 0 ? 0 : r) * k;
				d[1] = d[1] * (1.0f - k) + (g > 1 ? 1 : g < 0 ? 0 : g) * k;
				d[2] = d[2] * (1.0f - k) + (bb > 1 ? 1 : bb < 0 ? 0 : bb) * k;
			}
		}
	}
}

int raster_write_ppm(const char *path)
{
	FILE *f = fopen(path, "wb");
	if (!f)
		return -1;
	fprintf(f, "P6\n%d %d\n255\n", W, H);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			for (int ch = 0; ch < 3; ch++) {
				const float c = g_fb[y][x][ch];
				fputc((int)((c < 0 ? 0 : c > 1 ? 1 : c) * 255.0f + 0.5f), f);
			}
	fclose(f);
	return 0;
}
