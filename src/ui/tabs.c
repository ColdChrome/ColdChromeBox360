// ColdChromeBox360 - the curved blade tabs (ui_blades).
//
// Each reference render arranges the tabs its own way (order, colours, widths, which one is in
// front, whether labels read bottom-to-top or top-to-bottom), so every view carries the layout
// measured off its render, and the tab fan morphs between layouts as views change (the "re-fan"
// in video_refs/01 and 02). Dark theme uses the Quick Menu renders' look (11): silver bands in the
// canonical blade order, labels top-to-bottom, the active blade lit lime; the theme crossfade
// morphs between the two arrangements.
//
// A band is the strip between two parabolic arcs x = x_mid - bow ((y - 360) / 360)^2, shaded like
// a glass tube across its width, with a white rim line, a cast shadow on the band behind it and
// its rotated label.
#include <math.h>
#include <string.h>

#include "ui_internal.h"

typedef enum {
	TAB_SONG = 0,
	TAB_SEQ,
	TAB_DRUMS,
	TAB_SYNTH,
	TAB_CRATE,
	TAB_ARR,
	TAB_COMM,
	TAB_CDS, // Media Vault categories (12)
	TAB_DVDS,
	TAB_GAMES,
	TAB_HOMEBREW,
	TAB_IDS,
} tab_id_t;

static const char *const k_tab_label[TAB_IDS] = {
	"SONG PLAYER", "SEQUENCER", "DRUM SYNTHS", "SYNTH RACK", "CRATE DIGGER", "ARRANGER", "COMMUNITY",
	"CDs", "DVDs", "GAMES", "HOMEBREW",
};

typedef struct {
	uint8_t id;
	int16_t x, w;    // left edge and width at mid-height (y = 360)
	uint32_t color;
} tab_def_t;

typedef struct {
	float bow;
	float rot;        // -90: bottom-to-top, +90: top-to-bottom
	cc_font_id_t font;
	float label_y;    // label centre (or start, for anchor_start)
	bool anchor_start;
	float silver_to;  // the silver swoosh fills x < silver_to
	uint8_t active;   // tab id in front
	uint8_t n;
	tab_def_t tabs[8];
} tab_layout_t;

// Measured off ui_concepts/ (1280-wide coordinates, y = 360).
static const tab_layout_t k_light[CC_VIEW_COUNT] = {
	[CC_VIEW_SONG_PLAYER] = { 36, -90, CC_FONT_TAB26, 368, false, 58, TAB_SONG, 6,
		{ { TAB_SONG, 58, 42, 0xD448CC }, { TAB_SEQ, 100, 36, 0x7CBE3A }, { TAB_DRUMS, 136, 36, 0x3A86C4 },
			{ TAB_CRATE, 172, 35, 0x7A8288 }, { TAB_ARR, 207, 38, 0x3A9896 }, { TAB_COMM, 245, 37, 0x9AA4AA } } },
	[CC_VIEW_SEQUENCER] = { 48, -90, CC_FONT_TAB26, 398, false, 80, TAB_SEQ, 5,
		{ { TAB_SEQ, 80, 48, 0xE2E8EC }, { TAB_DRUMS, 128, 44, 0x8DBE3A }, { TAB_CRATE, 172, 43, 0x1E6A88 },
			{ TAB_ARR, 215, 46, 0x2A8A86 }, { TAB_COMM, 261, 45, 0xE57F28 } } },
	[CC_VIEW_DRUM_SYNTHS] = { 32, 90, CC_FONT_TAB21, 370, false, 47, TAB_DRUMS, 6,
		{ { TAB_COMM, 47, 33, 0x8A9AA8 }, { TAB_ARR, 80, 33, 0x3A7A98 }, { TAB_CRATE, 113, 33, 0xE07A30 },
			{ TAB_SEQ, 146, 31, 0xC8A050 }, { TAB_SONG, 177, 31, 0x4A90C8 }, { TAB_DRUMS, 208, 35, 0xA8D040 } } },
	[CC_VIEW_SYNTH_RACK] = { 40, -90, CC_FONT_TAB26, 372, false, 62, TAB_SYNTH, 7,
		{ { TAB_SYNTH, 62, 43, 0x4A90D0 }, { TAB_SONG, 105, 40, 0x6A7A90 }, { TAB_SEQ, 145, 40, 0x8A9098 },
			{ TAB_DRUMS, 185, 40, 0x9A8068 }, { TAB_CRATE, 225, 40, 0xA89A78 }, { TAB_ARR, 265, 37, 0x909A88 },
			{ TAB_COMM, 302, 40, 0xA0A8B0 } } },
	[CC_VIEW_CRATE_DIGGER] = { 35, 90, CC_FONT_TAB26, 207, true, 50, TAB_CRATE, 5,
		{ { TAB_COMM, 50, 47, 0x9A9A7A }, { TAB_ARR, 97, 43, 0xD8A040 }, { TAB_DRUMS, 140, 45, 0xE07A30 },
			{ TAB_SEQ, 185, 43, 0x8CC040 }, { TAB_CRATE, 228, 47, 0x3AB8C8 } } },
	[CC_VIEW_ARRANGER] = { 36, -90, CC_FONT_TAB21, 382, false, 58, TAB_ARR, 5,
		{ { TAB_SONG, 58, 39, 0x4A88C0 }, { TAB_SEQ, 97, 38, 0x8AB868 }, { TAB_DRUMS, 135, 37, 0xA8A090 },
			{ TAB_CRATE, 172, 38, 0xC0A070 }, { TAB_ARR, 210, 40, 0xE87820 } } },
	[CC_VIEW_COMMUNITY] = { 40, -90, CC_FONT_TAB21, 370, false, 52, TAB_COMM, 6,
		{ { TAB_COMM, 52, 43, 0xA8DCEC }, { TAB_SONG, 95, 33, 0x5A88B8 }, { TAB_SEQ, 128, 34, 0x88B060 },
			{ TAB_DRUMS, 162, 35, 0xD89040 }, { TAB_CRATE, 197, 35, 0x8A7058 }, { TAB_ARR, 232, 36, 0xB0B8C0 } } },
	[CC_VIEW_COMMUNITY_HUB] = { 33, 90, CC_FONT_TAB21, 375, false, 48, TAB_COMM, 6,
		{ { TAB_ARR, 48, 34, 0xA0A8B0 }, { TAB_CRATE, 82, 33, 0xE89A40 }, { TAB_DRUMS, 115, 34, 0x3A88C8 },
			{ TAB_SEQ, 149, 33, 0x8CC040 }, { TAB_SONG, 182, 33, 0xB8C0C8 }, { TAB_COMM, 215, 35, 0x3AC0D0 } } },
};

