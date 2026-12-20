// ColdChromeBox360 - shared real-time DSP building blocks (dsp_audio).
//
// Everything here is header-inline, allocation-free and table-free: the Xenon is an in-order
// PowerPC where a libm sinf/expf/powf call costs hundreds of cycles and a cache miss on a table
// costs more, so oscillators are phase accumulators shaped by polynomials, envelopes are
// recursive multipliers, and pitch/time conversions use a bit-trick exp2 with a polynomial
// mantissa. Accuracy targets are audio ones (~1e-4 relative), checked by tests/host/test_dsp_audio.c.
//
// Xenon note: the PPE has no direct move between integer and float registers, so every
// float<->int conversion goes through memory and stalls on a load-hit-store (~40 cycles). Per-sample
// code therefore never converts: phases wrap by compare-and-subtract, rounding uses the 1.5 * 2^23
// magic constant, noise comes from float tables indexed by integer counters, and sample playback
// keeps its integer index and float fraction separately.
//
// Conventions: phases are float turns in [0, 1); "dt" is the per-sample phase increment
// (frequency / sample rate); parameters arrive normalised 0..1 and are mapped with cc_map_*.
#ifndef CC_DSP_COMMON_H
#define CC_DSP_COMMON_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum {
	CC_DSP_RATE = 48000,
	CC_DSP_CONTROL = 16, // samples per control-rate tick (filter/pitch modulation updates)
	CC_DSP_PARAMS = 16,  // per-track engine parameters (cc_track_t.params)
};

#define CC_DSP_PI 3.14159265358979f
#define CC_DSP_INV_RATE (1.0f / (float)CC_DSP_RATE)
// Recursive states below this are flushed to zero once per block so the FPU never grinds through
// denormals (both x86 and Xenon's scalar FPU take a slow path on them).
#define CC_DSP_DENORMAL 1.0e-15f

// --- Scalar helpers -----------------------------------------------------------------------------

static inline float cc_clampf(float x, float lo, float hi)
{
	return x < lo ? lo : (x > hi ? hi : x);
}

static inline float cc_absf(float x)
{
	return x < 0.0f ? -x : x;
}

static inline float cc_flush(float x)
{
	return (x > -CC_DSP_DENORMAL && x < CC_DSP_DENORMAL) ? 0.0f : x;
}

// Sanitises a parameter coming from the UI or a project file: NaN/inf become def, the rest clamp.
static inline float cc_param_sane(float v, float def)
{
	if (!(v == v) || v > 1.0e30f || v < -1.0e30f)
		return def;
	return cc_clampf(v, 0.0f, 1.0f);
}

// 2^x, |relative error| < 3e-6 for x in [-126, 126]. Bit-builds the exponent from the nearest
// integer and fits 2^f, f in [-0.5, 0.5], with a 6th-order polynomial: no libm, no table.
static inline float cc_exp2f(float x)
{
	x = cc_clampf(x, -126.0f, 126.0f);
	const float xr = x + 0.5f;
	int32_t n = (int32_t)xr;
	if (xr < 0.0f && (float)n != xr)
		n--; // floor
	const float f = x - (float)n; // -0.5..0.5
	const float p = 1.0f + f * (0.693147181f + f * (0.240226507f + f * (0.0555041087f + f * (0.00961812911f +
		f * (0.00133335581f + f * 0.000154035304f)))));
	union {
		uint32_t u;
		float f;
	} e = { .u = (uint32_t)(n + 127) << 23 };
	return p * e.f;
}

// log2(x) for x > 0, |error| < 2e-5. Exponent from the bits; the mantissa m in [1, 2) goes through
// the atanh series log2(m) = 2/ln2 * (y + y^3/3 + y^5/5 + y^7/7), y = (m-1)/(m+1) <= 1/3.
// It divides, so it is for control-rate and set-up code only.
static inline float cc_log2f(float x)
{
	union {
		float f;
		uint32_t u;
	} v = { .f = x > 1.0e-30f ? x : 1.0e-30f };
	const float e = (float)((int32_t)((v.u >> 23) & 0xFF) - 127);
	v.u = (v.u & 0x007FFFFFu) | 0x3F800000u;
	const float m = v.f;
	const float y = (m - 1.0f) / (m + 1.0f);
	const float y2 = y * y;
	return e + 2.88539008f * y * (1.0f + y2 * (0.333333333f + y2 * (0.2f + y2 * (0.142857143f + y2 * 0.111111111f))));
}

