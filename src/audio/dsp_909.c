// ColdChromeBox360 - TR-909 clone (dsp_audio). See dsp_909.h.
#include "dsp_909.h"

static const float k_metal_hz[6] = { 263.0f, 400.0f, 421.0f, 474.0f, 587.0f, 845.0f };
static const float k_cowbell_hz[6] = { 587.0f, 845.0f, 0.0f, 0.0f, 0.0f, 0.0f };

bool cc_dsp909_init(void)
{
	return true;
}

void cc_909_init(cc_909_t *d, cc_drum_voice_t voice, uint32_t seed)
{
	cc_dsp_tables_init();
	memset(d, 0, sizeof *d);
	for (uint32_t i = 0; i < CC_DP_COUNT; i++)
		d->p[i] = 0.5f;
	d->voice = (uint8_t)voice;
	d->noise_state = (seed % CC_NOISE_A) | (((seed >> 16) % CC_NOISE_B) << 16);
	d->choke_mul = 1.0f;
}

void cc_909_set_voice(cc_909_t *d, cc_drum_voice_t voice)
{
	if (d->voice != (uint8_t)voice) {
		d->voice = (uint8_t)voice;
		d->active = false;
	}
}

void cc_909_set_param(cc_909_t *d, uint32_t index, float value)
{
	if (index < CC_DP_COUNT)
		d->p[index] = cc_param_sane(value, 0.5f);
}

static bool is_kick_like(uint8_t v)
{
	return v == CC_DRUM_KICK || v == CC_DRUM_TOM_LO || v == CC_DRUM_TOM_MID || v == CC_DRUM_TOM_HI;
}

static void setup_vcf(cc_909_t *d)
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

// Naive triangle from a 0..1 phase. Its harmonics fall at 12 dB/octave, so at drum pitches the
// aliasing is below -70 dB and a PolyBLAMP would buy nothing audible.
static inline float tri(float ph)
{
	const float t = 4.0f * ph;
	return ph < 0.5f ? t - 1.0f : 3.0f - t;
}

