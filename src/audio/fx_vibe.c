// ColdChromeBox360 - Vibe FX racks (dsp_audio). See fx_vibe.h.
#include "fx_vibe.h"

#include "../sequencer/song.h"

static const char *const k_vibe_names[CC_VIBE_COUNT] = {
	"NONE", "LO-FI TAPE", "COLD STERILE HOUSE", "WARM ANALOG / FRENCH HOUSE",
};

const char *cc_vibe_name(uint8_t vibe)
{
	return vibe < CC_VIBE_COUNT ? k_vibe_names[vibe] : "?";
}

bool cc_fx_vibe_init(void)
{
	return true;
}

static void reset_state(cc_vibe_rack_t *r)
{
	const uint8_t vibe = r->vibe;
	memset(r, 0, sizeof *r);
	r->vibe = vibe;
	r->noise = 0x7A9Eu;
	r->gate_gain = 1.0f;
	r->tape_delay = 0.005f * (float)CC_DSP_RATE;
	for (int c = 0; c < 2; c++) {
		cc_svf_set(&r->hp[c], 100.0f, 0.707f);
		cc_svf_set(&r->notch[c], 300.0f, 4.0f);
		cc_svf_set(&r->pres[c], 3000.0f, 1.5f);
		cc_svf_set(&r->lp[c], 7000.0f, 1.1f);
	}
}

void cc_vibe_rack_init(cc_vibe_rack_t *r)
{
	cc_dsp_tables_init();
	r->vibe = CC_VIBE_NONE;
	reset_state(r);
}

void cc_vibe_rack_set(cc_vibe_rack_t *r, uint8_t vibe)
{
	if (vibe >= CC_VIBE_COUNT)
		vibe = CC_VIBE_NONE;
	if (vibe == r->vibe)
		return;
	r->vibe = vibe;
	reset_state(r);
}

static void process_tape(cc_vibe_rack_t *r, float *l, float *rr, uint32_t n)
{
	const float hold_step = 18000.0f * CC_DSP_INV_RATE;
	const float roll = cc_onepole_coef(9000.0f);
	const float q = 2048.0f, iq = 1.0f / 2048.0f; // 12-bit
	for (uint32_t i = 0; i < n; i++) {
		// Wow/flutter: a new delay target every control tick, ramped per sample (no zipper). The
		// counter lives in the rack so the result does not depend on how the caller chunks blocks.
		if (r->tape_ctl == 0) {
			r->tape_ctl = CC_DSP_CONTROL;
			r->wow_ph += 0.6f * (float)CC_DSP_CONTROL * CC_DSP_INV_RATE;
			if (r->wow_ph >= 1.0f)
				r->wow_ph -= 1.0f;
			r->flutter_ph += 7.0f * (float)CC_DSP_CONTROL * CC_DSP_INV_RATE;
			if (r->flutter_ph >= 1.0f)
				r->flutter_ph -= 1.0f;
			r->tape_delay = (0.005f + 0.0012f * cc_sin_turn(r->wow_ph) + 0.00008f * cc_sin_turn(r->flutter_ph)) *
				(float)CC_DSP_RATE;
			// Integer and fractional delay once per tick (the 3 kHz update is far above the wow
			// and flutter rates, so the steps are inaudible; per-sample conversions are not free).
			r->tape_di = (uint32_t)r->tape_delay;
			r->tape_df = r->tape_delay - (float)r->tape_di;
		}
		r->tape_ctl--;
		r->buf[0][r->pos] = cc_flush(l[i]);
		r->buf[1][r->pos] = cc_flush(rr[i]);
		const uint32_t i0 = r->pos >= r->tape_di ? r->pos - r->tape_di : r->pos + CC_VIBE_DELAY - r->tape_di;
		const uint32_t im = i0 == 0 ? CC_VIBE_DELAY - 1 : i0 - 1; // one sample older
		const float fr = r->tape_df;
		float xl = r->buf[0][i0] + (r->buf[0][im] - r->buf[0][i0]) * fr;
		float xr = r->buf[1][i0] + (r->buf[1][im] - r->buf[1][i0]) * fr;
		r->pos = r->pos + 1 == CC_VIBE_DELAY ? 0 : r->pos + 1;
		// Sample-rate reduction: zero-order hold.
		r->hold_acc += hold_step;
		if (r->hold_acc >= 1.0f) {
			r->hold_acc -= 1.0f;
			r->hold_l = xl;
			r->hold_r = xr;
		}
		xl = r->hold_l;
		xr = r->hold_r;
		// Word length.
		xl = cc_roundf_fast(xl * q) * iq;
		xr = cc_roundf_fast(xr * q) * iq;
		// Tape saturation and head roll-off, plus hiss.
		xl = cc_softclip(xl * 1.3f) * 0.8f;
		xr = cc_softclip(xr * 1.3f) * 0.8f;
		r->roll_l += roll * (xl - r->roll_l);
		r->roll_r += roll * (xr - r->roll_r);
		l[i] = r->roll_l + cc_noise(&r->noise) * 0.0015f;
		rr[i] = r->roll_r + cc_noise(&r->noise) * 0.0015f;
	}
	r->roll_l = cc_flush(r->roll_l);
	r->roll_r = cc_flush(r->roll_r);
}

