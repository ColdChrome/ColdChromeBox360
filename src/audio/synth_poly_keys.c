// ColdChromeBox360 - 6-voice polyphonic keyboard synth (dsp_audio). See synth_poly_keys.h.
#include "synth_poly_keys.h"

#include "../sequencer/pattern.h"

// Wave order puts SAW in the middle fifth so the 0.5 default is the classic house chord saw.
static const uint8_t k_wave_order[5] = { CC_WAVE_SINE, CC_WAVE_TRIANGLE, CC_WAVE_SAW, CC_WAVE_SQUARE, CC_WAVE_SUPERSAW };

static void derive(cc_poly_t *s)
{
	const float *p = s->p;
	s->fm = p[0] > 0.55f;
	s->wave[0] = k_wave_order[cc_map_choice(p[1], 5)];
	s->wave[1] = k_wave_order[cc_map_choice(p[2], 5)];
	s->detune_cents = p[3] < 0.5f ? p[3] * 24.0f : 12.0f + (p[3] - 0.5f) * 76.0f;
	s->mix = p[4];
	s->unison = p[5];
	s->cutoff_hz = cc_map_exp(p[6], 80.0f, 18000.0f);
	s->q = cc_map_exp(p[7], 0.5f, 10.0f);
	s->slope24 = p[8] >= 0.5f;
	s->fenv_oct = (p[9] - 0.5f) * 10.0f;
	s->fdecay = cc_map_exp(p[10], 0.01f, 4.0f);
	s->attack = cc_map_exp(p[11], 0.001f, 4.0f);
	s->decay = cc_map_exp(p[12], 0.01f, 4.0f);
	s->sustain = p[13];
	s->release = cc_map_exp(p[14], 0.005f, 6.0f);
	s->chorus = p[15] * 0.5f;
	for (uint32_t i = 0; i < CC_POLY_VOICES; i++) {
		cc_poly_voice_t *v = &s->v[i];
		// Envelope times follow knob moves on sounding notes too (stage state is kept).
		cc_adsr_set(&v->amp, s->attack, s->decay, s->sustain, s->release);
		cc_adsr_set(&v->fenv, s->attack, s->fdecay, s->sustain, s->release);
	}
}

void cc_poly_init(cc_poly_t *s)
{
	memset(s, 0, sizeof *s);
	for (uint32_t i = 0; i < CC_DSP_PARAMS; i++)
		s->p[i] = 0.5f;
	derive(s);
	s->trem_l = s->trem_r = 1.0f;
}

void cc_poly_set_param(cc_poly_t *s, uint32_t index, float value)
{
	if (index >= CC_DSP_PARAMS)
		return;
	const float v = cc_param_sane(value, 0.5f);
	if (s->p[index] == v)
		return;
	s->p[index] = v;
	derive(s);
}

static cc_poly_voice_t *pick_voice(cc_poly_t *s, uint8_t note)
{
	cc_poly_voice_t *free_v = NULL, *oldest_rel = NULL, *oldest = NULL;
	for (uint32_t i = 0; i < CC_POLY_VOICES; i++) {
		cc_poly_voice_t *v = &s->v[i];
		if (v->active && v->note == note)
			return v; // retrigger the same key rather than doubling it
		if (!v->active) {
			if (!free_v)
				free_v = v;
			continue;
		}
		if (!v->gated && (!oldest_rel || v->age < oldest_rel->age))
			oldest_rel = v;
		if (!oldest || v->age < oldest->age)
			oldest = v;
	}
	return free_v ? free_v : (oldest_rel ? oldest_rel : oldest);
}

