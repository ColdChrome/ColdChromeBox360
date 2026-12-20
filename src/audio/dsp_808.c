// ColdChromeBox360 - TR-808 clone (dsp_audio). See dsp_808.h for the voice models and units.
#include "dsp_808.h"

// The six square-wave oscillators of the 808's metal section (service-manual frequencies).
static const float k_metal_hz[6] = { 205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f };
static const float k_cowbell_hz[6] = { 540.0f, 800.0f, 0.0f, 0.0f, 0.0f, 0.0f };

bool cc_dsp808_init(void)
{
	return true;
}

void cc_808_init(cc_808_t *d, cc_drum_voice_t voice, uint32_t seed)
{
	cc_dsp_tables_init();
	memset(d, 0, sizeof *d);
	for (uint32_t i = 0; i < CC_DP_COUNT; i++)
		d->p[i] = 0.5f;
	d->voice = (uint8_t)voice;
	d->noise_state = (seed % CC_NOISE_A) | (((seed >> 16) % CC_NOISE_B) << 16);
	d->choke_mul = 1.0f;
}

void cc_808_set_voice(cc_808_t *d, cc_drum_voice_t voice)
{
	if (d->voice != (uint8_t)voice) {
		d->voice = (uint8_t)voice;
		d->active = false;
	}
}

void cc_808_set_param(cc_808_t *d, uint32_t index, float value)
{
	if (index < CC_DP_COUNT)
		d->p[index] = cc_param_sane(value, 0.5f);
}

static bool is_kick_like(uint8_t v)
{
	return v == CC_DRUM_KICK || v == CC_DRUM_TOM_LO || v == CC_DRUM_TOM_MID || v == CC_DRUM_TOM_HI;
}

// Output filter. Kicks/toms: a lowpass swept 40 Hz..16 kHz. Everything else: a DJ-style filter,
// 0.5 = bypass, below = lowpass down to 400 Hz, above = highpass up to 4 kHz.
static void setup_vcf(cc_808_t *d)
{
	const float c = d->p[CC_DP_CUTOFF];
	d->vcf_on = false;
	if (is_kick_like(d->voice)) {
		if (c < 0.98f) {
			cc_svf_set(&d->vcf, cc_map_exp(c, 40.0f, 16000.0f), 0.707f);
			d->vcf_on = true;
		}
	} else if (c < 0.47f || c > 0.53f) {
		const float hz = c < 0.5f ? cc_map_exp(c * 2.0f, 400.0f, 20000.0f) : cc_map_exp((c - 0.5f) * 2.0f, 20.0f, 4000.0f);
		cc_svf_set(&d->vcf, hz, 0.707f);
		d->vcf_on = true;
	}
}

