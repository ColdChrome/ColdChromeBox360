// ColdChromeBox360 - shared drum-voice vocabulary and building blocks (dsp_audio).
//
// Every drum track (01 KICK .. 05 OH.HAT) exposes the same 16 normalised parameters,
// cc_track_t.params[0..15], laid out like the Voice Synthesis Engine panel of
// ui_concepts/04_DRUM_SYNTHS_BLADE.png. Each voice interprets them in its own units (see
// dsp_808.h / dsp_909.h / dsp_drumkit.h for the exact ranges). 0.5 is always a musical default,
// because cc_song_init_default() starts every parameter there.
//
//   idx  name               typical meaning
//   0    TONE               brightness / harmonic content of the body
//   1    TUNING             base pitch (kick 30..110 Hz, snare 120..300 Hz, metal ratio 0.7..1.4)
//   2    DECAY              main amplitude decay
//   3    SNAP ATTACK        transient / click level
//   4    PITCH ENV DEPTH    starting pitch above the base (kick, toms, 909 snare)
//   5    PITCH ENV DECAY    how fast the pitch falls
//   6    DRIVE/SATURATION   soft-clip drive
//   7    RESONANCE          808 bridged-T resonance (longer, purer ring) / noise filter Q
//   8    ACCENT             how much CC_STEP_ACCENT adds (level, pitch, click)
//   9    VCF CUTOFF         output lowpass, 40 Hz..16 kHz (exp; 0.5 ~ 800 Hz for kicks)
//   10   NOISE MIX          snare "snappy", clap tail, hat metal/noise balance
//   11   LEVEL              0..2 linear (0.5 = unity)
//   12   HYBRID BLEND       HYBRID kit: 0 = all 808, 1 = all 909 | USER WAV: loop when > 0.75
//   13   SYNTH VARIANT      SYNTH kit: FM index / character   | USER WAV: end marker
//   14   SAMPLE START       USER WAV: start marker | other kits: unused
//   15   VOICE              which voice of the kit this track plays: the middle third is the track's
//                           own voice, the outer thirds are alternates (toms, rim, cowbell, cymbal)
#ifndef CC_DSP_DRUM_H
#define CC_DSP_DRUM_H

#include "dsp_common.h"

typedef enum {
	CC_DP_TONE = 0,
	CC_DP_TUNING,
	CC_DP_DECAY,
	CC_DP_SNAP,
	CC_DP_PENV_DEPTH,
	CC_DP_PENV_DECAY,
	CC_DP_DRIVE,
	CC_DP_RESONANCE,
	CC_DP_ACCENT,
	CC_DP_CUTOFF,
	CC_DP_NOISE,
	CC_DP_LEVEL,
	CC_DP_HYBRID,
	CC_DP_VARIANT,
	CC_DP_START,
	CC_DP_VOICE,
	CC_DP_COUNT,
} cc_drum_param_t;

typedef enum {
	CC_DRUM_KICK = 0,
	CC_DRUM_SNARE,
	CC_DRUM_CLAP,
	CC_DRUM_CHAT,
	CC_DRUM_OHAT,
	CC_DRUM_COWBELL,
	CC_DRUM_TOM_LO,
	CC_DRUM_TOM_MID,
	CC_DRUM_TOM_HI,
	CC_DRUM_CYMBAL,
	CC_DRUM_RIM,
	CC_DRUM_VOICE_COUNT,
} cc_drum_voice_t;

const char *cc_drum_voice_name(cc_drum_voice_t v); // "KICK", "LOW TOM" ...

// Note-on context shared by all drum engines.
typedef struct {
	float pitch;     // semitones relative to the track's root note
	float vel;       // cc_vel_gain(velocity)
	bool accent;
	bool slide;      // 808 kick: glide from the previous pitch (trap slides)
} cc_drum_hit_t;

// --- Metallic oscillator bank: six band-limited squares (808 hats, cowbell, cymbal) -------------
typedef struct {
	float phase[6];
	float dt[6];
} cc_metal_t;

