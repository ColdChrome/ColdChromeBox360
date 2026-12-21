// ColdChromeBox360 - widgets (ui_blades): the recurring pieces of the reference renders.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui_internal.h"

cc_color_t ui_tc(uint32_t light, float la, uint32_t dark, float da)
{
	return cc_color_lerp(cc_rgb_hex(light, la), cc_rgb_hex(dark, da), cc_theme_mix());
}

float ui_dark(void)
{
	return cc_theme_mix();
}


// --- Backdrop ---------------------------------------------------------------------------------------------

void w_backdrop(ui_bg_t kind, float time)
{
	const cc_theme_t *t = cc_theme();
	const float d = ui_dark();
	// Base ramp. The Sequencer render (01) sits on a deeper teal-blue than the silver of the others.
	cc_color_t top = t->bg_top, bottom = t->bg_bottom, edge = t->bg_edge;
	if (kind == UI_BG_TEAL) {
		top = cc_color_lerp(rgb(0xA9C5CF), t->bg_top, d);
		bottom = cc_color_lerp(rgb(0x5E7884), t->bg_bottom, d);
		edge = cc_color_lerp(rgba(0x3F5B67, 0.75f), t->bg_edge, d);
	}
	cc_grad_t g = cc_grad3(top, 0.55f, cc_color_lerp(top, bottom, 0.45f), bottom);
	const float full[4] = { 0, 0, 0, 0 };
	cc_r_rrect4(-2, -2, CC_SCREEN_W + 4, CC_SCREEN_H + 4, full, &g, 90.0f);
	// Darker right edge and lower band (the renders vignette toward the right).
	cc_r_rect_hgrad(760, 0, 520, CC_SCREEN_H, cc_color_alpha(edge, 0.0f), edge);
	cc_r_rect_vgrad(0, 520, CC_SCREEN_W, 200, cc_color_alpha(edge, 0.0f), cc_color_alpha(edge, 0.6f));
	// Soft bloom behind the content, slowly breathing.
	const float breathe = 0.88f + 0.12f * sinf(time * 0.5f);
	cc_r_glow_disc(640.0f, 250.0f, 620.0f, cc_color_alpha(t->bg_glow, breathe * 0.85f));
	// Light streaks: long thin swooshes sweeping down-right, as in the renders' background.
	const cc_color_t s = t->bg_streak;
	for (int i = 0; i < 4; i++) {
		const float off = (float)i * 70.0f + 10.0f * sinf(time * 0.21f + (float)i);
		float pts[2 * 24];
		for (int k = 0; k < 24; k++) {
			const float u = (float)k / 23.0f;
			pts[2 * k] = 300.0f + u * 1100.0f;
			pts[2 * k + 1] = 40.0f + off + u * u * 520.0f - u * 140.0f;
		}
		cc_r_polyline(pts, 24, 1.2f + (float)(i & 1), cc_color_alpha(s, 0.55f - 0.1f * (float)i));
		cc_r_polyline(pts, 24, 14.0f, cc_color_alpha(s, 0.06f));
	}
}

// --- Glass ----------------------------------------------------------------------------------------------

// The renders' glass: a tinted body whose opacity (`frost`) ranges from nearly clear (01's panels show
// the teal backdrop through them) to frosted white (02), a broad diagonal specular sheen from the
// top-left, a soft drop shadow, a dark outer rim and a bright inner bevel. In the dark theme every
// pane is the same smoked obsidian, so frost only matters in the light palette.
static void glass(float x, float y, float w, float h, float r, cc_color_t top, cc_color_t bottom, float frost, float sheen)
{
	const cc_theme_t *t = cc_theme();
	const float d = ui_dark();
	const float k = cc_lerpf(0.22f + 0.78f * frost, 1.0f, d);
	cc_r_glow(x + 2, y + 5, w - 4, h - 3, r, 10.0f, cc_color_alpha(t->glass_inner_shadow, 0.9f));
	cc_r_rrect(x, y, w, h, r, cc_color_alpha(top, k), cc_color_alpha(bottom, k));
	if (sheen > 0.0f) {
		// Steep diagonal from the top-left corner (measured on 01: bright corner, half strength a
		// quarter of the way along, gone by ~45%).
		cc_grad_t g = cc_grad3(cc_color_alpha(t->glass_specular, sheen), 0.2f, cc_color_alpha(t->glass_specular, sheen * 0.45f),
			cc_color_alpha(t->glass_specular, 0.0f));
		cc_grad_add(&g, 0.1f, cc_color_alpha(t->glass_specular, sheen * 0.8f));
		cc_grad_add(&g, 0.32f, cc_color_alpha(t->glass_specular, sheen * 0.08f));
		cc_grad_add(&g, 0.42f, cc_color_alpha(t->glass_specular, 0.0f));
		const float radii[4] = { r, r, r, r };
		cc_r_rrect4(x + 1, y + 1, w - 2, h - 2, radii, &g, 75.0f);
	}
	// Top gloss band.
	cc_r_rrect(x + 2, y + 2, w - 4, fminf(h * 0.35f, 30.0f), r - 1, cc_color_alpha(t->glass_specular, 0.22f),
		cc_color_alpha(t->glass_specular, 0.0f));
	cc_r_rrect_stroke(x, y, w, h, r, 1.0f, cc_color_alpha(t->glass_inner_shadow, 1.4f));
	cc_r_rrect_stroke(x + 1, y + 1, w - 2, h - 2, r - 1, 1.2f, t->glass_rim_hi);
}

void w_glass(float x, float y, float w, float h, float r, float frost, float sheen)
{
	const cc_theme_t *t = cc_theme();
	glass(x, y, w, h, r, t->glass_top, t->glass_bottom, frost, sheen);
}

void w_plate(float x, float y, float w, float h, float r)
{
	const cc_theme_t *t = cc_theme();
	glass(x, y, w, h, r, t->chrome_top, t->chrome_bottom, 0.75f, 0.6f);
	cc_r_rect(x + r, y + h - 4, w - 2 * r, 1, cc_color_alpha(t->glass_rim_hi, 0.6f));
}

void w_plate_swoosh(float x, float y, float w, float h, float r, float swoosh_x, float swoosh_w)
{
	// 01: a mostly clear plate whose left part (behind the logo) is frosted white, bounded by an
	// S-curve that leans right toward the top.
	const cc_theme_t *t = cc_theme();
	glass(x, y, w, h, r, t->chrome_top, t->chrome_bottom, 0.0f, 0.0f);
	enum { N = 24 };
	float ys[N + 1], xl[N + 1], xr[N + 1];
	const float top = y + 2, bot = y + h - 2;
	for (int i = 0; i <= N; i++) {
		const float v = (float)i / N;
		ys[i] = top + (bot - top) * v;
		const float sv = 0.5f - 0.5f * cosf(v * 3.14159265f); // 0 at the top .. 1 at the bottom
		const float ry = v < 0.1f ? (0.1f - v) * 10.0f : v > 0.9f ? (v - 0.9f) * 10.0f : 0.0f;
		xl[i] = x + 2 + r * (1.0f - sqrtf(fmaxf(0.0f, 1.0f - ry * ry)));
		xr[i] = swoosh_x + swoosh_w * (1.0f - sv);
	}
	const float k = 1.0f - 0.75f * ui_dark();
	const cc_grad_t across = cc_grad3(cc_color_alpha(t->plate_hi, 1.0f * k), 0.85f, cc_color_alpha(t->plate_hi, 0.9f * k),
		cc_color_alpha(t->plate_hi, 0.55f * k));
	const cc_grad_t along = cc_grad3(rgba(0xFFFFFF, 1.0f), 0.55f, rgba(0xFFFFFF, 0.8f), rgba(0xFFFFFF, 0.9f));
	cc_r_yspan(ys, xl, xr, N, &across, &along);
	// The curve's bright lip and its shadow side.
	float pts[2 * (N + 1)];
	for (int i = 0; i <= N; i++) {
		pts[2 * i] = xr[i] + 1.5f;
		pts[2 * i + 1] = ys[i];
	}
	cc_r_polyline(pts, N + 1, 3.0f, cc_color_alpha(t->glass_inner_shadow, 0.35f));
	for (int i = 0; i <= N; i++)
		pts[2 * i] = xr[i] - 0.5f;
	cc_r_polyline(pts, N + 1, 1.5f, cc_color_alpha(t->glass_rim_hi, 0.95f));
}

void w_strip(float x, float y, float w, float h, float r)
{
	const cc_theme_t *t = cc_theme();
	cc_r_rrect(x, y, w, h, r, cc_color_lerp(t->chrome_top, t->chrome_bottom, 0.3f), t->chrome_bottom);
	cc_r_rect(x + r, y, w - 2 * r, 1, cc_color_alpha(t->glass_inner_shadow, 0.9f));
	cc_r_rect(x + r, y + 1, w - 2 * r, 1, cc_color_alpha(t->glass_rim_hi, 0.7f));
}