void cc_909_trigger(cc_909_t *d, const cc_drum_hit_t *hit)
{
	const float *p = d->p;
	const float accent = hit->accent ? 1.0f + 3.0f * p[CC_DP_ACCENT] : 1.0f;
	d->level = hit->vel * 2.0f * p[CC_DP_LEVEL] * accent;
	d->choke_mul = 1.0f;
	d->ctl = 0;
	d->click = p[CC_DP_SNAP] * (hit->accent ? 1.0f + p[CC_DP_ACCENT] : 1.0f);
	d->click_mul = cc_decay_mul(0.003f);
	d->amp2 = 0.0f;
	d->amp2_mul = 0.0f;
	const float tune = cc_exp2f(hit->pitch * (1.0f / 12.0f));
	const float penv_s = cc_map_exp(p[CC_DP_PENV_DECAY], 0.003f, 0.08f);
	d->penv = 1.0f;
	d->penv_mul16 = cc_exp2f(-1.44269504f * (float)CC_DSP_CONTROL / (penv_s * (float)CC_DSP_RATE));
	const float stretch = 0.7f + 0.6f * p[CC_DP_RESONANCE];
	const float spread = cc_map_exp(p[CC_DP_TUNING], 0.6f, 1.6f);
	const float metal_ratio = cc_map_exp(p[CC_DP_TUNING], 0.7f, 1.4f) * tune;
	d->ph1 = 0.25f; // triangle zero crossing, rising: click-free start
	d->ph2 = 0.25f;

	switch ((cc_drum_voice_t)d->voice) {
	case CC_DRUM_KICK:
		d->base_hz = cc_map_exp(p[CC_DP_TUNING], 40.0f, 90.0f) * tune;
		d->penv_depth = cc_map_lin(p[CC_DP_PENV_DEPTH], 0.0f, 6.0f) * (hit->accent ? 1.0f + 0.3f * p[CC_DP_ACCENT] : 1.0f);
		d->amp = 1.0f;
		d->amp_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.1f, 1.5f) * stretch);
		cc_svf_set(&d->f1, cc_map_exp(p[CC_DP_TONE], 1000.0f, 12000.0f), 0.707f);
		break;
	case CC_DRUM_SNARE:
		d->base_hz = 180.0f * spread * tune;
		d->penv_depth = 0.25f * cc_map_lin(p[CC_DP_PENV_DEPTH], 0.0f, 3.0f);
		d->amp = 1.0f;
		d->amp_mul = cc_decay_mul(0.12f * stretch);
		d->amp2 = 1.0f;
		d->amp2_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.05f, 0.6f));
		cc_svf_set(&d->f1, cc_map_exp(p[CC_DP_TONE], 3000.0f, 16000.0f), 0.707f);
		cc_svf_set(&d->f2, 500.0f, 0.707f);
		break;
	case CC_DRUM_CLAP:
		cc_clap_env_start(&d->clap, 4, 0.0085f, 0.0035f, cc_map_exp(p[CC_DP_DECAY], 0.06f, 0.6f));
		cc_svf_set(&d->f1, cc_map_exp(p[CC_DP_TONE], 600.0f, 2500.0f), cc_map_lin(p[CC_DP_RESONANCE], 0.7f, 3.0f));
		d->amp = 1.0f;
		d->amp_mul = 1.0f;
		break;
	case CC_DRUM_CHAT:
	case CC_DRUM_OHAT:
	case CC_DRUM_CYMBAL: {
		cc_metal_set(&d->metal, k_metal_hz, metal_ratio);
		const bool cym = d->voice == CC_DRUM_CYMBAL;
		cc_svf_set(&d->f1, (cym ? 5000.0f : 9000.0f) * metal_ratio, 0.9f);
		cc_svf_set(&d->f2, cc_map_exp(p[CC_DP_TONE], cym ? 3000.0f : 6000.0f, 14000.0f), 0.707f);
		d->amp = 1.0f;
		float dec;
		if (d->voice == CC_DRUM_CHAT)
			dec = cc_map_exp(p[CC_DP_DECAY], 0.02f, 0.2f);
		else if (d->voice == CC_DRUM_OHAT)
			dec = cc_map_exp(p[CC_DP_DECAY], 0.15f, 1.5f);
		else
			dec = cc_map_exp(p[CC_DP_DECAY], 0.6f, 4.0f);
		d->amp_mul = cc_decay_mul(dec * stretch);
		d->click = 0.5f * p[CC_DP_SNAP];
		break;
	}
	case CC_DRUM_COWBELL:
		cc_metal_set(&d->metal, k_cowbell_hz, cc_map_exp(p[CC_DP_TUNING], 0.8f, 1.25f) * tune);
		cc_svf_set(&d->f1, cc_map_exp(p[CC_DP_TONE], 800.0f, 2600.0f), 1.2f);
		d->amp = 0.7f;
		d->amp_mul = cc_decay_mul(0.025f);
		d->amp2 = 0.3f;
		d->amp2_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.08f, 0.5f));
		break;
	case CC_DRUM_TOM_LO:
	case CC_DRUM_TOM_MID:
	case CC_DRUM_TOM_HI: {
		const float base = d->voice == CC_DRUM_TOM_LO ? 100.0f : (d->voice == CC_DRUM_TOM_MID ? 150.0f : 210.0f);
		d->base_hz = base * spread * tune;
		d->penv_depth = 0.5f * p[CC_DP_PENV_DEPTH] * 2.0f;
		d->amp = 1.0f;
		d->amp_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.1f, 1.0f) * stretch);
		d->amp2 = 0.2f;
		d->amp2_mul = cc_decay_mul(0.04f);
		cc_svf_set(&d->f1, 2500.0f, 0.707f);
		break;
	}
	case CC_DRUM_RIM:
	default:
		cc_reso_set(&d->r1, 1800.0f * spread * tune);
		cc_reso_set(&d->r2, 520.0f * spread * tune);
		cc_reso_strike(&d->r1, 1.0f);
		cc_reso_strike(&d->r2, 0.7f);
		cc_svf_set(&d->f1, 400.0f, 0.707f);
		d->amp = 1.0f;
		d->amp_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.01f, 0.06f));
		break;
	}
	if (d->voice == CC_DRUM_COWBELL || d->voice == CC_DRUM_RIM || d->voice == CC_DRUM_CLAP)
		d->click = 0.0f; // these voices do not mix the click
	setup_vcf(d);
	d->active = true;
}

void cc_909_choke(cc_909_t *d)
{
	if (d->active)
		d->choke_mul = cc_decay_mul(0.006f);
}

static void control_tick(cc_909_t *d)
{
	const float hz = d->base_hz * (1.0f + d->penv_depth * d->penv);
	d->dt1 = cc_clampf(hz * CC_DSP_INV_RATE, 0.0f, 0.45f);
	d->dt2 = cc_clampf(hz * (330.0f / 180.0f) * CC_DSP_INV_RATE, 0.0f, 0.45f);
	d->penv = cc_flush(d->penv * d->penv_mul16);
}

