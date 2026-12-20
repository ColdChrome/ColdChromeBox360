#include "renderer.h"

#include <math.h>
#include <string.h>

#include "../core/cc_log.h"
#include "../core/cc_platform.h"
#include "atlas.h"

#if CC_TARGET_XBOX360
#include "coldchromebox360_shaders.h"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"
#endif

#define CC_PI 3.14159265358979f

enum {
	MAX_PATH = 512, // points in one outline (a rounded rect is at most 4 * 25)
};

// --- CPU staging batch (platform independent) ---------------------------------------------------

static cc_vertex_t g_batch[CC_R_BATCH_VERTICES];
CC_STATIC_ASSERT(CC_R_BATCH_VERTICES % 3 == 0 && CC_R_BATCH_VERTICES <= 65535, "whole triangles, one xsdk_gpu_draw");
static uint32_t g_batch_count;    // vertices waiting for the next flush
static uint32_t g_frame_vertices; // vertices already flushed this frame
static uint32_t g_width = CC_SCREEN_W;
static uint32_t g_height = CC_SCREEN_H;
static cc_r_stats_t g_stats;
// Layer transform and opacity.
static float g_m[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
static bool g_identity = true;
static float g_alpha = 1.0f;
// Clip stack (screen pixels, x0 y0 x1 y1).
static float g_clip[CC_R_CLIP_DEPTH + 1][4];
static uint32_t g_clip_depth;
// Atlas texel centre of the white block (what untextured geometry samples).
static float g_white_u, g_white_v;

// Active recording (cc_r_record_begin), or NULL.
static cc_r_recording_t *g_rec;

static void backend_flush(const cc_vertex_t *vertices, uint32_t count);
static void backend_scissor(const float clip[4]);

static inline void emit(float x, float y, float u, float v, cc_color_t c)
{
	if (g_rec) {
		// reserve() has checked the room.
		cc_vertex_t *rv = &g_rec->vertices[g_rec->count++];
		rv->x = x;
		rv->y = y;
		rv->u = u;
		rv->v = v;
		rv->r = c.r;
		rv->g = c.g;
		rv->b = c.b;
		rv->a = c.a;
		return;
	}
	if (!g_identity) {
		const float w = g_m[6] * x + g_m[7] * y + g_m[8];
		const float iw = w > 1e-4f ? 1.0f / w : 1e4f;
		const float tx = (g_m[0] * x + g_m[1] * y + g_m[2]) * iw;
		const float ty = (g_m[3] * x + g_m[4] * y + g_m[5]) * iw;
		x = tx;
		y = ty;
	}
	// D3D9-style pixel centres: a pixel's edges sit half a pixel up and left of its centre.
	cc_vertex_t *vx = &g_batch[g_batch_count++];
	vx->x = (x - 0.5f) * (2.0f / (float)CC_SCREEN_W) - 1.0f;
	vx->y = 1.0f - (y - 0.5f) * (2.0f / (float)CC_SCREEN_H);
	vx->u = u;
	vx->v = v;
	vx->r = c.r;
	vx->g = c.g;
	vx->b = c.b;
	vx->a = c.a * g_alpha;
}

static inline void emit_w(float x, float y, cc_color_t c)
{
	emit(x, y, g_white_u, g_white_v, c);
}

static bool reserve(uint32_t vertices)
{
	if (g_rec) {
		if (!g_rec->valid || g_rec->count + vertices > g_rec->capacity) {
			g_rec->valid = false;
			return false;
		}
		return true;
	}
	if (vertices > CC_R_BATCH_VERTICES) {
		g_stats.overflows++; // one primitive bigger than a draw: callers keep under this
		return false;
	}
	if (g_batch_count + vertices > CC_R_BATCH_VERTICES)
		cc_r_flush();
	if (g_frame_vertices + g_batch_count + vertices > CC_R_MAX_VERTICES) {
		g_stats.overflows++;
		return false;
	}
	return true;
}

void cc_r_flush(void)
{
	if (g_batch_count == 0)
		return;
	backend_flush(g_batch, g_batch_count);
	g_frame_vertices += g_batch_count;
	g_stats.vertices += g_batch_count;
	g_stats.draws++;
	g_batch_count = 0;
}

void cc_r_count_glyph(void)
{
	g_stats.glyphs++;
}

const cc_r_stats_t *cc_r_stats(void)
{
	return &g_stats;
}

static void frame_reset(void)
{
	g_batch_count = 0;
	g_frame_vertices = 0;
	memset(&g_stats, 0, sizeof g_stats);
	cc_r_reset_layer();
	g_clip_depth = 0;
	g_clip[0][0] = 0.0f;
	g_clip[0][1] = 0.0f;
	g_clip[0][2] = (float)CC_SCREEN_W;
	g_clip[0][3] = (float)CC_SCREEN_H;
	const cc_atlas_rect_t w = cc_atlas_sprite(CC_SPRITE_WHITE);
	g_white_u = ((float)w.x + (float)w.w * 0.5f) / CC_ATLAS_W;
	g_white_v = ((float)w.y + (float)w.h * 0.5f) / CC_ATLAS_H;
}

// --- Recordings ------------------------------------------------------------------------------------

void cc_r_record_begin(cc_r_recording_t *rec)
{
	rec->count = 0;
	rec->valid = rec->vertices != NULL && rec->capacity > 0;
	g_rec = rec;
}

void cc_r_record_end(void)
{
	g_rec = NULL;
}

void cc_r_replay(const cc_r_recording_t *rec, float dx, float dy)
{
	if (!rec->valid || rec->count == 0 || g_rec)
		return;
	// In pieces no larger than the batch, so a recording always fits whole triangles.
	for (uint32_t done = 0; done < rec->count;) {
		uint32_t n = rec->count - done;
		if (n > CC_R_BATCH_VERTICES)
			n = CC_R_BATCH_VERTICES;
		if (!reserve(n))
			return;
		const cc_vertex_t *v = rec->vertices + done;
		// An affine layer (no layer, the blade slides, the Quick Menu's zoom) folds the offset into
		// its constants: per vertex, two multiply-adds per axis and no divide.
		const bool affine = g_m[6] == 0.0f && g_m[7] == 0.0f && g_m[8] == 1.0f;
		if (affine) {
			const float kx = 2.0f / (float)CC_SCREEN_W, ky = 2.0f / (float)CC_SCREEN_H;
			// x' = m0 (x + dx) + m1 (y + dy) + m2, then NDC with D3D9 pixel centres (emit()).
			const float ax = g_m[0] * kx, bxy = g_m[1] * kx;
			const float cx = (g_m[0] * dx + g_m[1] * dy + g_m[2] - 0.5f) * kx - 1.0f;
			const float ay = g_m[4] * ky, byx = g_m[3] * ky;
			const float cy = 1.0f - (g_m[3] * dx + g_m[4] * dy + g_m[5] - 0.5f) * ky;
			const float alpha = g_alpha;
			cc_vertex_t *o = &g_batch[g_batch_count];
			for (uint32_t i = 0; i < n; i++) {
				o[i].x = v[i].x * ax + v[i].y * bxy + cx;
				o[i].y = cy - v[i].x * byx - v[i].y * ay;
				o[i].u = v[i].u;
				o[i].v = v[i].v;
				o[i].r = v[i].r;
				o[i].g = v[i].g;
				o[i].b = v[i].b;
				o[i].a = v[i].a * alpha;
			}
			g_batch_count += n;
		} else {
			for (uint32_t i = 0; i < n; i++) {
				const cc_color_t c = { v[i].r, v[i].g, v[i].b, v[i].a };
				emit(v[i].x + dx, v[i].y + dy, v[i].u, v[i].v, c);
			}
		}
		done += n;
	}
}

// --- Layer transform --------------------------------------------------------------------------------

void cc_r_set_transform(const float m[9])
{
	memcpy(g_m, m, sizeof g_m);
	g_identity = m[0] == 1.0f && m[1] == 0.0f && m[2] == 0.0f && m[3] == 0.0f && m[4] == 1.0f && m[5] == 0.0f &&
		m[6] == 0.0f && m[7] == 0.0f && m[8] == 1.0f;
}

void cc_r_get_transform(float m[9])
{
	memcpy(m, g_m, sizeof g_m);
}

void cc_r_set_alpha(float alpha)
{
	g_alpha = alpha < 0.0f ? 0.0f : alpha > 1.0f ? 1.0f : alpha;
}

float cc_r_alpha(void)
{
	return g_alpha;
}

void cc_r_set_layer(float offset_x, float offset_y, float alpha)
{
	const float m[9] = { 1, 0, offset_x, 0, 1, offset_y, 0, 0, 1 };
	cc_r_set_transform(m);
	cc_r_set_alpha(alpha);
}

void cc_r_set_layer_scaled(float pivot_x, float pivot_y, float scale, float offset_x, float offset_y, float alpha)
{
	const float m[9] = { scale, 0, pivot_x - pivot_x * scale + offset_x, 0, scale, pivot_y - pivot_y * scale + offset_y,
		0, 0, 1 };
	cc_r_set_transform(m);
	cc_r_set_alpha(alpha);
}

void cc_r_set_layer_swing(float axis_x, float angle, float distance, float offset_x, float alpha)
{
	// A layer point (x, y) rotates about the vertical line x = axis_x: dx = x - axis_x becomes
	// dx cos a across and dx sin a in depth. Perspective about the screen centre (cx, cy) with the
	// camera `distance` px away scales by D / (D + depth). In homogeneous 2D (w = 1 + dx sin a / D):
	//   x' w = x (cos a + cx sin a / D) + axis (1 - cos a) - cx axis sin a / D + offset
	//   y' w = y + cy sin a / D x - cy axis sin a / D
	const float cx = (float)CC_SCREEN_W * 0.5f, cy = (float)CC_SCREEN_H * 0.5f;
	const float c = cosf(angle), k = sinf(angle) / (distance > 1.0f ? distance : 1.0f);
	const float m[9] = {
		c + cx * k, 0.0f, axis_x * (1.0f - c) - cx * axis_x * k + offset_x,
		cy * k, 1.0f, -cy * axis_x * k,
		k, 0.0f, 1.0f - axis_x * k,
	};
	cc_r_set_transform(m);
	cc_r_set_alpha(alpha);
}

void cc_r_reset_layer(void)
{
	static const float id[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
	cc_r_set_transform(id);
	g_alpha = 1.0f;
}

// --- Clipping -----------------------------------------------------------------------------------------

void cc_r_push_clip(float x, float y, float w, float h)
{
	if (g_clip_depth >= CC_R_CLIP_DEPTH)
		return;
	cc_r_flush();
	const float *p = g_clip[g_clip_depth];
	float *c = g_clip[++g_clip_depth];
	c[0] = x > p[0] ? x : p[0];
	c[1] = y > p[1] ? y : p[1];
	c[2] = x + w < p[2] ? x + w : p[2];
	c[3] = y + h < p[3] ? y + h : p[3];
	if (c[2] < c[0])
		c[2] = c[0];
	if (c[3] < c[1])
		c[3] = c[1];
	backend_scissor(c);
}

void cc_r_pop_clip(void)
{
	if (g_clip_depth == 0)
		return;
	cc_r_flush();
	g_clip_depth--;
	backend_scissor(g_clip[g_clip_depth]);
}

void cc_r_current_clip(float out[4])
{
	memcpy(out, g_clip[g_clip_depth], 4 * sizeof(float));
}

// --- Gradients ----------------------------------------------------------------------------------------

cc_grad_t cc_grad_solid(cc_color_t c)
{
	cc_grad_t g;
	memset(&g, 0, sizeof g);
	g.n = 1;
	g.col[0] = c;
	return g;
}

cc_grad_t cc_grad2(cc_color_t a, cc_color_t b)
{
	cc_grad_t g;
	memset(&g, 0, sizeof g);
	g.n = 2;
	g.pos[1] = 1.0f;
	g.col[0] = a;
	g.col[1] = b;
	return g;
}

cc_grad_t cc_grad3(cc_color_t a, float mid_pos, cc_color_t mid, cc_color_t b)
{
	cc_grad_t g = cc_grad2(a, b);
	cc_grad_add(&g, mid_pos, mid);
	return g;
}

void cc_grad_add(cc_grad_t *g, float pos, cc_color_t c)
{
	if (g->n >= CC_GRAD_MAX_STOPS)
		return;
	uint32_t i = g->n;
	while (i > 0 && g->pos[i - 1] > pos) {
		g->pos[i] = g->pos[i - 1];
		g->col[i] = g->col[i - 1];
		i--;
	}
	g->pos[i] = pos;
	g->col[i] = c;
	g->n++;
}

cc_color_t cc_grad_eval(const cc_grad_t *g, float t)
{
	if (g->n <= 1 || t <= g->pos[0])
		return g->col[0];
	for (uint32_t i = 1; i < g->n; i++) {
		if (t <= g->pos[i]) {
			const float span = g->pos[i] - g->pos[i - 1];
			return cc_color_lerp(g->col[i - 1], g->col[i], span > 1e-6f ? (t - g->pos[i - 1]) / span : 1.0f);
		}
	}
	return g->col[g->n - 1];
}

// --- Filled outlines ------------------------------------------------------------------------------------

typedef struct {
	const cc_grad_t *g;
	float ox, oy;   // axis origin (pos 0)
	float dx, dy;   // axis direction scaled by 1 / length^2
} axis_t;

static inline float axis_t_of(const axis_t *a, float x, float y)
{
	return (x - a->ox) * a->dx + (y - a->oy) * a->dy;
}

static inline cc_color_t axis_col(const axis_t *a, float x, float y)
{
	return cc_grad_eval(a->g, axis_t_of(a, x, y));
}

static axis_t make_axis(const cc_grad_t *g, float x0, float y0, float x1, float y1)
{
	axis_t a = { g, x0, y0, 0.0f, 0.0f };
	const float ax = x1 - x0, ay = y1 - y0, l2 = ax * ax + ay * ay;
	if (l2 > 1e-9f) {
		a.dx = ax / l2;
		a.dy = ay / l2;
	}
	return a;
}

// Keeps the part of polygon `in` where s * (t(p) - t0) >= 0; returns the new count.
static uint32_t clip_half(const float *in, uint32_t n, float *out, const axis_t *a, float t0, float s)
{
	uint32_t m = 0;
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t j = (i + 1) % n;
		const float pi = s * (axis_t_of(a, in[2 * i], in[2 * i + 1]) - t0);
		const float pj = s * (axis_t_of(a, in[2 * j], in[2 * j + 1]) - t0);
		if (pi >= 0.0f) {
			out[2 * m] = in[2 * i];
			out[2 * m + 1] = in[2 * i + 1];
			m++;
		}
		if ((pi >= 0.0f) != (pj >= 0.0f)) {
			const float k = pi / (pi - pj);
			out[2 * m] = in[2 * i] + (in[2 * j] - in[2 * i]) * k;
			out[2 * m + 1] = in[2 * i + 1] + (in[2 * j + 1] - in[2 * i + 1]) * k;
			m++;
		}
	}
	return m;
}

static void fan(const float *p, uint32_t n, const axis_t *a)
{
	if (n < 3 || !reserve((n - 2) * 3))
		return;
	const cc_color_t c0 = axis_col(a, p[0], p[1]);
	for (uint32_t i = 1; i + 1 < n; i++) {
		emit_w(p[0], p[1], c0);
		emit_w(p[2 * i], p[2 * i + 1], axis_col(a, p[2 * i], p[2 * i + 1]));
		emit_w(p[2 * i + 2], p[2 * i + 3], axis_col(a, p[2 * i + 2], p[2 * i + 3]));
	}
}

// Fills a convex polygon, split into slabs at every gradient stop inside it so each slab is exactly
// linear (what the GPU interpolates).
static void fill_convex(const float *p, uint32_t n, const axis_t *a)
{
	if (n < 3)
		return;
	float tmin = 1e30f, tmax = -1e30f;
	for (uint32_t i = 0; i < n; i++) {
		const float t = axis_t_of(a, p[2 * i], p[2 * i + 1]);
		tmin = t < tmin ? t : tmin;
		tmax = t > tmax ? t : tmax;
	}
	float cuts[CC_GRAD_MAX_STOPS + 2];
	uint32_t nc = 0;
	if (a->g->n > 1)
		for (uint32_t i = 0; i < a->g->n; i++)
			if (a->g->pos[i] > tmin + 1e-5f && a->g->pos[i] < tmax - 1e-5f &&
				(nc == 0 || a->g->pos[i] > cuts[nc - 1] + 1e-5f))
				cuts[nc++] = a->g->pos[i];
	if (nc == 0) {
		fan(p, n, a);
		return;
	}
	static float s0[2 * (MAX_PATH + 16)], s1[2 * (MAX_PATH + 16)];
	for (uint32_t k = 0; k <= nc; k++) {
		uint32_t m = n;
		const float *src = p;
		if (k > 0) {
			m = clip_half(src, m, s0, a, cuts[k - 1], 1.0f);
			src = s0;
		}
		if (k < nc) {
			m = clip_half(src, m, s1, a, cuts[k], -1.0f);
			src = s1;
		}
		fan(src, m, a);
	}
}

// Outline with per-point outward unit normals: fills the polygon inset by feather/2 and adds a ring
// out to +feather/2 that fades to transparent - the anti-aliased edge.
static void fill_path(const float *p, const float *nrm, uint32_t n, const axis_t *a, float feather)
{
	if (n < 3)
		return;
	if (feather <= 0.0f) {
		fill_convex(p, n, a);
		return;
	}
	static float inner[2 * MAX_PATH], outer[2 * MAX_PATH];
	const float h = feather * 0.5f;
	for (uint32_t i = 0; i < n; i++) {
		inner[2 * i] = p[2 * i] - nrm[2 * i] * h;
		inner[2 * i + 1] = p[2 * i + 1] - nrm[2 * i + 1] * h;
		outer[2 * i] = p[2 * i] + nrm[2 * i] * h;
		outer[2 * i + 1] = p[2 * i + 1] + nrm[2 * i + 1] * h;
	}
	fill_convex(inner, n, a);
	if (!reserve(n * 6))
		return;
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t j = (i + 1) % n;
		const cc_color_t ci = axis_col(a, inner[2 * i], inner[2 * i + 1]);
		const cc_color_t cj = axis_col(a, inner[2 * j], inner[2 * j + 1]);
		const cc_color_t oi = cc_color_alpha(axis_col(a, outer[2 * i], outer[2 * i + 1]), 0.0f);
		const cc_color_t oj = cc_color_alpha(axis_col(a, outer[2 * j], outer[2 * j + 1]), 0.0f);
		emit_w(inner[2 * i], inner[2 * i + 1], ci);
		emit_w(inner[2 * j], inner[2 * j + 1], cj);
		emit_w(outer[2 * j], outer[2 * j + 1], oj);
		emit_w(inner[2 * i], inner[2 * i + 1], ci);
		emit_w(outer[2 * j], outer[2 * j + 1], oj);
		emit_w(outer[2 * i], outer[2 * i + 1], oi);
	}
}