// --- Logo --------------------------------------------------------------------------------------------------

void w_orb(float cx, float cy, float r)
{
	const cc_atlas_rect_t o = cc_atlas_sprite(CC_SPRITE_ORB);
	cc_r_glow_disc(cx, cy + r * 0.15f, r * 1.5f, rgba(0x000000, 0.25f));
	cc_r_image(cx - r, cy - r, 2 * r, 2 * r, o.x, o.y, (float)(o.x + o.w), (float)(o.y + o.h), rgb(0xFFFFFF));
}

float w_logo(float x, float y, cc_font_id_t font, float tracking, const ui_logo_seg_t *segs, uint32_t n, int orb_index)
{
	const cc_theme_t *t = cc_theme();
	const float cap = cc_text_cap(font);
	float pen = x;
	int letter = 0;
	for (uint32_t i = 0; i < n; i++) {
		cc_grad_t ramp;
		switch (segs[i].tint) {
		case LOGO_LIME:
			ramp = cc_grad3(t->logo_lime_hi, 0.48f, t->logo_lime_lo, cc_color_shade(t->logo_lime_lo, 0.25f));
			cc_grad_add(&ramp, 0.52f, cc_color_shade(t->logo_lime_lo, -0.15f));
			break;
		case LOGO_BLUE:
			ramp = cc_grad3(t->logo_blue_hi, 0.48f, t->logo_blue_lo, cc_color_shade(t->logo_blue_lo, 0.35f));
			cc_grad_add(&ramp, 0.52f, cc_color_shade(t->logo_blue_lo, -0.15f));
			break;
		default:
			// Chrome: bright sky above a horizon at mid height, a darker reflected band just below it,
			// lightening again toward the base (ui_concepts/02, zoomed).
			ramp = cc_grad3(t->logo_hi, 0.48f, t->logo_mid, t->logo_lo);
			cc_grad_add(&ramp, 0.52f, cc_color_shade(t->logo_mid, -0.22f));
			break;
		}
		cc_text_style_t st = cc_text_style(font, rgb(0xFFFFFF));
		st.ramp = &ramp;
		st.tracking = tracking;
		st.stroke = t->logo_rim;
		st.halo = t->logo_halo;
		// Draw letter by letter so one O can become the orb.
		for (const char *p = segs[i].text; *p; p++, letter++) {
			const char ch[2] = { *p, 0 };
			const float adv = cc_text_width(font, 0, ch);
			if (letter == orb_index) {
				w_orb(pen + adv * 0.5f, y + cap * 0.5f, cap * 0.58f);
			} else {
				cc_text(&st, pen, y, ch);
			}
			pen += adv + tracking;
		}
	}
	return pen - x - tracking;
}

// --- Panels -------------------------------------------------------------------------------------------------

void w_panel(float x, float y, float w, float h, float r)
{
	w_glass(x, y, w, h, r, 1.0f, 0.35f);
}

void w_panel_smoked(float x, float y, float w, float h, float r)
{
	// 04's dark smoked panes (dark in both themes).
	const cc_theme_t *t = cc_theme();
	cc_r_glow(x + 2, y + 5, w - 4, h - 3, r, 10.0f, rgba(0x000000, 0.35f));
	cc_r_rrect(x, y, w, h, r, ui_tc(0x48545D, 0.94f, 0x262D37, 0.92f), ui_tc(0x2C353C, 0.94f, 0x161B22, 0.92f));
	cc_r_rrect(x + 2, y + 2, w - 4, fminf(h * 0.3f, 50.0f), r - 1, rgba(0xFFFFFF, 0.10f), rgba(0xFFFFFF, 0.0f));
	cc_r_rrect_stroke(x, y, w, h, r, 1.0f, rgba(0x0A0E12, 0.7f));
	cc_r_rrect_stroke(x - 2, y - 2, w + 4, h + 4, r + 2, 2.0f, ui_tc(0xE8EEF2, 0.9f, 0x3A424F, 1.0f));
	(void)t;
}

void w_panel_titled(float x, float y, float w, float h, float r, float th, const char *title, cc_font_id_t font)
{
	const cc_theme_t *t = cc_theme();
	w_panel(x, y, w, h, r);
	const float radii[4] = { r - 1, r - 1, 0, 0 };
	const cc_grad_t g = cc_grad2(t->title_top, t->title_bottom);
	cc_r_rrect4(x + 1, y + 1, w - 2, th, radii, &g, 90.0f);
	cc_r_rect(x + 1, y + th, w - 2, 1, cc_color_alpha(t->glass_inner_shadow, 0.9f));
	cc_r_rect(x + 1, y + th + 1, w - 2, 1, cc_color_alpha(t->glass_rim_hi, 0.6f));
	if (title) {
		const float cap = cc_text_cap(font);
		cc_txt_sh(font, x + 12, y + (th - cap) * 0.5f, t->text_primary, t->text_shadow, title);
	}
}

void w_well(float x, float y, float w, float h, float r)
{
	const cc_theme_t *t = cc_theme();
	cc_r_rrect(x, y, w, h, r, t->inset_top, t->inset_bottom);
	cc_r_rrect_stroke(x, y, w, h, r, 1.0f, cc_color_alpha(t->glass_inner_shadow, 0.9f));
	cc_r_rect(x + r, y + h - 1, w - 2 * r, 1, cc_color_alpha(t->glass_rim_hi, 0.8f));
}

void w_display(float x, float y, float w, float h, float r)
{
	const cc_theme_t *t = cc_theme();
	// Chrome bezel, then the dark glass screen with a faint top reflection.
	cc_r_rrect(x - 2, y - 2, w + 4, h + 4, r + 2, cc_color_shade(t->display_rim, 0.35f), cc_color_shade(t->display_rim, -0.35f));
	cc_r_rrect(x, y, w, h, r, t->display_top, t->display_bottom);
	cc_r_rrect_stroke(x, y, w, h, r, 1.0f, rgba(0x000000, 0.6f));
	cc_r_rrect(x + 2, y + 2, w - 4, h * 0.42f, r - 1, rgba(0xFFFFFF, 0.07f), rgba(0xFFFFFF, 0.0f));
}

void w_row_plate(float x, float y, float w, float h, float r, bool selected)
{
	const cc_theme_t *t = cc_theme();
	cc_r_rrect(x, y, w, h, r, selected ? cc_color_shade(t->row_top, 0.12f) : t->row_top,
		selected ? cc_color_shade(t->row_bottom, 0.08f) : t->row_bottom);
	cc_r_rect(x + r, y, w - 2 * r, 1, cc_color_alpha(t->row_border, 0.9f));
	cc_r_rrect_stroke(x, y, w, h, r, 1.0f, rgba(0x000000, 0.25f));
}

void w_select(float x, float y, float w, float h, float r, float strength)
{
	const cc_theme_t *t = cc_theme();
	if (strength <= 0.0f)
		return;
	cc_r_glow(x, y, w, h, r, 9.0f, cc_color_alpha(t->select_glow, strength));
	cc_r_rrect(x, y, w, h, r, cc_color_alpha(t->select_top, strength), cc_color_alpha(t->select_bottom, strength));
	cc_r_rrect(x + 2, y + 2, w - 4, h * 0.45f, r - 1, rgba(0xFFFFFF, 0.45f * strength), rgba(0xFFFFFF, 0.0f));
	cc_r_rrect_stroke(x, y, w, h, r, 1.6f, cc_color_alpha(t->select_rim, strength));
}

void w_divider(float x, float y, float w)
{
	const cc_theme_t *t = cc_theme();
	cc_r_rect(x, y, w, 1, t->divider);
	cc_r_rect(x, y + 1, w, 1, cc_color_alpha(t->glass_rim_hi, 0.45f));
}

// --- Step cells -------------------------------------------------------------------------------------------

// --- Look cache: record a widget's tessellation once, replay it translated -----------------------------
//
// The Sequencer draws 128 step pads and 32 knobs a frame (twice that in a blade transition), ~1,000
// vertices a pad: tessellating them was over half the page's CPU time, which on Xenon alone overran
// the 16.7 ms frame. A pad's look depends only on its kind, glow, size and the theme colours it
// reads, so each look is recorded once at the origin and replayed translated (cc_r_replay): the
// same triangles (the host previews are pixel-identical), a fraction of the work. Anything animated
// per pad (the toggle / undo flash) is drawn directly. During a theme fade the colours change every
// frame, so a look is re-recorded once that frame and replayed for the rest.
enum {
	LOOK_KEY_FLOATS = 24,
	LOOK_SLOTS = 24,
	LOOK_VERTICES = 1200,
	LOOK_INDICES = 3000,
};

