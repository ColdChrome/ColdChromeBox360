// ColdChromeBox360 - lead synth + 960 PPQN arpeggiator (dsp_audio). See synth_lead_arp.h.
#include "synth_lead_arp.h"

#include "../sequencer/pattern.h"

enum {
	TICKS_8TH = 480,
	TICKS_16TH = 240,
};

static const uint8_t k_wave_order[5] = { CC_WAVE_SINE, CC_WAVE_TRIANGLE, CC_WAVE_SAW, CC_WAVE_SQUARE, CC_WAVE_SUPERSAW };
static const uint8_t k_arp_order[5] = { CC_ARP_UP, CC_ARP_DOWN, CC_ARP_OFF, CC_ARP_UPDOWN, CC_ARP_RANDOM };
static const uint32_t k_arp_rates[3] = { TICKS_8TH, TICKS_16TH, TICKS_16TH / 2 };

void cc_lead_init(cc_lead_t *s)
{
	memset(s, 0, sizeof *s);
	for (uint32_t i = 0; i < CC_DSP_PARAMS; i++)
		s->p[i] = 0.5f;
	s->pitch = s->target = 72.0f;
	s->glide_coef = 1.0f;
	s->arp_rng = 0xA5A5F00Du;
	s->samples_per_tick = (double)CC_DSP_RATE * 60.0 / (120.0 * 960.0);
}

void cc_lead_set_param(cc_lead_t *s, uint32_t index, float value)
{
	if (index < CC_DSP_PARAMS)
		s->p[index] = cc_param_sane(value, 0.5f);
}

cc_arp_mode_t cc_lead_arp_mode(const cc_lead_t *s)
{
	return (cc_arp_mode_t)k_arp_order[cc_map_choice(s->p[11], 5)];
}

uint32_t cc_lead_arp_rate_ticks(const cc_lead_t *s)
{
	return k_arp_rates[cc_map_choice(s->p[12], 3)];
}

// Within each 8th note the first 16th is stretched to 240 + swing and the second squeezed to
// 240 - swing: every odd 16th moves by exactly the sequencer's swing, and 1/32 steps in between
// move proportionally.
double cc_arp_swing_warp(double tick, float swing_ticks)
{
	const double sw = (double)cc_clampf(swing_ticks, -200.0f, 200.0f);
	const double base = (double)(uint64_t)(tick / TICKS_8TH) * TICKS_8TH;
	const double p = tick - base;
	if (p < TICKS_16TH)
		return base + p * (TICKS_16TH + sw) / TICKS_16TH;
	return base + TICKS_16TH + sw + (p - TICKS_16TH) * (TICKS_16TH - sw) / TICKS_16TH;
}

static double swing_unwarp(double tick, float swing_ticks)
{
	const double sw = (double)cc_clampf(swing_ticks, -200.0f, 200.0f);
	const double base = (double)(uint64_t)(tick / TICKS_8TH) * TICKS_8TH;
	const double p = tick - base;
	const double split = TICKS_16TH + sw;
	if (p < split)
		return base + p * TICKS_16TH / split;
	return base + TICKS_16TH + (p - split) * TICKS_16TH / (TICKS_16TH - sw);
}

// First arp step strictly after `tick`.
static uint64_t step_after(const cc_lead_t *s, double tick)
{
	const double rate = (double)cc_lead_arp_rate_ticks(s);
	const double straight = swing_unwarp(tick < 0.0 ? 0.0 : tick, s->swing_ticks);
	return (uint64_t)(straight / rate + 1.0e-6) + 1;
}

void cc_lead_set_clock(cc_lead_t *s, double tick, double samples_per_tick, float swing_ticks)
{
	const bool jump = tick + 0.5 < s->tick || tick > s->tick + 64.0; // transport restarted or relocated
	s->tick = tick;
	s->samples_per_tick = samples_per_tick > 1.0e-3 ? samples_per_tick : 1.0e-3;
	s->swing_ticks = swing_ticks;
	if (jump)
		s->next_step = step_after(s, tick);
}