static void render_chunk(cc_909_t *d, float *out, uint32_t n)
{
	const float lvl = d->level;
	const float cm = d->choke_mul;
	const float dr = d->p[CC_DP_DRIVE];
	const float g = 1.0f + 10.0f * dr * dr;
	const bool drive = g > 1.05f;
	float amp = d->amp, amp2 = d->amp2, click = d->click;
	const float am = d->amp_mul * cm, am2 = d->amp2_mul * cm, ckm = d->click_mul;
	float ph1 = d->ph1, ph2 = d->ph2;
	const float dt1 = d->dt1, dt2 = d->dt2;
	uint32_t *ns = &d->noise_state;

	switch ((cc_drum_voice_t)d->voice) {
	case CC_DRUM_KICK:
		for (uint32_t i = 0; i < n; i++) {
			// Triangle into a soft shaper: the 909's sine-ish kick waveform.
			float x = cc_softclip(1.35f * tri(ph1)) * amp;
			x += click * (cc_svf_lp(&d->f1, cc_noise(ns)) * 1.2f + 0.5f);
			if (drive)
				x = cc_softclip(x * g);
			if (d->vcf_on)
				x = cc_svf_lp(&d->vcf, x);
			out[i] += x * lvl * 0.8f;
			ph1 += dt1;
			if (ph1 >= 1.0f)
				ph1 -= 1.0f;
			amp *= am;
			click *= ckm;
		}
		break;
	case CC_DRUM_SNARE: {
		const float mix = d->p[CC_DP_NOISE];
		const float tone_g = 1.0f - 0.6f * mix, noise_g = 1.5f * mix;
		for (uint32_t i = 0; i < n; i++) {
			const float body = (0.55f * tri(ph1) + 0.45f * tri(ph2)) * amp;
			const float nz = cc_svf_hp(&d->f2, cc_svf_lp(&d->f1, cc_noise(ns))) * amp2;
			float x = body * tone_g + nz * noise_g + click * cc_noise(ns) * 0.4f;
			if (drive)
				x = cc_softclip(x * g);
			out[i] += x * lvl * 0.7f;
			ph1 += dt1;
			if (ph1 >= 1.0f)
				ph1 -= 1.0f;
			ph2 += dt2;
			if (ph2 >= 1.0f)
				ph2 -= 1.0f;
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
			amp *= cm;
		}
		break;
	case CC_DRUM_CHAT:
	case CC_DRUM_OHAT:
	case CC_DRUM_CYMBAL: {
		const float nmix = d->p[CC_DP_NOISE];
		float mb[CC_DSP_CONTROL];
		cc_metal_block(&d->metal, 6, mb, n);
		for (uint32_t i = 0; i < n; i++) {
			const float m = mb[i] * (1.0f - nmix) + cc_noise(ns) * nmix;
			const float b = cc_svf_bp(&d->f1, m) * 0.6f + m * 0.4f;
			float x = cc_svf_hp(&d->f2, b) * (amp + click) * 2.4f;
			if (drive)
				x = cc_softclip(x * g);
			out[i] += x * lvl;
			amp *= am;
			click *= ckm;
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
			float x = cc_softclip(1.3f * tri(ph1)) * amp + cc_svf_lp(&d->f1, cc_noise(ns)) * amp2 + click * 0.3f;
			if (drive)
				x = cc_softclip(x * g);
			if (d->vcf_on)
				x = cc_svf_lp(&d->vcf, x);
			out[i] += x * lvl * 0.7f;
			ph1 += dt1;
			if (ph1 >= 1.0f)
				ph1 -= 1.0f;
			amp *= am;
			amp2 *= am2;
			click *= ckm;
		}
		break;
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
	d->ph1 = ph1;
	d->ph2 = ph2;
}

static float voice_level(const cc_909_t *d)
{
	if (d->voice == CC_DRUM_CLAP) {
		const bool bursting = d->clap.t < d->clap.spacing * d->clap.bursts;
		return bursting ? 1.0f : (d->clap.burst + d->clap.tail) * d->amp;
	}
	return d->amp + d->amp2 + d->click;
}

void cc_909_render(cc_909_t *d, float *out, uint32_t n)
{
	if (!d->active)
		return;
	const bool post_vcf = d->vcf_on && !is_kick_like(d->voice);
	const bool hp = d->p[CC_DP_CUTOFF] > 0.5f;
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
			for (uint32_t k = 0; k < m; k++) {
				const cc_svf_out_t o = cc_svf_tick(&d->vcf, tmp[k]);
				out[i + k] += hp ? o.hp : o.lp;
			}
		} else {
			render_chunk(d, out + i, m);
		}
		i += m;
		d->ctl -= m;
	}
}

void cc_909_flush(cc_909_t *d)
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