// Round to the nearest integer without leaving the float unit (valid for |x| < 2^22). The
// volatile-free form relies on the compiler not re-associating float adds (no -ffast-math).
static inline float cc_roundf_fast(float x)
{
	const float magic = 12582912.0f; // 1.5 * 2^23
	return (x + magic) - magic;
}

// sin(2*pi*t) for any |t| < 2^21 turns. Reduces to [-0.5, 0.5] with the magic rounding, folds to a
// quarter wave and evaluates an odd 9th-order polynomial; max error ~2e-6, below 16-bit resolution.
static inline float cc_sin_turn(float t)
{
	float x = t - cc_roundf_fast(t); // [-0.5, 0.5]
	if (x > 0.25f)
		x = 0.5f - x;
	else if (x < -0.25f)
		x = -0.5f - x;
	const float a = x * (2.0f * CC_DSP_PI);
	const float a2 = a * a;
	return a * (1.0f + a2 * (-0.166666667f + a2 * (0.00833333333f + a2 * (-0.000198412698f + a2 * 2.75573192e-6f))));
}

static inline float cc_cos_turn(float t)
{
	return cc_sin_turn(t + 0.25f);
}

// Equal-power pan, p in -1..1.
static inline void cc_pan_gains(float p, float *gl, float *gr)
{
	const float a = (cc_clampf(p, -1.0f, 1.0f) + 1.0f) * 0.125f; // 0..0.25 turns
	*gl = cc_cos_turn(a);
	*gr = cc_sin_turn(a);
}

// MIDI note (fractional) to Hz.
static inline float cc_note_hz(float note)
{
	return 440.0f * cc_exp2f((note - 69.0f) * (1.0f / 12.0f));
}

// Velocity 0..127 to amplitude: a gentle curve (vel^1.6-ish) so 100 sits at ~-6 dB like a TR.
static inline float cc_vel_gain(uint8_t vel)
{
	const float v = (float)(vel > 127 ? 127 : vel) * (1.0f / 127.0f);
	return v * (0.35f + 0.65f * v);
}

// Parameter maps.
static inline float cc_map_lin(float v, float lo, float hi)
{
	return lo + (hi - lo) * v;
}
// Exponential map lo..hi (both > 0): equal ratio per unit of v, the way pitch/time knobs feel.
static inline float cc_map_exp(float v, float lo, float hi)
{
	return lo * cc_exp2f(v * cc_log2f(hi / lo));
}
// Quantised choice 0..count-1.
static inline uint32_t cc_map_choice(float v, uint32_t count)
{
	uint32_t i = (uint32_t)(v * (float)count);
	return i >= count ? count - 1 : i;
}

// Per-sample multiplier that decays by 60 dB in `seconds`.
static inline float cc_decay_mul(float seconds)
{
	if (seconds < 1.0e-4f)
		seconds = 1.0e-4f;
	return cc_exp2f(-9.96578428f / (seconds * (float)CC_DSP_RATE));
}

// One-pole smoothing coefficient for a time constant (approach ~63% in `seconds`).
static inline float cc_smooth_coef(float seconds)
{
	if (seconds < 1.0e-5f)
		return 1.0f;
	return 1.0f - cc_exp2f(-1.44269504f / (seconds * (float)CC_DSP_RATE));
}

// Cubic soft clipper: identity near zero, smooth knee, hard ceiling at +/-1. No division, no libm;
// bounded output keeps every feedback loop that uses it stable.
static inline float cc_softclip(float x)
{
	x = cc_clampf(x, -1.5f, 1.5f);
	return x * (1.0f - 0.148148148f * x * x);
}

// --- Noise --------------------------------------------------------------------------------------

// White noise without int->float conversions: two tables of uniform floats with coprime prime
// lengths, walked by two 16-bit counters packed in *state; their sum repeats only every
// 4093 x 4099 samples (5.8 minutes). The tables are filled once by cc_dsp_tables_init() (every
// instrument's init calls it) and are read-only afterwards, shared by all engines.
enum {
	CC_NOISE_A = 4093,
	CC_NOISE_B = 4099,
};
extern float cc_noise_a[CC_NOISE_A];
extern float cc_noise_b[CC_NOISE_B];
void cc_dsp_tables_init(void); // idempotent; not real-time (first call fills the tables)