// Vertex normals of a polygon (either winding), miter-scaled so offsets keep edges parallel.
static void poly_normals(const float *p, uint32_t n, float *nrm)
{
	float area = 0.0f;
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t j = (i + 1) % n;
		area += p[2 * i] * p[2 * j + 1] - p[2 * j] * p[2 * i + 1];
	}
	const float s = area > 0.0f ? 1.0f : -1.0f; // area > 0: clockwise on screen (y down)
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t pi = (i + n - 1) % n, ni = (i + 1) % n;
		float e0x = p[2 * i] - p[2 * pi], e0y = p[2 * i + 1] - p[2 * pi + 1];
		float e1x = p[2 * ni] - p[2 * i], e1y = p[2 * ni + 1] - p[2 * i + 1];
		float l0 = sqrtf(e0x * e0x + e0y * e0y), l1 = sqrtf(e1x * e1x + e1y * e1y);
		l0 = l0 > 1e-6f ? l0 : 1.0f;
		l1 = l1 > 1e-6f ? l1 : 1.0f;
		// Outward normal of a clockwise (screen) edge (ex, ey) is (-ey, ex).
		const float n0x = -e0y / l0 * s, n0y = e0x / l0 * s;
		const float n1x = -e1y / l1 * s, n1y = e1x / l1 * s;
		float mx = n0x + n1x, my = n0y + n1y;
		const float ml = sqrtf(mx * mx + my * my);
		if (ml < 1e-6f) {
			nrm[2 * i] = n1x;
			nrm[2 * i + 1] = n1y;
			continue;
		}
		mx /= ml;
		my /= ml;
		float k = mx * n1x + my * n1y;
		k = k < 0.25f ? 4.0f : 1.0f / k;
		nrm[2 * i] = mx * k;
		nrm[2 * i + 1] = my * k;
	}
}

