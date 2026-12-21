// ColdChromeBox360 - shared UI internals (ui_blades): widgets, screen entry points, data sources.
//
// Widgets draw the recurring pieces of the reference renders (glass plates and panels, the chrome
// logo, step cells, knobs, controller glyphs, legends, meters) from the live theme, so every
// screen gets both looks and the crossfade for free. Coordinates are 1280x720 UI pixels measured
// off ui_concepts/ (scaled by 1280 / 2720).
#ifndef CC_UI_INTERNAL_H
#define CC_UI_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "atlas.h"
#include "blades.h"
#include "easing.h"
#include "font.h"
#include "renderer.h"
#include "theme.h"
#include "ui_data.h"

#define CC_DEG (3.14159265f / 180.0f)

// Per-poll rates were tuned at 60 polls a second: this scales them by the measured poll interval
// (1 at 60 fps, clamped so a long hitch doesn't jump a value end to end).
static inline float ui_rate_scale(const cc_ui_t *ui)
{
	const float k = ui->frame_dt * 60.0f;
	return k < 0.0f ? 0.0f : k > 6.0f ? 6.0f : k;
}

static inline cc_color_t rgb(uint32_t hex)
{
	return cc_rgb_hex(hex, 1.0f);
}

static inline cc_color_t rgba(uint32_t hex, float a)
{
	return cc_rgb_hex(hex, a);
}

// Light-theme value, dark-theme value, blended by the live theme position (for the few colours
// that are screen specific rather than palette roles).
cc_color_t ui_tc(uint32_t light, float la, uint32_t dark, float da);
float ui_dark(void);

// --- Backdrop and chrome ------------------------------------------------------------------------------
typedef enum {
	UI_BG_SILVER = 0, // 02-06, 08, 09, 12: light silver-blue
	UI_BG_TEAL,       // 01: deeper teal-blue
} ui_bg_t;
void w_backdrop(ui_bg_t kind, float time);

// Header glass plate; swoosh_x > 0 adds the raised inner plate whose left edge is an S-curve there.
void w_plate(float x, float y, float w, float h, float r);
void w_plate_swoosh(float x, float y, float w, float h, float r, float swoosh_x, float swoosh_w);
// A one-line info strip under a logo plate (the header sub-bar).
void w_strip(float x, float y, float w, float h, float r);

typedef enum {
	LOGO_SILVER = 0,
	LOGO_LIME,
	LOGO_BLUE,
} ui_logo_tint_t;
typedef struct {
	const char *text;
	ui_logo_tint_t tint;
} ui_logo_seg_t;
// The chrome COLDCHROMEBOX 360 lettering. If orb_index >= 0, that letter (an O) is replaced by
// the generic chrome orb. Returns the width drawn.
float w_logo(float x, float y, cc_font_id_t font, float tracking, const ui_logo_seg_t *segs, uint32_t n, int orb_index);
void w_orb(float cx, float cy, float r);

// --- Panels -----------------------------------------------------------------------------------------------
// Glass pane: frost 0 = nearly clear (01), 1 = frosted white (02); sheen = diagonal specular strength.
void w_glass(float x, float y, float w, float h, float r, float frost, float sheen);
void w_panel(float x, float y, float w, float h, float r);       // frosted (frost 1)
void w_panel_smoked(float x, float y, float w, float h, float r); // 04's dark panes
void w_panel_steel(float x, float y, float w, float h, float r, float th, const char *title, cc_font_id_t font);
// Smoked pane with a chrome title strip (tab_w 0) or a slanted title tab tab_w wide.
void w_panel_dark_titled(float x, float y, float w, float h, float r, float th, const char *title, cc_font_id_t font,
	float tab_w);
// Panel with a title strip of height th and its title text (font, x offset).
void w_panel_titled(float x, float y, float w, float h, float r, float th, const char *title, cc_font_id_t font);
void w_well(float x, float y, float w, float h, float r);
void w_display(float x, float y, float w, float h, float r);
void w_row_plate(float x, float y, float w, float h, float r, bool selected);
void w_select(float x, float y, float w, float h, float r, float strength);
void w_divider(float x, float y, float w);

// --- Controls -------------------------------------------------------------------------------------------
typedef enum {
	STEP_OFF = 0,
	STEP_LIME,
	STEP_CYAN,
	STEP_AMBER,
	STEP_WHITE,
} ui_step_t;
void w_step(float x, float y, float w, float h, ui_step_t kind, float glow, float flash);
// Look cache counters (widgets.c): replays, recordings, and recordings that overflowed and drew directly.
// The flash halo under step pads (off while the page is moving: the white flash still shows).
void w_step_flash_glow(bool on);
void ui_look_stats(uint32_t *hits, uint32_t *records, uint32_t *fallbacks);
// Cached block (widgets.c): draw() is recorded once per distinct key (+ the theme blend) and replayed
// in place after that. draw() must depend on nothing but the key and the theme, and must not change
// the layer, alpha or clip.
void ui_cached(const float *key, uint32_t n, void (*draw)(const void *ctx), const void *ctx);
void ui_block_stats(uint32_t *hits, uint32_t *records);