static void set_envs(cc_lead_t *s)
{
	const float *p = s->p;
	const float a = cc_map_exp(p[5], 0.001f, 2.0f), d = cc_map_exp(p[6], 0.01f, 4.0f);
	const float r = cc_map_exp(p[8], 0.005f, 3.0f);
	cc_adsr_set(&s->amp, a, d, p[7], r);
	cc_adsr_set(&s->fenv, a, d, p[7] * 0.5f, r);
}

// Plays one note on the voice (direct or from the arp).
static void voice_on(cc_lead_t *s, uint8_t note, uint8_t velocity, uint8_t flags, uint32_t gate)
{
	const bool legato = s->active && s->gated;
	const float glide = s->p[15];
	s->target = (float)note;
	if (s->active && ((flags & CC_STEP_SLIDE) || (legato && glide >= 0.02f))) {
		const float t = glide >= 0.02f ? cc_map_exp(glide, 0.006f, 0.6f) : 0.06f;
		s->glide_coef = cc_smooth_coef(t / (float)CC_DSP_CONTROL);
	} else {
		s->pitch = s->target;
		s->glide_coef = 1.0f;
	}
	s->note = note;
	s->vel = cc_vel_gain(velocity) * ((flags & CC_STEP_ACCENT) ? 1.3f : 1.0f);
	s->gate = gate;
	s->gated = true;
	set_envs(s);
	if (!((flags & CC_STEP_SLIDE) && legato)) {
		cc_adsr_gate_on(&s->amp, !s->active);
		cc_adsr_gate_on(&s->fenv, true);
	}
	if (!s->active) {
		for (uint32_t o = 0; o < 2; o++)
			for (uint32_t k = 0; k < 3; k++) {
				s->osc[o][k].phase = (float)(o * 3 + k) * 0.17f;
				s->osc[o][k].tri = 0.0f;
			}
		memset(&s->filt, 0, sizeof s->filt);
	}
	s->active = true;
	s->ctl = 0;
}

static void voice_off(cc_lead_t *s)
{
	if (s->gated) {
		s->gated = false;
		s->gate = 0;
		cc_adsr_gate_off(&s->amp);
		cc_adsr_gate_off(&s->fenv);
	}
}

static void sort_notes(uint8_t *n, uint32_t count)
{
	for (uint32_t i = 1; i < count; i++) {
		const uint8_t v = n[i];
		uint32_t j = i;
		while (j > 0 && n[j - 1] > v) {
			n[j] = n[j - 1];
			j--;
		}
		n[j] = v;
	}
}

void cc_lead_note_on(cc_lead_t *s, uint8_t note, uint8_t velocity, uint8_t flags, uint32_t gate_samples,
	const uint8_t *chord, uint8_t chord_count)
{
	if (velocity == 0) {
		cc_lead_note_off(s, note);
		return;
	}
	note &= 0x7F;
	const cc_arp_mode_t mode = cc_lead_arp_mode(s);
	if (mode == CC_ARP_OFF) {
		if ((flags & CC_STEP_TIE) && s->active && s->gated && s->note == note) {
			s->gate = gate_samples;
			return;
		}
		s->hold_active = false;
		voice_on(s, note, velocity, flags, gate_samples);
		return;
	}
	if ((flags & CC_STEP_TIE) && s->hold_active) {
		s->hold_gate = gate_samples;
		return;
	}
	// Build the held set: base notes, sorted, de-duplicated, spread over the octave range.
	uint8_t base[CC_ARP_MAX_NOTES];
	uint32_t nb = 0;
	if (chord && chord_count > 1) {
		for (uint32_t i = 0; i < chord_count && nb < 5; i++)
			base[nb++] = chord[i] & 0x7F;
	} else {
		base[nb++] = note;
	}
	sort_notes(base, nb);
	uint32_t uniq = 0;
	for (uint32_t i = 0; i < nb; i++)
		if (uniq == 0 || base[uniq - 1] != base[i])
			base[uniq++] = base[i];
	const uint32_t octaves = 1 + cc_map_choice(s->p[13], 3);
	uint32_t count = 0;
	for (uint32_t o = 0; o < octaves; o++)
		for (uint32_t i = 0; i < uniq && count < CC_ARP_MAX_NOTES; i++) {
			const uint32_t n = base[i] + 12u * o;
			if (n <= 127)
				s->held[count++] = (uint8_t)n;
		}
	s->held_count = (uint8_t)count;
	s->held_vel = velocity;
	s->held_flags = flags & (uint8_t)~CC_STEP_TIE;
	s->hold_gate = gate_samples;
	s->hold_active = count > 0;
	s->arp_pos = -1;
	// The first arp note sounds now (the event lands on the grid); the rest follow the clock.
	s->next_step = step_after(s, s->tick);
	if (s->hold_active) {
		s->arp_pos = 0;
		const uint8_t first = mode == CC_ARP_DOWN ? s->held[count - 1] : s->held[0];
		const uint32_t gate = (uint32_t)((double)cc_lead_arp_rate_ticks(s) * s->samples_per_tick *
			(double)cc_map_lin(s->p[14], 0.1f, 1.0f));
		voice_on(s, first, velocity, s->held_flags, gate > 0 ? gate : 1);
		s->last_arp_note = first;
		s->arp_count++;
	}
}

