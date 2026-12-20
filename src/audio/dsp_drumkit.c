// ColdChromeBox360 - drum-kit layer and SYNTH-kit FM percussion (dsp_audio). See dsp_drumkit.h.
#include "dsp_drumkit.h"

#include "../sequencer/pattern.h"
#include "../sequencer/song.h"

static const char *const k_voice_names[CC_DRUM_VOICE_COUNT] = {
	"KICK", "SNARE", "CLAP", "CLOSED HAT", "OPEN HAT", "COWBELL", "LOW TOM", "MID TOM", "HIGH TOM", "CYMBAL", "RIM",
};

const char *cc_drum_voice_name(cc_drum_voice_t v)
{
	return (unsigned)v < CC_DRUM_VOICE_COUNT ? k_voice_names[v] : "?";
}

// Voice choices per drum track; the middle entry is the track's own voice so 0.5 (the default)
// selects it.
static const uint8_t k_voice_choices[CC_DRUMKIT_TRACKS][CC_DRUMKIT_VOICE_CHOICES] = {
	{ CC_DRUM_TOM_LO, CC_DRUM_KICK, CC_DRUM_TOM_HI },
	{ CC_DRUM_RIM, CC_DRUM_SNARE, CC_DRUM_TOM_MID },
	{ CC_DRUM_COWBELL, CC_DRUM_CLAP, CC_DRUM_RIM },
	{ CC_DRUM_RIM, CC_DRUM_CHAT, CC_DRUM_COWBELL },
	{ CC_DRUM_COWBELL, CC_DRUM_OHAT, CC_DRUM_CYMBAL },
};

cc_drum_voice_t cc_drumkit_voice_for(uint8_t role, float voice_param)
{
	if (role >= CC_DRUMKIT_TRACKS)
		return CC_DRUM_KICK;
	return (cc_drum_voice_t)k_voice_choices[role][cc_map_choice(cc_param_sane(voice_param, 0.5f), CC_DRUMKIT_VOICE_CHOICES)];
}

// --- SYNTH kit: FM percussion ---------------------------------------------------------------------

void cc_fmdrum_init(cc_fmdrum_t *d, cc_drum_voice_t voice, uint32_t seed)
{
	cc_dsp_tables_init();
	memset(d, 0, sizeof *d);
	for (uint32_t i = 0; i < CC_DP_COUNT; i++)
		d->p[i] = 0.5f;
	d->voice = (uint8_t)voice;
	d->noise_state = (seed % CC_NOISE_A) | (((seed >> 16) % CC_NOISE_B) << 16);
	d->choke_mul = 1.0f;
}