void cc_r_poly(const float *xy, uint32_t n, const cc_grad_t *g, float ax0, float ay0, float ax1, float ay1,
	float feather)
{
	if (n < 3 || n > MAX_PATH)
		return;
	static float nrm[2 * MAX_PATH];
	const axis_t a = make_axis(g, ax0, ay0, ax1, ay1);
	poly_normals(xy, n, nrm);
	fill_path(xy, nrm, n, &a, feather);
}

// Segments for an arc of radius r: chord error under ~0.3 px (below what the 1 px feather shows).
// The angular step 2 acos(1 - 0.3 / r) depends on r alone, and a frame asks for the same few radii
// thousands of times (every step pad's five rounded rects), so it is memoised: acosf is a libm call
// of ~100 cycles on Xenon, and this sits on the hottest path of the Sequencer page.
static float arc_step(float r)
{
	enum { STEP_CACHE = 64 };
	static float key[STEP_CACHE], val[STEP_CACHE];
	uint32_t bits;
	memcpy(&bits, &r, sizeof bits);
	const uint32_t slot = (bits ^ bits >> 11 ^ bits >> 19) & (STEP_CACHE - 1);
	if (key[slot] == r && val[slot] > 0.0f)
		return val[slot];
	const float step = 2.0f * acosf(1.0f - 0.3f / r);
	key[slot] = r;
	val[slot] = step;
	return step;
}