typedef struct {
	float key[LOOK_KEY_FLOATS];
	uint32_t stamp;
	cc_r_recording_t rec;
} look_t;

static look_t g_looks[LOOK_SLOTS];
static cc_vertex_t g_look_storage[LOOK_SLOTS][LOOK_VERTICES];
static uint16_t g_look_index_storage[LOOK_SLOTS][LOOK_INDICES];
static uint32_t g_look_clock;
static uint32_t g_look_hits, g_look_records, g_look_fallbacks;

void ui_look_stats(uint32_t *hits, uint32_t *records, uint32_t *fallbacks)
{
	*hits = g_look_hits;
	*records = g_look_records;
	*fallbacks = g_look_fallbacks;
}

// Key builder: floats and colours, compared bit for bit (a NaN key never matches, so it just redraws).
typedef struct {
	float v[LOOK_KEY_FLOATS];
	uint32_t n;
} look_key_t;

static void key_f(look_key_t *k, float f)
{
	if (k->n < LOOK_KEY_FLOATS)
		k->v[k->n++] = f;
}

static void key_c(look_key_t *k, cc_color_t c)
{
	key_f(k, c.r);
	key_f(k, c.g);
	key_f(k, c.b);
	key_f(k, c.a);
}

// Returns the slot for this key; *fresh says it must be recorded now.
static look_t *look_get(const look_key_t *k, bool *fresh)
{
	g_look_clock++;
	look_t *victim = &g_looks[0];
	for (uint32_t i = 0; i < LOOK_SLOTS; i++) {
		look_t *l = &g_looks[i];
		if (l->rec.valid && memcmp(l->key, k->v, sizeof l->key) == 0) {
			l->stamp = g_look_clock;
			g_look_hits++;
			*fresh = false;
			return l;
		}
		if (victim->rec.valid && (!l->rec.valid || l->stamp < victim->stamp))
			victim = l;
	}
	memcpy(victim->key, k->v, sizeof victim->key);
	victim->stamp = g_look_clock;
	victim->rec.vertices = g_look_storage[victim - g_looks];
	victim->rec.capacity = LOOK_VERTICES;
	victim->rec.indices = g_look_index_storage[victim - g_looks];
	victim->rec.index_capacity = LOOK_INDICES;
	victim->rec.valid = false;
	g_look_records++;
	*fresh = true;
	return victim;
}

// --- Cached blocks: record a whole piece of chrome once, replay it until its inputs change ----------------
//
// For pieces drawn every frame whose look is a pure function of a few numbers (a tab band's position,
// colour and alpha; a footer's view and mode flags) and the theme: the caller names those numbers as
// the key, the theme blend is added, and the block's geometry is recorded where it is drawn and
// replayed in place (bit-for-bit the vertices drawing it would emit) until the key changes. Text
// and looks inside take their direct paths while recording; the glyph count is replayed too.
enum {
	BLOCK_SLOTS = 64,
	BLOCK_KEY = 24,
	BLOCK_VERTICES = 65536,
	BLOCK_INDICES = 196608,
};

typedef struct {
	uint32_t gen;
	uint32_t n;
	float key[BLOCK_KEY];
	uint32_t stamp;
	uint32_t glyphs;
	cc_r_recording_t rec;
} block_t;

static block_t g_blocks[BLOCK_SLOTS];
static cc_vertex_t g_block_v[BLOCK_VERTICES];
static uint16_t g_block_i[BLOCK_INDICES];
static uint32_t g_block_vused, g_block_iused, g_block_gen = 1, g_block_clock;
static uint32_t g_block_hits, g_block_records;

void ui_block_stats(uint32_t *hits, uint32_t *records)
{
	*hits = g_block_hits;
	*records = g_block_records;
}

void ui_cached(const float *key, uint32_t n, void (*draw)(const void *ctx), const void *ctx)
{
	if (n + 1 > BLOCK_KEY || cc_r_recording()) {
		draw(ctx);
		return;
	}
	float k[BLOCK_KEY];
	memcpy(k, key, n * sizeof *k);
	k[n++] = cc_theme_blend();
	g_block_clock++;
	block_t *victim = NULL;
	for (uint32_t i = 0; i < BLOCK_SLOTS; i++) {
		block_t *b = &g_blocks[i];
		if (b->gen == g_block_gen && b->n == n && memcmp(b->key, k, n * sizeof *k) == 0) {
			b->stamp = g_block_clock;
			g_block_hits++;
			cc_r_count_glyphs(b->glyphs);
			cc_r_replay(&b->rec, 0.0f, 0.0f);
			return;
		}
		if (!victim || (victim->gen == g_block_gen && (b->gen != g_block_gen || b->stamp < victim->stamp)))
			victim = b;
	}
	// Room for one batch's worth; otherwise the arena starts over (blocks re-record as they are drawn).
	if (g_block_vused + CC_R_BATCH_VERTICES > BLOCK_VERTICES || g_block_iused + CC_R_BATCH_INDICES > BLOCK_INDICES) {
		g_block_gen++;
		g_block_vused = g_block_iused = 0;
		victim = &g_blocks[0];
	}
	cc_r_recording_t *rec = &victim->rec;
	rec->vertices = g_block_v + g_block_vused;
	rec->capacity = CC_R_BATCH_VERTICES;
	rec->indices = g_block_i + g_block_iused;
	rec->index_capacity = CC_R_BATCH_INDICES;
	const uint32_t glyphs0 = cc_r_stats()->glyphs;
	cc_r_record_begin(rec);
	draw(ctx);
	cc_r_record_end();
	const uint32_t glyphs = cc_r_stats()->glyphs - glyphs0;
	if (!rec->valid) {
		victim->gen = 0;
		cc_r_count_glyphs(0u - glyphs); // counted while recording; drawn (and counted) again below
		draw(ctx);
		return;
	}
	g_block_vused += rec->count;
	g_block_iused += rec->index_count;
	victim->gen = g_block_gen;
	victim->n = n;
	memcpy(victim->key, k, n * sizeof *k);
	victim->stamp = g_block_clock;
	victim->glyphs = glyphs;
	g_block_records++;
	cc_r_replay(rec, 0.0f, 0.0f);
}

static void w_step_draw(float x, float y, float w, float h, ui_step_t kind, float glow);
static void w_step_flash_under(float x, float y, float w, float h, ui_step_t kind, float flash);
static void w_step_flash_over(float x, float y, float w, float h, float flash);

static bool g_flash_glow = true;

void w_step_flash_glow(bool on)
{
	g_flash_glow = on;
}

void w_step(float x, float y, float w, float h, ui_step_t kind, float glow, float flash)
{
	if (flash > 0.0f && g_flash_glow)
		w_step_flash_under(x, y, w, h, kind, flash);
	const cc_theme_t *t = cc_theme();
	look_key_t k = { .n = 0 };
	memset(k.v, 0, sizeof k.v);
	key_f(&k, 1.0f); // widget id: step pad
	key_f(&k, (float)kind);
	key_f(&k, glow);
	key_f(&k, w);
	key_f(&k, h);
	key_f(&k, ui_dark());
	const bool off = kind == STEP_OFF;
	key_c(&k, off ? t->step_off_top : kind == STEP_LIME ? t->accent_lime : kind == STEP_CYAN ? t->accent_cyan
		: t->accent_amber);
	key_c(&k, off ? t->step_off_bottom : kind == STEP_LIME ? t->lime_hi : kind == STEP_CYAN ? t->cyan_hi
		: t->amber_hi);
	key_c(&k, t->step_border);
	if (cc_r_recording()) { // inside a cached block (ui_cached): no nested recording
		w_step_draw(x, y, w, h, kind, glow);
		if (flash > 0.0f)
			w_step_flash_over(x, y, w, h, flash);
		return;
	}
	bool fresh;
	look_t *l = look_get(&k, &fresh);
	if (fresh) {
		cc_r_record_begin(&l->rec);
		w_step_draw(0.0f, 0.0f, w, h, kind, glow);
		cc_r_record_end();
	}
	if (l->rec.valid) {
		cc_r_replay(&l->rec, x, y);
	} else {
		g_look_fallbacks++;
		w_step_draw(x, y, w, h, kind, glow);
	}
	if (flash > 0.0f)
		w_step_flash_over(x, y, w, h, flash);
}