void cc_lead_note_off(cc_lead_t *s, uint8_t note)
{
	if (s->hold_active) {
		s->hold_active = false;
		return; // the arp note already sounding finishes its own gate
	}
	if (s->active && s->note == (note & 0x7F))
		voice_off(s);
}

void cc_lead_panic(cc_lead_t *s)
{
	s->active = false;
	s->gated = false;
	s->hold_active = false;
	s->amp.stage = CC_ENV_IDLE;
	s->amp.value = 0.0f;
}

// Next note of the arp pattern.
static uint8_t arp_next(cc_lead_t *s, cc_arp_mode_t mode)
{
	const int32_t n = s->held_count;
	if (n <= 1)
		return s->held[0];
	s->arp_pos++;
	switch (mode) {
	case CC_ARP_DOWN:
		return s->held[n - 1 - (s->arp_pos % n)];
	case CC_ARP_UPDOWN: {
		const int32_t period = 2 * n - 2;
		const int32_t k = s->arp_pos % period;
		return s->held[k < n ? k : period - k];
	}
	case CC_ARP_RANDOM: {
		uint32_t x = s->arp_rng;
		uint8_t pick;
		do {
			x ^= x << 13;
			x ^= x >> 17;
			x ^= x << 5;
			pick = s->held[x % (uint32_t)n];
		} while (pick == s->last_arp_note); // n > 1 distinct notes: terminates within a few draws
		s->arp_rng = x;
		return pick;
	}
	case CC_ARP_UP:
	default:
		return s->held[s->arp_pos % n];
	}
}

static void control_tick(cc_lead_t *s)
{
	const float *p = s->p;
	s->pitch += (s->target - s->pitch) * s->glide_coef;
	s->lfo_phase += cc_map_exp(p[10], 0.5f, 10.0f) * (float)CC_DSP_CONTROL * CC_DSP_INV_RATE;
	if (s->lfo_phase >= 1.0f)
		s->lfo_phase -= 1.0f;
	const float vib = p[9] * p[9] * 50.0f * cc_sin_turn(s->lfo_phase) * (1.0f / 100.0f); // semitones
	const float hz = cc_note_hz(s->pitch + vib);
	const float det = p[1] * 30.0f;
	const float spread = 18.0f;
	for (uint32_t o = 0; o < 2; o++)
		for (uint32_t k = 0; k < 3; k++) {
			const float cents = (o ? det : 0.0f) + ((float)k - 1.0f) * spread;
			s->dt[o][k] = cc_clampf(hz * cc_exp2f(cents * (1.0f / 1200.0f)) * CC_DSP_INV_RATE, 0.0f, 0.45f);
		}
	const float cut = cc_map_exp(p[2], 100.0f, 16000.0f) * cc_exp2f(p[4] * 5.0f * s->fenv.value);
	cc_svf_set(&s->filt, cc_clampf(cut, 20.0f, 20000.0f), cc_map_exp(p[3], 0.5f, 8.0f));
}