// --- File I/O off Core 0 (blades.c) ------------------------------------------------------------------------
// Saves, loads, directory listings and drive probes started from input handlers run as a job on the
// storage worker (Core 2), never on the UI thread: run() there, then done() on Core 0 from
// cc_blades_update once it finished. One job at a time; ui_io_start returns false while one runs.
// Without a running worker (start-up, host tests) run() and done() happen inline, as before.
typedef void (*ui_io_run_t)(void);
typedef void (*ui_io_done_t)(cc_ui_t *ui);
bool ui_io_start(cc_ui_t *ui, ui_io_run_t run, ui_io_done_t done);
bool ui_io_busy(void);
bool ui_io_on_worker(void); // inside run(): true on the worker
void ui_io_poll(cc_ui_t *ui);
void w_cursor(float x, float y, float w, float h, float r, float time);
// Rotary knob: value 0..1 over a 270-degree sweep; arc shows the value in `arc`.
void w_knob(float cx, float cy, float r, float value, cc_color_t arc, bool big);
void w_knob_chrome(float cx, float cy, float r, float value, cc_color_t arc);
void w_fader(float x, float y, float w, float h, float value, bool vertical, cc_color_t fill);
void w_button(float x, float y, float w, float h, float r, const char *label, cc_font_id_t font, bool hot);
void w_chip(float x, float y, float w, float h, const char *label, cc_font_id_t font, cc_color_t lit, bool on);
void w_checkbox(float x, float y, float s, bool checked);
void w_stars(float x, float y, float size, float rating, cc_color_t color);
void w_progress(float x, float y, float w, float h, float frac, float time, bool shimmer);
void w_vu(float x, float y, float w, float h, float l, float r, float hold_l, float hold_r);
void w_icon(cc_icon_t icon, float x, float y, float size, cc_color_t color);
void w_spinner_box(float x, float y, float w, float h, const char *text);
// Procedural cover art (seed, dominant colour 0xRRGGBB) until scraped covers are cached.
void w_cover(float x, float y, float w, float h, uint32_t seed, uint32_t color);

// --- Controller glyphs and legends -----------------------------------------------------------------
typedef enum {
	GLYPH_A = 0,
	GLYPH_B,
	GLYPH_X,
	GLYPH_Y,
	GLYPH_LB_RB,
	GLYPH_LT_RT,
	GLYPH_BACK,      // round "view" glyph (two overlapping squares)
	GLYPH_BACK_PILL, // "Back" pill (07)
	GLYPH_START,
	GLYPH_LS,        // L / R stick glyphs (05 "L / R Pan & Zoom")
	GLYPH_RS,        // right stick click (Play / Pause; the renders show the Back glyph there)
	GLYPH_L_R,
	GLYPH_ORB,       // chrome orb before "COLDCHROMEBOX 360 v1.0"
	GLYPH_NONE,
} ui_glyph_t;
void w_btn(float cx, float cy, float r, ui_glyph_t g);
// Draws a glyph with its label; returns the x after the label.
float w_legend(float x, float cy, ui_glyph_t g, const char *text, cc_font_id_t font, cc_color_t color,
	cc_color_t shadow);
float w_glyph_width(ui_glyph_t g, float r);
// Glyph radius for the following legends (default 10 px; some footers use smaller glyphs).
void w_legend_size(float r);

// --- Visualisers ----------------------------------------------------------------------------------------
// Waveforms are drawn from a deterministic generator (seed) until real sample data is bound.
void w_wave(float x, float y, float w, float h, uint32_t seed, cc_color_t color, float glow, float amp);
void w_wave_bars(float x, float y, float w, float h, uint32_t seed, cc_color_t color, float amp);
void w_spectrum(float x, float y, float w, float h, const float *bands, uint32_t n, float time, bool rainbow);
void w_scope(float x, float y, float w, float h, const float *pts, uint32_t n, cc_color_t color);
void w_visualizer3d(float x, float y, float w, float h, const cc_ui_t *ui);

// --- Blade tabs and transitions -------------------------------------------------------------------------
void ui_tabs_draw(const cc_ui_t *ui);
// The Media Vault's own four category tabs (12), `category` in front.
void ui_vault_tabs_draw(uint32_t category, float time);