static void setup_pitch(cc_poly_t *s, cc_poly_voice_t *v)
{
	const float base = cc_note_hz((float)v->note);
	const float uni_cents = s->unison * 15.0f;
	const float spread_cents = 8.0f + s->detune_cents * 0.8f;
	for (uint32_t u = 0; u < CC_POLY_UNISON; u++) {
		const float ucents = s->unison > 0.02f ? (u == 0 ? -uni_cents : uni_cents) : 0.0f;
		for (uint32_t o = 0; o < 2; o++) {
			const float ocents = ucents + (o == 1 ? s->detune_cents : 0.0f);
			for (uint32_t k = 0; k < CC_POLY_SUPER; k++) {
				const float kc = (float)((int)k - 1) * spread_cents;
				v->dt[u][o][k] = cc_clampf(base * cc_exp2f((ocents + kc) * (1.0f / 1200.0f)) * CC_DSP_INV_RATE, 0.0f, 0.45f);
			}
		}
	}
	// FM EP: carrier at pitch, modulator 1:1 (fine-tuned by DETUNE for chorus-y beating), tine 14:1.
	v->cdt = cc_clampf(base * CC_DSP_INV_RATE, 0.0f, 0.45f);
	v->mdt = cc_clampf(base * (1.0f + (s->p[3] - 0.5f) * 0.02f) * CC_DSP_INV_RATE, 0.0f, 0.45f);
	v->tdt = cc_clampf(base * 14.0f * CC_DSP_INV_RATE, 0.0f, 0.45f);
}

void cc_poly_note_on(cc_poly_t *s, uint8_t note, uint8_t velocity, uint8_t flags, uint32_t gate_samples)
{
	if (velocity == 0) {
		cc_poly_note_off(s, note);
		return;
	}
	note &= 0x7F;
	if (flags & CC_STEP_TIE) {
		for (uint32_t i = 0; i < CC_POLY_VOICES; i++) {
			cc_poly_voice_t *v = &s->v[i];
			if (v->active && v->gated && v->note == note) {
				v->gate = gate_samples;
				return;
			}
		}
	}
	cc_poly_voice_t *v = pick_voice(s, note);
	const bool was_active = v->active;
	v->active = true;
	v->gated = true;
	v->note = note;
	v->vel = cc_vel_gain(velocity) * ((flags & CC_STEP_ACCENT) ? 1.3f : 1.0f);
	v->age = ++s->clock;
	v->gate = gate_samples;
	setup_pitch(s, v);
	if (!was_active) {
		// Free-running oscillators start at spread phases so unison/super-saw doesn't phase up.
		for (uint32_t u = 0; u < CC_POLY_UNISON; u++)
			for (uint32_t o = 0; o < 2; o++)
				for (uint32_t k = 0; k < CC_POLY_SUPER; k++) {
					v->osc[u][o][k].phase = (float)((u * 7 + o * 3 + k * 5 + s->clock) % 16) * (1.0f / 16.0f);
					v->osc[u][o][k].tri = 0.0f;
				}
		memset(v->filt, 0, sizeof v->filt);
		v->cph = v->mph = v->tph = 0.0f;
	}
	cc_adsr_set(&v->amp, s->attack, s->decay, s->sustain, s->release);
	cc_adsr_set(&v->fenv, s->attack, s->fdecay, s->sustain, s->release);
	// Retrigger from the current level (no click on a stolen voice) - but a stolen voice is faded
	// by the attack from where it was, which is what analog polys do.
	cc_adsr_gate_on(&v->amp, !was_active);
	cc_adsr_gate_on(&v->fenv, true);
	// FM EP: harder hits bark more (index grows with velocity), and the index decays.
	const float hard = s->p[1] * 3.0f;
	v->idx = hard * (0.4f + 0.6f * v->vel);
	v->idx_mul = cc_decay_mul(0.6f + 0.6f * (1.0f - v->vel));
	v->tine = s->p[4] * v->vel;
	v->tine_mul = cc_decay_mul(0.08f);
}

void cc_poly_note_off(cc_poly_t *s, uint8_t note)
{
	for (uint32_t i = 0; i < CC_POLY_VOICES; i++) {
		cc_poly_voice_t *v = &s->v[i];
		if (v->active && v->gated && v->note == (note & 0x7F)) {
			v->gated = false;
			v->gate = 0;
			cc_adsr_gate_off(&v->amp);
			cc_adsr_gate_off(&v->fenv);
		}
	}
}

