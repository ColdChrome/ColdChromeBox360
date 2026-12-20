// ColdChromeBox360 - dual theme engine (ui_blades).
//
// Two palettes with identical geometry:
//   Light (default) "Vista Crystal Chrome"  - brushed silver frames, frosted white-blue glass,
//                                             lime #7CC818 / cyan #2CD4E8 steps, dark slate text
//                                             (ui_concepts/01-06, 08, 09, 12).
//   Dark            "Obsidian Chrome / Studio Night" - smoked obsidian glass #14181F-#1E242E @ 82%,
//                                             gunmetal bevels #3A424F with top speculars,
//                                             neon lime #8EFF1A, electric cyan #00F0FF, amber #FFA826
//                                             (ui_concepts/07, 10, 11).
// Every colour the UI draws comes from here by role, so every screen has both looks. Toggling never
// snaps: the live palette is a per-channel interpolation of the two, driven by an eased 0..1 blend
// that animates over CC_THEME_FADE_SECONDS.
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
	// Backdrop: vertical base ramp, a brighter bloom, darker right edge, light streaks.
	cc_color_t bg_top, bg_bottom;
	cc_color_t bg_glow;
	cc_color_t bg_edge;
	cc_color_t bg_streak;
	// Glass panels (content panels, cards)
	cc_color_t glass_top, glass_bottom;
	cc_color_t glass_border;       // outer rim line
	cc_color_t glass_specular;     // top highlight band (alpha carries strength)
	cc_color_t glass_inner_shadow; // drop shadow / inner dark edge
	cc_color_t glass_rim_hi;       // bright inner bevel line
	cc_color_t title_top, title_bottom; // panel title strips
	cc_color_t inset_top, inset_bottom; // recessed list wells
	cc_color_t divider;            // 1 px separators in lists
	// Header plate (chrome glass)
	cc_color_t chrome_top, chrome_bottom;
	cc_color_t chrome_specular;
	cc_color_t plate_hi;           // raised inner plate highlight
	// Logo lettering
	cc_color_t logo_hi, logo_mid, logo_lo, logo_rim, logo_halo;
	cc_color_t logo_lime_hi, logo_lime_lo, logo_blue_hi, logo_blue_lo;
	// Text
	cc_color_t text_primary, text_secondary, text_on_accent;
	cc_color_t text_shadow;        // engraved light shadow under dark text (light theme)
	cc_color_t text_on_dark;       // text on dark wells / rows
	cc_color_t text_on_dark_dim;
	// Accents / LEDs
	cc_color_t accent_lime, accent_cyan, accent_amber, accent_red;
	cc_color_t lime_hi, cyan_hi, amber_hi;
	// Sequencer
	cc_color_t row_top, row_bottom, row_border; // dark slate track plates
	cc_color_t step_off_top, step_off_bottom, step_border;
	cc_color_t playhead;
	// Dark displays (waveform, spectrum, oscilloscope, VU)
	cc_color_t display_top, display_bottom, display_rim, display_grid;
	// Knobs
	cc_color_t knob_top, knob_bottom, knob_rim, knob_track, knob_mark;
	// Selection (list rows, menu items)
	cc_color_t select_top, select_bottom, select_rim, select_glow;
	// Buttons (pill buttons, chips)
	cc_color_t button_top, button_bottom, button_rim, button_text;
	// Blade tabs: colour pulled toward `tab_neutral` by tab_neutral.a for inactive tabs.
	cc_color_t blade[CC_BLADE_TAB_COLORS];
	cc_color_t blade_inactive;
	cc_color_t tab_neutral;
	cc_color_t tab_label, tab_label_halo, tab_label_active, tab_label_active_halo;
	// Footer legend strip
	cc_color_t footer_top, footer_bottom, footer_line, footer_text;
	// Controller glyph colors (A/B/X/Y), shoulder/back glyph plates.
	cc_color_t btn_a, btn_b, btn_x, btn_y;
	cc_color_t glyph_plate_top, glyph_plate_bottom, glyph_plate_text;
	// Overlays
	cc_color_t dim;                // Quick Menu backdrop dim
	cc_color_t menu_top, menu_bottom, menu_rim;
	cc_color_t toast_top, toast_bottom;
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
// Eased blend (what the live palette uses): 0 light .. 1 dark.
float cc_theme_mix(void);
const char *cc_theme_name(cc_theme_id_t id);

// Static palettes (for tests and the settings preview).
const cc_theme_t *cc_theme_palette(cc_theme_id_t id);

// Helpers
cc_color_t cc_rgb_hex(uint32_t rgb, float alpha);
cc_color_t cc_color_lerp(cc_color_t a, cc_color_t b, float t);
cc_color_t cc_color_alpha(cc_color_t c, float alpha_mul);
// Mixes toward white (amount > 0) or black (amount < 0), alpha kept.
cc_color_t cc_color_shade(cc_color_t c, float amount);
uint32_t cc_color_argb(cc_color_t c);

#endif
