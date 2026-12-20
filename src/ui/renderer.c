#include "renderer.h"

#include <math.h>
#include <string.h>

#include "../core/cc_log.h"
#include "../core/cc_platform.h"

#if CC_TARGET_XBOX360
#include "coldchromebox360_shaders.h"
#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/shader.h"
#include "xsdk/text.h"
#endif

// --- CPU staging batch (platform independent) ---------------------------------------------------

static cc_vertex_t g_batch[CC_R_MAX_VERTICES];
static uint32_t g_batch_count;     // vertices waiting for the next flush
static uint32_t g_frame_vertices;  // vertices already flushed this frame
static float g_inv_w = 2.0f / (float)CC_SCREEN_W;
static float g_inv_h = 2.0f / (float)CC_SCREEN_H;
static uint32_t g_width = CC_SCREEN_W;
static uint32_t g_height = CC_SCREEN_H;
static cc_r_stats_t g_stats;
// Layer transform: a translation and an opacity applied to everything drawn (blade slides, fades).
static float g_off_x, g_off_y;
static float g_alpha = 1.0f;

static void backend_flush(const cc_vertex_t *vertices, uint32_t count);

static inline void emit(float x, float y, cc_color_t c)
{
	// D3D9-style pixel centres: a pixel's edges sit half a pixel up and left of its centre.
	cc_vertex_t *v = &g_batch[g_batch_count++];
	v->x = (x + g_off_x - 0.5f) * g_inv_w - 1.0f;
	v->y = 1.0f - (y + g_off_y - 0.5f) * g_inv_h;
	v->r = c.r;
	v->g = c.g;
	v->b = c.b;
	v->a = c.a * g_alpha;
}

void cc_r_set_layer(float offset_x, float offset_y, float alpha)
{
	g_off_x = offset_x;
	g_off_y = offset_y;
	g_alpha = alpha < 0.0f ? 0.0f : alpha > 1.0f ? 1.0f : alpha;
}

void cc_r_reset_layer(void)
{
	cc_r_set_layer(0.0f, 0.0f, 1.0f);
}