void cc_poly_all_off(cc_poly_t *s)
{
	for (uint32_t i = 0; i < CC_POLY_VOICES; i++)
		if (s->v[i].active)
			cc_poly_note_off(s, s->v[i].note);
}

void cc_poly_panic(cc_poly_t *s)
{
	for (uint32_t i = 0; i < CC_POLY_VOICES; i++) {
		s->v[i].active = false;
		s->v[i].gated = false;
		s->v[i].amp.stage = CC_ENV_IDLE;
		s->v[i].amp.value = 0.0f;
	}
	memset(s->chorus_buf, 0, sizeof s->chorus_buf);
}

uint32_t cc_poly_active_voices(const cc_poly_t *s)
{
	uint32_t n = 0;
	for (uint32_t i = 0; i < CC_POLY_VOICES; i++)
		n += s->v[i].active;
	return n;
}

static void control_tick(cc_poly_t *s)
{
	// Finished voices free themselves on the control grid (chunking-independent).
	for (uint32_t i = 0; i < CC_POLY_VOICES; i++)
		if (s->v[i].active && s->v[i].amp.stage == CC_ENV_IDLE)
			s->v[i].active = false;
	// Per-voice filter coefficients: computed once, copied to every filter of the voice.
	for (uint32_t i = 0; i < CC_POLY_VOICES; i++) {
		cc_poly_voice_t *v = &s->v[i];
		if (!v->active)
			continue;
		const float key = ((float)v->note - 60.0f) * (0.5f / 12.0f); // 50 % key tracking, octaves
		const float hz = s->cutoff_hz * cc_exp2f(key + s->fenv_oct * v->fenv.value);
		cc_svf_t c;
		cc_svf_set(&c, cc_clampf(hz, 20.0f, 20000.0f), s->q);
		for (uint32_t u = 0; u < CC_POLY_UNISON; u++)
			for (uint32_t k = 0; k < 2; k++) {
				cc_svf_t *f = &v->filt[u][k];
				f->a1 = c.a1;
				f->a2 = c.a2;
				f->a3 = c.a3;
				f->k = c.k;
			}
	}
	// Chorus: two taps around 7 ms swept +/-3 ms in quadrature; FM EP tremolo auto-pan.
	const float step = (float)CC_DSP_CONTROL * CC_DSP_INV_RATE;
	s->chorus_phase += 0.6f * step;
	if (s->chorus_phase >= 1.0f)
		s->chorus_phase -= 1.0f;
	s->chorus_d0 = (0.007f + 0.003f * cc_sin_turn(s->chorus_phase)) * (float)CC_DSP_RATE;
	s->chorus_d1 = (0.007f + 0.003f * cc_cos_turn(s->chorus_phase)) * (float)CC_DSP_RATE;
	s->chorus_i0 = (uint32_t)s->chorus_d0;
	s->chorus_f0 = s->chorus_d0 - (float)s->chorus_i0;
	s->chorus_i1 = (uint32_t)s->chorus_d1;
	s->chorus_f1 = s->chorus_d1 - (float)s->chorus_i1;
	s->trem_phase += 4.5f * step;
	if (s->trem_phase >= 1.0f)
		s->trem_phase -= 1.0f;
	const float depth = s->fm ? s->p[2] : 0.0f;
	const float t = cc_sin_turn(s->trem_phase) * depth * 0.5f;
	s->trem_l = 1.0f - depth * 0.5f + t;
	s->trem_r = 1.0f - depth * 0.5f - t;
}

