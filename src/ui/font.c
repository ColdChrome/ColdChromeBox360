#include "font.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../core/cc_platform.h"
#include "perf_hud.h"

enum {
	SET_FILL = 0,
	SET_STROKE,
	SET_HALO,
};

static uint32_t g_glyphs; // fill glyphs laid out by the current cc_text

// Next code point of a UTF-8 string (malformed bytes read as '?').
static uint32_t next_cp(const unsigned char **s)
{
	const unsigned char *p = *s;
	uint32_t c = p[0];
	uint32_t len = 1;
	if (c >= 0xF0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
		c = (c & 0x07) << 18 | (uint32_t)(p[1] & 0x3F) << 12 | (uint32_t)(p[2] & 0x3F) << 6 | (p[3] & 0x3F);
		len = 4;
	} else if (c >= 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
		c = (c & 0x0F) << 12 | (uint32_t)(p[1] & 0x3F) << 6 | (p[2] & 0x3F);
		len = 3;
	} else if (c >= 0xC0 && (p[1] & 0xC0) == 0x80) {
		c = (c & 0x1F) << 6 | (p[1] & 0x3F);
		len = 2;
	} else if (c >= 0x80) {
		c = '?';
	}
	*s = p + len;
	return c;
}

static const cc_glyph_t *find_slow(const cc_font_face_t *f, int set, uint32_t cp)
{
	int32_t first = set == SET_FILL ? f->first : set == SET_STROKE ? f->stroke_first : f->halo_first;
	uint32_t count = set == SET_FILL ? f->count : set == SET_STROKE ? f->stroke_count : f->halo_count;
	if (first < 0 || count == 0)
		return NULL;
	uint32_t lo = 0, hi = count;
	while (lo < hi) {
		const uint32_t mid = (lo + hi) / 2;
		if (cc_font_glyphs[first + (int32_t)mid].cp < cp)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo < count && cc_font_glyphs[first + (int32_t)lo].cp == cp)
		return &cc_font_glyphs[first + (int32_t)lo];
	return NULL;
}

// ASCII glyphs of every face and set, looked up directly (a binary search a glyph was a fifth of the
// text cost on the hot screens). Built on first use of a face; absent glyphs stay NULL.
static const cc_glyph_t *g_ascii[CC_FONT_COUNT][3][128];
static bool g_ascii_ready[CC_FONT_COUNT];

static const cc_glyph_t *find(const cc_font_face_t *f, int set, uint32_t cp)
{
	if (cp >= 128)
		return find_slow(f, set, cp);
	const uint32_t face = (uint32_t)(f - cc_font_faces);
	if (!g_ascii_ready[face]) {
		for (int st = 0; st < 3; st++)
			for (uint32_t c = 0; c < 128; c++)
				g_ascii[face][st][c] = find_slow(f, st, c);
		g_ascii_ready[face] = true;
	}
	return g_ascii[face][set][cp];
}

static float advance_of(const cc_font_face_t *f, uint32_t cp)
{
	const cc_glyph_t *g = find(f, SET_FILL, cp);
	if (!g)
		g = find(f, SET_FILL, '?');
	return g ? (float)g->adv64 / 64.0f : (float)f->size * 0.5f;
}

float cc_text_width(cc_font_id_t font, float tracking, const char *utf8)
{
	if ((unsigned)font >= CC_FONT_COUNT || !utf8)
		return 0.0f;
	const cc_font_face_t *f = &cc_font_faces[font];
	float w = 0.0f, best = 0.0f;
	uint32_t n = 0;
	for (const unsigned char *s = (const unsigned char *)utf8; *s;) {
		const uint32_t cp = next_cp(&s);
		if (cp == '\n') {
			if (n)
				w -= tracking;
			best = w > best ? w : best;
			w = 0.0f;
			n = 0;
			continue;
		}
		w += advance_of(f, cp) + tracking;
		n++;
	}
	if (n)
		w -= tracking;
	return w > best ? w : best;
}

float cc_text_cap(cc_font_id_t font)
{
	return (unsigned)font < CC_FONT_COUNT ? (float)cc_font_faces[font].cap : 0.0f;
}

float cc_text_line(cc_font_id_t font)
{
	return (unsigned)font < CC_FONT_COUNT ? (float)(cc_font_faces[font].ascent + cc_font_faces[font].descent) : 0.0f;
}

cc_text_style_t cc_text_style(cc_font_id_t font, cc_color_t color)
{
	cc_text_style_t s;
	memset(&s, 0, sizeof s);
	s.font = font;
	s.color = color;
	return s;
}