static bool reserve(uint32_t vertices)
{
	if (g_batch_count + vertices > CC_R_MAX_VERTICES)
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

const cc_r_stats_t *cc_r_stats(void)
{
	return &g_stats;
}

void cc_r_tri(float x0, float y0, cc_color_t c0, float x1, float y1, cc_color_t c1, float x2, float y2, cc_color_t c2)
{
	if (!reserve(3))
		return;
	emit(x0, y0, c0);
	emit(x1, y1, c1);
	emit(x2, y2, c2);
}

void cc_r_quad(const float xy[8], const cc_color_t c[4])
{
	if (!reserve(6))
		return;
	emit(xy[0], xy[1], c[0]);
	emit(xy[2], xy[3], c[1]);
	emit(xy[4], xy[5], c[2]);
	emit(xy[0], xy[1], c[0]);
	emit(xy[4], xy[5], c[2]);
	emit(xy[6], xy[7], c[3]);
}

void cc_r_rect(float x, float y, float w, float h, cc_color_t color)
{
	cc_r_rect_vgrad(x, y, w, h, color, color);
}

void cc_r_rect_vgrad(float x, float y, float w, float h, cc_color_t top, cc_color_t bottom)
{
	if (w <= 0.0f || h <= 0.0f)
		return;
	const float xy[8] = { x, y, x + w, y, x + w, y + h, x, y + h };
	const cc_color_t c[4] = { top, top, bottom, bottom };
	cc_r_quad(xy, c);
}

void cc_r_rect_hgrad(float x, float y, float w, float h, cc_color_t left, cc_color_t right)
{
	if (w <= 0.0f || h <= 0.0f)
		return;
	const float xy[8] = { x, y, x + w, y, x + w, y + h, x, y + h };
	const cc_color_t c[4] = { left, right, right, left };
	cc_r_quad(xy, c);
}

enum {
	CORNER_SEGMENTS = 6,
	CIRCLE_SEGMENTS = 40,
};

// Rounded rectangle with a vertical gradient: each vertex's colour comes from its y, so the
// gradient is continuous across the corner fans and the body.
void cc_r_round_rect(float x, float y, float w, float h, float radius, cc_color_t top, cc_color_t bottom)
{
	if (w <= 0.0f || h <= 0.0f)
		return;
	if (radius * 2.0f > w)
		radius = w * 0.5f;
	if (radius * 2.0f > h)
		radius = h * 0.5f;
	if (radius < 0.5f) {
		cc_r_rect_vgrad(x, y, w, h, top, bottom);
		return;
	}
	// Outline polygon, clockwise from the top-left arc, fanned from the centre.
	float px[4 * (CORNER_SEGMENTS + 1)];
	float py[4 * (CORNER_SEGMENTS + 1)];
	const float cx[4] = { x + radius, x + w - radius, x + w - radius, x + radius };
	const float cy[4] = { y + radius, y + radius, y + h - radius, y + h - radius };
	const float start[4] = { (float)M_PI, 1.5f * (float)M_PI, 0.0f, 0.5f * (float)M_PI };
	uint32_t n = 0;
	for (uint32_t corner = 0; corner < 4; corner++) {
		for (uint32_t s = 0; s <= CORNER_SEGMENTS; s++) {
			const float a = start[corner] + (float)s / CORNER_SEGMENTS * 0.5f * (float)M_PI;
			px[n] = cx[corner] + cosf(a) * radius;
			py[n] = cy[corner] + sinf(a) * radius;
			n++;
		}
	}
	if (!reserve(n * 3))
		return;
	const float mx = x + w * 0.5f, my = y + h * 0.5f;
	const float inv_h = 1.0f / h;
	const cc_color_t mid = cc_color_lerp(top, bottom, 0.5f);
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t j = (i + 1) % n;
		emit(mx, my, mid);
		emit(px[i], py[i], cc_color_lerp(top, bottom, (py[i] - y) * inv_h));
		emit(px[j], py[j], cc_color_lerp(top, bottom, (py[j] - y) * inv_h));
	}
}

void cc_r_round_rect_outline(float x, float y, float w, float h, float radius, float thickness, cc_color_t color)
{
	if (radius * 2.0f > w)
		radius = w * 0.5f;
	if (radius * 2.0f > h)
		radius = h * 0.5f;
	// Straight edges.
	cc_r_rect(x + radius, y, w - 2.0f * radius, thickness, color);
	cc_r_rect(x + radius, y + h - thickness, w - 2.0f * radius, thickness, color);
	cc_r_rect(x, y + radius, thickness, h - 2.0f * radius, color);
	cc_r_rect(x + w - thickness, y + radius, thickness, h - 2.0f * radius, color);
	// Corner arcs.
	const float cx[4] = { x + radius, x + w - radius, x + w - radius, x + radius };
	const float cy[4] = { y + radius, y + radius, y + h - radius, y + h - radius };
	const float start[4] = { (float)M_PI, 1.5f * (float)M_PI, 0.0f, 0.5f * (float)M_PI };
	for (uint32_t c = 0; c < 4; c++)
		cc_r_ring(cx[c], cy[c], radius - thickness, radius, start[c], start[c] + 0.5f * (float)M_PI, color);
}

void cc_r_circle(float cx, float cy, float radius, cc_color_t inner, cc_color_t outer)
{
	if (!reserve(CIRCLE_SEGMENTS * 3))
		return;
	for (uint32_t i = 0; i < CIRCLE_SEGMENTS; i++) {
		const float a0 = (float)i / CIRCLE_SEGMENTS * 2.0f * (float)M_PI;
		const float a1 = (float)(i + 1) / CIRCLE_SEGMENTS * 2.0f * (float)M_PI;
		emit(cx, cy, inner);
		emit(cx + cosf(a0) * radius, cy + sinf(a0) * radius, outer);
		emit(cx + cosf(a1) * radius, cy + sinf(a1) * radius, outer);
	}
}