static uint32_t arc_segments(float r, float sweep)
{
	if (!(r > 0.6f)) // also NaN
		return 1;
	const float q = sweep / arc_step(r);
	if (!(q < 32.0f)) // also NaN / inf
		return 32;
	uint32_t n = (uint32_t)ceilf(q);
	return n < 2 ? 2 : n;
}

// cos / sin of s / n * (pi / 2) for every quarter-circle subdivision n = 1..32 (rounded-rect corners
// start at multiples of pi / 2, so each corner is this table with its signs and axes swapped). Built
// once; replaces two libm calls a corner point.
enum { QUARTER_MAX = 32 };
static float g_quarter_cs[QUARTER_MAX + 1][QUARTER_MAX + 1][2];
static bool g_quarter_ready;

static void quarter_table_build(void)
{
	for (uint32_t n = 1; n <= QUARTER_MAX; n++)
		for (uint32_t i = 0; i <= n; i++) {
			const double a = (double)i / (double)n * (0.5 * 3.14159265358979323846);
			g_quarter_cs[n][i][0] = (float)cos(a);
			g_quarter_cs[n][i][1] = (float)sin(a);
		}
	g_quarter_ready = true;
}

// n + 1 points of cos / sin from a0 in n equal steps to a1, by rotation (one cos and sin a call, in
// double so 512 steps stay exact to float precision).
static void sincos_steps(float a0, float a1, uint32_t n, float *cs, float *sn)
{
	const double d = n ? ((double)a1 - (double)a0) / (double)n : 0.0;
	const double cd = cos(d), sd = sin(d);
	double c = cos((double)a0), si = sin((double)a0);
	for (uint32_t i = 0; i <= n; i++) {
		cs[i] = (float)c;
		sn[i] = (float)si;
		const double nc = c * cd - si * sd;
		si = si * cd + c * sd;
		c = nc;
	}
}

// Rounded-rect outline, clockwise on screen from the top-left corner, with analytic normals.
static uint32_t rrect_path(float x, float y, float w, float h, const float radii[4], float *p, float *nrm)
{
	const float maxr = (w < h ? w : h) * 0.5f;
	float r[4];
	for (int i = 0; i < 4; i++)
		r[i] = radii[i] < 0.0f ? 0.0f : radii[i] > maxr ? maxr : radii[i];
	const float cx[4] = { x + r[0], x + w - r[1], x + w - r[2], x + r[3] };
	const float cy[4] = { y + r[0], y + r[1], y + h - r[2], y + h - r[3] };
	const float sx[4] = { -1, 1, 1, -1 }, sy[4] = { -1, -1, 1, 1 };
	uint32_t n = 0;
	for (int c = 0; c < 4; c++) {
		if (r[c] < 0.5f) {
			// Square corner: one point, diagonal miter normal.
			p[2 * n] = c == 0 || c == 3 ? x : x + w;
			p[2 * n + 1] = c < 2 ? y : y + h;
			nrm[2 * n] = sx[c];
			nrm[2 * n + 1] = sy[c];
			n++;
			continue;
		}
		const uint32_t seg = arc_segments(r[c], 0.5f * CC_PI);
		if (!g_quarter_ready)
			quarter_table_build();
		for (uint32_t s = 0; s <= seg; s++) {
			// Corner c runs from angle (c + 2) * pi / 2 (TL = pi, TR = 3pi/2, BR = 0, BL = pi/2).
			const float qc = g_quarter_cs[seg][s][0], qs = g_quarter_cs[seg][s][1];
			const float ca = c == 0 ? -qc : c == 1 ? qs : c == 2 ? qc : -qs;
			const float sa = c == 0 ? -qs : c == 1 ? -qc : c == 2 ? qs : qc;
			p[2 * n] = cx[c] + ca * r[c];
			p[2 * n + 1] = cy[c] + sa * r[c];
			nrm[2 * n] = ca;
			nrm[2 * n + 1] = sa;
			n++;
		}
	}
	return n;
}

static axis_t box_axis(const cc_grad_t *g, float x, float y, float w, float h, float angle_deg)
{
	// 90 (top to bottom) and 0 (left to right) are nearly every call: exact, without libm.
	float dx, dy;
	if (angle_deg == 90.0f) {
		dx = 0.0f;
		dy = 1.0f;
	} else if (angle_deg == 0.0f) {
		dx = 1.0f;
		dy = 0.0f;
	} else {
		const float a = angle_deg * (CC_PI / 180.0f);
		dx = cosf(a);
		dy = sinf(a);
	}
	const float e = fabsf(dx) * w * 0.5f + fabsf(dy) * h * 0.5f;
	const float mx = x + w * 0.5f, my = y + h * 0.5f;
	return make_axis(g, mx - dx * e, my - dy * e, mx + dx * e, my + dy * e);
}

void cc_r_rrect4(float x, float y, float w, float h, const float radii[4], const cc_grad_t *g, float angle_deg)
{
	if (w <= 0.0f || h <= 0.0f)
		return;
	static float p[2 * MAX_PATH], nrm[2 * MAX_PATH];
	const uint32_t n = rrect_path(x, y, w, h, radii, p, nrm);
	const axis_t a = box_axis(g, x, y, w, h, angle_deg);
	fill_path(p, nrm, n, &a, w < 2.0f || h < 2.0f ? 0.0f : 1.0f);
}

void cc_r_rrect_g(float x, float y, float w, float h, float radius, const cc_grad_t *g)
{
	const float r[4] = { radius, radius, radius, radius };
	cc_r_rrect4(x, y, w, h, r, g, 90.0f);
}

void cc_r_rrect(float x, float y, float w, float h, float radius, cc_color_t top, cc_color_t bottom)
{
	const cc_grad_t g = cc_grad2(top, bottom);
	cc_r_rrect_g(x, y, w, h, radius, &g);
}

// Axis-aligned rectangles stay hard-edged: they sit on whole pixels in the layouts, and a feather
// would blur a 1 px rule into two half-strength pixels.
static void rect_grad(float x, float y, float w, float h, cc_color_t c0, cc_color_t c1, bool vertical)
{
	if (w <= 0.0f || h <= 0.0f || !reserve(6))
		return;
	const cc_color_t tl = c0, tr = vertical ? c0 : c1, br = c1, bl = vertical ? c1 : c0;
	emit_w(x, y, tl);
	emit_w(x + w, y, tr);
	emit_w(x + w, y + h, br);
	emit_w(x, y, tl);
	emit_w(x + w, y + h, br);
	emit_w(x, y + h, bl);
}

void cc_r_rect(float x, float y, float w, float h, cc_color_t color)
{
	rect_grad(x, y, w, h, color, color, true);
}

void cc_r_rect_vgrad(float x, float y, float w, float h, cc_color_t top, cc_color_t bottom)
{
	rect_grad(x, y, w, h, top, bottom, true);
}

void cc_r_rect_hgrad(float x, float y, float w, float h, cc_color_t left, cc_color_t right)
{
	rect_grad(x, y, w, h, left, right, false);
}

