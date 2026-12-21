// ColdChromeBox360 - the audio engine: sequencer -> 8 instruments -> mixer -> master FX (dsp_audio).
//
// One cc_engine_t renders a song. The live feeder owns one (audio_thread.c); the offline bounce
// owns another. Nothing here touches globals, the heap, locks or I/O, and every loop is bounded by
// the block size, the track/voice counts or a fixed queue capacity.
//
// Per sub-block of at most CC_AUDIO_BLOCK samples:
//   1. sync parameters/kits/inserts from the song when they changed;
//   2. collect events: cc_sequencer_process() + queued auditions/injected events, sorted by offset;
//   3. build the sidechain duck envelope from track 1 (kick) note-ons, sample-accurately;
//   4. render each track, splitting at its events' offsets so every note starts on its sample
//      (the OH.HAT track also splits at CH.HAT hits: the choke is sample-accurate too);
//   5. per track: insert rack -> fader x pan x mute (ramped) x sidechain -> stem + master bus;
//   6. master: vibe rack -> resonant LP macro -> tempo-synced ping-pong delay macro -> volume;
//   7. quantise to 16-bit (the one quantiser shared by live and bounce), optional analysis.
#include "audio_thread.h"

#include "dsp_common.h"

enum {
	AUDITION_GATE = CC_AUDIO_RATE * 35 / 100, // 0.35 s held for melodic auditions
	BAND_COUNT = CC_AUDIO_SPECTRUM_BANDS,
	// The analyser runs its band-passes at three rates: bands below ~1.1 kHz on a 4:1 decimated
	// signal, up to ~4.5 kHz on 2:1, the top bands at full rate. Same picture, half the cost.
	BAND_QUARTER_END = 18,
	BAND_HALF_END = 25,
};

static const float k_test_tone_hz = 440.0f;
static const float k_test_tone_gain = 0.25f; // -12 dBFS
static const float k_center_comp = 1.41421356f; // equal-power pan, unity at centre

void cc_engine_init(cc_engine_t *e)
{
	cc_dsp_tables_init();
	memset(e, 0, sizeof *e);
	cc_sequencer_init(&e->seq, CC_AUDIO_RATE);
	for (uint32_t d = 0; d < CC_DRUM_TRACKS; d++)
		cc_drumkit_init(&e->drums[d], (uint8_t)d, cc_track_info[d].root_note);
	cc_bass_init(&e->bass);
	cc_poly_init(&e->poly);
	cc_lead_init(&e->lead);
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		cc_vibe_rack_init(&e->inserts[t]);
	cc_vibe_rack_init(&e->master_rack);
	cc_sample_voice_init(&e->preview);
	e->output_gain = 1.0f;
	e->mlp_cut = 1.0f;
	e->duck_min_gain = 1.0f;
	for (uint32_t b = 0; b < BAND_COUNT; b++) {
		const float hz = 40.0f * cc_exp2f((float)b / (float)(BAND_COUNT - 1) * cc_log2f(16000.0f / 40.0f));
		const float decim = b < BAND_QUARTER_END ? 4.0f : (b < BAND_HALF_END ? 2.0f : 1.0f);
		cc_svf_set(&e->bands[b], hz * decim, 4.0f); // coefficients for the band's own rate
	}
}

// --- Transport and control (called between renders, i.e. on the rendering thread) ---------------

void cc_engine_play(cc_engine_t *e, cc_play_mode_t mode, uint32_t start)
{
	if (mode == CC_PLAY_STOPPED) {
		cc_engine_stop(e);
		return;
	}
	cc_sequencer_play(&e->seq, mode, start);
	e->arp_tick = 0.0; // the sequencer starts at tick 0; the arp clock follows it
}

void cc_engine_stop(cc_engine_t *e)
{
	cc_sequencer_stop(&e->seq);
	// Release (not cut) what is held, as a hardware sequencer's stop does.
	cc_poly_all_off(&e->poly);
	cc_bass_note_off(&e->bass, e->bass.note);
	cc_lead_note_off(&e->lead, e->lead.note); // first call ends a held arp ...
	cc_lead_note_off(&e->lead, e->lead.note); // ... second releases the sounding note
	for (uint32_t d = 0; d < CC_DRUM_TRACKS; d++)
		cc_drumkit_note_off(&e->drums[d]);
	e->pending_count = 0;
}

void cc_engine_set_live(cc_engine_t *e, const cc_live_t *live)
{
	cc_sequencer_set_live(&e->seq, live);
}

bool cc_engine_queue_event(cc_engine_t *e, const cc_seq_event_t *ev)
{
	if (e->pending_count >= CC_ENGINE_PENDING || ev->track >= CC_TRACKS) {
		e->events_dropped++;
		return false;
	}
	e->pending[e->pending_count++] = *ev;
	return true;
}