void cc_fmdrum_trigger(cc_fmdrum_t *d, const cc_drum_hit_t *hit)
{
	const float *p = d->p;
	const float accent = hit->accent ? 1.0f + 3.0f * p[CC_DP_ACCENT] : 1.0f;
	d->level = hit->vel * 2.0f * p[CC_DP_LEVEL] * accent;
	d->choke_mul = 1.0f;
	d->ctl = 0;
	d->click = p[CC_DP_SNAP];
	d->click_mul = cc_decay_mul(0.003f);
	d->amp = 1.0f;
	d->amp2 = 0.0f;
	d->amp2_mul = 0.0f;
	d->cph = 0.0f;
	d->mph = 0.0f;
	d->penv = 1.0f;
	const float penv_s = cc_map_exp(p[CC_DP_PENV_DECAY], 0.004f, 0.15f);
	d->penv_mul16 = cc_exp2f(-1.44269504f * (float)CC_DSP_CONTROL / (penv_s * (float)CC_DSP_RATE));
	d->index = p[CC_DP_VARIANT] * 8.0f;
	const float tune = cc_exp2f(hit->pitch * (1.0f / 12.0f));
	const float spread = cc_map_exp(p[CC_DP_TUNING], 0.6f, 1.6f) * tune;
	d->penv_depth = 0.0f;

	switch ((cc_drum_voice_t)d->voice) {
	case CC_DRUM_KICK:
		d->base_hz = cc_map_exp(p[CC_DP_TUNING], 35.0f, 100.0f) * tune;
		d->ratio = 1.0f;
		d->index *= 0.5f;
		d->penv_depth = cc_map_lin(p[CC_DP_PENV_DEPTH], 0.0f, 5.0f);
		d->amp_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.08f, 1.5f));
		break;
	case CC_DRUM_TOM_LO:
	case CC_DRUM_TOM_MID:
	case CC_DRUM_TOM_HI:
		d->base_hz = (d->voice == CC_DRUM_TOM_LO ? 95.0f : d->voice == CC_DRUM_TOM_MID ? 140.0f : 200.0f) * spread;
		d->ratio = 1.0f;
		d->index *= 0.4f;
		d->penv_depth = p[CC_DP_PENV_DEPTH];
		d->amp_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.1f, 1.0f));
		break;
	case CC_DRUM_SNARE:
		d->base_hz = 200.0f * spread;
		d->ratio = 1.47f;
		d->index *= 0.5f;
		d->penv_depth = 0.5f * p[CC_DP_PENV_DEPTH];
		d->amp_mul = cc_decay_mul(0.1f);
		d->amp2 = 1.0f;
		d->amp2_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.05f, 0.5f));
		cc_svf_set(&d->f1, cc_map_exp(p[CC_DP_TONE], 1000.0f, 9000.0f), 0.8f);
		break;
	case CC_DRUM_CLAP:
		cc_clap_env_start(&d->clap, 3, 0.011f, 0.005f, cc_map_exp(p[CC_DP_DECAY], 0.06f, 0.6f));
		d->sweep = cc_map_exp(p[CC_DP_TONE], 1500.0f, 6000.0f);
		d->sweep_mul = cc_exp2f(-1.44269504f * (float)CC_DSP_CONTROL / (0.05f * (float)CC_DSP_RATE));
		d->amp_mul = 1.0f;
		break;
	case CC_DRUM_CHAT:
	case CC_DRUM_OHAT:
	case CC_DRUM_CYMBAL:
		d->base_hz = 3200.0f * cc_map_exp(p[CC_DP_TUNING], 0.7f, 1.4f) * tune;
		d->ratio = 1.4142f;
		d->index = 3.0f + d->index;
		d->amp_mul = cc_decay_mul(d->voice == CC_DRUM_CHAT ? cc_map_exp(p[CC_DP_DECAY], 0.015f, 0.15f)
				: d->voice == CC_DRUM_OHAT ? cc_map_exp(p[CC_DP_DECAY], 0.12f, 1.2f)
							   : cc_map_exp(p[CC_DP_DECAY], 0.5f, 3.5f));
		cc_svf_set(&d->f1, cc_map_exp(p[CC_DP_TONE], 5000.0f, 12000.0f), 0.707f);
		break;
	case CC_DRUM_COWBELL:
		d->base_hz = 560.0f * cc_map_exp(p[CC_DP_TUNING], 0.8f, 1.25f) * tune;
		d->ratio = 1.5f;
		d->index = 1.0f + d->index * 0.25f;
		d->amp_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.08f, 0.5f));
		break;
	case CC_DRUM_RIM:
	default:
		d->base_hz = 1700.0f * spread;
		d->ratio = 0.5f;
		d->index = 1.5f + d->index * 0.25f;
		d->amp_mul = cc_decay_mul(cc_map_exp(p[CC_DP_DECAY], 0.01f, 0.06f));
		break;
	}
	cc_svf_set(&d->f2, 120.0f, 0.707f); // DC/rumble guard on the FM output
	d->active = true;
}

void cc_fmdrum_choke(cc_fmdrum_t *d)
{
	if (d->active)
		d->choke_mul = cc_decay_mul(0.006f);
}