static tab_id_t view_tab(cc_view_t v)
{
	static const uint8_t map[CC_VIEW_COUNT] = { TAB_SONG, TAB_SEQ, TAB_DRUMS, TAB_SYNTH, TAB_CRATE, TAB_ARR, TAB_COMM,
		TAB_COMM };
	return (tab_id_t)map[v];
}

// Dark arrangement (ui_concepts/11): canonical order, 37 px silver bands from x = 44, the active
// one lime. The Synth Rack view adds its own tab after Drum Synths, as its light layout does.
static void dark_layout(cc_view_t view, tab_layout_t *out)
{
	memset(out, 0, sizeof *out);
	out->bow = 34;
	out->rot = 90;
	out->font = CC_FONT_TAB21;
	out->label_y = 186;
	out->anchor_start = true;
	out->silver_to = 44;
	out->active = (uint8_t)view_tab(view);
	static const uint8_t order[] = { TAB_SONG, TAB_SEQ, TAB_DRUMS, TAB_SYNTH, TAB_CRATE, TAB_ARR, TAB_COMM };
	float x = 44;
	for (uint32_t i = 0; i < sizeof order; i++) {
		if (order[i] == TAB_SYNTH && view != CC_VIEW_SYNTH_RACK)
			continue;
		tab_def_t *d = &out->tabs[out->n++];
		d->id = order[i];
		d->x = (int16_t)x;
		d->w = 37;
		d->color = order[i] == out->active ? 0x7CC818 : 0xC9CED3;
		x += 37;
	}
}

// One band ready to draw (after theme and transition blending).
typedef struct {
	float x, w, alpha;
	cc_color_t color;
	float active; // 0..1
	float label_y;
	bool anchor_start;
	float rot;
	cc_font_id_t font;
	float label_alpha;
	uint8_t id;
} band_t;

typedef struct {
	float bow;
	float silver_to;
	uint32_t n;
	band_t b[TAB_IDS];
} resolved_t;