static void w_step_draw(float x, float y, float w, float h, ui_step_t kind, float glow)
{
	const cc_theme_t *t = cc_theme();
	const float r = w * 0.16f;
	cc_color_t lit = { 0, 0, 0, 0 }, hi = { 0, 0, 0, 0 };
	switch (kind) {
	case STEP_LIME:
		lit = t->accent_lime;
		hi = t->lime_hi;
		break;
	case STEP_CYAN:
		lit = t->accent_cyan;
		hi = t->cyan_hi;
		break;
	case STEP_AMBER:
		lit = t->accent_amber;
		hi = t->amber_hi;
		break;
	case STEP_WHITE:
		lit = rgb(0xD8DEE2);
		hi = rgb(0xFFFFFF);
		break;
	case STEP_OFF:
		break;
	}
	if (kind != STEP_OFF && glow > 0.0f)
		cc_r_glow(x - 1, y - 1, w + 2, h + 2, r + 2, 6.0f, cc_color_alpha(lit, 0.6f * glow));
	// Pads as in the renders: a thin dark bezel, a bright inner rim, the body, and a gloss cap over
	// the top 40%; lit pads add a hot radial core.
	const cc_color_t bezel = kind == STEP_OFF ? t->step_border : cc_color_shade(lit, -0.6f);
	cc_r_rrect(x - 1, y - 1, w + 2, h + 2, r + 1, bezel, cc_color_shade(bezel, 0.15f));
	if (kind == STEP_OFF) {
		const cc_color_t rim = cc_color_lerp(t->step_off_top, rgb(0xFFFFFF), 0.45f - 0.3f * ui_dark());
		cc_r_rrect(x + 0.5f, y + 0.5f, w - 1, h - 1, r - 0.5f, rim, cc_color_lerp(t->step_off_bottom, rgb(0xFFFFFF), 0.25f - 0.15f * ui_dark()));
		cc_r_rrect(x + 1.6f, y + 1.6f, w - 3.2f, h - 3.2f, r - 1.2f, t->step_off_top, t->step_off_bottom);
		cc_r_rrect(x + 2.5f, y + 2.2f, w - 5, h * 0.42f, r - 1.5f, rgba(0xFFFFFF, 0.46f - 0.3f * ui_dark()), rgba(0xFFFFFF, 0.16f - 0.1f * ui_dark()));
	} else {
		cc_r_rrect(x + 0.5f, y + 0.5f, w - 1, h - 1, r - 0.5f, cc_color_lerp(hi, rgb(0xFFFFFF), 0.3f), cc_color_lerp(lit, hi, 0.4f));
		cc_r_rrect(x + 1.6f, y + 1.6f, w - 3.2f, h - 3.2f, r - 1.2f, cc_color_lerp(lit, hi, 0.4f), cc_color_lerp(lit, hi, 0.1f));
		const cc_grad_t core = cc_grad3(cc_color_alpha(hi, 0.95f), 0.45f, cc_color_alpha(hi, 0.45f), cc_color_alpha(hi, 0.0f));
		cc_r_disc(x + w * 0.5f, y + h * 0.56f, w * 0.44f, &core);
		cc_r_rrect(x + 2.5f, y + 2.2f, w - 5, h * 0.38f, r - 1.5f, rgba(0xFFFFFF, 0.45f), rgba(0xFFFFFF, 0.06f));
	}
}

// The toggle / undo / redo flash, around a pad's base look: a white-hot bloom under it and a white
// wash over it, both decaying with `flash`.
static void w_step_flash_under(float x, float y, float w, float h, ui_step_t kind, float flash)
{
	const cc_theme_t *t = cc_theme();
	const cc_color_t hi = kind == STEP_LIME ? t->lime_hi : kind == STEP_CYAN ? t->cyan_hi
		: kind == STEP_AMBER ? t->amber_hi : kind == STEP_WHITE ? rgb(0xFFFFFF) : t->accent_lime;
	cc_r_glow(x, y, w, h, w * 0.16f + 2, 10.0f + 8.0f * flash, cc_color_alpha(hi, 0.9f * flash));
}

static void w_step_flash_over(float x, float y, float w, float h, float flash)
{
	cc_r_rrect(x, y, w, h, w * 0.16f, rgba(0xFFFFFF, 0.65f * flash), rgba(0xFFFFFF, 0.35f * flash));
}

void w_cursor(float x, float y, float w, float h, float r, float time)
{
	const cc_theme_t *t = cc_theme();
	const float pulse = 0.65f + 0.35f * sinf(time * 6.0f);
	cc_r_glow(x, y, w, h, r, 6.0f, cc_color_alpha(t->accent_cyan, 0.45f * pulse));
	cc_r_rrect_stroke(x, y, w, h, r, 2.0f, cc_color_alpha(cc_color_lerp(t->accent_cyan, rgb(0xFFFFFF), 0.4f), pulse));
}

// --- Knobs and faders ----------------------------------------------------------------------------------

// The knob's two value-independent layers (the arc's track; the body), each a cached look.
static void knob_track(float cx, float cy, float r, bool big)
{
	const float a0 = 135.0f * CC_DEG, sweep = 270.0f * CC_DEG;
	const float ring_in = r + (big ? 2.5f : 1.5f), ring_out = r + (big ? 6.0f : 3.5f);
	cc_r_arc(cx, cy, ring_in, ring_out, a0, a0 + sweep, cc_theme()->knob_track);
}

static void knob_body(float cx, float cy, float r, bool big)
{
	const cc_theme_t *t = cc_theme();
	if (big)
		cc_r_glow_disc(cx, cy + r * 0.35f, r * 1.35f, rgba(0x000000, 0.35f));
	const cc_grad_t rim = cc_grad2(cc_color_shade(t->knob_rim, 0.4f), cc_color_shade(t->knob_rim, -0.55f));
	cc_r_disc_lin(cx, cy, r, &rim, 90.0f);
	const cc_grad_t body = cc_grad3(t->knob_top, 0.6f, cc_color_lerp(t->knob_top, t->knob_bottom, 0.65f), t->knob_bottom);
	cc_r_disc_lin(cx, cy, r - (big ? 2.5f : 1.5f), &body, 100.0f);
	// Specular highlight on the dome.
	cc_r_ellipse(cx - r * 0.12f, cy - r * 0.38f, r * 0.55f, r * 0.32f,
		&(cc_grad_t){ .n = 2, .pos = { 0, 1 }, .col = { rgba(0xFFFFFF, 0.28f), rgba(0xFFFFFF, 0.0f) } }, 90.0f);
}

static void knob_layer(float cx, float cy, float r, bool big, bool body)
{
	const cc_theme_t *t = cc_theme();
	look_key_t k = { .n = 0 };
	memset(k.v, 0, sizeof k.v);
	key_f(&k, body ? 3.0f : 2.0f); // widget id: knob body / knob track
	key_f(&k, r);
	key_f(&k, big ? 1.0f : 0.0f);
	if (body) {
		key_c(&k, t->knob_rim);
		key_c(&k, t->knob_top);
		key_c(&k, t->knob_bottom);
	} else {
		key_c(&k, t->knob_track);
	}
	if (cc_r_recording()) { // inside a cached block (ui_cached): no nested recording
		if (body)
			knob_body(cx, cy, r, big);
		else
			knob_track(cx, cy, r, big);
		return;
	}
	bool fresh;
	look_t *l = look_get(&k, &fresh);
	if (fresh) {
		cc_r_record_begin(&l->rec);
		if (body)
			knob_body(0.0f, 0.0f, r, big);
		else
			knob_track(0.0f, 0.0f, r, big);
		cc_r_record_end();
	}
	if (l->rec.valid)
		cc_r_replay(&l->rec, cx, cy);
	else if (g_look_fallbacks++, body)
		knob_body(cx, cy, r, big);
	else
		knob_track(cx, cy, r, big);
}

void w_knob(float cx, float cy, float r, float value, cc_color_t arc, bool big)
{
	const cc_theme_t *t = cc_theme();
	value = cc_clamp01(value);
	// 270-degree sweep from 135 deg (down-left) clockwise to 45 deg (down-right).
	const float a0 = 135.0f * CC_DEG, sweep = 270.0f * CC_DEG;
	const float av = a0 + sweep * value;
	const float ring_in = r + (big ? 2.5f : 1.5f), ring_out = r + (big ? 6.0f : 3.5f);
	// Track and lit arc (with glow). Layers keep their order: track, lit arc, body, pointer.
	knob_layer(cx, cy, r, big, false);
	if (value > 0.001f) {
		if (big)
			cc_r_arc(cx, cy, ring_in - 1.5f, ring_out + 1.5f, a0, av, cc_color_alpha(arc, 0.22f));
		cc_r_arc(cx, cy, ring_in, ring_out, a0, av, arc);
	}
	// Body: dark dome with a chrome rim.
	knob_layer(cx, cy, r, big, true);
	// Pointer.
	const float ca = cosf(av), sa = sinf(av);
	cc_r_line(cx + ca * r * 0.25f, cy + sa * r * 0.25f, cx + ca * r * 0.82f, cy + sa * r * 0.82f, big ? 3.0f : 2.0f,
		t->knob_mark);
}