static void fm_control(cc_fmdrum_t *d)
{
	const float hz = d->base_hz * (1.0f + d->penv_depth * d->penv);
	d->cdt = cc_clampf(hz * CC_DSP_INV_RATE, 0.0f, 0.45f);
	d->mdt = cc_clampf(hz * d->ratio * CC_DSP_INV_RATE, 0.0f, 0.45f);
	d->penv = cc_flush(d->penv * d->penv_mul16);
	if (d->voice == CC_DRUM_CLAP) {
		d->sweep = d->sweep * d->sweep_mul + 900.0f * (1.0f - d->sweep_mul);
		cc_svf_set(&d->f1, d->sweep, 4.0f);
	}
}

static void fm_chunk(cc_fmdrum_t *d, float *out, uint32_t n)
{
	const float lvl = d->level;
	const float cm = d->choke_mul;
	const float dr = d->p[CC_DP_DRIVE];
	const float g = 1.0f + 8.0f * dr * dr;
	float amp = d->amp, amp2 = d->amp2, click = d->click;
	const float am = d->amp_mul * cm, am2 = d->amp2_mul * cm, ckm = d->click_mul;
	// The modulation index follows the pitch envelope: bright strike, pure tail.
	const float idx = d->index * (0.25f + 0.75f * d->penv) * (1.0f / (2.0f * CC_DSP_PI));
	float cph = d->cph, mph = d->mph;
	uint32_t *ns = &d->noise_state;
	const float nmix = d->p[CC_DP_NOISE];
	const uint8_t v = d->voice;
	for (uint32_t i = 0; i < n; i++) {
		float x;
		if (v == CC_DRUM_CLAP) {
			x = cc_svf_bp(&d->f1, cc_noise(ns)) * cc_clap_env_tick(&d->clap) * amp * 2.0f;
			amp *= cm;
		} else {
			const float m = cc_sin_turn(mph) * idx;
			float s = cc_sin_turn(cph + m) * amp;
			if (v == CC_DRUM_SNARE)
				s = s * (1.0f - 0.5f * nmix) + cc_svf_hp(&d->f1, cc_noise(ns)) * amp2 * 1.4f * nmix;
			else if (v == CC_DRUM_CHAT || v == CC_DRUM_OHAT || v == CC_DRUM_CYMBAL)
				s = cc_svf_hp(&d->f1, s * (1.0f - nmix) + cc_noise(ns) * amp * nmix) * 1.6f;
			x = s + click * cc_noise(ns) * 0.4f;
			cph += d->cdt;
			if (cph >= 1.0f)
				cph -= 1.0f;
			mph += d->mdt;
			if (mph >= 1.0f)
				mph -= 1.0f;
			amp *= am;
			amp2 *= am2;
		}
		click *= ckm;
		x = cc_softclip(x * g);
		out[i] += cc_svf_hp(&d->f2, x) * lvl * 0.75f;
	}
	d->cph = cph;
	d->mph = mph;
	d->amp = cc_flush(amp);
	d->amp2 = cc_flush(amp2);
	d->click = cc_flush(click);
}

static float voice_level(const cc_fmdrum_t *d)
{
	if (d->voice == CC_DRUM_CLAP) {
		const bool bursting = d->clap.t < d->clap.spacing * d->clap.bursts;
		return bursting ? 1.0f : (d->clap.burst + d->clap.tail) * d->amp;
	}
	return d->amp + d->amp2 + d->click;
}

void cc_fmdrum_render(cc_fmdrum_t *d, float *out, uint32_t n)
{
	if (!d->active)
		return;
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
			fm_control(d);
			d->ctl = CC_DSP_CONTROL;
		}
		uint32_t m = n - i;
		if (m > d->ctl)
			m = d->ctl;
		fm_chunk(d, out + i, m);
		i += m;
		d->ctl -= m;
	}
	cc_svf_flush(&d->f1);
	cc_svf_flush(&d->f2);
}

// --- Kit layer -----------------------------------------------------------------------------------

