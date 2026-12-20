#include "font.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../core/cc_platform.h"

enum {
	SET_FILL = 0,
	SET_STROKE,
	SET_HALO,
};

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

static const cc_glyph_t *find(const cc_font_face_t *f, int set, uint32_t cp)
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
				cc_r_count_glyph();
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
	const float a = st->rotation_deg * (3.14159265f / 180.0f);
	const float cs = cosf(a), sn = sinf(a);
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

float cc_text(const cc_text_style_t *style, float x, float y, const char *utf8)
{
	if (!style || (unsigned)style->font >= CC_FONT_COUNT || !utf8)
		return 0.0f;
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