void cc_r_ring(float cx, float cy, float r_in, float r_out, float a0, float a1, cc_color_t color)
{
	if (r_in < 0.0f)
		r_in = 0.0f;
	const float span = a1 - a0;
	uint32_t segments = (uint32_t)(fabsf(span) / (2.0f * (float)M_PI) * CIRCLE_SEGMENTS) + 2;
	if (!reserve(segments * 6))
		return;
	for (uint32_t i = 0; i < segments; i++) {
		const float b0 = a0 + span * (float)i / (float)segments;
		const float b1 = a0 + span * (float)(i + 1) / (float)segments;
		const float xy[8] = {
			cx + cosf(b0) * r_out, cy + sinf(b0) * r_out,
			cx + cosf(b1) * r_out, cy + sinf(b1) * r_out,
			cx + cosf(b1) * r_in, cy + sinf(b1) * r_in,
			cx + cosf(b0) * r_in, cy + sinf(b0) * r_in,
		};
		const cc_color_t c[4] = { color, color, color, color };
		cc_r_quad(xy, c);
	}
}

void cc_r_line(float x0, float y0, float x1, float y1, float thickness, cc_color_t color)
{
	const float dx = x1 - x0, dy = y1 - y0;
	const float len = sqrtf(dx * dx + dy * dy);
	if (len <= 0.0f)
		return;
	const float nx = -dy / len * thickness * 0.5f, ny = dx / len * thickness * 0.5f;
	const float xy[8] = { x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny };
	const cc_color_t c[4] = { color, color, color, color };
	cc_r_quad(xy, c);
}

// --- Composite widgets ------------------------------------------------------------------------

void cc_r_glass_panel(float x, float y, float w, float h, float radius, const cc_theme_t *t)
{
	// Soft drop shadow.
	cc_r_round_rect(x + 2.0f, y + 4.0f, w, h, radius, cc_color_alpha(t->glass_inner_shadow, 0.6f),
		cc_color_alpha(t->glass_inner_shadow, 0.9f));
	// Rim, then the glass body inset by one pixel.
	cc_r_round_rect(x, y, w, h, radius, t->glass_border, cc_color_alpha(t->glass_border, 0.55f));
	cc_r_round_rect(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, radius - 1.0f, t->glass_top, t->glass_bottom);
	// Top specular band: the upper ~40% gets a highlight fading to nothing - the Vista sheen.
	const float band = h * 0.42f;
	cc_r_round_rect(x + 2.0f, y + 2.0f, w - 4.0f, band, radius - 2.0f, t->glass_specular,
		cc_color_alpha(t->glass_specular, 0.0f));
	// Bottom inner shadow line.
	cc_r_rect(x + radius, y + h - 3.0f, w - 2.0f * radius, 2.0f, cc_color_alpha(t->glass_inner_shadow, 0.8f));
}

void cc_r_chrome_bar(float x, float y, float w, float h, float radius, const cc_theme_t *t)
{
	cc_r_round_rect(x, y, w, h, radius, t->chrome_top, t->chrome_bottom);
	// Brushed-metal streaks: faint horizontal lines.
	for (float yy = y + 3.0f; yy < y + h - 3.0f; yy += 3.0f)
		cc_r_rect(x + radius, yy, w - 2.0f * radius, 1.0f, cc_color_alpha(t->chrome_specular, 0.06f));
	cc_r_round_rect(x + 2.0f, y + 1.0f, w - 4.0f, h * 0.45f, radius, t->chrome_specular,
		cc_color_alpha(t->chrome_specular, 0.0f));
	cc_r_round_rect_outline(x, y, w, h, radius, 1.0f, cc_color_alpha(t->glass_border, 0.9f));
}