static void process_sterile(cc_vibe_rack_t *r, float *l, float *rr, uint32_t n, const cc_vibe_ctx_t *ctx)
{
	const float bpm = cc_clampf(ctx->bpm, 40.0f, 300.0f);
	float delay = 30.0f / bpm * (float)CC_DSP_RATE; // 1/8 note
	if (delay > (float)(CC_VIBE_DELAY - 2))
		delay = (float)(CC_VIBE_DELAY - 2);
	const uint32_t d = (uint32_t)delay;
	const float fb = 0.35f, mix = 0.22f;
	const float att = cc_smooth_coef(0.0005f), rel = cc_smooth_coef(0.03f);
	const float open = cc_smooth_coef(0.001f), close = cc_smooth_coef(0.005f);
	const float fbl = cc_onepole_coef(6000.0f);
	for (uint32_t i = 0; i < n; i++) {
		float x[2] = { l[i], rr[i] };
		for (int c = 0; c < 2; c++) {
			float y = cc_svf_hp(&r->hp[c], x[c]);
			y -= 0.5f * cc_svf_bp(&r->notch[c], y);
			y += 0.41f * cc_svf_bp(&r->pres[c], y);
			x[c] = y;
		}
		// Gate: envelope follower on the louder channel.
		const float a = cc_absf(x[0]) > cc_absf(x[1]) ? cc_absf(x[0]) : cc_absf(x[1]);
		r->gate_env += (a > r->gate_env ? att : rel) * (a - r->gate_env);
		if (r->gate_env > 0.01f)
			r->gate_hold = (uint32_t)(0.02f * (float)CC_DSP_RATE);
		else if (r->gate_hold > 0)
			r->gate_hold--;
		const float target = r->gate_hold > 0 ? 1.0f : 0.0f;
		r->gate_gain += (target > r->gate_gain ? open : close) * (target - r->gate_gain);
		x[0] *= r->gate_gain;
		x[1] *= r->gate_gain;
		// Ping-pong: the mono input enters the left line, each line feeds the other.
		uint32_t rp = r->pos >= d ? r->pos - d : r->pos + CC_VIBE_DELAY - d;
		const float dl = r->buf[0][rp], dr = r->buf[1][rp];
		r->fb_l += fbl * (dr - r->fb_l);
		r->fb_r += fbl * (dl - r->fb_r);
		r->buf[0][r->pos] = cc_flush(0.5f * (x[0] + x[1]) + r->fb_l * fb);
		r->buf[1][r->pos] = cc_flush(r->fb_r * fb);
		r->pos = r->pos + 1 == CC_VIBE_DELAY ? 0 : r->pos + 1;
		l[i] = x[0] + dl * mix;
		rr[i] = x[1] + dr * mix;
	}
	for (int c = 0; c < 2; c++) {
		cc_svf_flush(&r->hp[c]);
		cc_svf_flush(&r->notch[c]);
		cc_svf_flush(&r->pres[c]);
	}
	r->fb_l = cc_flush(r->fb_l);
	r->fb_r = cc_flush(r->fb_r);
	r->gate_env = cc_flush(r->gate_env);
}

static void process_warm(cc_vibe_rack_t *r, float *l, float *rr, uint32_t n, const cc_vibe_ctx_t *ctx)
{
	const float dcc = cc_onepole_coef(10.0f);
	for (uint32_t i = 0; i < n; i++) {
		float x[2] = { l[i], rr[i] };
		if (ctx->duck) {
			const float g = 1.0f - ctx->duck_depth * ctx->duck[i];
			x[0] *= g;
			x[1] *= g;
		}
		if (ctx->warm_lp) {
			x[0] = cc_svf_lp(&r->lp[0], x[0]);
			x[1] = cc_svf_lp(&r->lp[1], x[1]);
		}
		// Tube: even-harmonic asymmetry (x^2 term) into a soft clip, unity small-signal gain;
		// the x^2 term's DC is removed by a 10 Hz high-pass.
		for (int c = 0; c < 2; c++) {
			const float t = cc_softclip(x[c] * 1.6f + 0.12f * x[c] * x[c]) * 0.625f;
			float *dc = c ? &r->dc_r : &r->dc_l;
			*dc += dcc * (t - *dc);
			x[c] = t - *dc;
		}
		l[i] = x[0];
		rr[i] = x[1];
	}
	cc_svf_flush(&r->lp[0]);
	cc_svf_flush(&r->lp[1]);
	r->dc_l = cc_flush(r->dc_l);
	r->dc_r = cc_flush(r->dc_r);
}

void cc_vibe_rack_process(cc_vibe_rack_t *r, float *l, float *rr, uint32_t n, const cc_vibe_ctx_t *ctx)
{
	switch (r->vibe) {
	case CC_VIBE_LOFI_TAPE:
		process_tape(r, l, rr, n);
		break;
	case CC_VIBE_COLD_STERILE:
		process_sterile(r, l, rr, n, ctx);
		break;
	case CC_VIBE_WARM_FRENCH:
		process_warm(r, l, rr, n, ctx);
		break;
	default:
		break; // NONE: bit-transparent bypass
	}
}