// A band between offsets d0 < d1 along the normals of a closed path (or open when `closed` is
// false), with feathered edges.
static void band(const float *p, const float *nrm, uint32_t n, bool closed, float d0, float d1, const axis_t *a)
{
	const float th = d1 - d0;
	float fade = 1.0f;
	float i0 = d0 + 0.5f, i1 = d1 - 0.5f;
	if (th < 1.0f) {
		// Thinner than a pixel: a 1 px band at reduced opacity reads as the right weight.
		fade = th;
		const float mid = (d0 + d1) * 0.5f;
		i0 = mid;
		i1 = mid;
	}
	const float o0 = i0 - 1.0f, o1 = i1 + 1.0f;
	const uint32_t edges = closed ? n : n - 1;
	if (!reserve(edges * 18))
		return;
	// Polylines, arcs and strokes are nearly always one colour: skip the 8 gradient lookups an edge.
	const bool solid = a->g->n <= 1;
	const cc_color_t solid_c = a->g->col[0];
	for (uint32_t i = 0; i < edges; i++) {
		const uint32_t j = (i + 1) % n;
		const float px[2] = { p[2 * i], p[2 * j] }, py[2] = { p[2 * i + 1], p[2 * j + 1] };
		const float nx[2] = { nrm[2 * i], nrm[2 * j] }, ny[2] = { nrm[2 * i + 1], nrm[2 * j + 1] };
		const float ds[4] = { o0, i0, i1, o1 };
		float vx[2][4], vy[2][4];
		cc_color_t vc[2][4];
		for (int k = 0; k < 2; k++)
			for (int l = 0; l < 4; l++) {
				vx[k][l] = px[k] + nx[k] * ds[l];
				vy[k][l] = py[k] + ny[k] * ds[l];
				vc[k][l] = cc_color_alpha(solid ? solid_c : axis_col(a, vx[k][l], vy[k][l]),
					(l == 0 || l == 3) ? 0.0f : fade);
			}
		for (int l = 0; l < 3; l++) {
			if (l == 1 && i1 <= i0)
				continue;
			emit_w(vx[0][l], vy[0][l], vc[0][l]);
			emit_w(vx[1][l], vy[1][l], vc[1][l]);
			emit_w(vx[1][l + 1], vy[1][l + 1], vc[1][l + 1]);
			emit_w(vx[0][l], vy[0][l], vc[0][l]);
			emit_w(vx[1][l + 1], vy[1][l + 1], vc[1][l + 1]);
			emit_w(vx[0][l + 1], vy[0][l + 1], vc[0][l + 1]);
		}
	}
}

void cc_r_rrect_stroke_g(float x, float y, float w, float h, float radius, float thickness, const cc_grad_t *g)
{
	if (w <= 0.0f || h <= 0.0f || thickness <= 0.0f)
		return;
	static float p[2 * MAX_PATH], nrm[2 * MAX_PATH];
	// Centre line of the band, inset by half the thickness.
	const float t2 = thickness * 0.5f;
	const float r = radius - t2 > 0.0f ? radius - t2 : 0.0f;
	const float radii[4] = { r, r, r, r };
	const uint32_t n = rrect_path(x + t2, y + t2, w - thickness, h - thickness, radii, p, nrm);
	const axis_t a = box_axis(g, x, y, w, h, 90.0f);
	band(p, nrm, n, true, -t2, t2, &a);
}

void cc_r_rrect_stroke(float x, float y, float w, float h, float radius, float thickness, cc_color_t color)
{
	const cc_grad_t g = cc_grad_solid(color);
	cc_r_rrect_stroke_g(x, y, w, h, radius, thickness, &g);
}

static uint32_t circle_path(float cx, float cy, float rx, float ry, float *p, float *nrm)
{
	const float r = rx > ry ? rx : ry;
	uint32_t n = arc_segments(r, 2.0f * CC_PI) * 1;
	n = n < 12 ? 12 : n > MAX_PATH ? MAX_PATH : n;
	static float cs[MAX_PATH + 1], sn[MAX_PATH + 1];
	sincos_steps(0.0f, 2.0f * CC_PI, n, cs, sn);
	for (uint32_t i = 0; i < n; i++) {
		const float ca = cs[i], sa = sn[i];
		p[2 * i] = cx + ca * rx;
		p[2 * i + 1] = cy + sa * ry;
		// Ellipse normal, normalised.
		float nx = ca * ry, ny = sa * rx;
		const float l = sqrtf(nx * nx + ny * ny);
		nrm[2 * i] = nx / l;
		nrm[2 * i + 1] = ny / l;
	}
	return n;
}

void cc_r_ellipse(float cx, float cy, float rx, float ry, const cc_grad_t *g, float angle_deg)
{
	if (rx <= 0.0f || ry <= 0.0f)
		return;
	static float p[2 * MAX_PATH], nrm[2 * MAX_PATH];
	const uint32_t n = circle_path(cx, cy, rx, ry, p, nrm);
	const axis_t a = box_axis(g, cx - rx, cy - ry, 2.0f * rx, 2.0f * ry, angle_deg);
	fill_path(p, nrm, n, &a, rx < 1.0f || ry < 1.0f ? 0.0f : 1.0f);
}

void cc_r_disc_lin(float cx, float cy, float radius, const cc_grad_t *g, float angle_deg)
{
	cc_r_ellipse(cx, cy, radius, radius, g, angle_deg);
}

void cc_r_disc(float cx, float cy, float radius, const cc_grad_t *radial)
{
	if (radius <= 0.0f)
		return;
	uint32_t n = arc_segments(radius, 2.0f * CC_PI);
	n = n < 12 ? 12 : n > 128 ? 128 : n;
	// Ring radii: every stop inside, then the rim (feathered by 1 px).
	float rr[CC_GRAD_MAX_STOPS + 2];
	uint32_t nr = 0;
	for (uint32_t i = 0; i < radial->n; i++)
		if (radial->pos[i] > 0.0f && radial->pos[i] < 1.0f && (nr == 0 || radial->pos[i] > rr[nr - 1]))
			rr[nr++] = radial->pos[i];
	rr[nr++] = 1.0f;
	const float inner_rim = radius > 1.0f ? (radius - 0.5f) / radius : 1.0f;
	if (!reserve(n * 3 + nr * n * 6 + n * 6))
		return;
	static float cs[129], sn[129];
	sincos_steps(0.0f, 2.0f * CC_PI, n, cs, sn);
	for (uint32_t i = 0; i < n; i++) {
		const float c0 = cs[i], s0 = sn[i], c1 = cs[i + 1], s1 = sn[i + 1];
		float prev = 0.0f;
		for (uint32_t k = 0; k < nr; k++) {
			float t = rr[k] < 1.0f ? rr[k] : inner_rim;
			if (t < prev)
				t = prev;
			const cc_color_t cp = cc_grad_eval(radial, prev), ct = cc_grad_eval(radial, t);
			const float r0 = prev * radius, r1 = t * radius;
			if (k == 0) {
				emit_w(cx, cy, cp);
				emit_w(cx + c0 * r1, cy + s0 * r1, ct);
				emit_w(cx + c1 * r1, cy + s1 * r1, ct);
			} else {
				emit_w(cx + c0 * r0, cy + s0 * r0, cp);
				emit_w(cx + c1 * r0, cy + s1 * r0, cp);
				emit_w(cx + c1 * r1, cy + s1 * r1, ct);
				emit_w(cx + c0 * r0, cy + s0 * r0, cp);
				emit_w(cx + c1 * r1, cy + s1 * r1, ct);
				emit_w(cx + c0 * r1, cy + s0 * r1, ct);
			}
			prev = t;
		}
		// Feathered rim.
		const float ri = prev * radius, ro = radius + 0.5f;
		const cc_color_t ci = cc_grad_eval(radial, prev), co = cc_color_alpha(cc_grad_eval(radial, 1.0f), 0.0f);
		emit_w(cx + c0 * ri, cy + s0 * ri, ci);
		emit_w(cx + c1 * ri, cy + s1 * ri, ci);
		emit_w(cx + c1 * ro, cy + s1 * ro, co);
		emit_w(cx + c0 * ri, cy + s0 * ri, ci);
		emit_w(cx + c1 * ro, cy + s1 * ro, co);
		emit_w(cx + c0 * ro, cy + s0 * ro, co);
	}
}