static void resolve(const tab_layout_t *l, resolved_t *r)
{
	memset(r, 0, sizeof *r);
	r->bow = l->bow;
	r->silver_to = l->silver_to;
	for (uint32_t i = 0; i < l->n; i++) {
		band_t *b = &r->b[r->n++];
		b->id = l->tabs[i].id;
		b->x = l->tabs[i].x;
		b->w = l->tabs[i].w;
		b->alpha = 1.0f;
		b->color = rgb(l->tabs[i].color);
		b->active = l->tabs[i].id == l->active ? 1.0f : 0.0f;
		b->label_y = l->label_y;
		b->anchor_start = l->anchor_start;
		b->rot = l->rot;
		b->font = l->font;
		b->label_alpha = 1.0f;
	}
}

static const band_t *find_band(const resolved_t *r, uint8_t id)
{
	for (uint32_t i = 0; i < r->n; i++)
		if (r->b[i].id == id)
			return &r->b[i];
	return NULL;
}

// Blends two arrangements. Tabs present in only one fade, keeping their position. Order follows
// `b` once past halfway so draw order (overlap) switches with the motion.
static void blend(const resolved_t *a, const resolved_t *b, float t, resolved_t *out, resolved_t *ghosts)
{
	memset(out, 0, sizeof *out);
	memset(ghosts, 0, sizeof *ghosts);
	out->bow = cc_lerpf(a->bow, b->bow, t);
	out->silver_to = cc_lerpf(a->silver_to, b->silver_to, t);
	const resolved_t *first = t < 0.5f ? a : b;
	const resolved_t *second = t < 0.5f ? b : a;
	for (uint32_t i = 0; i < first->n; i++) {
		const band_t *fa = find_band(a, first->b[i].id), *fb = find_band(b, first->b[i].id);
		band_t m;
		if (fa && fb) {
			m = *fa;
			m.x = cc_lerpf(fa->x, fb->x, t);
			m.w = cc_lerpf(fa->w, fb->w, t);
			m.color = cc_color_lerp(fa->color, fb->color, t);
			m.active = cc_lerpf(fa->active, fb->active, t);
			m.label_y = cc_lerpf(fa->label_y, fb->label_y, t);
			if (fa->rot != fb->rot || fa->anchor_start != fb->anchor_start || fa->font != fb->font) {
				// Labels can't rotate through 180 degrees gracefully: cross-fade the two.
				m.label_alpha = 1.0f - t;
				band_t g = m;
				g.rot = fb->rot;
				g.anchor_start = fb->anchor_start;
				g.label_y = fb->label_y;
				g.font = fb->font;
				g.label_alpha = t;
				g.alpha = 0.0f; // label only
				ghosts->b[ghosts->n++] = g;
			} else {
				m.label_alpha = 1.0f;
			}
		} else {
			m = fa ? *fa : *fb;
			m.alpha = fa ? 1.0f - t : t;
			m.label_alpha = m.alpha;
		}
		out->b[out->n++] = m;
	}
	// Tabs only in the second layout.
	for (uint32_t i = 0; i < second->n; i++) {
		if (find_band(first, second->b[i].id))
			continue;
		band_t m = second->b[i];
		const bool in_b = second == b;
		m.alpha = in_b ? t : 1.0f - t;
		m.label_alpha = m.alpha;
		out->b[out->n++] = m;
	}
}

static void layout_for(cc_view_t view, resolved_t *r)
{
	resolved_t l, d, ghosts;
	resolve(&k_light[view], &l);
	tab_layout_t dl;
	dark_layout(view, &dl);
	resolve(&dl, &d);
	const float m = ui_dark();
	if (m <= 0.0f) {
		*r = l;
		return;
	}
	if (m >= 1.0f) {
		*r = d;
		return;
	}
	blend(&l, &d, m, r, &ghosts);
	// Theme morph ghosts are rare and brief; draw the labels without them (they fade in place).
	for (uint32_t i = 0; i < r->n; i++)
		if (r->b[i].label_alpha < 1.0f && find_band(&l, r->b[i].id) && find_band(&d, r->b[i].id)) {
			const band_t *bd = find_band(m < 0.5f ? &l : &d, r->b[i].id);
			r->b[i].rot = bd->rot;
			r->b[i].anchor_start = bd->anchor_start;
			r->b[i].label_y = bd->label_y;
			r->b[i].font = bd->font;
			r->b[i].label_alpha = fabsf(m - 0.5f) * 2.0f;
		}
}

static inline float arc_x(float x_mid, float bow, float y)
{
	const float u = (y - 360.0f) / 360.0f;
	return x_mid - bow * u * u;
}

enum {
	ROWS = 20, // the fan's curves are gentle quadratics: 36 px of bow over 720 px
};