// Draws one set of glyphs (fill, stroke or halo) for a line. (ox0, oy0) is the pen origin on the
// baseline; (cx, sn) the rotation; ramp spans cap top (baseline - cap) .. baseline in local y.
static void draw_set(const cc_font_face_t *f, int set, const char *line, uint32_t len, float x0, float base, float cs,
	float sn, float tracking, const cc_grad_t *ramp, cc_color_t color, float px, float py, bool snap)
{
	const float scale = set == SET_HALO ? 2.0f : 1.0f;
	const float cap = (float)f->cap;
	float pen = x0;
	const unsigned char *s = (const unsigned char *)line;
	const unsigned char *end = s + len;
	while (s < end) {
		const uint32_t cp = next_cp(&s);
		const cc_glyph_t *fill = find(f, SET_FILL, cp);
		if (!fill)
			fill = find(f, SET_FILL, '?');
		const float adv = fill ? (float)fill->adv64 / 64.0f : (float)f->size * 0.5f;
		const cc_glyph_t *g = set == SET_FILL ? fill : find(f, set, cp);
		if (g && g->w && g->h) {
			if (set == SET_FILL)
				g_glyphs++;
			float lx = pen + (float)g->ox, ly = base + (float)g->oy;
			if (snap) {
				lx = floorf(lx + 0.5f);
				ly = floorf(ly + 0.5f);
			}
			const float gw = (float)g->w * scale, gh = (float)g->h * scale;
			// Colour ramp: split the quad into horizontal strips at the ramp's stops so every stop is
			// exact; without a ramp one quad.
			float cuts[CC_GRAD_MAX_STOPS + 2];
			uint32_t nc = 0;
			cuts[nc++] = 0.0f;
			if (ramp && ramp->n > 1) {
				for (uint32_t k = 0; k < ramp->n; k++) {
					const float yy = base - cap + ramp->pos[k] * cap - ly; // in glyph-local px
					if (yy > cuts[nc - 1] + 0.01f && yy < gh - 0.01f)
						cuts[nc++] = yy;
				}
			}
			cuts[nc++] = gh;
			for (uint32_t k = 0; k + 1 < nc; k++) {
				const float t0 = cuts[k], t1 = cuts[k + 1];
				cc_color_t c0 = color, c1 = color;
				if (ramp && ramp->n > 1) {
					c0 = cc_grad_eval(ramp, (ly + t0 - (base - cap)) / cap);
					c1 = cc_grad_eval(ramp, (ly + t1 - (base - cap)) / cap);
					c0.a *= color.a;
					c1.a *= color.a;
				}
				const float qx[4] = { lx, lx + gw, lx + gw, lx };
				const float qy[4] = { ly + t0, ly + t0, ly + t1, ly + t1 };
				float xy[8];
				for (int i = 0; i < 4; i++) {
					// Rotate about the pivot (px, py).
					const float dx = qx[i] - px, dy = qy[i] - py;
					xy[2 * i] = px + dx * cs - dy * sn;
					xy[2 * i + 1] = py + dx * sn + dy * cs;
				}
				const float v0 = (float)g->ay + t0 / scale, v1 = (float)g->ay + t1 / scale;
				const cc_color_t cc4[4] = { c0, c0, c1, c1 };
				cc_r_image_quad4(xy, (float)g->ax, v0, (float)(g->ax + g->w), v1, cc4);
			}
		}
		pen += adv + tracking;
	}
}

static float draw_line(const cc_text_style_t *st, const char *line, uint32_t len, float x, float y)
{
	const cc_font_face_t *f = &cc_font_faces[st->font];
	// Measure the line.
	float w = 0.0f;
	uint32_t n = 0;
	for (const unsigned char *s = (const unsigned char *)line; s < (const unsigned char *)line + len;) {
		w += advance_of(f, next_cp(&s)) + st->tracking;
		n++;
	}
	if (n)
		w -= st->tracking;
	float cs = 1.0f, sn = 0.0f;
	if (st->rotation_deg != 0.0f) {
		const float a = st->rotation_deg * (3.14159265f / 180.0f);
		cs = cosf(a);
		sn = sinf(a);
	}
	const bool snap = st->rotation_deg == 0.0f;
	float x0 = x;
	if (st->align == CC_ALIGN_CENTER)
		x0 = x - w * 0.5f;
	else if (st->align == CC_ALIGN_RIGHT)
		x0 = x - w;
	if (snap)
		x0 = floorf(x0 + 0.5f);
	const float base = y + (float)f->cap;
	if (st->halo.a > 0.0f) {
		if (f->halo_first >= 0)
			draw_set(f, SET_HALO, line, len, x0, base, cs, sn, st->tracking, NULL, st->halo, x, y, snap);
		else
			for (int i = 0; i < 4; i++)
				draw_set(f, SET_FILL, line, len, x0 + (float)(i & 1) * 2.0f - 1.0f, base + (float)(i >> 1) * 2.0f - 1.0f,
					cs, sn, st->tracking, NULL, cc_color_alpha(st->halo, 0.35f), x, y, snap);
	}
	if (st->shadow.a > 0.0f) {
		// The shadow offset is in screen space even when the text is rotated.
		const float sdx = st->shadow_dx * cs + st->shadow_dy * sn, sdy = -st->shadow_dx * sn + st->shadow_dy * cs;
		draw_set(f, SET_FILL, line, len, x0 + sdx, base + sdy, cs, sn, st->tracking, NULL, st->shadow, x, y, snap);
	}
	if (st->stroke.a > 0.0f && f->stroke_first >= 0)
		draw_set(f, SET_STROKE, line, len, x0, base, cs, sn, st->tracking, NULL, st->stroke, x, y, snap);
	draw_set(f, SET_FILL, line, len, x0, base, cs, sn, st->tracking, st->ramp, st->color, x, y, snap);
	return w;
}