void cc_r_circle(float cx, float cy, float radius, cc_color_t inner, cc_color_t outer)
{
	const cc_grad_t g = cc_grad2(inner, outer);
	cc_r_disc(cx, cy, radius, &g);
}

void cc_r_arc_g(float cx, float cy, float r_in, float r_out, float a0, float a1, cc_color_t c0, cc_color_t c1)
{
	if (r_out <= r_in || a1 == a0)
		return;
	static float p[2 * MAX_PATH], nrm[2 * MAX_PATH];
	const float rm = (r_in + r_out) * 0.5f;
	uint32_t n = arc_segments(r_out, fabsf(a1 - a0)) + 1;
	n = n > MAX_PATH ? MAX_PATH : n;
	// Colour runs along the arc: a gradient axis can't express that, so draw per-segment solid
	// colours by splitting into chunks.
	const uint32_t chunks = (c0.r == c1.r && c0.g == c1.g && c0.b == c1.b && c0.a == c1.a) ? 1 : n - 1;
	// The n points from a0 to a1 (chunk c spans points c and c + 1 when coloured per segment).
	static float cs[MAX_PATH + 1], sn[MAX_PATH + 1];
	sincos_steps(a0, a1, n - 1, cs, sn);
	for (uint32_t c = 0; c < chunks; c++) {
		const uint32_t m = chunks == 1 ? n : 2;
		for (uint32_t i = 0; i < m; i++) {
			const uint32_t k = chunks == 1 ? i : c + i;
			p[2 * i] = cx + cs[k] * rm;
			p[2 * i + 1] = cy + sn[k] * rm;
			nrm[2 * i] = cs[k];
			nrm[2 * i + 1] = sn[k];
		}
		const cc_grad_t g = cc_grad_solid(cc_color_lerp(c0, c1, ((float)c + 0.5f) / (float)chunks));
		const axis_t ax = make_axis(&g, 0, 0, 1, 0);
		band(p, nrm, m, false, r_in - rm, r_out - rm, &ax);
	}
}

void cc_r_arc(float cx, float cy, float r_in, float r_out, float a0, float a1, cc_color_t color)
{
	cc_r_arc_g(cx, cy, r_in, r_out, a0, a1, color, color);
}

void cc_r_ring(float cx, float cy, float r_in, float r_out, float a0, float a1, cc_color_t color)
{
	cc_r_arc(cx, cy, r_in, r_out, a0, a1, color);
}

void cc_r_line(float x0, float y0, float x1, float y1, float thickness, cc_color_t color)
{
	const float pts[4] = { x0, y0, x1, y1 };
	cc_r_polyline(pts, 2, thickness, color);
}

void cc_r_polyline(const float *xy, uint32_t n, float thickness, cc_color_t color)
{
	if (n < 2 || n > MAX_PATH)
		return;
	static float nrm[2 * MAX_PATH];
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t pi = i > 0 ? i - 1 : i, ni = i + 1 < n ? i + 1 : i;
		float e0x = xy[2 * i] - xy[2 * pi], e0y = xy[2 * i + 1] - xy[2 * pi + 1];
		float e1x = xy[2 * ni] - xy[2 * i], e1y = xy[2 * ni + 1] - xy[2 * i + 1];
		float l0 = sqrtf(e0x * e0x + e0y * e0y), l1 = sqrtf(e1x * e1x + e1y * e1y);
		if (l0 < 1e-6f) {
			e0x = e1x;
			e0y = e1y;
			l0 = l1;
		}
		if (l1 < 1e-6f) {
			e1x = e0x;
			e1y = e0y;
			l1 = l0;
		}
		if (l0 < 1e-6f) {
			nrm[2 * i] = 0.0f;
			nrm[2 * i + 1] = 1.0f;
			continue;
		}
		const float n0x = -e0y / l0, n0y = e0x / l0, n1x = -e1y / l1, n1y = e1x / l1;
		float mx = n0x + n1x, my = n0y + n1y;
		const float ml = sqrtf(mx * mx + my * my);
		if (ml < 1e-6f) {
			nrm[2 * i] = n1x;
			nrm[2 * i + 1] = n1y;
			continue;
		}
		mx /= ml;
		my /= ml;
		float k = mx * n1x + my * n1y;
		k = k < 0.3f ? 3.3f : 1.0f / k;
		nrm[2 * i] = mx * k;
		nrm[2 * i + 1] = my * k;
	}
	const cc_grad_t g = cc_grad_solid(color);
	const axis_t a = make_axis(&g, 0, 0, 1, 0);
	band(xy, nrm, n, false, -thickness * 0.5f, thickness * 0.5f, &a);
}

void cc_r_tri(float x0, float y0, cc_color_t c0, float x1, float y1, cc_color_t c1, float x2, float y2, cc_color_t c2)
{
	if (!reserve(3))
		return;
	emit_w(x0, y0, c0);
	emit_w(x1, y1, c1);
	emit_w(x2, y2, c2);
}

void cc_r_quad(const float xy[8], const cc_color_t c[4])
{
	if (!reserve(6))
		return;
	emit_w(xy[0], xy[1], c[0]);
	emit_w(xy[2], xy[3], c[1]);
	emit_w(xy[4], xy[5], c[2]);
	emit_w(xy[0], xy[1], c[0]);
	emit_w(xy[4], xy[5], c[2]);
	emit_w(xy[6], xy[7], c[3]);
}

void cc_r_area(const float *xy, uint32_t n, float base_y, cc_color_t top, cc_color_t bottom)
{
	if (n < 2 || !reserve((n - 1) * 6))
		return;
	for (uint32_t i = 0; i + 1 < n; i++) {
		emit_w(xy[2 * i], xy[2 * i + 1], top);
		emit_w(xy[2 * i + 2], xy[2 * i + 3], top);
		emit_w(xy[2 * i + 2], base_y, bottom);
		emit_w(xy[2 * i], xy[2 * i + 1], top);
		emit_w(xy[2 * i + 2], base_y, bottom);
		emit_w(xy[2 * i], base_y, bottom);
	}
}

static inline cc_color_t mul(cc_color_t a, cc_color_t b)
{
	const cc_color_t c = { a.r * b.r, a.g * b.g, a.b * b.b, a.a * b.a };
	return c;
}