void cc_808_trigger(cc_808_t *d, const cc_drum_hit_t *hit)
{
	const float *p = d->p;
	const bool was_active = d->active;
	const float accent = hit->accent ? 1.0f + 3.0f * p[CC_DP_ACCENT] : 1.0f;
	d->level = hit->vel * 2.0f * p[CC_DP_LEVEL] * accent;
	d->choked = false;
	d->choke_mul = 1.0f;
	d->ctl = 0; // control tick on the first sample
	d->click = p[CC_DP_SNAP] * (hit->accent ? 1.0f + p[CC_DP_ACCENT] : 1.0f);
	d->click_mul = cc_decay_mul(0.004f);
	d->amp2 = 0.0f;
	d->amp2_mul = 0.0f;
	const float tune = cc_exp2f(hit->pitch * (1.0f / 12.0f));
	const float penv_s = cc_map_exp(p[CC_DP_PENV_DECAY], 0.004f, 0.2f);
	d->penv = 1.0f;
	// e-folds every penv_s; stepped once per control tick.
	d->penv_mul16 = cc_exp2f(-1.44269504f * (float)CC_DSP_CONTROL / (penv_s * (float)CC_DSP_RATE));
	const float reso = 0.6f + 0.8f * p[CC_DP_RESONANCE];
	const float spread = cc_map_exp(p[CC_DP_TUNING], 0.6f, 1.6f);
	const float metal_ratio = cc_map_exp(p[CC_DP_TUNING], 0.7f, 1.4f) * tune;

	switch ((cc_drum_voice_t)d->voice) {
	case CC_DRUM_KICK: {
		const float hz = cc_map_exp(p[CC_DP_TUNING], 30.0f, 110.0f) * tune;
		d->target_hz = hz;
		if (hit->slide && was_active) {
			d->glide_coef = cc_smooth_coef(0.08f / (float)CC_DSP_CONTROL); // per control tick
		} else {
			d->base_hz = hz;
			d->glide_coef = 1.0f;
			cc_reso_strike(&d->r1, 1.0f);
		}
		d->penv_depth = cc_map_lin(p[CC_DP_PENV_DEPTH], 0.0f, 3.0f) * (hit->accent ? 1.0f + 0.5f * p[CC_DP_ACCENT] : 1.0f);
		if (hit->slide && was_active)
			d->penv = 0.0f; // a slide keeps the pitch line smooth: no new thump
		d->amp = 1.0f;
		d->amp_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.05f, 2.0f) * reso);
		break;
	}
	case CC_DRUM_SNARE:
		d->base_hz = d->target_hz = 180.0f * spread * tune;
		d->glide_coef = 1.0f;
		d->penv_depth = 0.25f * p[CC_DP_PENV_DEPTH];
		cc_reso_strike(&d->r1, 1.0f);
		cc_reso_strike(&d->r2, 1.0f);
		d->amp = 1.0f;
		d->amp_mul = cc_decay_mul(0.11f * reso * (0.5f + p[CC_DP_DECAY]));
		d->amp2 = 1.0f;
		d->amp2_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.04f, 0.5f));
		cc_svf_set(&d->f1, cc_map_exp(p[CC_DP_TONE], 1500.0f, 12000.0f), 0.6f);
		break;
	case CC_DRUM_CLAP:
		cc_clap_env_start(&d->clap, 3, 0.0105f, 0.0045f, cc_map_exp(p[CC_DP_DECAY], 0.06f, 0.6f));
		cc_svf_set(&d->f1, cc_map_exp(p[CC_DP_TONE], 600.0f, 3000.0f), cc_map_lin(p[CC_DP_RESONANCE], 0.7f, 3.0f));
		d->amp = 1.0f;
		d->amp_mul = 1.0f;
		break;
	case CC_DRUM_CHAT:
	case CC_DRUM_OHAT: {
		cc_metal_set(&d->metal, k_metal_hz, metal_ratio);
		cc_svf_set(&d->f1, 7100.0f * metal_ratio, 1.5f);
		cc_svf_set(&d->f2, cc_map_exp(p[CC_DP_TONE], 4000.0f, 12000.0f), 0.707f);
		d->amp = 1.0f;
		const float dec = d->voice == CC_DRUM_CHAT ? cc_map_exp(p[CC_DP_DECAY], 0.015f, 0.15f)
							   : cc_map_exp(p[CC_DP_DECAY], 0.12f, 1.2f);
		d->amp_mul = cc_decay_mul(dec);
		break;
	}
	case CC_DRUM_COWBELL:
		cc_metal_set(&d->metal, k_cowbell_hz, cc_map_exp(p[CC_DP_TUNING], 0.8f, 1.25f) * tune);
		cc_svf_set(&d->f1, cc_map_exp(p[CC_DP_TONE], 700.0f, 2400.0f), 1.2f);
		d->amp = 0.7f;
		d->amp_mul = cc_decay_mul(0.03f);
		d->amp2 = 0.3f;
		d->amp2_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.1f, 0.6f));
		break;
	case CC_DRUM_TOM_LO:
	case CC_DRUM_TOM_MID:
	case CC_DRUM_TOM_HI: {
		const float base = d->voice == CC_DRUM_TOM_LO ? 90.0f : (d->voice == CC_DRUM_TOM_MID ? 130.0f : 190.0f);
		d->base_hz = d->target_hz = base * spread * tune;
		d->glide_coef = 1.0f;
		d->penv_depth = 0.3f * p[CC_DP_PENV_DEPTH] * 2.0f;
		cc_reso_strike(&d->r1, 1.0f);
		d->amp = 1.0f;
		d->amp_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.1f, 1.0f) * reso);
		d->amp2 = 0.15f;
		d->amp2_mul = cc_decay_mul(0.03f);
		cc_svf_set(&d->f1, 1500.0f, 0.707f);
		break;
	}
	case CC_DRUM_CYMBAL:
		cc_metal_set(&d->metal, k_metal_hz, metal_ratio);
		cc_svf_set(&d->f1, 3440.0f * metal_ratio, 1.2f);
		cc_svf_set(&d->f2, 7100.0f * metal_ratio, 1.2f);
		cc_svf_set(&d->f3, cc_map_exp(p[CC_DP_TONE], 6000.0f, 12000.0f), 0.707f);
		d->amp = 1.0f;
		d->amp_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.4f, 3.0f) * 0.3f);
		d->amp2 = 1.0f;
		d->amp2_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.4f, 3.0f));
		break;
	case CC_DRUM_RIM:
	default:
		cc_reso_set(&d->r1, 1700.0f * spread * tune);
		cc_reso_set(&d->r2, 480.0f * spread * tune);
		cc_reso_strike(&d->r1, 1.0f);
		cc_reso_strike(&d->r2, 0.6f);
		cc_svf_set(&d->f1, 300.0f, 0.707f);
		d->amp = 1.0f;
		d->amp_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.015f, 0.08f));
		break;
	}
	// Only these voices mix the trigger click; the rest must not hold the voice open with it.
	if (d->voice != CC_DRUM_KICK && d->voice != CC_DRUM_SNARE && !is_kick_like(d->voice))
		d->click = 0.0f;
	setup_vcf(d);
	d->active = true;
}

