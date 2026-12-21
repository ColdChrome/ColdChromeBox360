// ColdChromeBox360 - Xenos 2D renderer (ui_blades).
//
// Immediate-mode 2D API in 1280x720 pixel coordinates (origin top-left). Everything - shapes,
// glows, sprites and text - is tessellated on the CPU into one vertex format (position, atlas UV,
// straight-alpha RGBA) and drawn by one shader pair, colour x texture(atlas). The atlas
// (src/ui/atlas.c) holds an opaque white block that solid geometry samples, the baked font glyphs,
// a Gaussian blob for glows and shadows, and procedurally drawn icons; so a whole frame normally
// goes to Xenos as a handful of triangle-list draws (one per scissor change), with no state change
// between shapes and text.
//
// Quality features the reference renders need:
//   * anti-aliased edges: every filled polygon gets a 1 px feather ring that fades to alpha 0
//     (Xenos renders the UI at 1 sample per pixel, so the edges would otherwise stair-step);
//   * multi-stop linear gradients along any axis, exact per stop (polygons are split into slabs
//     at each stop so the GPU's linear interpolation never smears a stop), and radial gradients;
//   * rounded rectangles with per-corner radii, rings, arcs, polylines;
//   * soft glows and shadows: a pre-blurred Gaussian blob 9-sliced around any rounded rectangle;
//   * a layer transform (3x3 projective matrix + opacity) for blade slides, the Quick Menu's
//     scale-in pop-out and the Media Vault's perspective swing;
//   * hardware scissor (clip stack) for scrolling lists and wipes.
//
// The GPU path copies the staged batch (vertices, then their 16-bit indices) into a triple-buffered
// ring of write-combined GPU memory with one bulk xsdk memcpy each, invalidates it, draws it with one
// xsdk_gpu_draw_indexed, fences each frame's region before reuse
// (xsdk docs/PITFALLS.md) and re-sets all its state on every flush, so xsdk_text_draw (the bitmap
// fallback font) or a resolve in between never leaves it drawing with someone else's shader.
//
// The tessellation half is platform independent and is exercised by the host tests and by
// tools/preview, which rasterises exactly these triangles with the same atlas.
#ifndef CC_RENDERER_H
#define CC_RENDERER_H

#include <stdbool.h>
#include <stdint.h>

#include "theme.h"

enum {
	CC_SCREEN_W = 1280,
	CC_SCREEN_H = 720,
	// Per frame. Geometry is indexed (16-bit indices): shared corners are stored once, so the
	// Sequencer page is ~50k vertices and ~150k indices (it was 150k unshared vertices).
	CC_R_MAX_VERTICES = 131072,
	CC_R_MAX_INDICES = 393216,
	// The CPU staging batch, flushed (one indexed draw) whenever either part is full. Small enough to
	// stay in Xenon's L2 between tessellation and the copy into write-combined memory (256 KiB of
	// vertices, 64 KiB of indices); vertices addressable by 16-bit indices, and an index count that
	// is a multiple of 3 below xsdk_gpu_draw_indexed's limit of 65535 indices a draw.
	CC_R_BATCH_VERTICES = 8192,
	CC_R_BATCH_INDICES = 32766,
	CC_R_FRAMES_IN_FLIGHT = 3,
	CC_GRAD_MAX_STOPS = 8,
	CC_R_CLIP_DEPTH = 8,
};

typedef struct {
	float x, y;       // NDC
	float u, v;       // atlas
	float r, g, b, a; // straight alpha
} cc_vertex_t;

typedef struct {
	uint32_t vertices; // unique vertices uploaded
	uint32_t indices;  // indices uploaded (triangles x 3)
	uint32_t draws;
	uint32_t text_draws;
	uint32_t glyphs;
	uint32_t overflows; // primitives dropped (only one bigger than a whole batch can be now)
	uint32_t wraps;     // times the frame's GPU region filled and was reused after a GPU wait
} cc_r_stats_t;

// A colour ramp: n stops at positions 0..1 (ascending).
typedef struct {
	uint32_t n;
	float pos[CC_GRAD_MAX_STOPS];
	cc_color_t col[CC_GRAD_MAX_STOPS];
} cc_grad_t;

// GPU must already be open (xsdk_gpu_open). Builds and uploads the atlas.
bool cc_r_init(void);
void cc_r_shutdown(void);
// Starts a frame targeting the given back buffer size (xsdk_gpu_set_target).
void cc_r_begin_frame(uint32_t width, uint32_t height);
// Flushes the batch; call before xsdk_gpu_resolve.
void cc_r_end_frame(void);
void cc_r_flush(void);
const cc_r_stats_t *cc_r_stats(void);
// Microseconds this frame spent handing batches to the GPU (copy into write-combined memory, the
// draw packets); on the host, expanding batches for the preview hook.
uint64_t cc_r_upload_us(void);
// Text accounting (font.c): one per glyph drawn, so tests can prove the screens carry their text.
void cc_r_count_glyph(void);
void cc_r_count_glyphs(uint32_t n);
// True between cc_r_record_begin and cc_r_record_end.
bool cc_r_recording(void);

