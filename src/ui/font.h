// ColdChromeBox360 - antialiased UI text (ui_blades).
//
// Draws the Roboto faces baked by tools/gen_font.py (src/ui/font_data.h) out of the UI atlas as
// textured quads in the renderer's batch, so text costs no state change. Positions are in UI
// pixels; `y` is the top of the capitals (cap height line), which is what the layouts measure off
// the reference renders. Unrotated glyphs snap to whole pixels so they stay as crisp as the bake.
//
// Styles add letter spacing, a hard drop shadow, a soft halo (glow), a dark stroke rim, a vertical
// colour ramp across the cap height (the chrome logo lettering) and rotation (the blade tabs'
// labels read bottom-to-top: rotation -90 degrees).
#ifndef CC_FONT_H
#define CC_FONT_H

#include <stdbool.h>
#include <stdint.h>

#include "font_data.h"
#include "renderer.h"
#include "theme.h"

typedef enum {
	CC_ALIGN_LEFT = 0,
	CC_ALIGN_CENTER,
	CC_ALIGN_RIGHT,
} cc_align_t;

typedef struct {
	cc_font_id_t font;
	cc_color_t color;
	const cc_grad_t *ramp; // optional: colour from cap top (0) to baseline (1); overrides color
	float tracking;        // extra px after every glyph
	cc_align_t align;
	float rotation_deg;    // about (x, y); -90 reads bottom-to-top
	cc_color_t shadow;     // alpha 0 = none
	float shadow_dx, shadow_dy;
	cc_color_t halo;       // alpha 0 = none (needs a face with a halo set; else a soft shadow)
	cc_color_t stroke;     // alpha 0 = none (needs a face with a stroke set)
} cc_text_style_t;

// A plain style (left aligned, no effects).
cc_text_style_t cc_text_style(cc_font_id_t font, cc_color_t color);
// Draws and returns the advance width of the first line.
float cc_text(const cc_text_style_t *style, float x, float y, const char *utf8);
// Shorthands.
float cc_txt(cc_font_id_t font, float x, float y, cc_color_t color, const char *utf8);
float cc_txt_al(cc_font_id_t font, float x, float y, cc_color_t color, cc_align_t align, const char *utf8);
// Text with a 1 px drop shadow (the references' engraved/embossed look).
float cc_txt_sh(cc_font_id_t font, float x, float y, cc_color_t color, cc_color_t shadow, const char *utf8);
float cc_text_width(cc_font_id_t font, float tracking, const char *utf8);
float cc_text_cap(cc_font_id_t font);       // cap height, px
float cc_text_line(cc_font_id_t font);      // line advance, px
// Glyph run cache (font.c): lifetime hits, recordings and arena resets; reset drops every run
// (tests, and a theme or font change would call it).
void cc_text_cache_stats(uint32_t *hits, uint32_t *records, uint32_t *resets);
void cc_text_cache_reset(void);
// Draws a printf-formatted string (static buffer; Core 0 only).
float cc_txtf(cc_font_id_t font, float x, float y, cc_color_t color, const char *fmt, ...)
	__attribute__((format(printf, 5, 6)));

#endif