void cc_engine_audition(cc_engine_t *e, uint8_t track, uint8_t note, uint8_t velocity)
{
	const cc_seq_event_t ev = {
		.sample_offset = 0, .track = track, .note = note & 0x7F, .velocity = velocity, .gate_samples = AUDITION_GATE,
	};
	(void)cc_engine_queue_event(e, &ev);
}

void cc_engine_release(cc_engine_t *e, uint8_t track, uint8_t note)
{
	const cc_seq_event_t ev = { .sample_offset = 0, .track = track, .note = note & 0x7F, .velocity = 0 };
	(void)cc_engine_queue_event(e, &ev);
}

void cc_engine_panic(cc_engine_t *e)
{
	cc_sequencer_stop(&e->seq);
	for (uint32_t d = 0; d < CC_DRUM_TRACKS; d++)
		cc_drumkit_panic(&e->drums[d]);
	cc_bass_panic(&e->bass);
	cc_poly_panic(&e->poly);
	cc_lead_panic(&e->lead);
	e->pending_count = 0;
	cc_sample_voice_stop(&e->preview);
	e->test_tone = false;
	e->duck_env = 0.0f;
	e->duck_hold = 0;
	// Echoes and tape wobble are "audio" too: clear every line so silence is immediate.
	memset(e->mdelay, 0, sizeof e->mdelay);
	e->mdelay_fb[0] = e->mdelay_fb[1] = 0.0f;
	for (uint32_t t = 0; t < CC_TRACKS; t++) {
		const uint8_t v = e->inserts[t].vibe;
		if (v != CC_VIBE_NONE) {
			cc_vibe_rack_set(&e->inserts[t], CC_VIBE_NONE);
			cc_vibe_rack_set(&e->inserts[t], v);
		}
	}
	const uint8_t mv = e->master_rack.vibe;
	if (mv != CC_VIBE_NONE) {
		cc_vibe_rack_set(&e->master_rack, CC_VIBE_NONE);
		cc_vibe_rack_set(&e->master_rack, mv);
	}
	memset(e->mlp, 0, sizeof e->mlp);
}

void cc_engine_set_test_tone(cc_engine_t *e, bool on)
{
	e->test_tone = on;
}

void cc_engine_set_sample(cc_engine_t *e, uint32_t slot, const cc_sample_t *sample)
{
	if (slot >= CC_SAMPLER_SLOTS)
		return;
	if (e->preview.active && e->preview.sample == e->samples[slot])
		cc_sample_voice_stop(&e->preview); // its memory goes back to the loader after this block
	e->samples[slot] = sample;
	e->cache_valid = false; // re-resolve every track's slot pointer next block
}

void cc_engine_command(cc_engine_t *e, const cc_audio_cmd_t *cmd)
{
	switch ((cc_audio_cmd_type_t)cmd->type) {
	case CC_AUDIO_CMD_NOTE_ON:
		cc_engine_audition(e, cmd->track, cmd->note, cmd->velocity);
		break;
	case CC_AUDIO_CMD_NOTE_OFF:
		cc_engine_release(e, cmd->track, cmd->note);
		break;
	case CC_AUDIO_CMD_SET_PARAM:
		if (cmd->param == CC_AUDIO_PARAM_MASTER_GAIN && cmd->value == cmd->value)
			e->output_gain = cc_clampf(cmd->value, 0.0f, 1.5f);
		break;
	case CC_AUDIO_CMD_PANIC:
		cc_engine_panic(e);
		break;
	case CC_AUDIO_CMD_TEST_TONE:
		e->test_tone = cmd->value != 0.0f;
		break;
	case CC_AUDIO_CMD_PLAY:
		cc_engine_play(e, (cc_play_mode_t)cmd->track, cmd->param);
		break;
	case CC_AUDIO_CMD_STOP:
		cc_engine_stop(e);
		break;
	case CC_AUDIO_CMD_SET_LIVE: {
		const cc_live_t live = { .mute_mask = cmd->track, .stutter = cmd->note, .fill = cmd->velocity };
		cc_engine_set_live(e, &live);
		break;
	}
	case CC_AUDIO_CMD_SET_SAMPLE:
		cc_engine_set_sample(e, cmd->param, (const cc_sample_t *)cmd->ptr);
		break;
	case CC_AUDIO_CMD_PREVIEW:
		if (cmd->param < CC_SAMPLER_SLOTS && e->samples[cmd->param])
			cc_sample_voice_play(&e->preview, e->samples[cmd->param], 0.0f, 0, 0, false, 0.8f, 0.0f);
		break;
	default:
		break;
	}
}

uint32_t cc_engine_active_voices(const cc_engine_t *e)
{
	uint32_t n = 0;
	for (uint32_t d = 0; d < CC_DRUM_TRACKS; d++) {
		const cc_drumkit_t *k = &e->drums[d];
		n += k->d808.active + k->d909.active + k->fm.active + k->smp.active;
	}
	n += cc_poly_active_voices(&e->poly);
	n += e->bass.active;
	n += e->lead.active;
	return n;
}