static void draw_silver(float to, float bow)
{
	if (to <= 2.0f)
		return;
	const cc_theme_t *t = cc_theme();
	const float d = ui_dark();
	float ys[ROWS + 1], xl[ROWS + 1], xr[ROWS + 1];
	for (int i = 0; i <= ROWS; i++) {
		ys[i] = -2.0f + (float)i * (724.0f / ROWS);
		xl[i] = -60.0f;
		xr[i] = arc_x(to, bow, ys[i]);
	}
	const cc_color_t base = cc_color_lerp(rgb(0xDDE3E7), rgb(0xB9C0C6), d);
	const cc_grad_t across = cc_grad3(cc_color_shade(base, 0.25f), 0.7f, base, cc_color_shade(base, -0.28f));
	cc_r_yspan(ys, xl, xr, ROWS, &across, NULL);
	// Concentric white rim lines (the big glossy "C" of the renders).
	for (int k = 0; k < 3; k++) {
		float pts[2 * (ROWS + 1)];
		const float off = to - 12.0f - (float)k * 18.0f;
		for (int i = 0; i <= ROWS; i++) {
			pts[2 * i] = arc_x(off, bow + 10.0f + (float)k * 8.0f, ys[i]);
			pts[2 * i + 1] = ys[i];
		}
		cc_r_polyline(pts, ROWS + 1, k == 0 ? 2.0f : 1.2f, rgba(0xFFFFFF, (0.75f - 0.2f * (float)k) * (1.0f - 0.4f * d)));
		cc_r_polyline(pts, ROWS + 1, 5.0f, cc_color_alpha(t->glass_inner_shadow, 0.12f));
	}
}

static void draw_band(const band_t *b, float bow, float time)
{
	const cc_theme_t *t = cc_theme();
	const float d = ui_dark();
	if (b->alpha <= 0.0f)
		return;
	float ys[ROWS + 1], xl[ROWS + 1], xr[ROWS + 1];
	for (int i = 0; i <= ROWS; i++) {
		ys[i] = -2.0f + (float)i * (724.0f / ROWS);
		xl[i] = arc_x(b->x, bow, ys[i]);
		xr[i] = arc_x(b->x + b->w, bow, ys[i]);
	}
	const float a = b->alpha;
	// Shadow cast on the band behind (to the left).
	{
		float sl[ROWS + 1], sr[ROWS + 1];
		for (int i = 0; i <= ROWS; i++) {
			sl[i] = xl[i] - 9.0f;
			sr[i] = xl[i] + 2.0f;
		}
		const cc_grad_t sh = cc_grad2(rgba(0x000000, 0.0f), rgba(0x000000, 0.30f * a));
		cc_r_yspan(ys, sl, sr, ROWS, &sh, NULL);
	}
	cc_color_t base = b->color;
	if (b->active < 1.0f && d > 0.0f) {
		// Dark theme: inactive tabs pulled toward the neutral silver.
		base = cc_color_lerp(base, rgb(0xC9CED3), (1.0f - b->active) * t->tab_neutral.a * d);
	}
	base = cc_color_shade(base, 0.08f * b->active);
	const cc_grad_t across = (cc_grad_t){ .n = 6,
		.pos = { 0.0f, 0.06f, 0.22f, 0.55f, 0.88f, 1.0f },
		.col = { cc_color_alpha(cc_color_shade(base, 0.55f), a), cc_color_alpha(cc_color_shade(base, 0.22f), a),
			cc_color_alpha(cc_color_shade(base, 0.10f), a), cc_color_alpha(base, a),
			cc_color_alpha(cc_color_shade(base, -0.16f), a), cc_color_alpha(cc_color_shade(base, -0.40f), a) } };
	const cc_grad_t along = cc_grad3(rgba(0xFFFFFF, 1.0f), 0.5f, rgba(0xEAEAEA, 1.0f), rgba(0xFFFFFF, 1.0f));
	if (b->active > 0.0f) {
		// Active blade glows a little onto its neighbours.
		float gl[ROWS + 1], gr[ROWS + 1];
		for (int i = 0; i <= ROWS; i++) {
			gl[i] = xr[i];
			gr[i] = xr[i] + 10.0f;
		}
		const cc_grad_t g = cc_grad2(cc_color_alpha(cc_color_shade(base, 0.3f), 0.45f * b->active * a), cc_color_alpha(base, 0.0f));
		cc_r_yspan(ys, gl, gr, ROWS, &g, NULL);
	}
	cc_r_yspan(ys, xl, xr, ROWS, &across, &along);
	// Specular streak and rim lines.
	{
		float sl[ROWS + 1], sr[ROWS + 1];
		for (int i = 0; i <= ROWS; i++) {
			sl[i] = xl[i] + b->w * 0.16f;
			sr[i] = xl[i] + b->w * 0.42f;
		}
		const cc_grad_t sp = cc_grad3(rgba(0xFFFFFF, 0.0f), 0.4f, rgba(0xFFFFFF, (0.16f + 0.14f * b->active) * a),
			rgba(0xFFFFFF, 0.0f));
		cc_r_yspan(ys, sl, sr, ROWS, &sp, NULL);
	}
	float pts[2 * (ROWS + 1)];
	for (int i = 0; i <= ROWS; i++) {
		pts[2 * i] = xl[i] + 1.5f;
		pts[2 * i + 1] = ys[i];
	}
	cc_r_polyline(pts, ROWS + 1, 1.3f, rgba(0xFFFFFF, (0.55f + 0.3f * b->active) * a));
	for (int i = 0; i <= ROWS; i++)
		pts[2 * i] = xr[i] - 0.8f;
	cc_r_polyline(pts, ROWS + 1, 1.0f, rgba(0x000000, 0.25f * a));
	// The top reflection "wave" the renders show near the top of each band.
	{
		float wl[13], wr[13], wy[13];
		for (int i = 0; i <= 12; i++) {
			wy[i] = 60.0f + (float)i * 9.0f;
			const float u = (float)i / 12.0f;
			wl[i] = arc_x(b->x + b->w * (0.08f + 0.5f * u * u), bow, wy[i]);
			wr[i] = arc_x(b->x + b->w * 0.92f, bow, wy[i]);
		}
		const cc_grad_t wv = cc_grad2(rgba(0xFFFFFF, 0.20f * a), rgba(0xFFFFFF, 0.02f * a));
		cc_r_yspan(wy, wl, wr, 12, &wv, NULL);
	}
	(void)time;
}