// --- Layer transform ------------------------------------------------------------------------------
// A 3x3 row-major projective matrix applied to every vertex (x' = (m0 x + m1 y + m2) / w, ...),
// and an opacity multiplied into every colour. Identity / 1 after cc_r_reset_layer.
void cc_r_set_transform(const float m[9]);
void cc_r_get_transform(float m[9]);
void cc_r_set_alpha(float alpha);
float cc_r_alpha(void);
// Convenience: translate + opacity (the blade slides).
void cc_r_set_layer(float offset_x, float offset_y, float alpha);
// Scale about a pivot, then translate (the Quick Menu pop-out).
void cc_r_set_layer_scaled(float pivot_x, float pivot_y, float scale, float offset_x, float offset_y, float alpha);
// Rotation about a vertical axis at axis_x, seen from a camera `distance` px in front of the screen
// centre: the Media Vault's door swing. angle in radians (0 = flat).
void cc_r_set_layer_swing(float axis_x, float angle, float distance, float offset_x, float alpha);
void cc_r_reset_layer(void);

// --- Clipping (pixels, screen space; nests by intersection) --------------------------------------
void cc_r_push_clip(float x, float y, float w, float h);
void cc_r_pop_clip(void);
// Current clip rectangle (x0, y0, x1, y1).
void cc_r_current_clip(float out[4]);
// True when nothing drawn inside the box (layer pixels) could reach the screen: the layer is fully
// transparent, or the box under an affine layer misses the clip. Callers skip whole widgets with it
// (never while recording).
bool cc_r_box_culled(float x, float y, float w, float h);

// --- Gradients ------------------------------------------------------------------------------------
cc_grad_t cc_grad_solid(cc_color_t c);
cc_grad_t cc_grad2(cc_color_t a, cc_color_t b);
cc_grad_t cc_grad3(cc_color_t a, float mid_pos, cc_color_t mid, cc_color_t b);
// Adds a stop (keeps ascending order; ignored when full).
void cc_grad_add(cc_grad_t *g, float pos, cc_color_t c);
cc_color_t cc_grad_eval(const cc_grad_t *g, float t);

// --- Primitives -----------------------------------------------------------------------------------
// Convex polygon, gradient along the axis from (ax0, ay0) [pos 0] to (ax1, ay1) [pos 1]; feather in
// px (0 = hard edge, 1 = normal anti-aliasing, larger = soft).
void cc_r_poly(const float *xy, uint32_t n, const cc_grad_t *g, float ax0, float ay0, float ax1, float ay1,
	float feather);
// Rounded rectangle, per-corner radii TL, TR, BR, BL; gradient at `angle_deg` across its box
// (90 = top to bottom, 0 = left to right).
void cc_r_rrect4(float x, float y, float w, float h, const float radii[4], const cc_grad_t *g, float angle_deg);
void cc_r_rrect(float x, float y, float w, float h, float radius, cc_color_t top, cc_color_t bottom);
void cc_r_rrect_g(float x, float y, float w, float h, float radius, const cc_grad_t *g);
void cc_r_rect(float x, float y, float w, float h, cc_color_t color);
void cc_r_rect_vgrad(float x, float y, float w, float h, cc_color_t top, cc_color_t bottom);
void cc_r_rect_hgrad(float x, float y, float w, float h, cc_color_t left, cc_color_t right);
// Outline band of a rounded rectangle (inside the box), anti-aliased on both edges.
void cc_r_rrect_stroke(float x, float y, float w, float h, float radius, float thickness, cc_color_t color);
void cc_r_rrect_stroke_g(float x, float y, float w, float h, float radius, float thickness, const cc_grad_t *g);
// Disc with a radial gradient (pos 0 = centre, 1 = rim); a 2-stop ramp is the old circle().
void cc_r_disc(float cx, float cy, float radius, const cc_grad_t *radial);
void cc_r_circle(float cx, float cy, float radius, cc_color_t inner, cc_color_t outer);
// Disc with a linear gradient at angle_deg (90 = top to bottom).
void cc_r_disc_lin(float cx, float cy, float radius, const cc_grad_t *g, float angle_deg);
void cc_r_ellipse(float cx, float cy, float rx, float ry, const cc_grad_t *g, float angle_deg);
// Ring segment between radii, angles in radians (0 = +x, clockwise on screen as y grows down).
void cc_r_arc(float cx, float cy, float r_in, float r_out, float a0, float a1, cc_color_t color);
void cc_r_arc_g(float cx, float cy, float r_in, float r_out, float a0, float a1, cc_color_t c0, cc_color_t c1);
void cc_r_ring(float cx, float cy, float r_in, float r_out, float a0, float a1, cc_color_t color);
void cc_r_line(float x0, float y0, float x1, float y1, float thickness, cc_color_t color);
// Connected polyline with mitred joins, anti-aliased.
void cc_r_polyline(const float *xy, uint32_t n, float thickness, cc_color_t color);
// Triangle with per-vertex colours (no feather) and a quad TL, TR, BR, BL.
void cc_r_tri(float x0, float y0, cc_color_t c0, float x1, float y1, cc_color_t c1, float x2, float y2, cc_color_t c2);
void cc_r_quad(const float xy[8], const cc_color_t c[4]);
// Filled area between a polyline and a baseline y (waveform fills, envelopes), colour top/bottom.
void cc_r_area(const float *xy, uint32_t n, float base_y, cc_color_t top, cc_color_t bottom);