// --- Screens ----------------------------------------------------------------------------------------------
// Each draws its header, content panels and footer for the view (the shell draws backdrop/tabs).
void scr_song_draw(const cc_ui_t *ui, bool content_only);
void scr_sequencer_draw(const cc_ui_t *ui, bool content_only);
void scr_drums_draw(const cc_ui_t *ui, bool content_only);
void scr_synth_draw(const cc_ui_t *ui, bool content_only);
void scr_crate_draw(const cc_ui_t *ui, bool content_only);
void scr_arranger_draw(const cc_ui_t *ui, bool content_only);
void scr_community_draw(const cc_ui_t *ui, bool content_only);
void scr_hub_draw(const cc_ui_t *ui, bool content_only);
// Header / footer parts per view (drawn outside the sliding content during transitions).
void scr_header_draw(const cc_ui_t *ui, cc_view_t view);
void scr_footer_draw(const cc_ui_t *ui, cc_view_t view);
ui_bg_t scr_backdrop(cc_view_t view);

// Per-view input (D-pad, A/X/Y, sticks as the view uses them). B, LB/RB, LT/RT, Back, Start and the
// Play/Pause button are handled by the shell.
void scr_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void seq_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void drums_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void synth_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void song_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void crate_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void arranger_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void community_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void hub_input(cc_ui_t *ui, const cc_pad_state_t *pad);

// Shared header pieces.
// Draws the logo so it spans exactly `width` px (tracking solved from the face's natural width).
float hdr_logo(float x, float y, cc_font_id_t font, float width, const ui_logo_seg_t *segs, uint32_t n, int orb_index);
// The engraved text colour used on light chrome (dark ink, white emboss) and its shadow.
cc_color_t ui_ink(void);
cc_color_t ui_ink_shadow(void);
// Text on the light glass: ink with the emboss shadow.
float ui_label(cc_font_id_t font, float x, float y, const char *text);
float ui_label_al(cc_font_id_t font, float x, float y, cc_align_t align, const char *text);
// Text on the light glass with letter spacing (the renders' type runs narrower than Roboto).
float ui_label_tr(cc_font_id_t font, float x, float y, float tracking, const char *text);
// Legend row entry.
typedef struct {
	ui_glyph_t glyph;
	const char *text;
	float x, cy;
} ui_legend_t;
void ui_legends(const ui_legend_t *l, uint32_t n, cc_font_id_t font, cc_color_t color, cc_color_t shadow);

// Per-frame screen work outside input (movie scrub playhead, crate auto-preview).
void scr_update(cc_ui_t *ui, float dt);
void crate_update(cc_ui_t *ui);
void song_update(cc_ui_t *ui, float dt);

// --- NETWORK PEERS (peers_ui.c) ----------------------------------------------------------------------
#include "../net/peer_stream.h"
#include "peers_ui.h"
// One shared item of one peer: library(slot)->items[index].
typedef struct {
	uint8_t slot;
	uint16_t index;
} ui_peer_ref_t;
void ui_peers_tick(void);                              // snapshot the view once per frame
const cc_peer_view_t *ui_peer_view(void);
const cc_peer_info_t *ui_peer_info(uint32_t slot);     // NULL if not in the view
uint32_t ui_peer_items(cc_share_cat_t cat, const ui_peer_ref_t **out); // across reachable peers
const cc_peer_item_t *ui_peer_item(ui_peer_ref_t r);
void ui_peers_refresh_all(void);
// The empty / waiting state of a category's peer list: false when items can be listed. title is
// "NETWORK OFFLINE", "No consoles found - add by IP", "FETCHING LIBRARY ..." etc.
bool ui_peer_state(cc_share_cat_t cat, char *title, size_t tn, char *sub, size_t sn);
// "MUSIC  .wav  4:05  42.1 MB"
void ui_peer_item_detail(const cc_peer_item_t *it, char *out, size_t n);
// "CHROMEKID @ 192.168.1.20"
void ui_peer_where(uint32_t slot, char *out, size_t n);
// Footer-style status: save progress / stream line ("" if none). Returns save progress 0..1 or -1.
float ui_peer_activity(char *out, size_t n);
// Actions with a status message.
void ui_peer_open(cc_ui_t *ui, ui_peer_ref_t r);
void ui_peer_save(cc_ui_t *ui, ui_peer_ref_t r);
void ui_share_toggle(cc_ui_t *ui, int cat); // -1 = master switch
// A small "(LS) Network Peers" / "(LS) Local Library" legend at a panel title's right end.
void ui_peer_toggle_hint(float right, float cy, bool net, const char *local_name, bool dark_panel);
// Centered empty-state text in a panel (dark: light ink on smoked glass).
void ui_peer_empty(float cx, float y, cc_share_cat_t cat, bool dark_panel);