static float text_direct(const cc_text_style_t *style, float x, float y, const char *utf8)
{
	const float lh = cc_text_line(style->font);
	float first = -1.0f;
	const char *line = utf8;
	for (;;) {
		const char *nl = strchr(line, '\n');
		const uint32_t len = nl ? (uint32_t)(nl - line) : (uint32_t)strlen(line);
		const float w = draw_line(style, line, len, x, y);
		if (first < 0.0f)
			first = w;
		if (!nl)
			break;
		line = nl + 1;
		y += lh;
	}
	return first;
}

// --- Glyph run cache ----------------------------------------------------------------------------------
//
// A string's quads depend only on its text, its style and its position (in layer pixels: blade slides,
// the Quick Menu zoom and the vault swing move text through the layer transform, so a string keeps its
// key while it animates). Each run is laid out once where it is drawn, recorded (cc_r_record_begin)
// and replayed on later frames - no UTF-8 decoding, glyph lookups, snapping or per-quad emission, and
// replays outside the clip are culled. (Recording at a fractional origin and replaying by whole pixels
// would cover more strings, but the pen's float sums then round differently and glyphs move by a pixel.)
// Runs live in one arena; when it fills (strings that change, like timers, add new runs), the cache
// starts over and re-records what the next frame draws. Gradient-ramped text (the chrome logo) and
// strings drawn inside another recording take the direct path.
enum {
	RUN_SLOTS = 2048, // power of 2
	RUN_PROBE = 8,
	RUN_TEXT = 96,    // longer strings are drawn directly
	RUN_VERTICES = 98304,
	RUN_INDICES = 147456,
};

typedef struct {
	int32_t font;
	uint32_t align;
	float color[4], shadow[4], halo[4], stroke[4];
	float tracking, rotation, sdx, sdy, x, y;
} run_key_t; // 4-byte fields only: no padding, so memcmp compares it exactly

typedef struct {
	uint32_t gen, hash;
	uint32_t stamp; // g_run_clock at its last use: a full probe window evicts its stalest run
	run_key_t key;
	char text[RUN_TEXT];
	cc_r_recording_t rec;
	uint32_t glyphs;
	float width;
} run_t;

static run_t g_runs[RUN_SLOTS];
static cc_vertex_t g_run_v[RUN_VERTICES];
static uint16_t g_run_i[RUN_INDICES];
static uint32_t g_run_vused, g_run_iused;
static uint32_t g_run_gen = 1, g_run_clock;
static uint32_t g_run_hits, g_run_records, g_run_resets;

void cc_text_cache_stats(uint32_t *hits, uint32_t *records, uint32_t *resets)
{
	*hits = g_run_hits;
	*records = g_run_records;
	*resets = g_run_resets;
}

void cc_text_cache_reset(void)
{
	g_run_gen++;
	g_run_vused = g_run_iused = 0;
	g_run_resets++;
}

static void color4(float *o, cc_color_t c)
{
	o[0] = c.r;
	o[1] = c.g;
	o[2] = c.b;
	o[3] = c.a;
}

static uint32_t fnv(uint32_t h, const void *p, size_t n)
{
	const uint8_t *b = p;
	for (size_t i = 0; i < n; i++)
		h = (h ^ b[i]) * 16777619u;
	return h;
}

