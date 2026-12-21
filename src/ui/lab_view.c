// ColdChromeBox360 - the Chop Lab's real waveform for the Crate Digger slicer and the Song Player's
// TIME STRETCH & CHOP LAB (ui_blades).
//
// cc_lab_waveform walks the whole source region, so the envelope is cached and only recomputed when
// the source, the region or the column count changes (never while the worker owns the lab). Static
// storage only: nothing here touches the heap.
#include <string.h>

#include "../storage/crate_digger.h"
#include "ui_internal.h"

typedef struct {
	const int16_t *src;
	uint32_t frames, start, end, columns;
	bool whole, valid;
	ui_wave_t wave;
} wave_cache_t;

static wave_cache_t g_cache[2]; // [0] whole source, [1] region

const ui_wave_t *ui_lab_wave(bool whole, uint32_t columns)
{
	if (columns > UI_WAVE_MAX)
		columns = UI_WAVE_MAX;
	wave_cache_t *c = &g_cache[whole ? 0 : 1];
	if (!cc_crate_lab_ready())
		return NULL;
	if (cc_crate_busy())
		return c->valid ? &c->wave : NULL; // the worker may be replacing the source: keep the last
	const cc_chop_lab_t *lab = cc_crate_lab();
	if (!lab->src || !lab->src_frames)
		return NULL;
	if (c->valid && c->src == lab->src && c->frames == lab->src_frames && c->columns == columns &&
		(whole || (c->start == lab->start && c->end == lab->end)))
		return &c->wave;
	c->src = lab->src;
	c->frames = lab->src_frames;
	c->start = lab->start;
	c->end = lab->end;
	c->columns = columns;
	c->whole = whole;
	c->wave.n = cc_lab_waveform(lab, whole, c->wave.mins, c->wave.maxs, columns);
	c->wave.first = whole ? 0 : lab->start;
	c->wave.last = whole ? lab->src_frames : lab->end;
	c->valid = c->wave.n > 0;
	return c->valid ? &c->wave : NULL;
}

void ui_wave_draw(const ui_wave_t *w, float x, float y, float width, float h, cc_color_t color, float amp)
{
	if (!w || !w->n)
		return;
	const float col = width / (float)w->n;
	const float bar = col > 2.0f ? col - 1.0f : col;
	const float mid = y + h * 0.5f;
	for (uint32_t i = 0; i < w->n; i++) {
		float lo = w->mins[i] * amp, hi = w->maxs[i] * amp;
		lo = lo < -1.0f ? -1.0f : lo;
		hi = hi > 1.0f ? 1.0f : hi;
		float top = mid - hi * h * 0.5f, bot = mid - lo * h * 0.5f;
		if (bot - top < 1.0f) {
			top = mid - 0.5f;
			bot = mid + 0.5f;
		}
		cc_r_rect(x + (float)i * col, top, bar, bot - top, color);
	}
}

float ui_wave_x(const ui_wave_t *w, float x, float width, uint32_t frame)
{
	if (!w || w->last <= w->first)
		return x;
	float f = (float)((double)((int64_t)frame - (int64_t)w->first) / (double)(w->last - w->first));
	f = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
	return x + width * f;
}