float cc_engine_swing_ticks(const cc_song_t *song)
{
	static const float k_amount[CC_SWING_COUNT] = {
		[CC_SWING_LINEAR] = 0.50f, [CC_SWING_MPC_54] = 0.54f, [CC_SWING_MPC_58] = 0.58f, [CC_SWING_MPC_62] = 0.62f,
		[CC_SWING_MPC_66] = 0.66f, [CC_SWING_MPC_71] = 0.71f, [CC_SWING_MPC_CUSTOM] = 0.0f, [CC_SWING_SP1200] = 0.58f,
		[CC_SWING_DILLA] = 0.58f, [CC_SWING_PUSHED] = 0.0f,
	};
	float a = 0.5f;
	if (song->swing_profile < CC_SWING_COUNT) {
		a = k_amount[song->swing_profile];
		if (song->swing_profile == CC_SWING_MPC_CUSTOM)
			a = cc_clampf(song->swing_amount, 0.5f, 0.75f);
		else if (song->swing_profile == CC_SWING_PUSHED)
			a = cc_clampf(song->swing_amount, 0.4f, 0.5f);
	}
	if (!(a == a))
		a = 0.5f;
	return (a - 0.5f) * 2.0f * (float)CC_TICKS_PER_STEP;
}

// --- Song -> instruments ------------------------------------------------------------------------

static void apply_param(cc_engine_t *e, uint32_t t, uint32_t p, float v)
{
	if (t < CC_DRUM_TRACKS)
		cc_drumkit_set_param(&e->drums[t], p, v);
	else if (t == CC_TRACK_BASS)
		cc_bass_set_param(&e->bass, p, v);
	else if (t == CC_TRACK_CHORD)
		cc_poly_set_param(&e->poly, p, v);
	else
		cc_lead_set_param(&e->lead, p, v);
}

static void sync_song(cc_engine_t *e, const cc_song_t *song)
{
	const bool valid = e->cache_valid;
	for (uint32_t t = 0; t < CC_TRACKS; t++) {
		const cc_track_t *tr = &song->tracks[t];
		if (t < CC_DRUM_TRACKS) {
			if (!valid || tr->kit != e->kit_cache[t]) {
				cc_drumkit_set_kit(&e->drums[t], tr->kit);
				e->kit_cache[t] = tr->kit;
			}
			if (!valid || tr->sample_slot != e->slot_cache[t]) {
				cc_drumkit_set_sample(&e->drums[t], tr->sample_slot < CC_SAMPLER_SLOTS ? e->samples[tr->sample_slot] : NULL);
				e->slot_cache[t] = tr->sample_slot;
			}
		}
		for (uint32_t p = 0; p < CC_TRACK_PARAMS; p++) {
			const float v = tr->params[p];
			if (!valid || v != e->param_cache[t][p]) {
				apply_param(e, t, p, v);
				e->param_cache[t][p] = v;
			}
		}
		cc_vibe_rack_set(&e->inserts[t], tr->insert_vibe);
	}
	cc_vibe_rack_set(&e->master_rack, song->master_vibe);
	e->cache_valid = true;
}

// --- Events -------------------------------------------------------------------------------------

static void collect_events(cc_engine_t *e, const cc_song_t *song, uint32_t m)
{
	uint32_t n = cc_sequencer_process(&e->seq, song, m, e->events, CC_SEQ_MAX_EVENTS);
	if (n > CC_SEQ_MAX_EVENTS)
		n = CC_SEQ_MAX_EVENTS;
	// Queued events due in this sub-block join; later ones move one sub-block closer.
	uint32_t keep = 0;
	for (uint32_t i = 0; i < e->pending_count; i++) {
		cc_seq_event_t ev = e->pending[i];
		if (ev.sample_offset < m) {
			e->events[n++] = ev;
		} else {
			ev.sample_offset -= m;
			e->pending[keep++] = ev;
		}
	}
	e->pending_count = keep;
	// Stable insertion sort by offset (n <= 128); sequencer events stay ahead of auditions at the
	// same sample, and clamp anything out of range onto the block.
	for (uint32_t i = 0; i < n; i++)
		if (e->events[i].sample_offset >= m)
			e->events[i].sample_offset = m - 1;
	for (uint32_t i = 1; i < n; i++) {
		const cc_seq_event_t v = e->events[i];
		uint32_t j = i;
		while (j > 0 && e->events[j - 1].sample_offset > v.sample_offset) {
			e->events[j] = e->events[j - 1];
			j--;
		}
		e->events[j] = v;
	}
	e->event_count = n;
}