// Modals (peers_ui.c, media_vault.c, scr_arranger.c).
void ui_ip_open(cc_ui_t *ui);
// Opens the Trigger-Reverse Movie Sampler on a .VOB (Song Player, movie mode).
void ui_open_movie(cc_ui_t *ui, const char *path, const char *title);
void ui_ip_text(const cc_ui_t *ui, char *out, size_t n); // "192.168.1.20"
void ip_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void meta_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void pick_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void ui_modals_update(cc_ui_t *ui, float dt);
void ui_modals_draw(const cc_ui_t *ui);
void meta_draw(const cc_ui_t *ui);
void pick_draw(const cc_ui_t *ui);
// Shared modal chrome: dims the screen and draws a titled frosted panel.
void ui_modal_frame(float x, float y, float w, float h, const char *title);
// On-screen keyboard (console: xsdk_xam_keyboard; false on the host). Poll: 0 pending, 1 done, -1
// cancelled / failed / none open.
bool ui_kbd_open(const char *title, const char *desc, const char *def);
int ui_kbd_poll(char *out, size_t n);
bool ui_kbd_busy(void);
// Lays out legends left to right from x with a gap; returns the end x.
float ui_legend_run(const ui_legend_t *l, uint32_t n, float x, float cy, float gap, cc_font_id_t font, cc_color_t c,
	cc_color_t sh);

// Overlays
void qm_draw(const cc_ui_t *ui);
void qm_input(cc_ui_t *ui, const cc_pad_state_t *pad);
// Commits a SONG SETTINGS change still held open (the Quick Menu closes, or the D-pad was released).
void qm_end_edit(cc_ui_t *ui);
void toast_draw(const cc_ui_t *ui);
// The status toast (ui_set_status): bottom centre, over everything but the perf HUD.
void status_draw(const cc_ui_t *ui);
// Song Player: RS previews the Chop Lab slice there (true) instead of play / pause.
bool song_rs_preview(cc_ui_t *ui);
// Crate Digger: RS auditions the loaded sample there (true) instead of play / pause.
bool crate_rs_preview(cc_ui_t *ui);
// Per-frame watchers that turn background results (rips, saves, streams, scans, bounces, remote
// project loads) into status toasts, and apply a remote project once it has loaded.
void ui_events_update(cc_ui_t *ui);
// The Chop Lab's waveform (lab_view.c): min / max per column of the whole source or the region,
// cached until the source or region changes. NULL when no sample is loaded.
enum {
	UI_WAVE_MAX = 256,
};
typedef struct {
	uint32_t n;
	uint32_t first, last; // source frames the columns cover
	float mins[UI_WAVE_MAX], maxs[UI_WAVE_MAX];
} ui_wave_t;
const ui_wave_t *ui_lab_wave(bool whole, uint32_t columns);
void ui_wave_draw(const ui_wave_t *w, float x, float y, float width, float h, cc_color_t color, float amp);
float ui_wave_x(const ui_wave_t *w, float x, float width, uint32_t frame); // a source frame's x
void vault_draw(const cc_ui_t *ui);
void vault_input(cc_ui_t *ui, const cc_pad_state_t *pad);

// --- Actions (shared by the Quick Menu and the per-view buttons) ------------------------------------------
void ui_publish(cc_ui_t *ui);               // cc_song_publish now
void ui_mark_dirty(cc_ui_t *ui);            // publish soon (rate-limited, for stick macros)
// Ends an A + stick edit whose A release the screen will not see (an overlay took the pad, the view
// changed, undo / redo, the pad was swapped or unplugged): commits it to history and publishes it.
void ui_end_edit(cc_ui_t *ui);
void ui_toggle_step(cc_ui_t *ui, uint32_t track, uint32_t step);
void ui_set_step(cc_ui_t *ui, uint32_t track, uint32_t step, uint8_t velocity, int8_t pitch, const char *label);
bool ui_undo(cc_ui_t *ui);
bool ui_redo(cc_ui_t *ui);
void ui_copy_paste(cc_ui_t *ui);
void ui_reset_track(cc_ui_t *ui);
void ui_reroll(cc_ui_t *ui);
void ui_panic(cc_ui_t *ui);
void ui_play_toggle(cc_ui_t *ui);
void ui_play(cc_ui_t *ui, cc_play_mode_t mode, uint32_t start);
void ui_stop(cc_ui_t *ui);
void ui_set_status(cc_ui_t *ui, const char *text);
void ui_quick_save(cc_ui_t *ui);           // Quick Save on the worker (status toast with the result)
void ui_switch_view(cc_ui_t *ui, cc_view_t view, cc_transition_t how);

// Flash every cell of a pattern (whole-pattern undo/redo, paste, reroll).
void ui_flash_all(cc_ui_t *ui);

#endif