void cc_808_choke(cc_808_t *d)
{
	if (!d->active)
		return;
	d->choked = true;
	d->choke_mul = cc_decay_mul(0.006f);
}

// Pitch tracking for the resonator voices, once per control tick.
static void control_tick(cc_808_t *d)
{
	switch ((cc_drum_voice_t)d->voice) {
	case CC_DRUM_KICK:
	case CC_DRUM_SNARE:
	case CC_DRUM_TOM_LO:
	case CC_DRUM_TOM_MID:
	case CC_DRUM_TOM_HI: {
		d->base_hz += (d->target_hz - d->base_hz) * d->glide_coef;
		const float hz = d->base_hz * (1.0f + d->penv_depth * d->penv);
		cc_reso_set(&d->r1, hz);
		if (d->voice == CC_DRUM_SNARE)
			cc_reso_set(&d->r2, hz * (330.0f / 180.0f));
		d->penv = cc_flush(d->penv * d->penv_mul16);
		break;
	}
	default:
		break;
	}
}

static float drive_gain(const cc_808_t *d)
{
	const float x = d->p[CC_DP_DRIVE];
	return 1.0f + 8.0f * x * x;
}

static void render_chunk(cc_808_t *d, float *out, uint32_t n)
{
	const float lvl = d->level;
	const float cm = d->choke_mul;
	const float g = drive_gain(d);
	const bool drive = g > 1.05f;
	float amp = d->amp, amp2 = d->amp2, click = d->click;
	const float am = d->amp_mul * cm, am2 = d->amp2_mul * cm, ckm = d->click_mul;
	uint32_t *ns = &d->noise_state;

	switch ((cc_drum_voice_t)d->voice) {
	case CC_DRUM_KICK: {
		const float tone = d->p[CC_DP_TONE];
		for (uint32_t i = 0; i < n; i++) {
			const float s = cc_reso_tick(&d->r1);
			// Tone: odd-harmonic shaping of the body (the 808's tone pot brightens the ring).
			float x = (s + tone * (cc_softclip(1.4f * s) - 0.82f * s) * 2.0f) * amp;
			x += click * (0.6f + 0.4f * cc_noise(ns));
			if (drive)
				x = cc_softclip(x * g);
			if (d->vcf_on)
				x = cc_svf_lp(&d->vcf, x);
			out[i] += x * lvl * 0.8f;
			amp *= am;
			click *= ckm;
		}
		break;
	}
	case CC_DRUM_SNARE: {
		const float mix = d->p[CC_DP_NOISE];
		const float tone_g = 1.0f - 0.6f * mix, noise_g = 1.4f * mix;
		for (uint32_t i = 0; i < n; i++) {
			const float body = (0.6f * cc_reso_tick(&d->r1) + 0.4f * cc_reso_tick(&d->r2)) * amp;
			const float nz = cc_svf_hp(&d->f1, cc_noise(ns)) * amp2;
			float x = body * tone_g + nz * noise_g + click * cc_noise(ns) * 0.5f;
			if (drive)
				x = cc_softclip(x * g);
			out[i] += x * lvl * 0.7f;
			amp *= am;
			amp2 *= am2;
			click *= ckm;
		}
		break;
	}
	case CC_DRUM_CLAP:
		for (uint32_t i = 0; i < n; i++) {
			const float e = cc_clap_env_tick(&d->clap) * amp;
			float x = cc_svf_bp(&d->f1, cc_noise(ns)) * e * 2.5f;
			if (drive)
				x = cc_softclip(x * g);
			out[i] += x * lvl;
			amp *= cm; // only a choke moves this
		}
		break;
	case CC_DRUM_CHAT:
	case CC_DRUM_OHAT: {
		const float nmix = 0.6f * d->p[CC_DP_NOISE] * d->p[CC_DP_NOISE];
		float mb[CC_DSP_CONTROL];
		cc_metal_block(&d->metal, 6, mb, n);
		for (uint32_t i = 0; i < n; i++) {
			const float m = mb[i];
			const float b = cc_svf_bp(&d->f1, m * (1.0f - nmix) + cc_noise(ns) * nmix);
			float x = cc_svf_hp(&d->f2, b) * amp * 3.0f;
			if (drive)
				x = cc_softclip(x * g);
			out[i] += x * lvl;
			amp *= am;
		}
		break;
	}
	case CC_DRUM_COWBELL: {
		float mb[CC_DSP_CONTROL];
		cc_metal_block(&d->metal, 2, mb, n);
		for (uint32_t i = 0; i < n; i++) {
			const float m = mb[i] * 3.0f;
			float x = cc_svf_bp(&d->f1, m) * (amp + amp2) * 1.5f;
			if (drive)
				x = cc_softclip(x * g);
			out[i] += x * lvl;
			amp *= am;
			amp2 *= am2;
		}
		break;
	}
	case CC_DRUM_TOM_LO:
	case CC_DRUM_TOM_MID:
	case CC_DRUM_TOM_HI:
		for (uint32_t i = 0; i < n; i++) {
			float x = cc_reso_tick(&d->r1) * amp + cc_svf_lp(&d->f1, cc_noise(ns)) * amp2 + click * 0.3f;
			if (drive)
				x = cc_softclip(x * g);
			if (d->vcf_on)
				x = cc_svf_lp(&d->vcf, x);
			out[i] += x * lvl * 0.7f;
			amp *= am;
			amp2 *= am2;
			click *= ckm;
		}
		break;
	case CC_DRUM_CYMBAL: {
		float mb[CC_DSP_CONTROL];
		cc_metal_block(&d->metal, 6, mb, n);
		for (uint32_t i = 0; i < n; i++) {
			const float m = mb[i];
			const float lo = cc_svf_bp(&d->f1, m) * amp;
			const float hi = cc_svf_hp(&d->f3, cc_svf_bp(&d->f2, m)) * amp2;
			float x = (lo * 0.6f + hi * 1.6f) * 1.8f;
			if (drive)
				x = cc_softclip(x * g);
			out[i] += x * lvl;
			amp *= am;
			amp2 *= am2;
		}
		break;
	}
	case CC_DRUM_RIM:
	default:
		for (uint32_t i = 0; i < n; i++) {
			float x = cc_svf_hp(&d->f1, cc_reso_tick(&d->r1) + cc_reso_tick(&d->r2)) * amp;
			if (drive)
				x = cc_softclip(x * g);
			out[i] += x * lvl * 0.6f;
			amp *= am;
		}
		break;
	}
	// Decaying multipliers would otherwise crawl through the denormal range for seconds.
	d->amp = cc_flush(amp);
	d->amp2 = cc_flush(amp2);
	d->click = cc_flush(click);
}