static void render_chunk(cc_lead_t *s, float *l, float *r, uint32_t n)
{
	const cc_wave_t w = (cc_wave_t)k_wave_order[cc_map_choice(s->p[0], 5)];
	const bool two = s->p[1] >= 0.02f;
	const float g = s->vel * (two ? 0.22f : 0.3f);
	for (uint32_t i = 0; i < n; i++) {
		if (cc_gate_tick(&s->gate))
			voice_off(s);
		const float a = cc_adsr_tick(&s->amp) * g;
		cc_adsr_tick(&s->fenv);
		float x = 0.0f;
		for (uint32_t o = 0; o < (two ? 2u : 1u); o++) {
			if (w == CC_WAVE_SUPERSAW) {
				for (uint32_t k = 0; k < 3; k++)
					x += cc_osc_tick(&s->osc[o][k], CC_WAVE_SAW, s->dt[o][k]) * 0.5774f;
			} else {
				x += cc_osc_tick(&s->osc[o][1], w, s->dt[o][1]);
			}
		}
		x = cc_svf_lp(&s->filt, x) * a;
		l[i] += x;
		r[i] += x;
	}
}

static void render_voice(cc_lead_t *s, float *l, float *r, uint32_t n)
{
	if (!s->active)
		return;
	uint32_t i = 0;
	while (i < n) {
		if (s->ctl == 0) {
			if (s->amp.stage == CC_ENV_IDLE) { // on the control grid: chunking-independent
				s->active = false;
				break;
			}
			control_tick(s);
			s->ctl = CC_DSP_CONTROL;
		}
		uint32_t m = n - i;
		if (m > s->ctl)
			m = s->ctl;
		render_chunk(s, l + i, r + i, m);
		i += m;
		s->ctl -= m;
	}
}

void cc_lead_render(cc_lead_t *s, float *l, float *r, uint32_t n)
{
	const cc_arp_mode_t mode = cc_lead_arp_mode(s);
	uint32_t pos = 0;
	// Bounded: at most n arp steps can fall inside n samples (1/32 at 300 BPM is 1200 samples).
	for (uint32_t guard = 0; guard <= n && s->hold_active && mode != CC_ARP_OFF; guard++) {
		const double rate = (double)cc_lead_arp_rate_ticks(s);
		const double step_tick = cc_arp_swing_warp((double)s->next_step * rate, s->swing_ticks);
		// s->tick is the tick at sample `pos`; the step lands `rel` samples later.
		double off = (step_tick - s->tick) * s->samples_per_tick;
		if (off < 0.0)
			off = 0.0;
		const double rel_d = off + 0.999999;
		if (rel_d >= (double)(n - pos))
			break;
		const uint32_t rel = (uint32_t)rel_d;
		// The source note's gate ends before this step: the arp stops there.
		if (s->hold_gate != 0 && rel >= s->hold_gate)
			break;
		if (rel > 0) {
			render_voice(s, l + pos, r + pos, rel);
			if (s->hold_gate != 0)
				s->hold_gate -= rel;
			s->tick += (double)rel / s->samples_per_tick;
			pos += rel;
		}
		const uint8_t note = arp_next(s, mode);
		const uint32_t gate = (uint32_t)(rate * s->samples_per_tick * (double)cc_map_lin(s->p[14], 0.1f, 1.0f));
		voice_on(s, note, s->held_vel, s->held_flags, gate > 0 ? gate : 1);
		s->last_arp_note = note;
		s->arp_count++;
		s->next_step++;
	}
	if (pos < n) {
		render_voice(s, l + pos, r + pos, n - pos);
		if (s->hold_active && s->hold_gate != 0) {
			if (s->hold_gate <= n - pos) {
				s->hold_gate = 0;
				s->hold_active = false;
			} else {
				s->hold_gate -= n - pos;
			}
		}
		s->tick += (double)(n - pos) / s->samples_per_tick;
	}
	cc_svf_flush(&s->filt);
}