static void dispatch(cc_engine_t *e, const cc_seq_event_t *ev, uint32_t default_gate)
{
	const uint32_t t = ev->track;
	const uint32_t gate = ev->gate_samples ? ev->gate_samples : default_gate;
	const uint8_t cc = ev->chord_count > CC_CHORD_NOTES_MAX ? CC_CHORD_NOTES_MAX : ev->chord_count;
	if (ev->velocity == 0) {
		if (t < CC_DRUM_TRACKS) {
			cc_drumkit_note_off(&e->drums[t]);
		} else if (t == CC_TRACK_BASS) {
			cc_bass_note_off(&e->bass, ev->note);
		} else if (t == CC_TRACK_CHORD) {
			if (cc == 0)
				cc_poly_note_off(&e->poly, ev->note);
			for (uint32_t i = 0; i < cc; i++)
				cc_poly_note_off(&e->poly, ev->chord_notes[i]);
		} else {
			cc_lead_note_off(&e->lead, ev->note);
		}
		return;
	}
	if (t < CC_DRUM_TRACKS) {
		cc_drumkit_note_on(&e->drums[t], ev->note, ev->velocity, ev->flags);
	} else if (t == CC_TRACK_BASS) {
		cc_bass_note_on(&e->bass, ev->note, ev->velocity, ev->flags, gate);
	} else if (t == CC_TRACK_CHORD) {
		if (cc == 0)
			cc_poly_note_on(&e->poly, ev->note, ev->velocity, ev->flags, gate);
		for (uint32_t i = 0; i < cc; i++)
			cc_poly_note_on(&e->poly, ev->chord_notes[i], ev->velocity, ev->flags, gate);
	} else {
		cc_lead_note_on(&e->lead, ev->note, ev->velocity, ev->flags, gate, ev->chord_notes, cc);
	}
}

static void render_track(cc_engine_t *e, uint32_t t, float *l, float *r, uint32_t n)
{
	if (n == 0)
		return;
	if (t < CC_DRUM_TRACKS)
		cc_drumkit_render(&e->drums[t], l, r, n);
	else if (t == CC_TRACK_BASS)
		cc_bass_render(&e->bass, l, r, n);
	else if (t == CC_TRACK_CHORD)
		cc_poly_render(&e->poly, l, r, n);
	else
		cc_lead_render(&e->lead, l, r, n);
}

// --- Sidechain ----------------------------------------------------------------------------------

static void build_duck(cc_engine_t *e, float bpm, uint32_t m)
{
	const float att = cc_smooth_coef(0.0008f);
	const float rel = 1.0f - cc_smooth_coef(0.22f * 60.0f / bpm); // recovers within the beat
	const uint32_t hold = (uint32_t)(0.003f * (float)CC_AUDIO_RATE);
	uint32_t k = 0;
	float env = e->duck_env;
	uint32_t h = e->duck_hold;
	for (uint32_t i = 0; i < m; i++) {
		for (; k < e->event_count && e->events[k].sample_offset <= i; k++)
			if (e->events[k].track == CC_TRACK_KICK && e->events[k].velocity > 0)
				h = hold;
		if (h > 0) {
			env += att * (1.0f - env);
			h--;
		} else {
			env *= rel;
		}
		e->duck[i] = env;
	}
	e->duck_env = cc_flush(env);
	e->duck_hold = h;
}

// --- Master section -----------------------------------------------------------------------------

static void master_filter(cc_engine_t *e, const cc_song_t *song, uint32_t m)
{
	float target = song->master_filter;
	if (e->seq.pos.playing && e->seq.pos.mode == CC_PLAY_SONG && e->seq.pos.filter > 0.0f)
		target = e->seq.pos.filter; // chain automation x live macro, from the sequencer
	target = cc_param_sane(target, 1.0f);
	float res = cc_param_sane(song->master_resonance, 0.0f);
	if (song->master_vibe == CC_VIBE_WARM_FRENCH)
		res = cc_clampf(res + 0.3f, 0.0f, 1.0f); // the French house resonant master LP
	if (target >= 0.999f && e->mlp_cut >= 0.999f) {
		e->mlp_cut = 1.0f;
		e->mlp_ctl = 0;
		memset(e->mlp, 0, sizeof e->mlp); // bypassed: bit-transparent, clean re-entry
		return;
	}
	e->mlp_res = res;
	const float q = 0.707f + res * 7.0f;
	// Coefficients step every CC_DSP_CONTROL samples on a counter that survives block boundaries,
	// so any render chunking (live 256, bounce arbitrary) produces identical samples.
	for (uint32_t k = 0; k < m; k++) {
		if (e->mlp_ctl == 0) {
			e->mlp_ctl = CC_DSP_CONTROL;
			e->mlp_cut += (target - e->mlp_cut) * 0.05f; // ~7 ms glide: stick moves never zipper
			const float hz = cc_map_exp(cc_clampf(e->mlp_cut, 0.0f, 1.0f), 60.0f, 20000.0f);
			cc_svf_t c;
			cc_svf_set(&c, hz, q);
			for (int ch = 0; ch < 2; ch++)
				for (int s = 0; s < 2; s++) {
					e->mlp[ch][s].a1 = c.a1;
					e->mlp[ch][s].a2 = c.a2;
					e->mlp[ch][s].a3 = c.a3;
					e->mlp[ch][s].k = s == 0 ? c.k : 1.41421356f; // resonance on one stage only
				}
		}
		e->mlp_ctl--;
		e->ml[k] = cc_svf_lp(&e->mlp[0][1], cc_svf_lp(&e->mlp[0][0], e->ml[k]));
		e->mr[k] = cc_svf_lp(&e->mlp[1][1], cc_svf_lp(&e->mlp[1][0], e->mr[k]));
	}
	for (int ch = 0; ch < 2; ch++)
		for (int s = 0; s < 2; s++)
			cc_svf_flush(&e->mlp[ch][s]);
}