void cc_drumkit_init(cc_drumkit_t *k, uint8_t role, uint8_t root_note)
{
	memset(k, 0, sizeof *k);
	k->role = role < CC_DRUMKIT_TRACKS ? role : 0;
	k->root_note = root_note;
	k->kit = CC_KIT_808;
	for (uint32_t i = 0; i < CC_DP_COUNT; i++)
		k->p[i] = 0.5f;
	k->voice = (uint8_t)cc_drumkit_voice_for(k->role, 0.5f);
	const uint32_t seed = 0x9E3779B9u * (uint32_t)(role + 1);
	cc_808_init(&k->d808, (cc_drum_voice_t)k->voice, seed);
	cc_909_init(&k->d909, (cc_drum_voice_t)k->voice, seed ^ 0x5bd1e995u);
	cc_fmdrum_init(&k->fm, (cc_drum_voice_t)k->voice, seed ^ 0x27d4eb2fu);
	cc_sample_voice_init(&k->smp);
	k->g808 = 1.0f;
	k->g909 = 1.0f;
}

void cc_drumkit_set_kit(cc_drumkit_t *k, uint8_t kit)
{
	k->kit = kit < CC_KIT_COUNT ? kit : CC_KIT_808;
}

void cc_drumkit_set_param(cc_drumkit_t *k, uint32_t index, float value)
{
	if (index >= CC_DP_COUNT)
		return;
	const float v = cc_param_sane(value, 0.5f);
	k->p[index] = v;
	cc_808_set_param(&k->d808, index, v);
	cc_909_set_param(&k->d909, index, v);
	k->fm.p[index] = v;
}

void cc_drumkit_set_sample(cc_drumkit_t *k, const cc_sample_t *sample)
{
	if (k->sample != sample && k->smp.sample != sample)
		cc_sample_voice_stop(&k->smp); // never read a buffer that is being replaced
	k->sample = sample;
}

static void play_sample(cc_drumkit_t *k, const cc_drum_hit_t *hit)
{
	const cc_sample_t *s = k->sample;
	if (!s || !s->data || s->frames < 2) {
		cc_sample_voice_stop(&k->smp);
		return;
	}
	const float *p = k->p;
	const float semis = cc_map_lin(p[CC_DP_TUNING], -24.0f, 24.0f) + hit->pitch;
	const float start_f = p[CC_DP_START] > 0.5f ? (p[CC_DP_START] - 0.5f) : 0.0f;          // 0..0.5
	const float end_f = p[CC_DP_VARIANT] < 0.5f ? 0.02f + p[CC_DP_VARIANT] * 1.96f : 1.0f; // 0.02..1
	uint32_t start = (uint32_t)(start_f * (float)s->frames);
	uint32_t end = (uint32_t)(end_f * (float)s->frames);
	if (end <= start + 2)
		end = start + 2 < s->frames ? start + 2 : s->frames;
	const float decay = p[CC_DP_DECAY] < 0.5f ? cc_map_exp(p[CC_DP_DECAY] * 2.0f, 0.03f, 2.0f) : 0.0f;
	const float accent = hit->accent ? 1.0f + 3.0f * p[CC_DP_ACCENT] : 1.0f;
	cc_sample_voice_play(&k->smp, s, semis, start, end, p[CC_DP_HYBRID] > 0.75f, hit->vel * 2.0f * p[CC_DP_LEVEL] * accent,
		decay);
}