void cc_r_led_cell(float x, float y, float w, float h, cc_color_t lit, float glow, const cc_theme_t *t)
{
	const float r = 4.0f;
	if (lit.a > 0.0f && glow > 0.0f) {
		// Outer bloom.
		const cc_color_t bloom = cc_color_alpha(lit, 0.35f * glow);
		cc_r_round_rect(x - 4.0f, y - 4.0f, w + 8.0f, h + 8.0f, r + 4.0f, bloom, bloom);
	}
	cc_r_round_rect(x, y, w, h, r, t->step_border, t->step_border);
	if (lit.a > 0.0f) {
		const cc_color_t top = cc_color_lerp(lit, cc_rgb_hex(0xFFFFFF, 1.0f), 0.35f);
		cc_r_round_rect(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, r - 1.0f, top, lit);
	} else {
		cc_r_round_rect(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, r - 1.0f, t->step_off_top, t->step_off_bottom);
	}
	// Glossy cap.
	cc_r_round_rect(x + 2.0f, y + 2.0f, w - 4.0f, (h - 4.0f) * 0.45f, r - 2.0f, cc_rgb_hex(0xFFFFFF, 0.45f),
		cc_rgb_hex(0xFFFFFF, 0.05f));
}

void cc_r_button_glyph(float cx, float cy, float radius, cc_color_t color, const char *letter)
{
	cc_r_circle(cx, cy + 1.0f, radius + 1.0f, cc_rgb_hex(0x000000, 0.35f), cc_rgb_hex(0x000000, 0.0f));
	cc_r_circle(cx, cy, radius, cc_color_lerp(color, cc_rgb_hex(0xFFFFFF, 1.0f), 0.35f), color);
	cc_r_circle(cx, cy - radius * 0.35f, radius * 0.6f, cc_rgb_hex(0xFFFFFF, 0.35f), cc_rgb_hex(0xFFFFFF, 0.0f));
	if (letter && letter[0]) {
		const float w = cc_r_text_width(letter, 1);
		cc_r_text(cx - w * 0.5f, cy - cc_r_text_height(1) * 0.5f, 1, cc_rgb_hex(0xFFFFFF, 1.0f), letter);
	}
}

float cc_r_text_height(uint32_t scale)
{
	return 20.0f * (float)scale;
}

void cc_r_text_shadow(float x, float y, uint32_t scale, cc_color_t color, cc_color_t shadow, const char *utf8)
{
	cc_r_text(x + 1.0f, y + 1.0f, scale, shadow, utf8);
	cc_r_text(x, y, scale, color, utf8);
}

// --- Backends -----------------------------------------------------------------------------------

#if CC_TARGET_XBOX360

enum {
	VERTEX_BYTES = sizeof(cc_vertex_t),
	REGION_BYTES = CC_R_MAX_VERTICES * VERTEX_BYTES,
	FENCE_TIMEOUT_MS = 1000,
};

CC_STATIC_ASSERT(sizeof(cc_vertex_t) == 24, "vertex layout must match ui.vert");

static const XsdkVertexElement k_layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 0 },
	{ .usage = XSDK_USAGE_COLOR, .format = XSDK_VERTEX_FLOAT4, .offset_bytes = 8 },
};

static XsdkShader g_vs;
static XsdkShader g_ps;
static XsdkBlendState g_blend;
static volatile uint32_t *g_gpu_vertices; // CC_R_FRAMES_IN_FLIGHT regions
static uint32_t g_region;
static uint32_t g_region_fence[CC_R_FRAMES_IN_FLIGHT];
static bool g_ready;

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
	memset(g_region_fence, 0, sizeof g_region_fence);
	g_ready = true;
	CC_LOGI("render", "2D renderer ready: %u KiB of vertex ring", (unsigned)(REGION_BYTES * 3 / 1024));
	return true;
}

void cc_r_shutdown(void)
{
	if (!g_ready)
		return;
	(void)xsdk_gpu_wait(xsdk_gpu_fence(), FENCE_TIMEOUT_MS);
	xsdk_gpu_free(g_gpu_vertices);
	xsdk_shader_free(&g_ps);
	xsdk_shader_free(&g_vs);
	g_ready = false;
}

