// ColdChromeBox360 - monophonic bass synth with a 24 dB/oct ZDF ladder (dsp_audio).
// See synth_mono_bass.h.
#include "synth_mono_bass.h"

#include "../sequencer/pattern.h"

void cc_bass_init(cc_bass_t *b)
{
	memset(b, 0, sizeof *b);
	for (uint32_t i = 0; i < CC_DSP_PARAMS; i++)
		b->p[i] = 0.5f;
	b->pitch = b->target = 36.0f;
	b->glide_coef = 1.0f;
	cc_svf_set(&b->dc, 18.0f, 0.707f);
}

void cc_bass_set_param(cc_bass_t *b, uint32_t index, float value)
{
	if (index < CC_DSP_PARAMS)
		b->p[index] = cc_param_sane(value, 0.5f);
}

float cc_bass_pitch(const cc_bass_t *b)
{
	return b->pitch;
}

static void set_amp_env(cc_bass_t *b)
{
	const float p = b->p[11];
	const bool hold = p >= 0.99f;
	cc_adsr_set(&b->amp, 0.002f, cc_map_exp(p, 0.05f, 8.0f), hold ? 1.0f : 0.0f, 0.012f);
}

void cc_bass_note_on(cc_bass_t *b, uint8_t note, uint8_t velocity, uint8_t flags, uint32_t gate_samples)
{
	if (velocity == 0) {
		cc_bass_note_off(b, note);
		return;
	}
	note &= 0x7F;
	if ((flags & CC_STEP_TIE) && b->active && b->gated && b->note == note) {
		b->gate = gate_samples;
		return;
	}
	const bool slide = (flags & CC_STEP_SLIDE) != 0 && b->active;
	const bool legato = slide && b->gated;
	b->note = note;
	b->target = (float)note;
	if (slide) {
		// One time constant per control tick: reaches ~99 % of the interval in 4.6 x GLIDE.
		const float t = cc_map_exp(b->p[10], 0.005f, 0.5f);
		b->glide_coef = cc_smooth_coef(t / (float)CC_DSP_CONTROL);
	} else {
		b->pitch = b->target;
		b->glide_coef = 1.0f;
	}
	b->gate = gate_samples;
	b->gated = true;
	b->accent = (flags & CC_STEP_ACCENT) != 0;
	b->vel = cc_vel_gain(velocity);
	b->ctl = 0;
	if (!legato) {
		set_amp_env(b);
		cc_adsr_gate_on(&b->amp, !b->active);
		b->fenv = 1.0f;
		const float dec = b->accent ? 0.06f + 0.1f * (1.0f - b->p[9]) : cc_map_exp(b->p[8], 0.03f, 2.0f);
		b->fenv_mul = cc_exp2f(-9.96578428f * (float)CC_DSP_CONTROL / (dec * (float)CC_DSP_RATE)); // per tick
		if (b->accent)
			b->accent_env += (1.0f - b->accent_env) * 0.6f * b->p[9]; // consecutive accents build up
		if (!b->active) {
			b->osc.phase = 0.0f;
			b->sub_ph = b->fm_cph = b->fm_mph = 0.0f;
		}
	}
	b->active = true;
}

void cc_bass_note_off(cc_bass_t *b, uint8_t note)
{
	if (b->active && b->gated && b->note == (note & 0x7F)) {
		b->gated = false;
		b->gate = 0;
		cc_adsr_gate_off(&b->amp);
	}
}

void cc_bass_panic(cc_bass_t *b)
{
	b->active = false;
	b->gated = false;
	b->amp.stage = CC_ENV_IDLE;
	b->amp.value = 0.0f;
	memset(b->s, 0, sizeof b->s);
	b->accent_env = 0.0f;
}

static const float k_growl_ratio[3] = { 0.5f, 1.0f, 2.0f };