void cc_drumkit_note_on(cc_drumkit_t *k, uint8_t note, uint8_t velocity, uint8_t flags)
{
	if (velocity == 0)
		return;
	const cc_drum_voice_t voice = cc_drumkit_voice_for(k->role, k->p[CC_DP_VOICE]);
	if ((uint8_t)voice != k->voice) {
		k->voice = (uint8_t)voice;
		cc_808_set_voice(&k->d808, voice);
		cc_909_set_voice(&k->d909, voice);
		k->fm.voice = (uint8_t)voice;
		k->fm.active = false;
	}
	cc_drum_hit_t hit = {
		.pitch = cc_clampf((float)note - (float)k->root_note, -36.0f, 36.0f),
		.vel = cc_vel_gain(velocity),
		.accent = (flags & CC_STEP_ACCENT) != 0,
		.slide = (flags & CC_STEP_SLIDE) != 0,
	};
	switch (k->kit) {
	case CC_KIT_909:
		cc_909_trigger(&k->d909, &hit);
		break;
	case CC_KIT_HYBRID: {
		// Equal-power-ish crossfade so the blend never dips in the middle.
		const float b = k->p[CC_DP_HYBRID];
		k->g808 = cc_cos_turn(b * 0.25f) * 1.1f;
		k->g909 = cc_sin_turn(b * 0.25f) * 1.1f;
		cc_808_trigger(&k->d808, &hit);
		cc_909_trigger(&k->d909, &hit);
		break;
	}
	case CC_KIT_SYNTH:
		cc_fmdrum_trigger(&k->fm, &hit);
		break;
	case CC_KIT_USER_WAV:
		play_sample(k, &hit);
		break;
	case CC_KIT_808:
	default:
		cc_808_trigger(&k->d808, &hit);
		break;
	}
	if (k->kit != CC_KIT_HYBRID) {
		k->g808 = 1.0f;
		k->g909 = 1.0f;
	}
}

void cc_drumkit_note_off(cc_drumkit_t *k)
{
	if (k->smp.active && k->smp.loop)
		cc_sample_voice_release(&k->smp);
}

void cc_drumkit_choke(cc_drumkit_t *k)
{
	if (k->voice != CC_DRUM_OHAT)
		return;
	cc_808_choke(&k->d808);
	cc_909_choke(&k->d909);
	cc_fmdrum_choke(&k->fm);
	if (k->smp.active)
		cc_sample_voice_release(&k->smp);
}

void cc_drumkit_panic(cc_drumkit_t *k)
{
	k->d808.active = false;
	k->d909.active = false;
	k->fm.active = false;
	cc_sample_voice_stop(&k->smp);
}

bool cc_drumkit_active(const cc_drumkit_t *k)
{
	return k->d808.active || k->d909.active || k->fm.active || k->smp.active;
}

void cc_drumkit_render(cc_drumkit_t *k, float *l, float *r, uint32_t n)
{
	if (n > CC_DRUMKIT_MAX_FRAMES)
		n = CC_DRUMKIT_MAX_FRAMES;
	if (!cc_drumkit_active(k))
		return;
	float mono[CC_DRUMKIT_MAX_FRAMES];
	float tmp[CC_DRUMKIT_MAX_FRAMES];
	memset(mono, 0, n * sizeof *mono);
	if (k->d808.active) {
		if (k->g808 == 1.0f) {
			cc_808_render(&k->d808, mono, n);
		} else {
			memset(tmp, 0, n * sizeof *tmp);
			cc_808_render(&k->d808, tmp, n);
			for (uint32_t i = 0; i < n; i++)
				mono[i] += tmp[i] * k->g808;
		}
	}
	if (k->d909.active) {
		if (k->g909 == 1.0f) {
			cc_909_render(&k->d909, mono, n);
		} else {
			memset(tmp, 0, n * sizeof *tmp);
			cc_909_render(&k->d909, tmp, n);
			for (uint32_t i = 0; i < n; i++)
				mono[i] += tmp[i] * k->g909;
		}
	}
	cc_fmdrum_render(&k->fm, mono, n);
	for (uint32_t i = 0; i < n; i++) {
		l[i] += mono[i];
		r[i] += mono[i];
	}
	cc_sample_voice_render(&k->smp, l, r, n); // samples may be stereo
}

void cc_drumkit_flush(cc_drumkit_t *k)
{
	cc_808_flush(&k->d808);
	cc_909_flush(&k->d909);
}