void cc_r_begin_frame(uint32_t width, uint32_t height)
{
	g_width = width;
	g_height = height;
	// Our coordinates are 1280x720; letterboxing to other outputs is done by xsdk's present.
	g_inv_w = 2.0f / (float)CC_SCREEN_W;
	g_inv_h = 2.0f / (float)CC_SCREEN_H;
	g_batch_count = 0;
	g_frame_vertices = 0;
	memset(&g_stats, 0, sizeof g_stats);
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
	const uint32_t words = count * VERTEX_BYTES / sizeof(uint32_t);
	const uint32_t *src = (const uint32_t *)(const void *)vertices;
	// Write-combined GPU memory takes aligned 32-bit volatile stores only (xsdk PITFALLS.md).
	for (uint32_t i = 0; i < words; i++)
		dst[i] = src[i];
	const uint32_t address = xsdk_gpu_address(dst);
	xsdk_gpu_invalidate(address, count * VERTEX_BYTES);
	xsdk_gpu_set_shaders(&g_vs, &g_ps);
	xsdk_built_shader_set_literals(&ui_vert);
	xsdk_built_shader_set_literals(&ui_frag);
	xsdk_gpu_set_blend(&g_blend);
	xsdk_gpu_set_vertices(0, address, count * VERTEX_BYTES);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_LIST, count);
}

void cc_r_clip(int32_t x, int32_t y, int32_t w, int32_t h)
{
	cc_r_flush();
	if (x < 0) {
		w += x;
		x = 0;
	}
	if (y < 0) {
		h += y;
		y = 0;
	}
	if (w < 0)
		w = 0;
	if (h < 0)
		h = 0;
	xsdk_gpu_set_scissor((uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
}

void cc_r_clip_reset(void)
{
	cc_r_flush();
	xsdk_gpu_set_scissor(0, 0, g_width, g_height);
}

void cc_r_text(float x, float y, uint32_t scale, cc_color_t color, const char *utf8)
{
	cc_r_flush();
	xsdk_text_draw((int32_t)(x + g_off_x + 0.5f), (int32_t)(y + g_off_y + 0.5f), scale,
		cc_color_argb(cc_color_alpha(color, g_alpha)), utf8);
	g_stats.text_draws++;
}

float cc_r_text_width(const char *utf8, uint32_t scale)
{
	uint32_t w = 0, h = 0;
	xsdk_text_measure(utf8, scale, &w, &h);
	return (float)w;
}

#else // host: geometry only; counts what would be drawn, and can hand it to a preview tool.

static uint32_t g_host_vertices_flushed;
cc_r_host_hook_t cc_r_host_hook;

bool cc_r_init(void)
{
	return true;
}

void cc_r_shutdown(void)
{
}

void cc_r_begin_frame(uint32_t width, uint32_t height)
{
	g_width = width;
	g_height = height;
	g_batch_count = 0;
	g_frame_vertices = 0;
	memset(&g_stats, 0, sizeof g_stats);
}

void cc_r_end_frame(void)
{
	cc_r_flush();
}

static void backend_flush(const cc_vertex_t *vertices, uint32_t count)
{
	g_host_vertices_flushed += count;
	if (cc_r_host_hook.triangles)
		cc_r_host_hook.triangles(vertices, count);
}

void cc_r_clip(int32_t x, int32_t y, int32_t w, int32_t h)
{
	CC_UNUSED(x);
	CC_UNUSED(y);
	CC_UNUSED(w);
	CC_UNUSED(h);
	cc_r_flush();
}

void cc_r_clip_reset(void)
{
	cc_r_flush();
}

void cc_r_text(float x, float y, uint32_t scale, cc_color_t color, const char *utf8)
{
	cc_r_flush();
	g_stats.text_draws++;
	if (cc_r_host_hook.text)
		cc_r_host_hook.text(x + g_off_x, y + g_off_y, scale, cc_color_alpha(color, g_alpha), utf8);
}

float cc_r_text_width(const char *utf8, uint32_t scale)
{
	// misc-fixed 10x20: 10 px per code point (ASCII in tests).
	return (float)(strlen(utf8) * 10u * scale);
}

#endif