static void master_delay(cc_engine_t *e, const cc_song_t *song, float bpm, uint32_t m)
{
	const float mix = cc_param_sane(song->delay_mix, 0.0f) * 0.6f;
	uint32_t d = (uint32_t)(0.75f * 60.0f / bpm * (float)CC_AUDIO_RATE); // dotted 8th (3/16)
	if (d >= CC_ENGINE_DELAY)
		d = CC_ENGINE_DELAY - 1;
	const float fb = 0.42f;
	const float damp = cc_onepole_coef(5000.0f);
	uint32_t pos = e->mdelay_pos;
	for (uint32_t i = 0; i < m; i++) {
		const uint32_t rp = (pos - d) & (CC_ENGINE_DELAY - 1);
		const float dl = e->mdelay[0][rp], dr = e->mdelay[1][rp];
		// Ping-pong with darkened repeats; written even at mix 0 so a stick throw has history.
		e->mdelay_fb[0] += damp * (dr - e->mdelay_fb[0]);
		e->mdelay_fb[1] += damp * (dl - e->mdelay_fb[1]);
		// Flushed on write: a fading echo would otherwise park denormals in the line.
		e->mdelay[0][pos] = cc_flush(0.5f * (e->ml[i] + e->mr[i]) + e->mdelay_fb[0] * fb);
		e->mdelay[1][pos] = cc_flush(e->mdelay_fb[1] * fb);
		if (mix > 0.0f) {
			e->ml[i] += dl * mix;
			e->mr[i] += dr * mix;
		}
		pos = (pos + 1) & (CC_ENGINE_DELAY - 1);
	}
	e->mdelay_pos = pos;
	e->mdelay_fb[0] = cc_flush(e->mdelay_fb[0]);
	e->mdelay_fb[1] = cc_flush(e->mdelay_fb[1]);
}

static inline int16_t quantize(float x, uint32_t *clipped)
{
	float scaled = x * 32767.0f;
	if (!(scaled == scaled))
		scaled = 0.0f; // never let a NaN reach the DAC
	if (scaled > 32767.0f) {
		(*clipped)++;
		scaled = 32767.0f;
	} else if (scaled < -32768.0f) {
		(*clipped)++;
		scaled = -32768.0f;
	}
	// Round half away from zero.
	return (int16_t)(scaled >= 0.0f ? scaled + 0.5f : scaled - 0.5f);
}