static void control_tick(cc_bass_t *b)
{
	const float *p = b->p;
	b->pitch += (b->target - b->pitch) * b->glide_coef;
	const float tune = (float)(int)cc_map_lin(p[12], -12.0f, 12.49f) + (p[13] - 0.5f);
	const float hz = cc_note_hz(b->pitch + tune);
	b->dt = cc_clampf(hz * CC_DSP_INV_RATE, 0.0f, 0.45f);
	b->sub_dt = b->dt * (p[2] > 0.5f ? 0.25f : 0.5f);
	b->fm_cdt = b->dt;
	b->fm_mdt = cc_clampf(b->dt * k_growl_ratio[cc_map_choice(p[15], 3)], 0.0f, 0.45f);

	// Cutoff: base * key tracking * envelope (+ accent sweep), in octaves.
	const float env_oct = cc_map_lin(p[7], 0.0f, 6.0f) * (0.6f + 0.4f * b->vel) * b->fenv;
	const float acc_oct = b->accent ? 2.5f * p[9] * (b->fenv + b->accent_env) : 0.0f;
	const float key_oct = (b->pitch - 36.0f) * (1.0f / 12.0f) * p[14];
	const float hz_c = cc_clampf(cc_map_exp(p[5], 30.0f, 12000.0f) * cc_exp2f(env_oct + acc_oct + key_oct), 20.0f, 20000.0f);
	const float g = cc_tan_warp(hz_c);
	b->G = g / (1.0f + g);
	b->k = p[6] * 4.2f;
	const float G2 = b->G * b->G;
	b->inv = 1.0f / (1.0f + b->k * G2 * G2);
	// Envelopes at control rate.
	b->fenv = cc_flush(b->fenv * b->fenv_mul);
	b->accent_env = cc_flush(b->accent_env * 0.9985f); // ~0.2 s at 3 kHz tick rate: the accent capacitor bleeds off
}

static void render_chunk(cc_bass_t *b, float *l, float *r, uint32_t n)
{
	const float *p = b->p;
	const float wave = p[0];
	const float sub = p[1];
	const float growl = p[3] * 0.8f;
	const float index = p[3] * p[3] * 6.0f * (1.0f / (2.0f * CC_DSP_PI));
	const float drive = 1.0f + 6.0f * p[4] * p[4];
	const float G = b->G, k = b->k, inv = b->inv, beta = 1.0f - G;
	const float G2 = G * G, G3 = G2 * G;
	const float comp = 1.0f + 0.5f * k; // passband loss of the ladder at high resonance
	const float gain = b->vel * (b->accent ? 1.0f + 0.6f * p[9] : 1.0f) * 0.55f;
	float s1 = b->s[0], s2 = b->s[1], s3 = b->s[2], s4 = b->s[3];
	for (uint32_t i = 0; i < n; i++) {
		if (cc_gate_tick(&b->gate)) {
			b->gated = false;
			cc_adsr_gate_off(&b->amp);
		}
		const float a = cc_adsr_tick(&b->amp);
		const float dt = b->dt;
		const float saw = cc_blep_saw(b->osc.phase, dt);
		const float sq = cc_blep_square(b->osc.phase, dt);
		b->osc.phase += dt;
		if (b->osc.phase >= 1.0f)
			b->osc.phase -= 1.0f;
		float x = saw + (sq - saw) * wave;
		x += cc_sin_turn(b->sub_ph) * sub;
		b->sub_ph += b->sub_dt;
		if (b->sub_ph >= 1.0f)
			b->sub_ph -= 1.0f;
		if (growl > 0.0f) {
			x += cc_sin_turn(b->fm_cph + cc_sin_turn(b->fm_mph) * index) * growl;
			b->fm_cph += b->fm_cdt;
			if (b->fm_cph >= 1.0f)
				b->fm_cph -= 1.0f;
			b->fm_mph += b->fm_mdt;
			if (b->fm_mph >= 1.0f)
				b->fm_mph -= 1.0f;
		}
		x *= 0.45f * drive;

		// ZDF ladder: solve the feedback, saturate, run four TPT one-poles.
		const float S = beta * (G3 * s1 + G2 * s2 + G * s3 + s4);
		float u = cc_softclip((x - k * S) * inv);
		float v = (u - s1) * G;
		float y = v + s1;
		s1 = y + v;
		v = (y - s2) * G;
		y = v + s2;
		s2 = y + v;
		v = (y - s3) * G;
		y = v + s3;
		s3 = y + v;
		v = (y - s4) * G;
		y = v + s4;
		s4 = y + v;
		const float out = cc_svf_hp(&b->dc, y * comp) * a * gain;
		l[i] += out;
		r[i] += out;
	}
	b->s[0] = cc_flush(s1);
	b->s[1] = cc_flush(s2);
	b->s[2] = cc_flush(s3);
	b->s[3] = cc_flush(s4);
}

void cc_bass_render(cc_bass_t *b, float *l, float *r, uint32_t n)
{
	if (!b->active)
		return;
	uint32_t i = 0;
	while (i < n) {
		if (b->ctl == 0) {
			if (b->amp.stage == CC_ENV_IDLE) { // on the control grid: chunking-independent
				b->active = false;
				memset(b->s, 0, sizeof b->s);
				break;
			}
			control_tick(b);
			b->ctl = CC_DSP_CONTROL;
		}
		uint32_t m = n - i;
		if (m > b->ctl)
			m = b->ctl;
		render_chunk(b, l + i, r + i, m);
		i += m;
		b->ctl -= m;
	}
	cc_svf_flush(&b->dc);
}