float cc_text(const cc_text_style_t *style, float x, float y, const char *utf8)
{
	if (!style || (unsigned)style->font >= CC_FONT_COUNT || !utf8)
		return 0.0f;
	const uint64_t t0 = cc_perf_now();
	g_glyphs = 0;
	const size_t len = strlen(utf8);
	if (style->ramp || cc_r_recording() || len >= RUN_TEXT || !(x == x && y == y)) {
		const float w = text_direct(style, x, y, utf8);
		cc_r_count_glyphs(g_glyphs);
		cc_perf_add(CC_PERF_TEXT, cc_perf_now() - t0);
		return w;
	}
	run_key_t k;
	memset(&k, 0, sizeof k);
	k.font = (int32_t)style->font;
	k.align = (uint32_t)style->align;
	color4(k.color, style->color);
	color4(k.shadow, style->shadow);
	color4(k.halo, style->halo);
	color4(k.stroke, style->stroke);
	k.tracking = style->tracking;
	k.rotation = style->rotation_deg;
	k.sdx = style->shadow_dx;
	k.sdy = style->shadow_dy;
	k.x = x;
	k.y = y;
	const uint32_t h = fnv(fnv(2166136261u, &k, sizeof k), utf8, len);
	run_t *slot = NULL, *stalest = NULL;
	g_run_clock++;
	for (uint32_t p = 0; p < RUN_PROBE; p++) {
		run_t *r = &g_runs[(h + p) & (RUN_SLOTS - 1)];
		if (r->gen != g_run_gen) {
			if (!slot)
				slot = r;
			continue;
		}
		if (!stalest || r->stamp < stalest->stamp)
			stalest = r;
		if (r->hash == h && memcmp(&r->key, &k, sizeof k) == 0 && memcmp(r->text, utf8, len + 1) == 0) {
			r->stamp = g_run_clock;
			g_run_hits++;
			cc_r_count_glyphs(r->glyphs);
			cc_r_replay(&r->rec, 0.0f, 0.0f);
			cc_perf_add(CC_PERF_TEXT, cc_perf_now() - t0);
			return r->width;
		}
	}
	if (!slot)
		slot = stalest; // full window: the least recently drawn run goes (its arena space returns at the next reset)
	// Record where it is drawn. A run needs room for every glyph of every set (stroke, halo,
	// shadow, fill: at most 7 quads a glyph); start the arena over when it can't be sure to fit.
	const uint32_t need_v = (uint32_t)len * 7u * 4u + 4u, need_i = (uint32_t)len * 7u * 6u + 6u;
	if (g_run_vused + need_v > RUN_VERTICES || g_run_iused + need_i > RUN_INDICES) {
		cc_text_cache_reset();
		slot = &g_runs[h & (RUN_SLOTS - 1)];
	}
	cc_r_recording_t *rec = &slot->rec;
	rec->vertices = g_run_v + g_run_vused;
	rec->capacity = need_v;
	rec->indices = g_run_i + g_run_iused;
	rec->index_capacity = need_i;
	cc_r_record_begin(rec);
	const float w = text_direct(style, x, y, utf8);
	cc_r_record_end();
	cc_r_count_glyphs(g_glyphs);
	if (rec->valid) {
		g_run_vused += rec->count;
		g_run_iused += rec->index_count;
		slot->gen = g_run_gen;
		slot->stamp = g_run_clock;
		slot->hash = h;
		slot->key = k;
		memcpy(slot->text, utf8, len + 1);
		slot->glyphs = g_glyphs;
		slot->width = w;
		g_run_records++;
		cc_r_replay(rec, 0.0f, 0.0f);
	} else {
		slot->gen = 0;
		g_glyphs = 0;
		text_direct(style, x, y, utf8);
	}
	cc_perf_add(CC_PERF_TEXT, cc_perf_now() - t0);
	return w;
}

float cc_txt(cc_font_id_t font, float x, float y, cc_color_t color, const char *utf8)
{
	const cc_text_style_t s = cc_text_style(font, color);
	return cc_text(&s, x, y, utf8);
}

float cc_txt_al(cc_font_id_t font, float x, float y, cc_color_t color, cc_align_t align, const char *utf8)
{
	cc_text_style_t s = cc_text_style(font, color);
	s.align = align;
	return cc_text(&s, x, y, utf8);
}

float cc_txt_sh(cc_font_id_t font, float x, float y, cc_color_t color, cc_color_t shadow, const char *utf8)
{
	cc_text_style_t s = cc_text_style(font, color);
	s.shadow = shadow;
	s.shadow_dy = 1.0f;
	return cc_text(&s, x, y, utf8);
}

float cc_txtf(cc_font_id_t font, float x, float y, cc_color_t color, const char *fmt, ...)
{
	static char buf[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	return cc_txt(font, x, y, color, buf);
}