static void analyse(cc_engine_t *e, uint32_t m)
{
	float energy[BAND_COUNT];
	memset(energy, 0, sizeof energy);
	uint32_t n_full = 0, n_half = 0, n_quarter = 0;
	for (uint32_t i = 0; i < m; i++) {
		const float x = 0.5f * (e->ml[i] + e->mr[i]);
		for (uint32_t b = BAND_HALF_END; b < BAND_COUNT; b++) {
			const float y = cc_svf_bp(&e->bands[b], x);
			energy[b] += y * y;
		}
		n_full++;
		// Boxcar decimators (crude anti-aliasing is fine for a display).
		e->dec2_acc += x;
		if (++e->dec2_n < 2)
			continue;
		const float x2 = e->dec2_acc * 0.5f;
		e->dec2_acc = 0.0f;
		e->dec2_n = 0;
		for (uint32_t b = BAND_QUARTER_END; b < BAND_HALF_END; b++) {
			const float y = cc_svf_bp(&e->bands[b], x2);
			energy[b] += y * y;
		}
		n_half++;
		e->dec4_acc += x2;
		if (++e->dec4_n < 2)
			continue;
		const float x4 = e->dec4_acc * 0.5f;
		e->dec4_acc = 0.0f;
		e->dec4_n = 0;
		for (uint32_t b = 0; b < BAND_QUARTER_END; b++) {
			const float y = cc_svf_bp(&e->bands[b], x4);
			energy[b] += y * y;
		}
		n_quarter++;
	}
	for (uint32_t b = 0; b < BAND_COUNT; b++) {
		const uint32_t cnt = b < BAND_QUARTER_END ? n_quarter : (b < BAND_HALF_END ? n_half : n_full);
		if (cnt == 0)
			continue;
		cc_svf_flush(&e->bands[b]);
		// mean square -> dB (10 log10 = 3.0103 log2) -> -60..0 dB onto 0..1; +6 dB because a
		// band-passed full-scale sine reads about half power.
		const float db = 3.0103f * cc_log2f(energy[b] / (float)cnt * 4.0f + 1.0e-12f);
		const float v = cc_clampf((db + 60.0f) * (1.0f / 60.0f), 0.0f, 1.0f);
		const float fall = e->band_level[b] * 0.88f; // ~ 40 ms decay at 187 blocks/s: smooth bars
		e->band_level[b] = v > fall ? v : fall;
	}
	// Scope: the newest 256 samples decimated 2:1 (shorter blocks shift the window).
	const uint32_t pts = m / 2;
	if (pts >= CC_AUDIO_SCOPE_POINTS) {
		for (uint32_t i = 0; i < CC_AUDIO_SCOPE_POINTS; i++) {
			e->scope_l[i] = cc_clampf(e->ml[2 * i], -1.0f, 1.0f);
			e->scope_r[i] = cc_clampf(e->mr[2 * i], -1.0f, 1.0f);
		}
	} else if (pts > 0) {
		memmove(e->scope_l, e->scope_l + pts, (CC_AUDIO_SCOPE_POINTS - pts) * sizeof(float));
		memmove(e->scope_r, e->scope_r + pts, (CC_AUDIO_SCOPE_POINTS - pts) * sizeof(float));
		for (uint32_t i = 0; i < pts; i++) {
			e->scope_l[CC_AUDIO_SCOPE_POINTS - pts + i] = cc_clampf(e->ml[2 * i], -1.0f, 1.0f);
			e->scope_r[CC_AUDIO_SCOPE_POINTS - pts + i] = cc_clampf(e->mr[2 * i], -1.0f, 1.0f);
		}
	}
}

// --- Render -------------------------------------------------------------------------------------