static inline void cc_metal_set(cc_metal_t *m, const float hz[6], float ratio)
{
	for (int i = 0; i < 6; i++)
		m->dt[i] = cc_clampf(hz[i] * ratio * CC_DSP_INV_RATE, 0.0f, 0.45f);
}

// Sum of the first `count` oscillators, scaled to roughly +/-1.
static inline float cc_metal_tick(cc_metal_t *m, int count)
{
	float s = 0.0f;
	for (int i = 0; i < count; i++) {
		s += cc_blep_square(m->phase[i], m->dt[i]);
		float p = m->phase[i] + m->dt[i];
		if (p >= 1.0f)
			p -= 1.0f;
		m->phase[i] = p;
	}
	return s * (1.0f / 6.0f);
}

// Block form: writes the bank's sum for n samples into out. One oscillator per pass keeps the
// inner loop short and branch-predictable, which is what an in-order core wants.
static inline void cc_metal_block(cc_metal_t *m, int count, float *out, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++)
		out[i] = 0.0f;
	for (int k = 0; k < count; k++) {
		float p = m->phase[k];
		const float dt = m->dt[k];
		for (uint32_t i = 0; i < n; i++) {
			out[i] += cc_blep_square(p, dt);
			p += dt;
			if (p >= 1.0f)
				p -= 1.0f;
		}
		m->phase[k] = p;
	}
	for (uint32_t i = 0; i < n; i++)
		out[i] *= 1.0f / 6.0f;
}

// --- Magic-circle resonator: the bridged-T / twin-T ringing filter of analog drums --------------
// x += e*y; y -= e*x has determinant 1, so it neither grows nor decays for any e: amplitude is set
// by the strike and shaped by a separate envelope, and the frequency (e = 2 sin(pi f / fs)) can be
// swept every control tick without the state blowing up.
typedef struct {
	float x, y, e;
} cc_reso_t;

static inline void cc_reso_set(cc_reso_t *r, float hz)
{
	r->e = 2.0f * cc_sin_turn(cc_clampf(hz * CC_DSP_INV_RATE, 0.0f, 0.24f) * 0.5f);
}
static inline void cc_reso_strike(cc_reso_t *r, float amp)
{
	// Start at a zero crossing (x = 0) moving positive: a click-free attack the way the circuit's
	// trigger pulse kicks the filter.
	r->x = 0.0f;
	r->y = amp;
}
static inline float cc_reso_tick(cc_reso_t *r)
{
	r->x += r->e * r->y;
	r->y -= r->e * r->x;
	return r->x;
}

// --- Multi-burst clap envelope ------------------------------------------------------------------
typedef struct {
	uint32_t t;         // samples since trigger
	uint32_t next;      // countdown to the next burst (no per-sample modulo)
	uint32_t spacing;   // samples between bursts
	uint8_t bursts;     // count before the tail
	float burst, burst_mul;
	float tail, tail_mul;
} cc_clap_env_t;

static inline void cc_clap_env_start(cc_clap_env_t *c, uint8_t bursts, float spacing_s, float burst_s, float tail_s)
{
	c->t = 0;
	c->bursts = bursts;
	c->spacing = (uint32_t)(spacing_s * (float)CC_DSP_RATE);
	if (c->spacing < 1)
		c->spacing = 1;
	c->burst = 1.0f;
	c->next = c->spacing;
	c->burst_mul = cc_decay_mul(burst_s);
	c->tail = 0.0f;
	c->tail_mul = cc_decay_mul(tail_s);
}

static inline float cc_clap_env_tick(cc_clap_env_t *c)
{
	const uint32_t end = c->spacing * c->bursts;
	if (c->t < end) {
		if (--c->next == 0) {
			c->next = c->spacing;
			if (c->t + 1 < end)
				c->burst = 1.0f; // next burst (the first one was armed at start)
		}
		if (c->t + 1 == end)
			c->tail = 0.85f; // the reverberant tail starts as the last burst lands
	}
	c->t++;
	c->burst = cc_flush(c->burst * c->burst_mul);
	c->tail = cc_flush(c->tail * c->tail_mul);
	return c->burst + c->tail;
}

#endif
