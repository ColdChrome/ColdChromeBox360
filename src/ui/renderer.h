// ColdChromeBox360 - Xenos 2D renderer (ui_blades).
//
// Immediate-mode 2D API in 1280x720 pixel coordinates (origin top-left). Shapes are tessellated
// on the CPU into a static staging batch of coloured triangles, then copied with 32-bit volatile
// stores into a triple-buffered ring of write-combined GPU memory (one xsdk_gpu_alloc at start-up,
// sub-allocated per frame and fenced, per xsdk docs/PITFALLS.md) and drawn as one triangle list
// per flush with premultiplied-free source-alpha blending.
//
// Text goes through xsdk's bitmap font (xsdk_text_draw), which changes shader and blend state, so
// cc_r_text flushes the pending batch first and the next flush restores our state.
//
// The tessellation half is platform independent and is exercised by the host tests.
#ifndef CC_RENDERER_H
#define CC_RENDERER_H

#include <stdbool.h>
#include <stdint.h>

#include "theme.h"

enum {
	CC_SCREEN_W = 1280,
	CC_SCREEN_H = 720,
	CC_R_MAX_VERTICES = 3 * 16384, // per frame
	CC_R_FRAMES_IN_FLIGHT = 3,
};

typedef struct {
	float x, y;       // NDC
	float r, g, b, a; // straight alpha
} cc_vertex_t;

typedef struct {
	uint32_t vertices;
	uint32_t draws;
	uint32_t text_draws;
	uint32_t overflows;
} cc_r_stats_t;

// GPU must already be open (xsdk_gpu_open) and xsdk_text_open called.
bool cc_r_init(void);
void cc_r_shutdown(void);
// Starts a frame targeting the given back buffer size (xsdk_gpu_set_target).
void cc_r_begin_frame(uint32_t width, uint32_t height);
// Flushes the batch; call before xsdk_gpu_resolve.
void cc_r_end_frame(void);
void cc_r_flush(void);
const cc_r_stats_t *cc_r_stats(void);

// Layer transform applied to all following primitives and text until changed.
void cc_r_set_layer(float offset_x, float offset_y, float alpha);
void cc_r_reset_layer(void);

// Clipping (pixels). cc_r_clip_reset restores the full screen.
void cc_r_clip(int32_t x, int32_t y, int32_t w, int32_t h);
void cc_r_clip_reset(void);

// --- Primitives -------------------------------------------------------------------------------
void cc_r_tri(float x0, float y0, cc_color_t c0, float x1, float y1, cc_color_t c1, float x2, float y2, cc_color_t c2);
void cc_r_quad(const float xy[8], const cc_color_t c[4]); // corners in order TL, TR, BR, BL
void cc_r_rect(float x, float y, float w, float h, cc_color_t color);
void cc_r_rect_vgrad(float x, float y, float w, float h, cc_color_t top, cc_color_t bottom);
void cc_r_rect_hgrad(float x, float y, float w, float h, cc_color_t left, cc_color_t right);
void cc_r_round_rect(float x, float y, float w, float h, float radius, cc_color_t top, cc_color_t bottom);
void cc_r_round_rect_outline(float x, float y, float w, float h, float radius, float thickness, cc_color_t color);
void cc_r_circle(float cx, float cy, float radius, cc_color_t inner, cc_color_t outer);
void cc_r_ring(float cx, float cy, float r_in, float r_out, float a0, float a1, cc_color_t color);
void cc_r_line(float x0, float y0, float x1, float y1, float thickness, cc_color_t color);

// --- Composite "Vista glass" widgets ----------------------------------------------------------
// A frosted glass panel: vertical gradient body, rim, inner shadow and the top specular band.
void cc_r_glass_panel(float x, float y, float w, float h, float radius, const cc_theme_t *t);
// A brushed chrome bar (header plate).
void cc_r_chrome_bar(float x, float y, float w, float h, float radius, const cc_theme_t *t);
// A glossy LED/pad cell (sequencer step) lit with `lit` (alpha 0 = off) and a glow amount 0..1.
void cc_r_led_cell(float x, float y, float w, float h, cc_color_t lit, float glow, const cc_theme_t *t);
// A round controller-button glyph (A/B/X/Y...) with its letter.
void cc_r_button_glyph(float cx, float cy, float radius, cc_color_t color, const char *letter);

// --- Text -------------------------------------------------------------------------------------
// scale 1..8 multiplies the 10x20 font cell.
void cc_r_text(float x, float y, uint32_t scale, cc_color_t color, const char *utf8);
void cc_r_text_shadow(float x, float y, uint32_t scale, cc_color_t color, cc_color_t shadow, const char *utf8);
float cc_r_text_width(const char *utf8, uint32_t scale);
float cc_r_text_height(uint32_t scale);

#if !defined(__XSDK__)
// Host builds only: receives everything the renderer would draw (tools/preview uses it to render
// a PNG of the UI on a PC).
typedef struct {
	void (*triangles)(const cc_vertex_t *vertices, uint32_t count);
	void (*text)(float x, float y, uint32_t scale, cc_color_t color, const char *utf8);
} cc_r_host_hook_t;
extern cc_r_host_hook_t cc_r_host_hook;
#endif

#endif