static void render_block(cc_engine_t *e, const cc_song_t *song, uint32_t m, int16_t *out, float *const stems[CC_TRACKS],
	uint32_t stem_base)
{
	const float bpm = cc_clampf(song->bpm == song->bpm ? song->bpm : 120.0f, 40.0f, 300.0f);
	const double spt = cc_samples_per_tick(bpm, CC_AUDIO_RATE);
	const uint32_t step_gate = (uint32_t)(spt * (double)CC_TICKS_PER_STEP * 0.9);

	sync_song(e, song);
	// While the transport runs, the arp clock is the sequencer's playhead (exact integer tick
	// math, tempo changes included) read before it advances; stopped, it free-runs at song tempo.
	if (e->seq.pos.playing) {
		const double frac = e->seq.tick_phase;
		e->arp_tick = (double)e->seq.pos.tick + (frac >= 0.0 && frac < 1.0 ? frac : 0.0);
	}
	collect_events(e, song, m);
	build_duck(e, bpm, m);
	cc_lead_set_clock(&e->lead, e->arp_tick, spt, cc_engine_swing_ticks(song));

	// 4. Instruments, split at event offsets.
	for (uint32_t t = 0; t < CC_TRACKS; t++) {
		float *l = e->tl[t], *r = e->tr[t];
		memset(l, 0, m * sizeof *l);
		memset(r, 0, m * sizeof *r);
		uint32_t pos = 0;
		for (uint32_t k = 0; k < e->event_count; k++) {
			const cc_seq_event_t *ev = &e->events[k];
			const bool mine = ev->track == t;
			const bool choke = t == CC_TRACK_OHAT && ev->track == CC_TRACK_CHAT && ev->velocity > 0;
			if (!mine && !choke)
				continue;
			const uint32_t off = ev->sample_offset;
			if (off > pos) {
				render_track(e, t, l + pos, r + pos, off - pos);
				pos = off;
			}
			if (mine)
				dispatch(e, ev, step_gate);
			else
				cc_drumkit_choke(&e->drums[CC_TRACK_OHAT]);
		}
		render_track(e, t, l + pos, r + pos, m - pos);
	}
	e->arp_tick += (double)m / spt;
	for (uint32_t d = 0; d < CC_DRUM_TRACKS; d++)
		cc_drumkit_flush(&e->drums[d]);

	// 5. Mixer.
	bool any_solo = false;
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		any_solo = any_solo || song->tracks[t].solo;
	const uint8_t live_mutes = e->seq.live.mute_mask | e->seq.pos.block_mute_mask;
	float depth = cc_param_sane(song->sidechain_pump, 0.0f) * 0.9f;
	if (song->master_vibe == CC_VIBE_WARM_FRENCH)
		depth += 0.25f;
	depth = cc_clampf(depth, 0.0f, 0.95f);
	memset(e->ml, 0, m * sizeof *e->ml);
	memset(e->mr, 0, m * sizeof *e->mr);
	const float inv_m = 1.0f / (float)m;
	float min_gain = 1.0f;
	for (uint32_t t = 0; t < CC_TRACKS; t++) {
		const cc_track_t *tr = &song->tracks[t];
		float *l = e->tl[t], *r = e->tr[t];
		const cc_vibe_ctx_t ctx = {
			.bpm = bpm, .duck = t == CC_TRACK_KICK ? NULL : e->duck, .duck_depth = 0.5f, .warm_lp = true,
		};
		cc_vibe_rack_process(&e->inserts[t], l, r, m, &ctx);
		const bool muted = tr->mute || (any_solo && !tr->solo) || ((live_mutes >> t) & 1u);
		float vol = muted ? 0.0f : tr->volume;
		vol = vol == vol ? cc_clampf(vol, 0.0f, 1.5f) : 0.0f;
		float pl, pr;
		cc_pan_gains(tr->pan == tr->pan ? tr->pan : 0.0f, &pl, &pr);
		const float tgl = vol * pl * k_center_comp, tgr = vol * pr * k_center_comp;
		const float gl0 = e->gains_primed ? e->gain_l[t] : tgl, gr0 = e->gains_primed ? e->gain_r[t] : tgr;
		const float dgl = (tgl - gl0) * inv_m, dgr = (tgr - gr0) * inv_m;
		const bool sc = t != CC_TRACK_KICK && depth > 0.0f;
		float *stem = stems ? stems[t] : NULL;
		float peak = 0.0f;
		float gl = gl0, gr = gr0;
		for (uint32_t i = 0; i < m; i++) {
			gl += dgl; // incremental ramp: no per-sample int->float conversion
			gr += dgr;
			const float s = sc ? 1.0f - depth * e->duck[i] : 1.0f;
			const float ol = l[i] * gl * s;
			const float orr = r[i] * gr * s;
			e->ml[i] += ol;
			e->mr[i] += orr;
			if (stem) {
				stem[2 * (stem_base + i)] = ol;
				stem[2 * (stem_base + i) + 1] = orr;
			}
			const float a = cc_absf(ol) > cc_absf(orr) ? cc_absf(ol) : cc_absf(orr);
			peak = a > peak ? a : peak;
		}
		e->gain_l[t] = tgl;
		e->gain_r[t] = tgr;
		e->track_peak[t] = peak;
	}
	if (depth > 0.0f) {
		float dmax = 0.0f;
		for (uint32_t i = 0; i < m; i++)
			dmax = e->duck[i] > dmax ? e->duck[i] : dmax;
		min_gain = 1.0f - depth * dmax;
	}
	e->duck_min_gain = min_gain;
	e->gains_primed = true;

	// 6. Master bus.
	const cc_vibe_ctx_t mctx = { .bpm = bpm, .duck = NULL, .duck_depth = 0.0f, .warm_lp = false };
	cc_vibe_rack_process(&e->master_rack, e->ml, e->mr, m, &mctx);
	master_filter(e, song, m);
	master_delay(e, song, bpm, m);
	float mv = song->master_volume == song->master_volume ? cc_clampf(song->master_volume, 0.0f, 1.5f) : 0.0f;
	mv *= e->output_gain;
	const float tone_step = k_test_tone_hz * CC_DSP_INV_RATE;
	for (uint32_t i = 0; i < m; i++) {
		e->ml[i] *= mv;
		e->mr[i] *= mv;
		if (e->test_tone) {
			const float s = cc_sin_turn(e->test_phase) * k_test_tone_gain * e->output_gain;
			e->test_phase += tone_step;
			if (e->test_phase >= 1.0f)
				e->test_phase -= 1.0f;
			e->ml[i] += s;
			e->mr[i] += s;
		}
	}

	// 6b. Stream input (live engine only): streamed music / movie scrub audio.
	if (e->stream)
		(void)cc_audio_stream_pull(e->stream, e->ml, e->mr, m, e->output_gain);
	if (e->preview.active) {
		// The voice's gain is fixed at its start; output_gain trims it like the rest of the master.
		e->preview.gain = 0.8f * e->output_gain;
		cc_sample_voice_render(&e->preview, e->ml, e->mr, m);
	}

	// 7. Quantise (shared by live and bounce) and analyse.
	for (uint32_t i = 0; i < m; i++) {
		out[2 * i] = quantize(e->ml[i], &e->clipped_samples);
		out[2 * i + 1] = quantize(e->mr[i], &e->clipped_samples);
	}
	if (e->analysis)
		analyse(e, m);
}