void w_fader(float x, float y, float w, float h, float value, bool vertical, cc_color_t fill)
{
	const cc_theme_t *t = cc_theme();
	value = cc_clamp01(value);
	if (vertical) {
		const float cx = x + w * 0.5f;
		cc_r_rrect(cx - 2.5f, y, 5, h, 2.5f, rgba(0x1A2026, 0.9f), rgba(0x3A444C, 0.9f));
		const float ky = y + h * (1.0f - value);
		cc_r_rrect(cx - 2, ky, 4, y + h - ky, 2, fill, cc_color_shade(fill, -0.2f));
		cc_r_rrect(x, ky - 6, w, 12, 3, t->button_top, t->button_bottom);
		cc_r_rrect_stroke(x, ky - 6, w, 12, 3, 1.0f, t->button_rim);
		cc_r_rect(x + 3, ky - 0.5f, w - 6, 1, cc_color_alpha(t->text_secondary, 0.8f));
	} else {
		const float cy = y + h * 0.5f;
		cc_r_rrect(x, cy - 2.5f, w, 5, 2.5f, rgba(0x1A2026, 0.85f), rgba(0x3A444C, 0.85f));
		const float kx = x + w * value;
		cc_r_rrect(x, cy - 2, kx - x, 4, 2, fill, cc_color_shade(fill, -0.2f));
		cc_r_rrect(kx - 6, y, 12, h, 3, t->button_top, t->button_bottom);
		cc_r_rrect_stroke(kx - 6, y, 12, h, 3, 1.0f, t->button_rim);
		cc_r_rect(kx - 0.5f, y + 3, 1, h - 6, cc_color_alpha(t->text_secondary, 0.8f));
	}
}

void w_button(float x, float y, float w, float h, float r, const char *label, cc_font_id_t font, bool hot)
{
	const cc_theme_t *t = cc_theme();
	cc_r_glow(x + 1, y + 3, w - 2, h - 2, r, 6.0f, cc_color_alpha(t->glass_inner_shadow, 0.8f));
	if (hot)
		cc_r_glow(x, y, w, h, r, 8.0f, cc_color_alpha(t->accent_cyan, 0.45f));
	cc_r_rrect(x, y, w, h, r, t->button_top, t->button_bottom);
	cc_r_rrect(x + 2, y + 1.5f, w - 4, h * 0.45f, r - 1, rgba(0xFFFFFF, 0.55f * (1.0f - ui_dark() * 0.7f)),
		rgba(0xFFFFFF, 0.0f));
	cc_r_rrect_stroke(x, y, w, h, r, 1.0f, hot ? t->accent_cyan : t->button_rim);
	if (label)
		cc_txt_al(font, x + w * 0.5f, y + (h - cc_text_cap(font)) * 0.5f, t->button_text, CC_ALIGN_CENTER, label);
}

void w_chip(float x, float y, float w, float h, const char *label, cc_font_id_t font, cc_color_t lit, bool on)
{
	const cc_theme_t *t = cc_theme();
	if (on) {
		cc_r_glow(x, y, w, h, 3, 5.0f, cc_color_alpha(lit, 0.6f));
		cc_r_rrect(x, y, w, h, 3, cc_color_lerp(lit, rgb(0xFFFFFF), 0.55f), lit);
		cc_r_rrect_stroke(x, y, w, h, 3, 1.0f, cc_color_shade(lit, -0.3f));
	} else {
		cc_r_rrect(x, y, w, h, 3, t->button_top, t->button_bottom);
		cc_r_rrect_stroke(x, y, w, h, 3, 1.0f, t->button_rim);
	}
	cc_txt_al(font, x + w * 0.5f, y + (h - cc_text_cap(font)) * 0.5f, on ? rgb(0x10202A) : t->button_text,
		CC_ALIGN_CENTER, label);
}

void w_checkbox(float x, float y, float s, bool checked)
{
	const cc_theme_t *t = cc_theme();
	cc_r_rect(x, y, s, s, cc_color_alpha(t->glass_top, 0.9f));
	cc_r_rrect_stroke(x, y, s, s, 1, 1.2f, t->text_primary);
	if (checked) {
		cc_r_line(x + 3, y + 3, x + s - 3, y + s - 3, 1.6f, t->text_primary);
		cc_r_line(x + s - 3, y + 3, x + 3, y + s - 3, 1.6f, t->text_primary);
	}
}

void w_stars(float x, float y, float size, float rating, cc_color_t color)
{
	for (int i = 0; i < 5; i++) {
		const float v = rating - (float)i;
		const cc_icon_t ic = v >= 0.75f ? CC_ICON_STAR : v >= 0.25f ? CC_ICON_STAR_HALF : CC_ICON_STAR_OUTLINE;
		w_icon(ic, x + (float)i * size * 0.92f, y, size, color);
	}
}

void w_progress(float x, float y, float w, float h, float frac, float time, bool shimmer)
{
	const cc_theme_t *t = cc_theme();
	frac = cc_clamp01(frac);
	const float r = h * 0.5f;
	cc_r_rrect(x, y, w, h, r, rgba(0x1A2229, 0.55f + 0.3f * ui_dark()), rgba(0x46525B, 0.45f + 0.3f * ui_dark()));
	cc_r_rrect_stroke(x, y, w, h, r, 1.0f, cc_color_alpha(t->glass_rim_hi, 0.7f));
	const float fw = (w - 4) * frac;
	if (fw > 1.0f) {
		cc_r_glow(x + 2, y + 2, fw, h - 4, r, 6.0f, cc_color_alpha(t->accent_lime, 0.45f));
		cc_r_rrect(x + 2, y + 2, fw, h - 4, r - 1, cc_color_lerp(t->accent_lime, t->lime_hi, 0.45f),
			cc_color_shade(t->accent_lime, -0.2f));
		cc_r_rrect(x + 3, y + 2.5f, fw - 2, (h - 4) * 0.45f, r - 1, rgba(0xFFFFFF, 0.5f), rgba(0xFFFFFF, 0.05f));
		if (shimmer) {
			// A light sweep travelling along the filled part (the toast's "animated shimmer").
			const float p = fmodf(time * 0.6f, 1.4f) - 0.2f;
			const float sx = x + 2 + fw * p;
			cc_r_push_clip(x + 2, y, fw, h);
			const cc_atlas_rect_t s = cc_atlas_sprite(CC_SPRITE_SHEEN);
			cc_r_image(sx - h * 1.5f, y - 2, h * 3.0f, h + 4, s.x, s.y, (float)(s.x + s.w), (float)(s.y + s.h),
				rgba(0xFFFFFF, 0.85f));
			cc_r_pop_clip();
		}
	}
}

void w_vu(float x, float y, float w, float h, float l, float rr, float hold_l, float hold_r)
{
	const cc_theme_t *t = cc_theme();
	// Chrome bezel and dark smoked glass (ui_concepts/01 header meter).
	cc_r_glow(x + 1, y + 3, w - 2, h - 2, 8, 6.0f, rgba(0x000000, 0.3f));
	cc_r_rrect(x - 3, y - 3, w + 6, h + 6, 11, rgba(0xF4F8FA, 0.95f), rgba(0x8996A0, 0.95f));
	cc_r_rrect(x, y, w, h, 8, rgb(0x2B353C), rgb(0x0E1418));
	cc_r_rrect_stroke(x, y, w, h, 8, 1.0f, rgba(0x000000, 0.8f));
	enum { SEG = 30 };
	const float x0 = x + 10, x1 = x + w - 10;
	const float sw = (x1 - x0) / SEG;
	const float bars[2] = { l, rr }, holds[2] = { hold_l, hold_r };
	const float rows[2] = { y + h * 0.27f, y + h * 0.58f };
	const float bh = h * 0.15f;
	// One soft bloom under each lit run (cheaper than a glow per segment, and reads the same).
	for (int ch = 0; ch < 2; ch++)
		if (bars[ch] > 0.02f)
			cc_r_glow(x0, rows[ch], (x1 - x0) * cc_clamp01(bars[ch]), bh, 1, 4.0f, rgba(0x9CF0A0, 0.30f));
	for (int ch = 0; ch < 2; ch++) {
		for (int s = 0; s < SEG; s++) {
			const float pos = ((float)s + 0.5f) / SEG;
			cc_color_t c;
			if (pos < 0.30f)
				c = cc_color_lerp(t->accent_cyan, rgb(0x5FE0C8), pos / 0.30f);
			else if (pos < 0.62f)
				c = cc_color_lerp(rgb(0x5FE0C8), t->accent_lime, (pos - 0.30f) / 0.32f);
			else if (pos < 0.80f)
				c = cc_color_lerp(t->accent_lime, rgb(0xF6C42A), (pos - 0.62f) / 0.18f);
			else
				c = cc_color_lerp(rgb(0xF29A2A), rgb(0xD8392B), (pos - 0.80f) / 0.2f);
			const bool on = bars[ch] >= pos;
			const bool hold = fabsf(holds[ch] - pos) < 0.5f / SEG;
			const float bx = x0 + (float)s * sw;
			cc_r_rect(bx, rows[ch], sw - 1.5f, bh, cc_color_alpha(c, on || hold ? 1.0f : 0.16f));
		}
	}
	// dB scale between the rows.
	static const char *const marks[] = { "-30", "-20", "-30", "-5", "0", "-5", "-6", "0" };
	for (int i = 0; i < 8; i++)
		cc_txt_al(CC_FONT_M10, x0 + 4 + (float)i * (x1 - x0 - 8) / 7.0f, y + h * 0.44f, rgba(0xDCE6EC, 0.9f), CC_ALIGN_CENTER,
			marks[i]);
	cc_r_rrect(x + 3, y + 2, w - 6, h * 0.42f, 6, rgba(0xFFFFFF, 0.14f), rgba(0xFFFFFF, 0.0f));
}

