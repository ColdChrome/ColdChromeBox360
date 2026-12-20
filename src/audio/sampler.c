// ColdChromeBox360 - sampler voices (dsp_audio). See sampler.h.
#include "sampler.h"

#include "dsp_common.h"

bool cc_sampler_init(void)
{
	return true;
}

void cc_sample_voice_init(cc_sample_voice_t *v)
{
	memset(v, 0, sizeof *v);
}

void cc_sample_voice_play(cc_sample_voice_t *v, const cc_sample_t *s, float pitch_semitones, uint32_t start,
	uint32_t end, bool loop, float gain, float decay_seconds)
{
	if (!s || !s->data || s->frames < 2 || (s->channels != 1 && s->channels != 2)) {
		v->active = false;
		return;
	}
	if (end == 0 || end > s->frames)
		end = s->frames;
	if (start >= end - 1)
		start = end > 2 ? end - 2 : 0;
	v->sample = s;
	v->start = start;
	v->end = end;
	v->idx = start;
	v->frac = 0.0f;
	const float rate = s->rate ? (float)s->rate : (float)CC_DSP_RATE;
	const float step = rate * CC_DSP_INV_RATE * cc_exp2f(cc_clampf(pitch_semitones, -48.0f, 48.0f) * (1.0f / 12.0f));
	v->step_i = (uint32_t)step;
	v->step_f = step - (float)v->step_i;
	v->loop = loop && end - start > 16;
	v->gain = gain;
	v->amp = 1.0f;
	v->decay_mul = decay_seconds > 0.0f ? cc_decay_mul(decay_seconds) : 1.0f;
	v->release_mul = cc_decay_mul(0.03f);
	v->releasing = false;
	v->active = true;
}

void cc_sample_voice_release(cc_sample_voice_t *v)
{
	v->releasing = true;
}

void cc_sample_voice_stop(cc_sample_voice_t *v)
{
	v->active = false;
}

void cc_sample_voice_render(cc_sample_voice_t *v, float *l, float *r, uint32_t n)
{
	if (!v->active)
		return;
	const cc_sample_t *s = v->sample;
	const int16_t *d = s->data;
	const uint32_t last = v->end - 1; // interpolation reads frame idx + 1
	const uint32_t span = v->end - v->start;
	const float k = 1.0f / 32768.0f;
	uint32_t idx = v->idx;
	float frac = v->frac;
	float amp = v->amp;
	const float mul = v->releasing ? v->release_mul : v->decay_mul;
	// The int16 -> float loads are conversions too, but unavoidable: the sample is 16-bit.
	for (uint32_t i = 0; i < n; i++) {
		if (idx >= last) {
			if (!v->loop) {
				v->active = false;
				break;
			}
			idx -= span - 1;
			if (idx < v->start)
				idx = v->start;
		}
		const float g = amp * v->gain * k;
		if (s->channels == 2) {
			const int16_t *p = d + 2 * idx;
			const float a0 = (float)p[0], a1 = (float)p[1];
			l[i] += (a0 + ((float)p[2] - a0) * frac) * g;
			r[i] += (a1 + ((float)p[3] - a1) * frac) * g;
		} else {
			const float a0 = (float)d[idx];
			const float sm = a0 + ((float)d[idx + 1] - a0) * frac;
			l[i] += sm * g;
			r[i] += sm * g;
		}
		idx += v->step_i;
		frac += v->step_f;
		if (frac >= 1.0f) {
			frac -= 1.0f;
			idx++;
		}
		amp *= mul;
		if (amp < 1.0e-5f) { // per sample: the cut-off never depends on render chunking
			v->active = false;
			break;
		}
	}
	v->idx = idx;
	v->frac = frac;
	v->amp = amp;
}