static inline float cc_noise(uint32_t *state)
{
	uint32_t ia = *state & 0xFFFFu, ib = *state >> 16;
	if (ia >= CC_NOISE_A)
		ia %= CC_NOISE_A; // only for a fresh seed
	if (ib >= CC_NOISE_B)
		ib %= CC_NOISE_B;
	const float v = cc_noise_a[ia] + cc_noise_b[ib]; // each -0.5..0.5
	ia = ia + 1 == CC_NOISE_A ? 0 : ia + 1;
	ib = ib + 1 == CC_NOISE_B ? 0 : ib + 1;
	*state = ia | (ib << 16);
	return v;
}
static inline float cc_noise01(uint32_t *state)
{
	return cc_noise(state) * 0.5f + 0.5f;
}

// --- Band-limited oscillators (PolyBLEP) --------------------------------------------------------

typedef enum {
	CC_WAVE_SAW = 0,
	CC_WAVE_SQUARE,
	CC_WAVE_TRIANGLE,
	CC_WAVE_SINE,
	CC_WAVE_SUPERSAW,
	CC_WAVE_COUNT,
} cc_wave_t;

// Two-sample polynomial band-limited step residual.
static inline float cc_polyblep(float t, float dt)
{
	if (t < dt) {
		t /= dt;
		return t + t - t * t - 1.0f;
	}
	if (t > 1.0f - dt) {
		t = (t - 1.0f) / dt;
		return t * t + t + t + 1.0f;
	}
	return 0.0f;
}

static inline float cc_blep_saw(float phase, float dt)
{
	return 2.0f * phase - 1.0f - cc_polyblep(phase, dt);
}

static inline float cc_blep_square(float phase, float dt)
{
	float s = phase < 0.5f ? 1.0f : -1.0f;
	s += cc_polyblep(phase, dt);
	float p2 = phase + 0.5f;
	if (p2 >= 1.0f)
		p2 -= 1.0f;
	s -= cc_polyblep(p2, dt);
	return s;
}

// Oscillator: one phase plus the leaky integrator state the band-limited triangle needs.
typedef struct {
	float phase;
	float tri;
} cc_osc_t;

static inline float cc_osc_tick(cc_osc_t *o, cc_wave_t wave, float dt)
{
	const float p = o->phase;
	float s;
	switch (wave) {
	case CC_WAVE_SQUARE:
		s = cc_blep_square(p, dt);
		break;
	case CC_WAVE_TRIANGLE: {
		// Integrated band-limited square: 4*dt per sample spans -1..1 in half a period; the small
		// leak removes integration drift without audibly bending the shape.
		const float sq = cc_blep_square(p, dt);
		o->tri = o->tri * 0.9995f + 4.0f * dt * sq;
		s = o->tri;
		break;
	}
	case CC_WAVE_SINE:
		s = cc_sin_turn(p);
		break;
	default:
		s = cc_blep_saw(p, dt);
		break;
	}
	float np = p + dt;
	if (np >= 1.0f)
		np -= 1.0f;
	o->phase = np;
	return s;
}

// --- Filters ------------------------------------------------------------------------------------

// tan(pi * fc / fs) for the TPT filters, from the polynomial sine/cosine (control rate only: it
// divides). fc is clamped below Nyquist so the warp never blows up.
static inline float cc_tan_warp(float hz)
{
	const float t = cc_clampf(hz * CC_DSP_INV_RATE, 1.0e-5f, 0.49f) * 0.5f; // turns of pi*fc/fs
	return cc_sin_turn(t) / cc_cos_turn(t);
}

// Zero-delay-feedback state-variable filter (Simper/Zavalishin). Unconditionally stable for any
// cutoff and any k > 0, so it can be modulated every control tick.
typedef struct {
	float ic1, ic2;
	float a1, a2, a3, k;
} cc_svf_t;

static inline void cc_svf_set(cc_svf_t *f, float hz, float q)
{
	const float g = cc_tan_warp(hz);
	const float k = 1.0f / (q < 0.3f ? 0.3f : q);
	f->k = k;
	f->a1 = 1.0f / (1.0f + g * (g + k));
	f->a2 = g * f->a1;
	f->a3 = g * f->a2;
}