void cc_engine_render(cc_engine_t *e, const cc_song_t *song, uint32_t frames, int16_t *master, float *const stems[CC_TRACKS])
{
	if (!song) { // contract violation: render silence rather than crash the audio thread
		memset(master, 0, (size_t)frames * 2 * sizeof *master);
		for (uint32_t t = 0; stems && t < CC_TRACKS; t++)
			if (stems[t])
				memset(stems[t], 0, (size_t)frames * 2 * sizeof(float));
		return;
	}
	uint32_t done = 0;
	while (done < frames) {
		const uint32_t m = frames - done < CC_AUDIO_BLOCK ? frames - done : CC_AUDIO_BLOCK;
		render_block(e, song, m, master + 2 * done, stems, done);
		done += m;
	}
}

void cc_engine_set_stream(cc_engine_t *e, cc_audio_stream_t *stream)
{
	e->stream = stream;
}

// Consumer side of the stream ring (audio_thread.h). Real-time: bounded by `frames`, no locks.
uint32_t cc_audio_stream_pull(cc_audio_stream_t *s, float *l, float *r, uint32_t frames, float extra_gain)
{
	uint32_t tail = s->tail; // own index
	const uint32_t head = __atomic_load_n(&s->head, __ATOMIC_ACQUIRE);
	const uint32_t disc = __atomic_load_n(&s->discard_to, __ATOMIC_ACQUIRE);
	if ((int32_t)(disc - tail) > 0)
		tail = disc;
	uint32_t avail = head - tail;
	if (avail > CC_AUDIO_STREAM_FRAMES) // cannot happen with a well-behaved producer; stay in bounds
		avail = 0;
	const uint32_t n = avail < frames ? avail : frames;
	float gain;
	__atomic_load(&s->gain, &gain, __ATOMIC_RELAXED);
	if (!(gain >= 0.0f) || gain > 2.0f)
		gain = 1.0f;
	const float k = gain * extra_gain * (1.0f / 32768.0f);
	float peak = 0.0f;
	for (uint32_t i = 0; i < n; i++) {
		const uint32_t at = (tail + i) & (CC_AUDIO_STREAM_FRAMES - 1);
		const float a = (float)s->data[2 * at] * k, b = (float)s->data[2 * at + 1] * k;
		l[i] += a;
		r[i] += b;
		const float m = cc_absf(a) > cc_absf(b) ? cc_absf(a) : cc_absf(b);
		peak = m > peak ? m : peak;
	}
	if (n < frames && s->was_full)
		__atomic_store_n(&s->underruns, s->underruns + 1, __ATOMIC_RELAXED);
	s->was_full = n == frames;
	__atomic_store(&s->level, &peak, __ATOMIC_RELAXED);
	__atomic_store_n(&s->frames_played, s->frames_played + n, __ATOMIC_RELAXED);
	__atomic_store_n(&s->tail, tail + n, __ATOMIC_RELEASE);
	return n;
}

void cc_engine_fill_meter(const cc_engine_t *e, cc_audio_meter_t *m)
{
	m->transport = e->seq.pos;
	memcpy(m->track_peak, e->track_peak, sizeof m->track_peak);
	memcpy(m->spectrum, e->band_level, sizeof m->spectrum);
	memcpy(m->scope_l, e->scope_l, sizeof m->scope_l);
	memcpy(m->scope_r, e->scope_r, sizeof m->scope_r);
	m->sidechain_gr = 1.0f - e->duck_min_gain;
	m->arp_notes = e->lead.arp_count;
	m->arp_note = e->lead.last_arp_note;
	m->active_voices = cc_engine_active_voices(e);
	m->clipped_samples = e->clipped_samples;
}

void cc_audio_measure(const int16_t *in, uint32_t frames, cc_audio_meter_t *m)
{
	float pl = 0.0f, pr = 0.0f, sl = 0.0f, sr = 0.0f;
	for (uint32_t i = 0; i < frames; i++) {
		const float l = (float)in[2 * i] * (1.0f / 32768.0f);
		const float r = (float)in[2 * i + 1] * (1.0f / 32768.0f);
		const float al = cc_absf(l), ar = cc_absf(r);
		if (al > pl)
			pl = al;
		if (ar > pr)
			pr = ar;
		sl += l * l;
		sr += r * r;
	}
	m->peak_l = pl;
	m->peak_r = pr;
	// sqrt via exp2(log2/2): this runs once per block, so the precision of the helpers is plenty.
	m->rms_l = frames && sl > 0.0f ? cc_exp2f(0.5f * cc_log2f(sl / (float)frames)) : 0.0f;
	m->rms_r = frames && sr > 0.0f ? cc_exp2f(0.5f * cc_log2f(sr / (float)frames)) : 0.0f;
}