static void draw_label(const band_t *b, float bow)
{
	const cc_theme_t *t = cc_theme();
	const float la = b->label_alpha * (b->alpha > 0.0f ? b->alpha : 1.0f);
	if (la <= 0.01f)
		return;
	const char *label = k_tab_label[b->id];
	const float lum = b->color.r * 0.3f + b->color.g * 0.55f + b->color.b * 0.15f;
	const float d = ui_dark();
	// Light bands (silver) take dark lettering, coloured bands white.
	const bool dark_text = (lum > 0.72f && b->active < 0.5f) || (lum > 0.80f);
	cc_color_t col = dark_text ? cc_color_lerp(rgb(0x1A232B), t->tab_label, d * (1.0f - b->active))
							   : (b->active > 0.5f ? t->tab_label_active : rgb(0xFFFFFF));
	if (d > 0.5f && b->active < 0.5f)
		col = t->tab_label;
	cc_color_t halo = dark_text || (d > 0.5f && b->active < 0.5f) ? rgba(0xFFFFFF, 0.45f) : rgba(0x0A141A, 0.55f);
	cc_text_style_t st = cc_text_style(b->font, cc_color_alpha(col, la));
	st.rotation_deg = b->rot;
	st.halo = cc_color_alpha(halo, la);
	st.shadow = cc_color_alpha(dark_text ? rgba(0xFFFFFF, 0.5f) : rgba(0x000000, 0.35f), la);
	st.shadow_dx = 1.0f;
	st.shadow_dy = 1.0f;
	const float len = cc_text_width(b->font, 0, label);
	const float cap = cc_text_cap(b->font);
	// Glyph run: the pen runs along the band (up for -90, down for +90), the cap height across it.
	float y_start;
	if (b->rot < 0.0f)
		y_start = b->anchor_start ? b->label_y + len : b->label_y + len * 0.5f; // pen starts at the bottom
	else
		y_start = b->anchor_start ? b->label_y : b->label_y - len * 0.5f;
	const float y_mid = b->rot < 0.0f ? y_start - len * 0.5f : y_start + len * 0.5f;
	const float cx = arc_x(b->x + b->w * 0.5f, bow, y_mid);
	// For -90 the cap top faces left: x of the cap top = centre - cap / 2; for +90 it faces right.
	const float x = b->rot < 0.0f ? cx - cap * 0.5f : cx + cap * 0.5f;
	cc_text(&st, x, y_start, label);
}