typedef struct {
	float lp, bp, hp;
} cc_svf_out_t;

static inline cc_svf_out_t cc_svf_tick(cc_svf_t *f, float v0)
{
	const float v3 = v0 - f->ic2;
	const float v1 = f->a1 * f->ic1 + f->a2 * v3;
	const float v2 = f->ic2 + f->a2 * f->ic1 + f->a3 * v3;
	f->ic1 = 2.0f * v1 - f->ic1;
	f->ic2 = 2.0f * v2 - f->ic2;
	const cc_svf_out_t o = { v2, v1, v0 - f->k * v1 - v2 };
	return o;
}

static inline float cc_svf_lp(cc_svf_t *f, float v0)
{
	return cc_svf_tick(f, v0).lp;
}
static inline float cc_svf_bp(cc_svf_t *f, float v0)
{
	return cc_svf_tick(f, v0).bp;
}
static inline float cc_svf_hp(cc_svf_t *f, float v0)
{
	return cc_svf_tick(f, v0).hp;
}

static inline void cc_svf_flush(cc_svf_t *f)
{
	f->ic1 = cc_flush(f->ic1);
	f->ic2 = cc_flush(f->ic2);
}

// One-pole lowpass (y += a * (x - y)); a from cc_onepole_coef.
static inline float cc_onepole_coef(float hz)
{
	const float a = 2.0f * CC_DSP_PI * hz * CC_DSP_INV_RATE;
	return a > 1.0f ? 1.0f : a;
}

// --- Envelopes ----------------------------------------------------------------------------------

// Analog-style ADSR: each stage is a one-pole approach to a target, so per sample it is one
// multiply-add. Attack aims past 1.0 (overshoot target) so it reaches the top in finite time.
typedef enum {
	CC_ENV_IDLE = 0,
	CC_ENV_ATTACK,
	CC_ENV_DECAY,
	CC_ENV_SUSTAIN,
	CC_ENV_RELEASE,
} cc_env_stage_t;

typedef struct {
	float value;
	float att, dec, rel; // coefficients
	float sustain;
	uint8_t stage;
} cc_adsr_t;

static inline void cc_adsr_set(cc_adsr_t *e, float attack_s, float decay_s, float sustain, float release_s)
{
	e->att = cc_smooth_coef(attack_s * 0.5f);
	e->dec = cc_smooth_coef(decay_s * 0.25f);
	e->rel = cc_smooth_coef(release_s * 0.25f);
	e->sustain = cc_clampf(sustain, 0.0f, 1.0f);
}

static inline void cc_adsr_gate_on(cc_adsr_t *e, bool retrigger_from_zero)
{
	if (retrigger_from_zero)
		e->value = 0.0f;
	e->stage = CC_ENV_ATTACK;
}

static inline void cc_adsr_gate_off(cc_adsr_t *e)
{
	if (e->stage != CC_ENV_IDLE)
		e->stage = CC_ENV_RELEASE;
}

static inline float cc_adsr_tick(cc_adsr_t *e)
{
	switch (e->stage) {
	case CC_ENV_ATTACK:
		e->value += e->att * (1.25f - e->value);
		if (e->value >= 1.0f) {
			e->value = 1.0f;
			e->stage = CC_ENV_DECAY;
		}
		break;
	case CC_ENV_DECAY:
		e->value += e->dec * (e->sustain - e->value);
		if (e->value - e->sustain < 1.0e-4f)
			e->stage = CC_ENV_SUSTAIN;
		break;
	case CC_ENV_SUSTAIN:
		e->value = e->sustain;
		if (e->sustain < 1.0e-5f)
			e->stage = CC_ENV_IDLE;
		break;
	case CC_ENV_RELEASE:
		e->value -= e->rel * e->value;
		if (e->value < 1.0e-5f) {
			e->value = 0.0f;
			e->stage = CC_ENV_IDLE;
		}
		break;
	default:
		e->value = 0.0f;
		break;
	}
	return e->value;
}

// --- Gate tracking ------------------------------------------------------------------------------
// Sequencer events carry a gate length in samples; instruments count it down and release.
static inline bool cc_gate_tick(uint32_t *remaining)
{
	if (*remaining == 0)
		return false;
	return --*remaining == 0; // true exactly once: the sample the gate closes
}

#endif