// The DJ filter on non-kick voices runs after the voice in a separate pass so the per-voice loops
// stay branch-light; kick and toms filter inline above.
static void render_vcf_pass(cc_808_t *d, float *tmp, float *out, uint32_t n)
{
	const bool hp = d->p[CC_DP_CUTOFF] > 0.5f;
	for (uint32_t i = 0; i < n; i++) {
		const cc_svf_out_t o = cc_svf_tick(&d->vcf, tmp[i]);
		out[i] += hp ? o.hp : o.lp;
	}
}

static float voice_level(const cc_808_t *d)
{
	if (d->voice == CC_DRUM_CLAP) {
		const bool bursting = d->clap.t < d->clap.spacing * d->clap.bursts;
		return bursting ? 1.0f : (d->clap.burst + d->clap.tail) * d->amp;
	}
	return d->amp + d->amp2 + d->click;
}

void cc_808_render(cc_808_t *d, float *out, uint32_t n)
{
	if (!d->active)
		return;
	const bool post_vcf = d->vcf_on && !is_kick_like(d->voice);
	float tmp[CC_DSP_CONTROL];
	uint32_t i = 0;
	while (i < n) {
		if (d->ctl == 0) {
			// Deactivate on the voice's own control grid, never at a render-call boundary: the
			// cut-off sample is then independent of how the caller chunks blocks (live and bounce
			// match bit for bit).
			if (voice_level(d) < 1.0e-5f) {
				d->active = false;
				break;
			}
			control_tick(d);
			d->ctl = CC_DSP_CONTROL;
		}
		uint32_t m = n - i;
		if (m > d->ctl)
			m = d->ctl;
		if (post_vcf) {
			memset(tmp, 0, m * sizeof *tmp);
			render_chunk(d, tmp, m);
			render_vcf_pass(d, tmp, out + i, m);
		} else {
			render_chunk(d, out + i, m);
		}
		i += m;
		d->ctl -= m;
	}
}

void cc_808_flush(cc_808_t *d)
{
	d->r1.x = cc_flush(d->r1.x);
	d->r1.y = cc_flush(d->r1.y);
	d->r2.x = cc_flush(d->r2.x);
	d->r2.y = cc_flush(d->r2.y);
	cc_svf_flush(&d->f1);
	cc_svf_flush(&d->f2);
	cc_svf_flush(&d->f3);
	cc_svf_flush(&d->vcf);
}