// Adds `gain` x one oscillator into x[0..n). The wave switch sits outside the sample loop so each
// loop is branch-light straight-line code (the Xenon's in-order pipeline punishes per-sample
// switches far more than x86 does).
static void osc_block(cc_osc_t *o, cc_wave_t w, float dt, float gain, float *x, uint32_t n)
{
	float ph = o->phase;
	switch (w) {
	case CC_WAVE_SQUARE:
		for (uint32_t i = 0; i < n; i++) {
			x[i] += gain * cc_blep_square(ph, dt);
			ph += dt;
			if (ph >= 1.0f)
				ph -= 1.0f;
		}
		break;
	case CC_WAVE_TRIANGLE: {
		float tri = o->tri;
		const float k = 4.0f * dt;
		for (uint32_t i = 0; i < n; i++) {
			tri = tri * 0.9995f + k * cc_blep_square(ph, dt);
			x[i] += gain * tri;
			ph += dt;
			if (ph >= 1.0f)
				ph -= 1.0f;
		}
		o->tri = tri;
		break;
	}
	case CC_WAVE_SINE:
		for (uint32_t i = 0; i < n; i++) {
			x[i] += gain * cc_sin_turn(ph);
			ph += dt;
			if (ph >= 1.0f)
				ph -= 1.0f;
		}
		break;
	default:
		for (uint32_t i = 0; i < n; i++) {
			x[i] += gain * cc_blep_saw(ph, dt);
			ph += dt;
			if (ph >= 1.0f)
				ph -= 1.0f;
		}
		break;
	}
	o->phase = ph;
}

static void render_voice_va(cc_poly_t *s, cc_poly_voice_t *v, float *l, float *r, uint32_t n)
{
	const uint32_t sides = s->unison > 0.02f ? 2 : 1;
	const float width = s->unison;
	float gl[2], gr[2];
	if (sides == 1) {
		gl[0] = gr[0] = 0.7071f;
	} else {
		cc_pan_gains(-width, &gl[0], &gr[0]);
		cc_pan_gains(width, &gl[1], &gr[1]);
	}
	const float mix[2] = { 1.0f - s->mix, s->mix };
	const float gain = v->vel * (sides == 2 ? 0.22f : 0.3f);
	float env[CC_DSP_CONTROL];
	for (uint32_t i = 0; i < n; i++) {
		if (cc_gate_tick(&v->gate)) {
			v->gated = false;
			cc_adsr_gate_off(&v->amp);
			cc_adsr_gate_off(&v->fenv);
		}
		env[i] = cc_adsr_tick(&v->amp) * gain;
		cc_adsr_tick(&v->fenv);
	}
	for (uint32_t u = 0; u < sides; u++) {
		float x[CC_DSP_CONTROL];
		memset(x, 0, n * sizeof *x);
		for (uint32_t k = 0; k < 2; k++) {
			if (mix[k] <= 0.0f)
				continue; // a fully-mixed-out oscillator costs nothing (its phase is free-running anyway)
			const cc_wave_t w = (cc_wave_t)s->wave[k];
			if (w == CC_WAVE_SUPERSAW) {
				for (uint32_t j = 0; j < CC_POLY_SUPER; j++)
					osc_block(&v->osc[u][k][j], CC_WAVE_SAW, v->dt[u][k][j], mix[k] * 0.5774f, x, n);
			} else {
				osc_block(&v->osc[u][k][1], w, v->dt[u][k][1], mix[k], x, n);
			}
		}
		cc_svf_t *f0 = &v->filt[u][0];
		if (s->slope24) {
			cc_svf_t *f1 = &v->filt[u][1];
			for (uint32_t i = 0; i < n; i++)
				x[i] = cc_svf_lp(f1, cc_svf_lp(f0, x[i]));
		} else {
			for (uint32_t i = 0; i < n; i++)
				x[i] = cc_svf_lp(f0, x[i]);
		}
		const float a = gl[u], b = gr[u];
		for (uint32_t i = 0; i < n; i++) {
			const float y = x[i] * env[i];
			l[i] += y * a;
			r[i] += y * b;
		}
	}
}

