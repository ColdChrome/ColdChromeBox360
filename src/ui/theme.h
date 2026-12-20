// ColdChromeBox360 - dual theme engine (ui_blades).
//
// Two palettes with identical geometry:
//   Light (default) "Vista Crystal Chrome"  - brushed silver frames, frosted white-blue glass,
//                                             lime #7CC818 / cyan #2CD4E8 steps, dark slate text.
//   Dark            "Obsidian Chrome / Studio Night" - smoked obsidian glass #14181F-#1E242E @ 82%,
//                                             gunmetal bevels #3A424F with top speculars,
//                                             neon lime #8EFF1A, electric cyan #00F0FF, amber #FFA826.
// Toggling never snaps: the live palette is a per-channel interpolation of the two, driven by an
// eased 0..1 blend that animates over CC_THEME_FADE_SECONDS.
#ifndef CC_THEME_H
#define CC_THEME_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	float r, g, b, a;
} cc_color_t;

typedef enum {
	CC_THEME_LIGHT = 0,
	CC_THEME_DARK = 1,
} cc_theme_id_t;

enum {
	CC_BLADE_TAB_COLORS = 6,
};

typedef struct {
	// Backdrop
	cc_color_t bg_top, bg_bottom;
	cc_color_t bg_glow;            // soft radial glow behind the content
	// Glass panels
	cc_color_t glass_top, glass_bottom;
	cc_color_t glass_border;       // 1 px outer rim
	cc_color_t glass_specular;     // top highlight band (alpha carries strength)
	cc_color_t glass_inner_shadow;
	// Chrome (header bar, bevels, knobs)
	cc_color_t chrome_top, chrome_bottom;
	cc_color_t chrome_specular;
	// Text
	cc_color_t text_primary, text_secondary, text_on_accent;
	// Accents / LEDs
	cc_color_t accent_lime, accent_cyan, accent_amber, accent_red;
	// Sequencer steps
	cc_color_t step_off_top, step_off_bottom, step_border;
	cc_color_t playhead;
	// Blade tabs, left to right: Song Player, Sequencer, Drum Synths, Crate Digger, Arranger, Community
	cc_color_t blade[CC_BLADE_TAB_COLORS];
	cc_color_t blade_inactive;
	// Footer legend strip
	cc_color_t footer_top, footer_bottom;
	// Controller glyph colors (A/B/X/Y) - same in both themes, but kept here so skins can change them.
	cc_color_t btn_a, btn_b, btn_x, btn_y;
} cc_theme_t;

#define CC_THEME_FADE_SECONDS 0.45f

void cc_theme_init(cc_theme_id_t initial);
// Starts a crossfade to the other theme (or to target). Safe to call mid-fade: it reverses smoothly.
void cc_theme_toggle(void);
void cc_theme_set(cc_theme_id_t target);
// Advances the crossfade; dt in seconds. Call once per frame.
void cc_theme_update(float dt);
// The live, interpolated palette.
const cc_theme_t *cc_theme(void);
cc_theme_id_t cc_theme_target(void);
// Raw 0 (light) .. 1 (dark) blend position, before easing.
float cc_theme_blend(void);
const char *cc_theme_name(cc_theme_id_t id);

// Static palettes (for tests and the settings preview).
const cc_theme_t *cc_theme_palette(cc_theme_id_t id);

// Helpers
cc_color_t cc_rgb_hex(uint32_t rgb, float alpha);
cc_color_t cc_color_lerp(cc_color_t a, cc_color_t b, float t);
cc_color_t cc_color_alpha(cc_color_t c, float alpha_mul);
uint32_t cc_color_argb(cc_color_t c);

#endif