// The bands and the silver swoosh are pure functions of their geometry, colour and the theme: cached
// blocks (ui_cached) that re-record only while the fan moves.
typedef struct {
	const band_t *b;
	float bow;
} band_ctx_t;

static void band_block(const void *ctx)
{
	const band_ctx_t *c = ctx;
	draw_band(c->b, c->bow, 0.0f);
}

static void silver_block(const void *ctx)
{
	const float *v = ctx;
	draw_silver(v[0], v[1]);
}

static void draw_resolved(const resolved_t *r, float time)
{
	(void)time;
	if (r->silver_to > 2.0f) {
		const float sk[3] = { 1.0f, r->silver_to, r->bow };
		ui_cached(sk, 3, silver_block, sk + 1);
	}
	for (uint32_t i = 0; i < r->n; i++) {
		const band_t *b = &r->b[i];
		if (b->alpha <= 0.0f)
			continue;
		const float k[9] = { 2.0f, b->x, b->w, b->alpha, b->color.r, b->color.g, b->color.b, b->color.a,
			b->active };
		float key[10];
		memcpy(key, k, sizeof k);
		key[9] = r->bow;
		const band_ctx_t c = { b, r->bow };
		ui_cached(key, 10, band_block, &c);
	}
	for (uint32_t i = 0; i < r->n; i++)
		draw_label(&r->b[i], r->bow);
}

void ui_tabs_draw(const cc_ui_t *ui)
{
	resolved_t cur;
	layout_for(ui->view, &cur);
	if (ui->transition != CC_TRANS_NONE && ui->trans_t < 1.0f) {
		resolved_t prev, out, ghosts;
		layout_for(ui->prev_view, &prev);
		const float e = cc_blade_ease(ui->trans_t);
		blend(&prev, &cur, e, &out, &ghosts);
		draw_resolved(&out, ui->time);
		for (uint32_t i = 0; i < ghosts.n; i++)
			draw_label(&ghosts.b[i], out.bow);
		return;
	}
	const float q = cc_ease_out_cubic(cc_clamp01(ui->qm_t));
	if (q > 0.0f && ui_dark() < 1.0f) {
		// Quick Menu in the light theme (ui_concepts/10): the fan settles into the canonical silver
		// arrangement, labels top-to-bottom, nothing lit.
		tab_layout_t ql;
		dark_layout(ui->view, &ql);
		// 10 spreads the six bands 45 px apart (x 48..318) with a deeper bow.
		ql.bow = 44;
		ql.silver_to = 48;
		for (uint32_t i = 0; i < ql.n; i++) {
			ql.tabs[i].color = 0xD9DEE2;
			ql.tabs[i].x = (int16_t)(48 + 45 * i);
			ql.tabs[i].w = 45;
		}
		ql.active = TAB_IDS; // none in front
		resolved_t qr, out, ghosts;
		resolve(&ql, &qr);
		blend(&cur, &qr, q * (1.0f - ui_dark()), &out, &ghosts);
		draw_resolved(&out, ui->time);
		for (uint32_t i = 0; i < ghosts.n; i++)
			draw_label(&ghosts.b[i], out.bow);
		return;
	}
	draw_resolved(&cur, ui->time);
}

void ui_vault_tabs_draw(uint32_t category, float time)
{
	// ui_concepts/12: four coloured category blades over a silver swoosh, labels bottom-to-top,
	// centred at y 409; widths at mid-height 56 / 57 / 65 / 52 px.
	static const tab_def_t k_vault[4] = {
		{ TAB_CDS, 80, 56, 0x3E9AA0 }, { TAB_DVDS, 136, 57, 0xD28A3C },
		{ TAB_GAMES, 193, 65, 0x8CC63C }, { TAB_HOMEBREW, 258, 52, 0x6C8298 },
	};
	resolved_t r;
	memset(&r, 0, sizeof r);
	r.bow = 50.0f;
	r.silver_to = 80.0f;
	for (uint32_t i = 0; i < 4; i++) {
		band_t *b = &r.b[r.n++];
		b->id = k_vault[i].id;
		b->x = k_vault[i].x;
		b->w = k_vault[i].w;
		b->alpha = 1.0f;
		b->color = rgb(k_vault[i].color);
		b->active = i == category ? 1.0f : 0.0f;
		b->label_y = 409.0f;
		b->rot = -90.0f;
		b->font = CC_FONT_TAB30;
		b->label_alpha = i == category ? 1.0f : 0.8f;
	}
	draw_resolved(&r, time);
}