void w_icon(cc_icon_t icon, float x, float y, float size, cc_color_t color)
{
	const cc_atlas_rect_t r = cc_atlas_icon(icon);
	cc_r_image(x, y, size, size, r.x, r.y, (float)(r.x + r.w), (float)(r.y + r.h), color);
}

void w_spinner_box(float x, float y, float w, float h, const char *text)
{
	const cc_theme_t *t = cc_theme();
	cc_r_rrect(x, y, w, h, 3, t->button_top, t->button_bottom);
	cc_r_rrect_stroke(x, y, w, h, 3, 1.0f, t->button_rim);
	cc_txt(CC_FONT_M13, x + 7, y + (h - cc_text_cap(CC_FONT_M13)) * 0.5f, t->text_primary, text);
	// Up/down arrows.
	const float ax = x + w - 9, ay = y + h * 0.5f;
	cc_r_tri(ax - 3, ay - 2, t->text_secondary, ax + 3, ay - 2, t->text_secondary, ax, ay - 6, t->text_secondary);
	cc_r_tri(ax - 3, ay + 2, t->text_secondary, ax + 3, ay + 2, t->text_secondary, ax, ay + 6, t->text_secondary);
}

// --- Controller glyphs -------------------------------------------------------------------------------------

static void ball(float cx, float cy, float r, cc_color_t c, const char *letter)
{
	// Glossy jewel button: dark rim, saturated body brighter at the bottom, white top highlight, the
	// letter in the body colour's dark shade.
	cc_r_glow_disc(cx, cy + 1.5f, r * 1.45f, rgba(0x000000, 0.28f));
	cc_r_disc_lin(cx, cy, r, &(cc_grad_t){ .n = 2, .pos = { 0, 1 }, .col = { cc_color_shade(c, -0.45f), cc_color_shade(c, -0.25f) } }, 90.0f);
	const cc_grad_t body = cc_grad3(cc_color_shade(c, 0.25f), 0.55f, c, cc_color_shade(c, 0.35f));
	cc_r_disc_lin(cx, cy, r - 1.2f, &body, 90.0f);
	cc_r_ellipse(cx, cy - r * 0.42f, r * 0.62f, r * 0.36f,
		&(cc_grad_t){ .n = 2, .pos = { 0, 1 }, .col = { rgba(0xFFFFFF, 0.75f), rgba(0xFFFFFF, 0.05f) } }, 90.0f);
	const cc_font_id_t f = r >= 11.0f ? CC_FONT_B14 : CC_FONT_B12;
	cc_txt_al(f, cx, cy - cc_text_cap(f) * 0.5f, cc_color_shade(c, -0.6f), CC_ALIGN_CENTER, letter);
}

static float plate_glyph(float x, float cy, float h, const char *text, bool trigger)
{
	const cc_theme_t *t = cc_theme();
	const float w = trigger ? h : h * 1.38f;
	const float y = cy - h * 0.5f;
	const float radii[4] = { trigger ? h * 0.45f : h * 0.5f, trigger ? 3 : h * 0.5f, h * 0.3f, h * 0.3f };
	cc_r_glow(x, y + 1.5f, w, h, 4, 3.0f, rgba(0x000000, 0.35f));
	const cc_grad_t rim = cc_grad2(rgba(0x8A949C, 1.0f), rgba(0x4A535A, 1.0f));
	cc_r_rrect4(x, y, w, h, radii, &rim, 90.0f);
	const float ri[4] = { radii[0] - 1, radii[1] - 1, radii[2] - 1, radii[3] - 1 };
	const cc_grad_t body = cc_grad3(t->glyph_plate_top, 0.5f, cc_color_lerp(t->glyph_plate_top, t->glyph_plate_bottom, 0.4f),
		t->glyph_plate_bottom);
	cc_r_rrect4(x + 1, y + 1, w - 2, h - 2, ri, &body, 90.0f);
	cc_txt_al(CC_FONT_B9, x + w * 0.5f, cy - cc_text_cap(CC_FONT_B9) * 0.5f, t->glyph_plate_text, CC_ALIGN_CENTER, text);
	return w;
}

static void round_plate(float cx, float cy, float r)
{
	const cc_theme_t *t = cc_theme();
	cc_r_glow_disc(cx, cy + 1.5f, r * 1.45f, rgba(0x000000, 0.28f));
	cc_r_disc_lin(cx, cy, r, &(cc_grad_t){ .n = 2, .pos = { 0, 1 }, .col = { rgb(0x9AA4AC), rgb(0x4E575E) } }, 90.0f);
	const cc_grad_t body = cc_grad3(t->glyph_plate_top, 0.55f, cc_color_lerp(t->glyph_plate_top, t->glyph_plate_bottom, 0.5f),
		t->glyph_plate_bottom);
	cc_r_disc_lin(cx, cy, r - 1.2f, &body, 90.0f);
}

void w_btn(float cx, float cy, float r, ui_glyph_t g)
{
	const cc_theme_t *t = cc_theme();
	switch (g) {
	case GLYPH_A:
		ball(cx, cy, r, t->btn_a, "A");
		break;
	case GLYPH_B:
		ball(cx, cy, r, t->btn_b, "B");
		break;
	case GLYPH_X:
		ball(cx, cy, r, t->btn_x, "X");
		break;
	case GLYPH_Y:
		ball(cx, cy, r, t->btn_y, "Y");
		break;
	case GLYPH_BACK: {
		round_plate(cx, cy, r);
		// The "view" glyph: two overlapping rounded squares.
		const cc_color_t ink = t->glyph_plate_text;
		cc_r_rrect_stroke(cx - r * 0.52f, cy - r * 0.40f, r * 0.72f, r * 0.58f, 1.5f, 1.4f, ink);
		cc_r_rrect(cx - r * 0.16f, cy - r * 0.10f, r * 0.72f, r * 0.58f, 1.5f, t->glyph_plate_top, t->glyph_plate_top);
		cc_r_rrect_stroke(cx - r * 0.16f, cy - r * 0.10f, r * 0.72f, r * 0.58f, 1.5f, 1.4f, ink);
		break;
	}
	case GLYPH_START: {
		round_plate(cx, cy, r);
		const cc_color_t ink = t->glyph_plate_text;
		for (int i = 0; i < 3; i++)
			cc_r_rect(cx - r * 0.42f, cy - r * 0.34f + (float)i * r * 0.30f, r * 0.84f, 1.6f, ink);
		break;
	}
	case GLYPH_RS: {
		// Stick cap seen from above: a dished ring with "R", pressed.
		round_plate(cx, cy, r);
		cc_r_ring(cx, cy, r * 0.62f, r * 0.78f, 0.0f, 6.2831853f, cc_color_alpha(t->glyph_plate_text, 0.55f));
		cc_txt_al(CC_FONT_B10, cx, cy - cc_text_cap(CC_FONT_B10) * 0.5f, t->glyph_plate_text, CC_ALIGN_CENTER, "R");
		break;
	}
	case GLYPH_LS:
	case GLYPH_L_R:
		round_plate(cx, cy, r);
		cc_txt_al(CC_FONT_B12, cx, cy - cc_text_cap(CC_FONT_B12) * 0.5f, t->glyph_plate_text, CC_ALIGN_CENTER, "L");
		break;
	case GLYPH_ORB:
		w_orb(cx, cy, r);
		break;
	default:
		break;
	}
}

float w_glyph_width(ui_glyph_t g, float r)
{
	const float h = r * 1.55f;
	switch (g) {
	case GLYPH_LB_RB:
		return h * 1.38f * 2 + 10;
	case GLYPH_LT_RT:
		return h * 2 + 10;
	case GLYPH_BACK_PILL:
		return 40;
	case GLYPH_NONE:
		return 0;
	case GLYPH_L_R:
		return 4 * r + 14;
	default:
		return 2 * r;
	}
}