void cc_r_yspan(const float *ys, const float *xl, const float *xr, uint32_t n, const cc_grad_t *across,
	const cc_grad_t *along)
{
	if (n < 1)
		return;
	const float y0 = ys[0], y1 = ys[n];
	const float iy = y1 > y0 ? 1.0f / (y1 - y0) : 0.0f;
	// Columns at every stop of `across` plus the two edges.
	float us[CC_GRAD_MAX_STOPS + 2];
	uint32_t nu = 0;
	us[nu++] = 0.0f;
	for (uint32_t k = 0; k < across->n; k++)
		if (across->pos[k] > us[nu - 1] + 1e-4f && across->pos[k] < 1.0f - 1e-4f)
			us[nu++] = across->pos[k];
	us[nu++] = 1.0f;
	if (!reserve(n * ((nu - 1) * 6 + 12)))
		return;
	for (uint32_t i = 0; i < n; i++) {
		const float ya = ys[i], yb = ys[i + 1];
		const cc_color_t ta = along ? cc_grad_eval(along, (ya - y0) * iy) : cc_rgb_hex(0xFFFFFF, 1.0f);
		const cc_color_t tb = along ? cc_grad_eval(along, (yb - y0) * iy) : cc_rgb_hex(0xFFFFFF, 1.0f);
		const float la = xl[i], lb = xl[i + 1], ra = xr[i], rb = xr[i + 1];
		for (uint32_t k = 0; k + 1 < nu; k++) {
			const float u0 = us[k], u1 = us[k + 1];
			const float xa0 = la + (ra - la) * u0, xa1 = la + (ra - la) * u1;
			const float xb0 = lb + (rb - lb) * u0, xb1 = lb + (rb - lb) * u1;
			const cc_color_t c0 = cc_grad_eval(across, u0), c1 = cc_grad_eval(across, u1);
			const cc_color_t a0 = mul(c0, ta), a1 = mul(c1, ta), b0 = mul(c0, tb), b1 = mul(c1, tb);
			emit_w(xa0, ya, a0);
			emit_w(xa1, ya, a1);
			emit_w(xb1, yb, b1);
			emit_w(xa0, ya, a0);
			emit_w(xb1, yb, b1);
			emit_w(xb0, yb, b0);
		}
		// 1 px fringes outside both edges.
		const cc_color_t lc_a = mul(cc_grad_eval(across, 0.0f), ta), lc_b = mul(cc_grad_eval(across, 0.0f), tb);
		const cc_color_t rc_a = mul(cc_grad_eval(across, 1.0f), ta), rc_b = mul(cc_grad_eval(across, 1.0f), tb);
		emit_w(la - 1.0f, ya, cc_color_alpha(lc_a, 0.0f));
		emit_w(la, ya, lc_a);
		emit_w(lb, yb, lc_b);
		emit_w(la - 1.0f, ya, cc_color_alpha(lc_a, 0.0f));
		emit_w(lb, yb, lc_b);
		emit_w(lb - 1.0f, yb, cc_color_alpha(lc_b, 0.0f));
		emit_w(ra, ya, rc_a);
		emit_w(ra + 1.0f, ya, cc_color_alpha(rc_a, 0.0f));
		emit_w(rb + 1.0f, yb, cc_color_alpha(rc_b, 0.0f));
		emit_w(ra, ya, rc_a);
		emit_w(rb + 1.0f, yb, cc_color_alpha(rc_b, 0.0f));
		emit_w(rb, yb, rc_b);
	}
}

// --- Sprites ----------------------------------------------------------------------------------------------

void cc_r_image_quad4(const float xy[8], float u0, float v0, float u1, float v1, const cc_color_t c[4])
{
	if (!reserve(6))
		return;
	const float iu = 1.0f / CC_ATLAS_W, iv = 1.0f / CC_ATLAS_H;
	u0 *= iu;
	u1 *= iu;
	v0 *= iv;
	v1 *= iv;
	emit(xy[0], xy[1], u0, v0, c[0]);
	emit(xy[2], xy[3], u1, v0, c[1]);
	emit(xy[4], xy[5], u1, v1, c[2]);
	emit(xy[0], xy[1], u0, v0, c[0]);
	emit(xy[4], xy[5], u1, v1, c[2]);
	emit(xy[6], xy[7], u0, v1, c[3]);
}

void cc_r_image_quad(const float xy[8], float u0, float v0, float u1, float v1, cc_color_t tint)
{
	const cc_color_t c[4] = { tint, tint, tint, tint };
	cc_r_image_quad4(xy, u0, v0, u1, v1, c);
}

void cc_r_image(float x, float y, float w, float h, float u0, float v0, float u1, float v1, cc_color_t tint)
{
	const float xy[8] = { x, y, x + w, y, x + w, y + h, x, y + h };
	cc_r_image_quad(xy, u0, v0, u1, v1, tint);
}

void cc_r_glow_disc(float cx, float cy, float radius, cc_color_t color)
{
	const cc_atlas_rect_t b = cc_atlas_sprite(CC_SPRITE_BLOB);
	cc_r_image(cx - radius, cy - radius, radius * 2.0f, radius * 2.0f, b.x, b.y, (float)(b.x + b.w),
		(float)(b.y + b.h), color);
}

void cc_r_glow(float x, float y, float w, float h, float radius, float spread, cc_color_t color)
{
	if (w <= 0.0f || h <= 0.0f || spread <= 0.0f)
		return;
	const cc_atlas_rect_t s = cc_atlas_sprite(CC_SPRITE_GLOWSQ);
	const float maxr = (w < h ? w : h) * 0.5f;
	const float r = radius < 0.0f ? 0.0f : radius > maxr ? maxr : radius;
	const float F = CC_GLOWSQ_FALLOFF, R = CC_GLOWSQ_RADIUS, N = CC_GLOWSQ_SIZE;
	const float sx[6] = { x - spread, x, x + r, x + w - r, x + w, x + w + spread };
	const float sy[6] = { y - spread, y, y + r, y + h - r, y + h, y + h + spread };
	const float tu[6] = { 0, F, F + R, N - F - R, N - F, N };
	for (int j = 0; j < 5; j++) {
		for (int i = 0; i < 5; i++) {
			if (sx[i + 1] <= sx[i] || sy[j + 1] <= sy[j])
				continue;
			cc_r_image(sx[i], sy[j], sx[i + 1] - sx[i], sy[j + 1] - sy[j], (float)s.x + tu[i], (float)s.y + tu[j],
				(float)s.x + tu[i + 1], (float)s.y + tu[j + 1], color);
		}
	}
}

// --- Backends ---------------------------------------------------------------------------------------------

#if CC_TARGET_XBOX360

enum {
	VERTEX_BYTES = sizeof(cc_vertex_t),
	REGION_BYTES = CC_R_MAX_VERTICES * VERTEX_BYTES,
	FENCE_TIMEOUT_MS = 1000,
};

CC_STATIC_ASSERT(sizeof(cc_vertex_t) == 32, "vertex layout must match ui.vert");

static const XsdkVertexElement k_layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_TEXCOORD, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 8 },
	{ .usage = XSDK_USAGE_COLOR, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 16 },
};

static XsdkShader g_vs;
static XsdkShader g_ps;
static XsdkBlendState g_blend;
static XsdkDepthStencilState g_depth;
static XsdkRasterState g_raster;
static XsdkTexture g_atlas;
static XsdkSamplerState g_sampler;
static volatile uint32_t *g_gpu_vertices; // CC_R_FRAMES_IN_FLIGHT regions
static uint32_t g_region;
static uint32_t g_region_fence[CC_R_FRAMES_IN_FLIGHT];
static bool g_ready;