static void render_voice_ep(cc_poly_t *s, cc_poly_voice_t *v, float *l, float *r, uint32_t n)
{
	const float gain = v->vel * 0.35f;
	const float tl = s->trem_l * 0.7071f, tr = s->trem_r * 0.7071f;
	const float im = v->idx_mul, tm = v->tine_mul;
	float idx = v->idx, tine = v->tine;
	float cph = v->cph, mph = v->mph, tph = v->tph;
	for (uint32_t i = 0; i < n; i++) {
		if (cc_gate_tick(&v->gate)) {
			v->gated = false;
			cc_adsr_gate_off(&v->amp);
			cc_adsr_gate_off(&v->fenv);
		}
		const float a = cc_adsr_tick(&v->amp) * gain;
		cc_adsr_tick(&v->fenv);
		const float mod = cc_sin_turn(mph) * idx * (1.0f / (2.0f * CC_DSP_PI));
		float x = cc_sin_turn(cph + mod) + cc_sin_turn(tph) * tine;
		x = cc_svf_lp(&v->filt[0][0], x) * a;
		l[i] += x * tl;
		r[i] += x * tr;
		cph += v->cdt;
		if (cph >= 1.0f)
			cph -= 1.0f;
		mph += v->mdt;
		if (mph >= 1.0f)
			mph -= 1.0f;
		tph += v->tdt;
		if (tph >= 1.0f)
			tph -= 1.0f;
		idx = idx * im + 0.15f * (1.0f - im); // decays to a gentle sustained index
		tine *= tm;
	}
	v->idx = idx;
	v->tine = cc_flush(tine);
	v->cph = cph;
	v->mph = mph;
	v->tph = tph;
}

// Linear-interpolated tap `di + df` samples behind pos (di/df split once per control tick).
static inline float chorus_read(const float *buf, uint32_t pos, uint32_t di, float df)
{
	const uint32_t i0 = (pos - di) & (CC_POLY_CHORUS_LEN - 1);
	const uint32_t i1 = (i0 - 1) & (CC_POLY_CHORUS_LEN - 1);
	return buf[i0] + (buf[i1] - buf[i0]) * df;
}

void cc_poly_render(cc_poly_t *s, float *l, float *r, uint32_t n)
{
	float bl[CC_DSP_CONTROL], br[CC_DSP_CONTROL];
	uint32_t i = 0;
	while (i < n) {
		if (s->ctl == 0) {
			control_tick(s);
			s->ctl = CC_DSP_CONTROL;
		}
		uint32_t m = n - i;
		if (m > s->ctl)
			m = s->ctl;
		memset(bl, 0, sizeof bl);
		memset(br, 0, sizeof br);
		for (uint32_t k = 0; k < CC_POLY_VOICES; k++) {
			cc_poly_voice_t *v = &s->v[k];
			if (!v->active)
				continue;
			if (s->fm)
				render_voice_ep(s, v, bl, br, m);
			else
				render_voice_va(s, v, bl, br, m);
		}
		// Chorus (always written so turning it up never replays stale audio).
		const float wet = s->chorus, dry = 1.0f - 0.5f * s->chorus;
		for (uint32_t k = 0; k < m; k++) {
			const uint32_t pos = s->chorus_pos;
			s->chorus_buf[0][pos] = cc_flush(bl[k]);
			s->chorus_buf[1][pos] = cc_flush(br[k]);
			float ol = bl[k], orr = br[k];
			if (wet > 0.0f) {
				// Cross-fed taps widen the image: left hears the right line and vice versa.
				ol = ol * dry + chorus_read(s->chorus_buf[1], pos, s->chorus_i0, s->chorus_f0) * wet;
				orr = orr * dry + chorus_read(s->chorus_buf[0], pos, s->chorus_i1, s->chorus_f1) * wet;
			}
			l[i + k] += ol;
			r[i + k] += orr;
			s->chorus_pos = (pos + 1) & (CC_POLY_CHORUS_LEN - 1);
		}
		i += m;
		s->ctl -= m;
	}
	for (uint32_t k = 0; k < CC_POLY_VOICES; k++)
		for (uint32_t u = 0; u < CC_POLY_UNISON; u++) {
			cc_svf_flush(&s->v[k].filt[u][0]);
			cc_svf_flush(&s->v[k].filt[u][1]);
			for (uint32_t o = 0; o < 2; o++)
				for (uint32_t j = 0; j < CC_POLY_SUPER; j++)
					s->v[k].osc[u][o][j].tri = cc_flush(s->v[k].osc[u][o][j].tri);
		}
}