static float g_legend_r = 10.0f;

void w_legend_size(float r)
{
	g_legend_r = r > 0.0f ? r : 10.0f;
}

float w_legend(float x, float cy, ui_glyph_t g, const char *text, cc_font_id_t font, cc_color_t color, cc_color_t shadow)
{
	const float r = g_legend_r;
	const float h = r * 1.7f;
	const cc_theme_t *t = cc_theme();
	switch (g) {
	case GLYPH_LB_RB:
	case GLYPH_LT_RT: {
		const bool trig = g == GLYPH_LT_RT;
		const float w0 = plate_glyph(x, cy, h, trig ? "LT" : "LB", trig);
		cc_txt_sh(CC_FONT_M15, x + w0 + 2, cy - cc_text_cap(CC_FONT_M15) * 0.5f, color, shadow, "/");
		x += w0 + 10 + plate_glyph(x + w0 + 10, cy, h, trig ? "RT" : "RB", trig);
		break;
	}
	case GLYPH_BACK_PILL: {
		const float w = 40;
		cc_r_rrect(x, cy - 9, w, 18, 9, rgba(0x0A0E12, 0.35f), rgba(0x0A0E12, 0.35f));
		cc_r_rrect_stroke(x, cy - 9, w, 18, 9, 1.2f, rgba(0xE6EDF5, 0.85f));
		cc_txt_al(CC_FONT_M12, x + w * 0.5f, cy - cc_text_cap(CC_FONT_M12) * 0.5f, rgb(0xE6EDF5), CC_ALIGN_CENTER, "Back");
		x += w;
		break;
	}
	case GLYPH_L_R:
		round_plate(x + r, cy, r);
		cc_txt_al(CC_FONT_B12, x + r, cy - cc_text_cap(CC_FONT_B12) * 0.5f, t->glyph_plate_text, CC_ALIGN_CENTER, "L");
		cc_txt_sh(CC_FONT_M15, x + 2 * r + 2, cy - cc_text_cap(CC_FONT_M15) * 0.5f, color, shadow, "/");
		round_plate(x + 3 * r + 12, cy, r);
		cc_txt_al(CC_FONT_B12, x + 3 * r + 12, cy - cc_text_cap(CC_FONT_B12) * 0.5f, t->glyph_plate_text, CC_ALIGN_CENTER,
			"R");
		x += 4 * r + 12;
		break;
	case GLYPH_NONE:
		break;
	default:
		w_btn(x + r, cy, r, g);
		x += 2 * r;
		break;
	}
	if (!text || !text[0])
		return x;
	x += 6;
	return x + cc_txt_sh(font, x, cy - cc_text_cap(font) * 0.5f - 0.5f, color, shadow, text);
}

// --- Visualisers -------------------------------------------------------------------------------------------

static float hash01(uint32_t a)
{
	a ^= a >> 16;
	a *= 0x7FEB352Du;
	a ^= a >> 15;
	a *= 0x846CA68Bu;
	a ^= a >> 16;
	return (float)(a & 0xFFFFFF) / 16777216.0f;
}

// A plausible transient-rich sample: decaying bursts with a deterministic jitter.
static float wave_sample(uint32_t seed, float u)
{
	const float bursts[4] = { 0.08f, 0.30f, 0.52f, 0.78f };
	float env = 0.0f;
	for (int i = 0; i < 4; i++) {
		const float d = u - bursts[(i + seed) % 4] - 0.02f * (float)(seed % 3);
		if (d > -0.01f)
			env += expf(-d * 14.0f) * (d < 0.0f ? (d + 0.01f) * 100.0f : 1.0f) * (0.55f + 0.45f * hash01(seed * 7u + (uint32_t)i));
	}
	env = env > 1.0f ? 1.0f : env;
	return env * sinf(u * (220.0f + (float)(seed % 5) * 40.0f)) * (0.6f + 0.4f * sinf(u * 37.0f + (float)seed));
}

void w_wave(float x, float y, float w, float h, uint32_t seed, cc_color_t color, float glow, float amp)
{
	enum { N = 150 };
	float pts[2 * N];
	const float cy = y + h * 0.5f;
	for (int i = 0; i < N; i++) {
		const float u = (float)i / (N - 1);
		pts[2 * i] = x + u * w;
		pts[2 * i + 1] = cy - wave_sample(seed, u) * h * 0.46f * amp;
	}
	if (glow > 0.0f)
		cc_r_polyline(pts, N, 4.5f, cc_color_alpha(color, 0.22f * glow));
	cc_r_polyline(pts, N, 1.4f, cc_color_lerp(color, rgb(0xFFFFFF), 0.25f));
}

void w_wave_bars(float x, float y, float w, float h, uint32_t seed, cc_color_t color, float amp)
{
	// Dense program material (02, 03, 06, 09): 1.5 px columns whose loudness envelope is a train of
	// transients (a hit jumps the level, which then decays), with per-column noise inside it and a
	// low floor, so it reads as the bursty, solid waveform of the renders.
	const float cy = y + h * 0.5f;
	const int n = (int)(w / 1.5f);
	float env = 0.35f;
	for (int i = 0; i < n; i++) {
		const uint32_t k = seed * 2654435761u + (uint32_t)i * 40503u;
		if (hash01(k ^ 0x9E37u) < 0.045f)
			env = fmaxf(env, 0.55f + 0.45f * hash01(k + 7u));
		else
			env = 0.14f + (env - 0.14f) * 0.962f;
		float v = env * (0.45f + 0.55f * hash01(k + 3u));
		v = v > 1.0f ? 1.0f : v;
		const float bh = fmaxf(0.6f, v * h * 0.5f * amp);
		cc_r_rect(x + (float)i * 1.5f, cy - bh, 1.0f, bh * 2.0f, color);
	}
}

void w_spectrum(float x, float y, float w, float h, const float *bands, uint32_t n, float time, bool rainbow)
{
	const cc_theme_t *t = cc_theme();
	if (n == 0)
		return;
	const float bw = w / (float)n;
	for (uint32_t i = 0; i < n; i++) {
		const float v = cc_clamp01(bands[i]);
		const float bh = v * h;
		const float u = (float)i / (float)(n - 1 ? n - 1 : 1);
		cc_color_t c = rainbow ? (u < 0.5f ? cc_color_lerp(rgb(0xF2A24A), rgb(0xA8D86A), u * 2.0f)
										 : cc_color_lerp(rgb(0xA8D86A), rgb(0x5CC8E8), (u - 0.5f) * 2.0f))
							   : t->accent_cyan;
		cc_r_rect_vgrad(x + (float)i * bw + 1, y + h - bh, bw - 2, bh, cc_color_shade(c, 0.25f), cc_color_alpha(c, 0.85f));
		// Peak cap.
		const float pk = cc_clamp01(v + 0.08f + 0.04f * sinf(time * 3.0f + (float)i));
		cc_r_rect(x + (float)i * bw + 1, y + h - pk * h - 2, bw - 2, 1.5f, cc_color_alpha(c, 0.9f));
	}
}

void w_scope(float x, float y, float w, float h, const float *pts_in, uint32_t n, cc_color_t color)
{
	enum { N = 128 };
	if (n > N)
		n = N;
	float pts[2 * N];
	for (uint32_t i = 0; i < n; i++) {
		pts[2 * i] = x + (float)i / (float)(n - 1) * w;
		pts[2 * i + 1] = y + h * 0.5f - pts_in[i] * h * 0.45f;
	}
	cc_r_polyline(pts, n, 4.0f, cc_color_alpha(color, 0.18f));
	cc_r_polyline(pts, n, 1.5f, color);
}

// --- Procedural cover art ------------------------------------------------------------------------------