static bool upload_atlas(void)
{
	cc_atlas_build();
	NTSTATUS status = xsdk_texture_create(&g_atlas, XSDK_FORMAT_A8R8G8B8, CC_ATLAS_W, CC_ATLAS_H, 1, true);
	if (!NT_SUCCESS(status)) {
		CC_LOG_STATUS("render", "xsdk_texture_create (atlas)", status);
		return false;
	}
	// 0xAARRGGBB words in the CPU's order, as XSDK_FORMAT_A8R8G8B8 uploads take them.
	xsdk_texture_upload(&g_atlas, 0, cc_atlas_pixels(), CC_ATLAS_W * 4);
	xsdk_gpu_invalidate(g_atlas.address, g_atlas.size_bytes);
	const XsdkSampler sampler = {
		.mag_filter = XSDK_FILTER_LINEAR,
		.min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_POINT,
		.address_u = XSDK_ADDRESS_CLAMP,
		.address_v = XSDK_ADDRESS_CLAMP,
		.address_w = XSDK_ADDRESS_CLAMP,
	};
	xsdk_texture_sampler_state(&g_sampler, &sampler);
	return true;
}

bool cc_r_init(void)
{
	NTSTATUS status = xsdk_shader_load(&g_vs, ui_vert.container, ui_vert.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_load(&g_ps, ui_frag.container, ui_frag.container_bytes);
	if (NT_SUCCESS(status))
		status = xsdk_shader_set_vertex_layout(
			&g_vs, k_layout, CC_ARRAY_COUNT(k_layout), (const uint32_t[]){ VERTEX_BYTES });
	if (!NT_SUCCESS(status)) {
		CC_LOG_STATUS("render", "loading the UI shaders", status);
		return false;
	}
	if (!upload_atlas())
		return false;
	// One allocation for every frame in flight (each xsdk_gpu_alloc takes >= 64 KiB).
	g_gpu_vertices = xsdk_gpu_alloc(REGION_BYTES * CC_R_FRAMES_IN_FLIGHT);
	if (!g_gpu_vertices) {
		CC_LOGE("render", "xsdk_gpu_alloc(%u) failed", (unsigned)(REGION_BYTES * CC_R_FRAMES_IN_FLIGHT));
		return false;
	}
	const XsdkBlend blend = {
		.color_source = XSDK_BLEND_SRC_ALPHA,
		.color_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
		.color_op = XSDK_BLEND_OP_ADD,
		.alpha_source = XSDK_BLEND_ONE,
		.alpha_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
		.alpha_op = XSDK_BLEND_OP_ADD,
		.write_mask = XSDK_WRITE_ALL,
	};
	xsdk_gpu_blend_state(&g_blend, &blend);
	xsdk_gpu_depth_stencil_state(&g_depth, &(const XsdkDepthStencil){ .depth_test = false });
	xsdk_gpu_raster_state(&g_raster, &(const XsdkRaster){ .cull = XSDK_CULL_NONE });
	memset(g_region_fence, 0, sizeof g_region_fence);
	frame_reset();
	g_ready = true;
	CC_LOGI("render", "2D renderer ready: %u KiB vertex ring, %ux%u atlas", (unsigned)(REGION_BYTES * 3 / 1024),
		(unsigned)CC_ATLAS_W, (unsigned)CC_ATLAS_H);
	return true;
}

void cc_r_shutdown(void)
{
	if (!g_ready)
		return;
	(void)xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
	xsdk_gpu_free(g_gpu_vertices);
	xsdk_texture_free(&g_atlas);
	xsdk_shader_free(&g_ps);
	xsdk_shader_free(&g_vs);
	g_ready = false;
}

void cc_r_begin_frame(uint32_t width, uint32_t height)
{
	g_width = width;
	g_height = height;
	frame_reset();
	g_region = (g_region + 1) % CC_R_FRAMES_IN_FLIGHT;
	// The GPU must be done reading this region from CC_R_FRAMES_IN_FLIGHT frames ago.
	if (g_region_fence[g_region]) {
		const NTSTATUS status = xsdk_gpu_wait(g_region_fence[g_region], FENCE_TIMEOUT_MS);
		if (!NT_SUCCESS(status))
			CC_LOG_STATUS("render", "xsdk_gpu_wait (vertex region)", status);
	}
	xsdk_gpu_set_target(width, height);
}

void cc_r_end_frame(void)
{
	cc_r_flush();
	g_region_fence[g_region] = xsdk_gpu_fence();
}

static void backend_flush(const cc_vertex_t *vertices, uint32_t count)
{
	volatile uint32_t *dst =
		g_gpu_vertices + (g_region * REGION_BYTES + g_frame_vertices * VERTEX_BYTES) / sizeof(uint32_t);
	// Write-combined GPU memory: never plain stores GCC may merge into unaligned 64-bit ones (xsdk
	// PITFALLS.md). xsdk's memcpy keeps to the stores that memory takes and, from a source still in
	// L2 (the batch is 512 KiB and was just written), copies at ~5.5 GB/s where a volatile 32-bit
	// word loop managed ~0.5 GB/s (xsdk docs/HARDWARE.md, "Copies into write-combined and cached
	// memory", "The SDK's memcpy, milestone 20"): 6 MB of vertices a frame is ~1.2 ms instead of ~12.
	// Both ends are 32-byte aligned (64 KiB-aligned block, 32-byte vertices).
	memcpy((void *)(uintptr_t)dst, vertices, (size_t)count * VERTEX_BYTES);
	const uint32_t address = xsdk_gpu_address(dst);
	xsdk_gpu_invalidate(address, count * VERTEX_BYTES);
	// Every flush re-sets all state: xsdk_text_draw or a resolve may have changed any of it.
	xsdk_gpu_set_shaders(&g_vs, &g_ps);
	xsdk_built_shader_set_literals(&ui_vert);
	xsdk_built_shader_set_literals(&ui_frag);
	xsdk_gpu_set_texture(UI_FRAG_SAMPLER_0_0, &g_atlas, &g_sampler);
	xsdk_gpu_set_blend(&g_blend);
	xsdk_gpu_set_depth_stencil(&g_depth);
	xsdk_gpu_set_raster(&g_raster);
	xsdk_gpu_set_vertices(0, address, count * VERTEX_BYTES);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, count);
}

static void backend_scissor(const float clip[4])
{
	// Clip rectangles are in 1280x720 UI pixels; scale if the back buffer differs.
	const float sx = (float)g_width / (float)CC_SCREEN_W, sy = (float)g_height / (float)CC_SCREEN_H;
	const uint32_t x0 = (uint32_t)(clip[0] * sx + 0.5f), y0 = (uint32_t)(clip[1] * sy + 0.5f);
	const uint32_t x1 = (uint32_t)(clip[2] * sx + 0.5f), y1 = (uint32_t)(clip[3] * sy + 0.5f);
	xsdk_gpu_set_scissor(x0, y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0);
}

#else // host: geometry only; counts what would be drawn, and can hand it to a preview tool.

cc_r_host_hook_t cc_r_host_hook;

bool cc_r_init(void)
{
	cc_atlas_build();
	frame_reset();
	return true;
}

void cc_r_shutdown(void)
{
}

void cc_r_begin_frame(uint32_t width, uint32_t height)
{
	g_width = width;
	g_height = height;
	cc_atlas_build();
	frame_reset();
}

void cc_r_end_frame(void)
{
	cc_r_flush();
}

static void backend_flush(const cc_vertex_t *vertices, uint32_t count)
{
	if (cc_r_host_hook.triangles)
		cc_r_host_hook.triangles(vertices, count, g_clip[g_clip_depth]);
}

static void backend_scissor(const float clip[4])
{
	CC_UNUSED(clip);
}

#endif