// Shape bounded by two curves x = xl(y), x = xr(y) sampled at n+1 rows ys[0..n] (ascending), filled
// with `across`: a gradient across the span at each row (pos 0 = left edge, 1 = right edge), times
// `along`: a gradient from ys[0] (pos 0) to ys[n] (pos 1) whose colours multiply (use white for
// none). Left/right edges are anti-aliased (the blade tabs, the header plate's swoosh).
void cc_r_yspan(const float *ys, const float *xl, const float *xr, uint32_t n, const cc_grad_t *across,
	const cc_grad_t *along);

// --- Glows, shadows, sprites ----------------------------------------------------------------------
// Soft halo around a rounded rectangle: a Gaussian falloff `spread` px wide outside (and under) it.
void cc_r_glow(float x, float y, float w, float h, float radius, float spread, cc_color_t color);
// Soft round blob (point light, bloom).
void cc_r_glow_disc(float cx, float cy, float radius, cc_color_t color);
// Textured quad from the atlas, tinted (u/v in atlas texels).
void cc_r_image(float x, float y, float w, float h, float u0, float v0, float u1, float v1, cc_color_t tint);
// Textured quad with arbitrary corners TL, TR, BR, BL.
void cc_r_image_quad(const float xy[8], float u0, float v0, float u1, float v1, cc_color_t tint);
// Same with a colour per corner.
void cc_r_image_quad4(const float xy[8], float u0, float v0, float u1, float v1, const cc_color_t c[4]);

// --- Recordings (tessellate once, replay many times) ---------------------------------------------
// Between cc_r_record_begin and cc_r_record_end every primitive appends its vertices to `rec`, in
// untransformed pixel coordinates with straight colour, instead of drawing. cc_r_replay then emits
// them translated by (dx, dy) through the current layer transform, opacity and clip, exactly as
// drawing the same primitives there would (shapes are translation invariant), at a fraction of the
// CPU cost: no paths, normals, gradient evaluation or libm. Used for widgets drawn dozens of times
// a frame with the same look (the Sequencer's 128 step pads). No clip changes while recording.
// A recording that ran out of room (or outgrew one batch) is marked !valid and must not be replayed.
typedef struct {
	cc_vertex_t *vertices; // caller's storage
	uint32_t capacity;
	uint32_t count;
	uint16_t *indices;     // caller's storage: triangles, indexing `vertices`
	uint32_t index_capacity;
	uint32_t index_count;
	bool valid;
	float bounds[4];       // x0, y0, x1, y1 of the recorded vertices (replay culls against the clip)
} cc_r_recording_t;

void cc_r_record_begin(cc_r_recording_t *rec);
void cc_r_record_end(void);
void cc_r_replay(const cc_r_recording_t *rec, float dx, float dy);

#if !defined(__XSDK__)
// Host builds only: receives everything the renderer would draw (tools/preview rasterises it into a
// PNG of the UI on a PC). clip is the scissor rectangle (x0, y0, x1, y1) in pixels.
// The indexed batch is expanded back into a plain triangle list for `triangles` (count = indices);
// `batch` (tools/perf) receives it as the console's flush does: vertices and 16-bit indices.
typedef struct {
	void (*triangles)(const cc_vertex_t *vertices, uint32_t count, const float clip[4]);
	void (*batch)(const cc_vertex_t *vertices, uint32_t count, const uint16_t *indices, uint32_t index_count);
} cc_r_host_hook_t;
extern cc_r_host_hook_t cc_r_host_hook;
#endif

#endif