// Stand-in box art until the metadata scraper caches real covers: the title's dominant colour as a
// lit backdrop, a horizon and a figure silhouette varied by seed, and a glossy rounded frame.
void w_cover(float x, float y, float w, float h, uint32_t seed, uint32_t color)
{
	const cc_color_t c = rgb(color);
	const float r = w * 0.08f;
	cc_r_glow(x + 1, y + 2, w - 2, h - 1, r, 4.0f, rgba(0x000000, 0.35f));
	cc_r_rrect(x, y, w, h, r, cc_color_shade(c, 0.35f), cc_color_shade(c, -0.55f));
	cc_r_push_clip(x, y, w, h);
	// Sky glow and horizon.
	cc_r_glow_disc(x + w * (0.3f + 0.4f * hash01(seed)), y + h * 0.35f, w * 0.55f, cc_color_alpha(cc_color_shade(c, 0.7f), 0.65f));
	float hz[2 * 9];
	for (int i = 0; i < 9; i++) {
		hz[2 * i] = x + w * (float)i / 8.0f;
		hz[2 * i + 1] = y + h * (0.62f + 0.12f * (hash01(seed * 31u + (uint32_t)i) - 0.5f));
	}
	cc_r_area(hz, 9, y + h, cc_color_shade(c, -0.45f), cc_color_shade(c, -0.75f));
	// A figure: helmeted head and shoulders, placed by seed.
	const float fx = x + w * (0.35f + 0.3f * hash01(seed * 7u)), fy = y + h * 0.42f;
	const cc_color_t ink = cc_color_alpha(cc_color_shade(c, -0.8f), 0.9f);
	cc_r_ellipse(fx, fy, w * 0.11f, h * 0.12f, &(cc_grad_t){ .n = 2, .pos = { 0, 1 }, .col = { ink, ink } }, 90.0f);
	const float body[8] = { fx - w * 0.24f, y + h, fx - w * 0.14f, fy + h * 0.12f, fx + w * 0.14f, fy + h * 0.12f, fx + w * 0.24f, y + h };
	const cc_grad_t bg = cc_grad2(ink, ink);
	cc_r_poly(body, 4, &bg, 0, 0, 0, 1, 1.0f);
	// Visor glint.
	cc_r_ellipse(fx + w * 0.02f, fy - h * 0.01f, w * 0.06f, h * 0.025f,
		&(cc_grad_t){ .n = 2, .pos = { 0, 1 }, .col = { rgba(0xFFE7A0, 0.9f), rgba(0xFFB040, 0.6f) } }, 90.0f);
	// Title band across the top.
	cc_r_rect(x, y + h * 0.06f, w, h * 0.14f, rgba(0x000000, 0.35f));
	cc_r_rect(x + w * 0.12f, y + h * 0.10f, w * (0.45f + 0.3f * hash01(seed * 13u)), h * 0.05f, rgba(0xF4F0E0, 0.85f));
	cc_r_pop_clip();
	cc_r_rrect(x + 1, y + 1, w - 2, h * 0.45f, r, rgba(0xFFFFFF, 0.22f), rgba(0xFFFFFF, 0.0f));
	cc_r_rrect_stroke(x, y, w, h, r, 1.0f, rgba(0x000000, 0.45f));
}

// A smoked pane with a light chrome title strip (03's lower panels, 05's timeline) or, with tab_w > 0,
// a chrome title tab whose right end is cut on a slant (03's REACTIVE VISUALIZER).
void w_panel_dark_titled(float x, float y, float w, float h, float r, float th, const char *title, cc_font_id_t font,
	float tab_w)
{
	const cc_theme_t *t = cc_theme();
	cc_r_glow(x + 2, y + 5, w - 4, h - 3, r, 10.0f, rgba(0x000000, 0.35f));
	// Chrome frame.
	cc_r_rrect(x - 2, y - 2, w + 4, h + 4, r + 2, ui_tc(0xF4F8FA, 0.95f, 0x4A5361, 1.0f), ui_tc(0x9AA8B0, 0.95f, 0x252B34, 1.0f));
	cc_r_rrect(x, y, w, h, r, ui_tc(0x3E4A53, 0.95f, 0x1E242E, 0.92f), ui_tc(0x26313A, 0.95f, 0x14181F, 0.92f));
	const cc_color_t strip_top = ui_tc(0xF2F6F8, 1.0f, 0x3A4452, 1.0f), strip_bot = ui_tc(0xC2CDD4, 1.0f, 0x262D37, 1.0f);
	if (tab_w > 0.0f) {
		const float xy[10] = { x + r, y, x + tab_w, y, x + tab_w + th * 0.8f, y + th, x, y + th, x, y + r };
		const cc_grad_t g = cc_grad2(strip_top, strip_bot);
		cc_r_poly(xy, 5, &g, x, y, x, y + th, 1.0f);
		cc_r_rrect4(x, y, tab_w, r * 2, (float[4]){ r, 0, 0, 0 }, &(cc_grad_t){ .n = 2, .pos = { 0, 1 }, .col = { strip_top, cc_color_lerp(strip_top, strip_bot, r * 2 / th) } }, 90.0f);
		// Thin chrome rule continuing along the top.
		cc_r_rect(x + tab_w, y, w - tab_w - r, 2, cc_color_alpha(strip_top, 0.8f));
	} else {
		const float radii[4] = { r, r, 0, 0 };
		const cc_grad_t g = cc_grad2(strip_top, strip_bot);
		cc_r_rrect4(x, y, w, th, radii, &g, 90.0f);
		cc_r_rect(x, y + th, w, 1, rgba(0x0A0E12, 0.8f));
	}
	cc_r_rrect_stroke(x, y, w, h, r, 1.0f, rgba(0x0A0E12, 0.6f));
	if (title)
		cc_txt_sh(font, x + 15, y + (th - cc_text_cap(font)) * 0.5f, ui_tc(0x1A222A, 1.0f, 0xE6EDF5, 1.0f), cc_color_alpha(t->text_shadow, 0.8f), title);
}

// 04's steel panes: dark smoked body with a darker steel title strip carrying white text.
void w_panel_steel(float x, float y, float w, float h, float r, float th, const char *title, cc_font_id_t font)
{
	cc_r_glow(x + 2, y + 5, w - 4, h - 3, r, 10.0f, rgba(0x000000, 0.35f));
	cc_r_rrect(x - 2, y - 2, w + 4, h + 4, r + 2, ui_tc(0xF4F8FA, 0.95f, 0x4A5361, 1.0f), ui_tc(0x9AA8B0, 0.95f, 0x252B34, 1.0f));
	cc_r_rrect(x, y, w, h, r, ui_tc(0x44505A, 0.95f, 0x1E242E, 0.92f), ui_tc(0x2A343C, 0.95f, 0x14181F, 0.92f));
	const float radii[4] = { r, r, 0, 0 };
	const cc_grad_t g = cc_grad3(ui_tc(0x6A7680, 1.0f, 0x3A4452, 1.0f), 0.5f, ui_tc(0x56626C, 1.0f, 0x2E3642, 1.0f),
		ui_tc(0x46525C, 1.0f, 0x262D37, 1.0f));
	cc_r_rrect4(x, y, w, th, radii, &g, 90.0f);
	cc_r_rect(x + r, y + 1, w - 2 * r, 1, rgba(0xFFFFFF, 0.25f));
	cc_r_rect(x, y + th, w, 1, rgba(0x0A0E12, 0.8f));
	cc_r_rect(x, y + th + 1, w, 1, rgba(0xFFFFFF, 0.08f));
	cc_r_rrect_stroke(x, y, w, h, r, 1.0f, rgba(0x0A0E12, 0.6f));
	if (title)
		cc_txt_sh(font, x + 13, y + (th - cc_text_cap(font)) * 0.5f, rgb(0xFFFFFF), rgba(0x000000, 0.55f), title);
}

// Chrome knob (04, 08): polished silver dome with radial brushing, a dark pointer notch, the value
// arc on a recessed track.
void w_knob_chrome(float cx, float cy, float r, float value, cc_color_t arc)
{
	const cc_theme_t *t = cc_theme();
	value = cc_clamp01(value);
	const float a0 = 135.0f * CC_DEG, sweep = 270.0f * CC_DEG, av = a0 + sweep * value;
	const float ri = r + 2.5f, ro = r + 6.0f;
	cc_r_arc(cx, cy, ri, ro, a0, a0 + sweep, ui_tc(0x1E262C, 0.55f, 0x05080A, 0.8f));
	if (value > 0.001f) {
		cc_r_arc(cx, cy, ri - 1.5f, ro + 1.5f, a0, av, cc_color_alpha(arc, 0.25f));
		cc_r_arc(cx, cy, ri, ro, a0, av, arc);
	}
	cc_r_glow_disc(cx, cy + r * 0.4f, r * 1.4f, rgba(0x000000, 0.4f));
	cc_r_disc_lin(cx, cy, r, &(cc_grad_t){ .n = 2, .pos = { 0, 1 }, .col = { rgb(0xF4F7F9), rgb(0x5A646C) } }, 90.0f);
	cc_grad_t body = cc_grad3(rgb(0xE8EDF0), 0.5f, rgb(0xA8B2BA), rgb(0xDCE2E6));
	cc_grad_add(&body, 0.25f, rgb(0xFAFCFD));
	cc_r_disc_lin(cx, cy, r - 1.5f, &body, 120.0f);
	cc_r_ring(cx, cy, r * 0.55f, r * 0.62f, 0, 6.2831853f, rgba(0x6A747C, 0.35f));
	const float ca = cosf(av), sa = sinf(av);
	cc_r_line(cx + ca * r * 0.2f, cy + sa * r * 0.2f, cx + ca * r * 0.85f, cy + sa * r * 0.85f, 2.4f, rgb(0x2A3238));
	(void)t;
}
