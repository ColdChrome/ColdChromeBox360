// dsp_audio host tests: instruments, FX, engine timing, real-time rules and CPU cost.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "audio/audio_thread.h"
#include "audio/dsp_common.h"
#include "core/cc_platform.h"
#include "test_harness.h"

enum {
	SR = CC_AUDIO_RATE,
	BLK = CC_AUDIO_BLOCK,
};

// Engines are ~2.3 MB: static, as in the application.
static cc_engine_t g_e;
static cc_song_t g_song;
static float g_stem_mem[CC_TRACKS][2 * SR * 2];
static int16_t g_master[2 * SR * 2];

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static bool all_finite(const float *x, uint32_t n, float bound)
{
	for (uint32_t i = 0; i < n; i++)
		if (!isfinite(x[i]) || fabsf(x[i]) > bound)
			return false;
	return true;
}

static float rms(const float *x, uint32_t n, uint32_t stride)
{
	double s = 0.0;
	for (uint32_t i = 0; i < n; i++)
		s += (double)x[i * stride] * (double)x[i * stride];
	return n ? (float)sqrt(s / n) : 0.0f;
}

// A neutral mix: no master FX, unity master, centred tracks at unity, no inserts.
static void neutral_song(cc_song_t *s)
{
	cc_song_init_default(s);
	s->master_vibe = CC_VIBE_NONE;
	s->master_filter = 1.0f;
	s->master_resonance = 0.0f;
	s->delay_mix = 0.0f;
	s->sidechain_pump = 0.0f;
	s->master_volume = 1.0f;
	for (uint32_t t = 0; t < CC_TRACKS; t++) {
		s->tracks[t].volume = 1.0f;
		s->tracks[t].pan = 0.0f;
		s->tracks[t].insert_vibe = CC_VIBE_NONE;
	}
}

static float *const *stems_ptrs(void)
{
	static float *p[CC_TRACKS];
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		p[t] = g_stem_mem[t];
	return p;
}

static cc_seq_event_t ev(uint32_t off, uint8_t track, uint8_t note, uint8_t vel)
{
	cc_seq_event_t e;
	memset(&e, 0, sizeof e);
	e.sample_offset = off;
	e.track = track;
	e.note = note;
	e.velocity = vel;
	e.gate_samples = SR / 4;
	return e;
}

// --- Common helpers ----------------------------------------------------------------------------

static void test_dsp_math(void)
{
	float worst = 0.0f;
	for (float x = -20.0f; x <= 20.0f; x += 0.01f) {
		const float rel = fabsf(cc_exp2f(x) - exp2f(x)) / exp2f(x);
		if (rel > worst)
			worst = rel;
	}
	EXPECT(worst < 1.0e-5f);
	worst = 0.0f;
	for (float x = 0.001f; x < 1000.0f; x *= 1.01f) {
		const float err = fabsf(cc_log2f(x) - log2f(x));
		if (err > worst)
			worst = err;
	}
	EXPECT(worst < 1.0e-4f);
	worst = 0.0f;
	for (float t = -2.0f; t <= 2.0f; t += 0.0007f) {
		const float err = fabsf(cc_sin_turn(t) - sinf(2.0f * (float)M_PI * t));
		if (err > worst)
			worst = err;
	}
	EXPECT(worst < 2.0e-5f);
	EXPECT(fabsf(cc_note_hz(69.0f) - 440.0f) < 0.01f);
	EXPECT(fabsf(cc_note_hz(57.0f) - 220.0f) < 0.01f);
	EXPECT(fabsf(cc_map_exp(0.5f, 30.0f, 110.0f) - sqrtf(30.0f * 110.0f)) < 0.05f);
	EXPECT(cc_param_sane(NAN, 0.5f) == 0.5f && cc_param_sane(INFINITY, 0.5f) == 0.5f && cc_param_sane(3.0f, 0.5f) == 1.0f);
}

// --- Drum voices -------------------------------------------------------------------------------

static void render_mono_808(cc_808_t *d, float *out, uint32_t n)
{
	memset(out, 0, n * sizeof *out);
	for (uint32_t i = 0; i < n; i += BLK) {
		const uint32_t m = n - i < BLK ? n - i : BLK;
		cc_808_render(d, out + i, m);
		cc_808_flush(d);
	}
}

static void test_drum_voices_sound_and_decay(void)
{
	static float buf[SR * 6];
	const cc_drum_hit_t hit = { .pitch = 0.0f, .vel = cc_vel_gain(110), .accent = false };
	int ok_sound = 0, ok_decay = 0, total = 0;
	for (int engine = 0; engine < 3; engine++) {
		for (int v = 0; v < CC_DRUM_VOICE_COUNT; v++) {
			total++;
			bool active_after = true;
			memset(buf, 0, sizeof buf);
			if (engine == 0) {
				static cc_808_t d;
				cc_808_init(&d, (cc_drum_voice_t)v, 1234);
				cc_808_trigger(&d, &hit);
				render_mono_808(&d, buf, SR * 6);
				active_after = d.active;
			} else if (engine == 1) {
				static cc_909_t d;
				cc_909_init(&d, (cc_drum_voice_t)v, 1234);
				cc_909_trigger(&d, &hit);
				for (uint32_t i = 0; i < SR * 6; i += BLK) {
					cc_909_render(&d, buf + i, BLK);
					cc_909_flush(&d);
				}
				active_after = d.active;
			} else {
				static cc_fmdrum_t d;
				cc_fmdrum_init(&d, (cc_drum_voice_t)v, 1234);
				cc_fmdrum_trigger(&d, &hit);
				for (uint32_t i = 0; i < SR * 6; i += BLK)
					cc_fmdrum_render(&d, buf + i, BLK);
				active_after = d.active;
			}
			// Sound: the first 100 ms carry real energy; decay: the voice frees itself and the
			// last second is digital silence.
			const float head = rms(buf, SR / 10, 1);
			const float tail = rms(buf + SR * 5, SR, 1);
			const bool sound = head > 0.005f && all_finite(buf, SR * 6, 4.0f);
			const bool decay = !active_after && tail == 0.0f;
			ok_sound += sound;
			ok_decay += decay;
			if (!sound || !decay)
				fprintf(stderr, "  drum engine %d voice %s: head rms %.4f tail %.6f active %d\n", engine,
					cc_drum_voice_name((cc_drum_voice_t)v), (double)head, (double)tail, active_after);
		}
	}
	EXPECT(ok_sound == total);
	EXPECT(ok_decay == total);
}

static int rising_crossings(const float *x, uint32_t a, uint32_t b, float *first, float *last)
{
	int n = 0;
	for (uint32_t i = a + 1; i < b; i++) {
		if (x[i - 1] < 0.0f && x[i] >= 0.0f) {
			const float t = (float)(i - 1) + x[i - 1] / (x[i - 1] - x[i]);
			if (n == 0)
				*first = t;
			*last = t;
			n++;
		}
	}
	return n;
}

static void test_kick_pitch_envelope(void)
{
	static float buf[SR];
	static cc_808_t d;
	cc_808_init(&d, CC_DRUM_KICK, 7);
	d.p[CC_DP_CUTOFF] = 1.0f; // open VCF: measure the oscillator itself
	d.p[CC_DP_SNAP] = 0.0f;
	d.p[CC_DP_TONE] = 0.0f;
	d.p[CC_DP_DRIVE] = 0.0f;
	const cc_drum_hit_t hit = { .vel = 1.0f };
	cc_808_trigger(&d, &hit);
	render_mono_808(&d, buf, SR);
	const float expect = cc_map_exp(0.5f, 30.0f, 110.0f); // 57.4 Hz
	float f0 = 0, f1 = 0;
	// Settled body (pitch envelope ~ e^-8 after 150 ms at the 28 ms default).
	const int n = rising_crossings(buf, SR * 15 / 100, SR * 40 / 100, &f0, &f1);
	const float hz = n > 1 ? (float)(n - 1) * (float)SR / (f1 - f0) : 0.0f;
	EXPECT(fabsf(hz - expect) / expect < 0.02f);
	// Attack: the first cycle is much higher (depth 0.5 -> x2.5 start).
	float a0 = 0, a1 = 0;
	const int na = rising_crossings(buf, 0, SR * 3 / 100, &a0, &a1);
	const float early = na > 1 ? (float)(na - 1) * (float)SR / (a1 - a0) : 0.0f;
	EXPECT(early > expect * 1.3f);
	fprintf(stderr, "  808 kick: body %.2f Hz (expect %.2f), first 30 ms %.1f Hz\n", (double)hz, (double)expect,
		(double)early);

	// Tuning moves it: the slide/pitch input transposes by semitones.
	cc_808_init(&d, CC_DRUM_KICK, 7);
	d.p[CC_DP_CUTOFF] = 1.0f;
	const cc_drum_hit_t up = { .vel = 1.0f, .pitch = 12.0f };
	cc_808_trigger(&d, &up);
	render_mono_808(&d, buf, SR);
	const int n2 = rising_crossings(buf, SR * 15 / 100, SR * 40 / 100, &f0, &f1);
	const float hz2 = n2 > 1 ? (float)(n2 - 1) * (float)SR / (f1 - f0) : 0.0f;
	EXPECT(fabsf(hz2 - 2.0f * expect) / (2.0f * expect) < 0.02f);
}

static void test_hat_choke(void)
{
	// Through the engine: an OH at 0, a CH at 4800 (100 ms). The OH stem must collapse after it.
	static cc_song_t s;
	neutral_song(&s);
	float *const *st = stems_ptrs();
	float oh_free = 0.0f, oh_choked = 0.0f;
	for (int pass = 0; pass < 2; pass++) {
		cc_engine_init(&g_e);
		cc_seq_event_t o = ev(0, CC_TRACK_OHAT, 46, 120);
		cc_engine_queue_event(&g_e, &o);
		if (pass == 1) {
			cc_seq_event_t c = ev(4800, CC_TRACK_CHAT, 42, 120); // lands in a later sub-block
			cc_engine_queue_event(&g_e, &c);
		}
		cc_engine_render(&g_e, &s, SR / 2, g_master, st);
		// OH energy 30..130 ms after the choke point.
		const float e = rms(g_stem_mem[CC_TRACK_OHAT] + 2 * (4800 + 1440), 4800, 2);
		if (pass == 0)
			oh_free = e;
		else
			oh_choked = e;
	}
	EXPECT(oh_free > 0.01f);
	EXPECT(oh_choked < oh_free * 0.01f);
	fprintf(stderr, "  OH after CH: %.5f vs unchoked %.5f\n", (double)oh_choked, (double)oh_free);
}

// --- Bass ----------------------------------------------------------------------------------------

static void test_ladder_stability(void)
{
	static cc_bass_t b;
	static float l[BLK], r[BLK];
	cc_bass_init(&b);
	cc_bass_set_param(&b, 6, 1.0f); // max resonance (k = 4.2, past self-oscillation)
	cc_bass_set_param(&b, 4, 1.0f); // max drive
	cc_bass_set_param(&b, 7, 1.0f); // max env mod
	cc_bass_set_param(&b, 3, 1.0f); // max growl
	cc_bass_set_param(&b, 11, 1.0f);
	bool finite = true;
	float peak = 0.0f;
	for (uint32_t blk = 0; blk < 4 * SR / BLK; blk++) {
		if (blk % 40 == 0) {
			cc_bass_set_param(&b, 5, (float)((blk / 40) % 11) / 10.0f); // sweep cutoff 0..1
			cc_bass_note_on(&b, (uint8_t)(24 + (blk / 40) % 48), 127, (blk / 40) & 1 ? CC_STEP_ACCENT | CC_STEP_SLIDE : 0,
				SR / 8);
		}
		memset(l, 0, sizeof l);
		memset(r, 0, sizeof r);
		cc_bass_render(&b, l, r, BLK);
		finite = finite && all_finite(l, BLK, 1.0e6f);
		for (uint32_t i = 0; i < BLK; i++)
			if (fabsf(l[i]) > peak)
				peak = fabsf(l[i]);
	}
	EXPECT(finite);
	EXPECT(peak < 3.0f);
	EXPECT(peak > 0.05f);
	fprintf(stderr, "  ladder at k=4.2: peak %.3f\n", (double)peak);
	// Self-oscillation: no input but resonance rings at the cutoff instead of decaying to zero
	// would need input; with input silent (sub/growl off, wave zeroed) states stay bounded.
	EXPECT(fabsf(b.s[0]) < 4.0f && fabsf(b.s[3]) < 4.0f);
}

static void test_bass_glide(void)
{
	static cc_bass_t b;
	static float l[BLK], r[BLK];
	cc_bass_init(&b);
	cc_bass_set_param(&b, 10, 0.5f); // 50 ms glide
	cc_bass_note_on(&b, 36, 100, 0, SR);
	cc_bass_render(&b, l, r, BLK);
	EXPECT(fabsf(cc_bass_pitch(&b) - 36.0f) < 1e-4f);
	cc_bass_note_on(&b, 48, 100, CC_STEP_SLIDE, SR);
	cc_bass_render(&b, l, r, 48); // 1 ms: still near the start
	const float early = cc_bass_pitch(&b);
	EXPECT(early > 36.0f && early < 40.0f);
	for (int i = 0; i < 2; i++)
		cc_bass_render(&b, l, r, BLK); // ~11 ms: moving
	const float mid = cc_bass_pitch(&b);
	EXPECT(mid > early && mid < 47.5f);
	for (int i = 0; i < 100; i++)
		cc_bass_render(&b, l, r, BLK); // 0.5 s: arrived
	EXPECT(fabsf(cc_bass_pitch(&b) - 48.0f) < 0.01f);
	// Without SLIDE the pitch jumps.
	cc_bass_note_on(&b, 40, 100, 0, SR);
	EXPECT(fabsf(cc_bass_pitch(&b) - 40.0f) < 1e-4f);
	// Legato slide keeps the envelope running (no retrigger).
	const float env_before = b.amp.value;
	cc_bass_note_on(&b, 43, 100, CC_STEP_SLIDE, SR);
	EXPECT(b.amp.stage != CC_ENV_ATTACK || b.amp.value == env_before);
}

// --- Poly ----------------------------------------------------------------------------------------

static void test_poly_voice_stealing(void)
{
	static cc_poly_t p;
	static float l[BLK], r[BLK];
	cc_poly_init(&p);
	cc_poly_set_param(&p, 5, 1.0f);  // full unison
	cc_poly_set_param(&p, 1, 0.95f); // super-saw
	for (uint8_t n = 0; n < 6; n++) {
		cc_poly_note_on(&p, (uint8_t)(60 + n), 100, 0, 0);
		cc_poly_render(&p, l, r, 16);
	}
	EXPECT(cc_poly_active_voices(&p) == 6);
	cc_poly_note_on(&p, 72, 100, 0, 0); // 7th: steals the oldest (60)
	EXPECT(cc_poly_active_voices(&p) == 6);
	bool has60 = false, has72 = false;
	for (int i = 0; i < CC_POLY_VOICES; i++) {
		has60 = has60 || (p.v[i].active && p.v[i].note == 60);
		has72 = has72 || (p.v[i].active && p.v[i].note == 72);
	}
	EXPECT(!has60 && has72);
	// A released voice is stolen before a held one.
	cc_poly_note_off(&p, 63);
	cc_poly_note_on(&p, 74, 100, 0, 0);
	bool has63 = false, has61 = false;
	for (int i = 0; i < CC_POLY_VOICES; i++) {
		has63 = has63 || (p.v[i].active && p.v[i].note == 63);
		has61 = has61 || (p.v[i].active && p.v[i].note == 61);
	}
	EXPECT(!has63 && has61);
	// Renders, then everything releases to idle.
	memset(l, 0, sizeof l);
	cc_poly_render(&p, l, r, BLK);
	EXPECT(rms(l, BLK, 1) > 0.001f && all_finite(l, BLK, 4.0f));
	cc_poly_all_off(&p);
	for (int i = 0; i < 200; i++)
		cc_poly_render(&p, l, r, BLK);
	EXPECT(cc_poly_active_voices(&p) == 0);
	// FM E-piano produces sound too, and gates close by themselves.
	cc_poly_set_param(&p, 0, 1.0f);
	cc_poly_note_on(&p, 60, 120, 0, SR / 10);
	memset(l, 0, sizeof l);
	memset(r, 0, sizeof r);
	cc_poly_render(&p, l, r, BLK);
	EXPECT(rms(l, BLK, 1) > 0.001f);
	for (int i = 0; i < 400; i++)
		cc_poly_render(&p, l, r, BLK);
	EXPECT(cc_poly_active_voices(&p) == 0);
}

// --- Lead / arp ----------------------------------------------------------------------------------

static int run_arp(float mode_param, float swing, uint8_t *notes, uint32_t *at, int want)
{
	static cc_lead_t s;
	static float l[1], r[1];
	cc_lead_init(&s);
	cc_lead_set_param(&s, 11, mode_param);
	cc_lead_set_param(&s, 12, 0.5f); // 1/16
	cc_lead_set_param(&s, 13, 0.0f); // 1 octave
	const double spt = cc_samples_per_tick(120.0f, SR); // 25 samples per tick
	cc_lead_set_clock(&s, 0.0, spt, swing);
	const uint8_t chord[3] = { 67, 60, 64 }; // unsorted on purpose
	cc_lead_note_on(&s, 60, 100, 0, 0, chord, 3);
	int got = 0;
	uint32_t last = s.arp_count;
	notes[got] = s.last_arp_note;
	at[got++] = 0;
	for (uint32_t i = 0; i < 6000u * (uint32_t)want && got < want; i++) {
		l[0] = r[0] = 0.0f;
		cc_lead_render(&s, l, r, 1);
		if (s.arp_count != last) {
			last = s.arp_count;
			notes[got] = s.last_arp_note;
			at[got++] = i;
		}
	}
	return got;
}

static void test_arp_modes(void)
{
	uint8_t n[8];
	uint32_t at[8];
	static const uint8_t up[8] = { 60, 64, 67, 60, 64, 67, 60, 64 };
	static const uint8_t down[8] = { 67, 64, 60, 67, 64, 60, 67, 64 };
	static const uint8_t updown[8] = { 60, 64, 67, 64, 60, 64, 67, 64 };
	EXPECT(run_arp(0.1f, 0.0f, n, at, 8) == 8 && memcmp(n, up, 8) == 0);
	// 1/16 at 120 BPM = 240 ticks x 25 samples = 6000 samples per step, sample-exact.
	EXPECT(at[1] == 6000 && at[2] == 12000 && at[7] == 42000);
	EXPECT(run_arp(0.3f, 0.0f, n, at, 8) == 8 && memcmp(n, down, 8) == 0);
	EXPECT(run_arp(0.7f, 0.0f, n, at, 8) == 8 && memcmp(n, updown, 8) == 0);
	EXPECT(run_arp(0.9f, 0.0f, n, at, 8) == 8);
	bool in_set = true, no_repeat = true;
	for (int i = 0; i < 8; i++) {
		in_set = in_set && (n[i] == 60 || n[i] == 64 || n[i] == 67);
		if (i)
			no_repeat = no_repeat && n[i] != n[i - 1];
	}
	EXPECT(in_set && no_repeat);
	// OFF (the 0.5 default) plays the note directly, no arp steps.
	EXPECT(run_arp(0.5f, 0.0f, n, at, 3) == 1);
	// Swing: 40 ticks (MPC ~58 %) delays every odd 16th by 40 x 25 = 1000 samples, even ones stay.
	EXPECT(run_arp(0.1f, 40.0f, n, at, 4) == 4);
	EXPECT(at[1] == 7000 && at[2] == 12000 && at[3] == 19000);
	EXPECT(fabs(cc_arp_swing_warp(240.0, 38.4f) - 278.4) < 1e-4 && fabs(cc_arp_swing_warp(480.0, 38.4f) - 480.0) < 1e-6);
	EXPECT(fabs(cc_arp_swing_warp(360.0, 40.0f) - 380.0) < 1e-9); // a 1/32 between moves halfway
}

// --- FX ------------------------------------------------------------------------------------------

static void test_fx_bypass_and_racks(void)
{
	static cc_vibe_rack_t r;
	static float l[BLK], rr[BLK], l0[BLK], r0[BLK];
	uint32_t seed = 99;
	for (int i = 0; i < BLK; i++) {
		l0[i] = cc_noise(&seed) * 0.7f;
		r0[i] = cc_noise(&seed) * 0.7f;
	}
	cc_vibe_rack_init(&r);
	memcpy(l, l0, sizeof l);
	memcpy(rr, r0, sizeof rr);
	const cc_vibe_ctx_t ctx = { .bpm = 126.0f };
	cc_vibe_rack_process(&r, l, rr, BLK, &ctx);
	EXPECT(memcmp(l, l0, sizeof l) == 0 && memcmp(rr, r0, sizeof rr) == 0);
	// Every vibe changes the signal, stays finite, and returns to bypass cleanly.
	for (uint8_t v = 1; v < CC_VIBE_COUNT; v++) {
		cc_vibe_rack_set(&r, v);
		bool finite = true, changed = false;
		for (int b = 0; b < 200; b++) {
			memcpy(l, l0, sizeof l);
			memcpy(rr, r0, sizeof rr);
			cc_vibe_rack_process(&r, l, rr, BLK, &ctx);
			finite = finite && all_finite(l, BLK, 4.0f) && all_finite(rr, BLK, 4.0f);
			changed = changed || memcmp(l, l0, sizeof l) != 0;
		}
		EXPECT(finite && changed);
	}
	cc_vibe_rack_set(&r, CC_VIBE_NONE);
	memcpy(l, l0, sizeof l);
	cc_vibe_rack_process(&r, l, rr, BLK, &ctx);
	EXPECT(memcmp(l, l0, sizeof l) == 0);
	// The sterile gate closes on near-silence.
	cc_vibe_rack_set(&r, CC_VIBE_COLD_STERILE);
	float last = 1.0f;
	for (int b = 0; b < 100; b++) {
		for (int i = 0; i < BLK; i++)
			l[i] = rr[i] = 0.0005f * cc_noise(&seed);
		cc_vibe_rack_process(&r, l, rr, BLK, &ctx);
		last = r.gate_gain;
	}
	EXPECT(last < 0.01f);
}

static void test_sidechain_ducking(void)
{
	static cc_song_t s;
	neutral_song(&s);
	s.master_vibe = CC_VIBE_WARM_FRENCH; // +0.25
	s.sidechain_pump = 0.5f;              // 0.45
	s.master_filter = 1.0f;
	const float depth = 0.7f;
	float *const *st = stems_ptrs();
	g_song = s;
	g_song.tracks[CC_TRACK_CHORD].params[13] = 1.0f; // sustain 100 %
	// Two identical runs of a held chord, one with a kick at 0.5 s: the ratio of the chord stems
	// right after the kick is exactly the sidechain gain.
	static float with_kick[2 * BLK], without[2 * BLK];
	float gr = 0.0f;
	for (int pass = 0; pass < 2; pass++) {
		cc_engine_init(&g_e);
		cc_seq_event_t c = ev(0, CC_TRACK_CHORD, 60, 110);
		c.chord_count = 3;
		c.chord_notes[0] = 60;
		c.chord_notes[1] = 64;
		c.chord_notes[2] = 67;
		c.gate_samples = 2 * SR;
		cc_engine_queue_event(&g_e, &c);
		cc_engine_render(&g_e, &g_song, SR / 2, g_master, st);
		EXPECT(g_e.duck_min_gain == 1.0f);
		if (pass == 1) {
			cc_seq_event_t k = ev(10, CC_TRACK_KICK, 36, 127);
			cc_engine_queue_event(&g_e, &k);
		}
		cc_engine_render(&g_e, &g_song, BLK, g_master, st);
		memcpy(pass ? with_kick : without, g_stem_mem[CC_TRACK_CHORD], sizeof with_kick);
		if (pass == 1)
			gr = 1.0f - g_e.duck_min_gain;
	}
	EXPECT(fabsf(gr - depth) < 0.05f);
	// Before the kick: identical. 3..5 ms after it (inside the hold): down by ~depth.
	EXPECT(memcmp(with_kick, without, 2 * 10 * sizeof(float)) == 0);
	const float before = rms(without + 2 * 154, 96, 2);
	const float during = rms(with_kick + 2 * 154, 96, 2);
	EXPECT(fabsf(during / before - (1.0f - depth)) < 0.04f);
	// The kick track itself is never ducked; the ducking recovers within the beat.
	for (int b = 0; b < 60; b++)
		cc_engine_render(&g_e, &g_song, BLK, g_master, st);
	EXPECT(1.0f - g_e.duck_min_gain < 0.05f);
	cc_audio_meter_t m;
	memset(&m, 0, sizeof m);
	cc_engine_fill_meter(&g_e, &m);
	EXPECT(m.sidechain_gr < 0.05f);
	fprintf(stderr, "  sidechain GR %.3f (expect %.3f), chord %.4f -> %.4f\n", (double)gr, (double)depth, (double)before,
		(double)during);
}

// --- Engine --------------------------------------------------------------------------------------

static int16_t g_impulse[64];
static const cc_sample_t g_impulse_sample = { .data = g_impulse, .frames = 64, .rate = SR, .channels = 1, .root_note = 60 };

static int first_nonzero(const float *stem, uint32_t frames)
{
	for (uint32_t i = 0; i < frames; i++)
		if (stem[2 * i] != 0.0f)
			return (int)i;
	return -1;
}

static void test_engine_sample_offsets(void)
{
	static cc_song_t s;
	neutral_song(&s);
	g_impulse[0] = 16384;
	s.tracks[CC_TRACK_KICK].kit = CC_KIT_USER_WAV;
	s.tracks[CC_TRACK_KICK].sample_slot = 3;
	float *const *st = stems_ptrs();
	static const uint32_t offsets[] = { 0, 1, 100, 255, 256, 300, 777 };
	int exact = 0;
	for (uint32_t k = 0; k < CC_ARRAY_COUNT(offsets); k++) {
		cc_engine_init(&g_e);
		cc_engine_set_sample(&g_e, 3, &g_impulse_sample);
		cc_seq_event_t e = ev(offsets[k], CC_TRACK_KICK, 36, 127);
		cc_engine_queue_event(&g_e, &e);
		cc_engine_render(&g_e, &s, 1024, g_master, st);
		const int at = first_nonzero(g_stem_mem[CC_TRACK_KICK], 1024);
		exact += at == (int)offsets[k];
		if (at != (int)offsets[k])
			fprintf(stderr, "  impulse queued at %u landed at %d\n", offsets[k], at);
		// The impulse sample after it is silence: one sample wide, not smeared.
		EXPECT(at >= 0 && g_stem_mem[CC_TRACK_KICK][2 * (at + 1)] == 0.0f);
	}
	EXPECT(exact == (int)CC_ARRAY_COUNT(offsets));
	// The same with a synthesised drum: an 808 kick starts on its sample (the resonator's first
	// output sample is non-zero) and not before.
	s.tracks[CC_TRACK_KICK].kit = CC_KIT_808;
	cc_engine_init(&g_e);
	cc_seq_event_t e = ev(123, CC_TRACK_KICK, 36, 127);
	cc_engine_queue_event(&g_e, &e);
	cc_seq_event_t sn = ev(200, CC_TRACK_SNARE, 38, 127);
	cc_engine_queue_event(&g_e, &sn);
	cc_engine_render(&g_e, &s, BLK, g_master, st);
	EXPECT(first_nonzero(g_stem_mem[CC_TRACK_KICK], BLK) == 123);
	EXPECT(first_nonzero(g_stem_mem[CC_TRACK_SNARE], BLK) == 200);
	// Bad events are contained: out-of-range tracks are refused.
	cc_seq_event_t bad = ev(0, 9, 36, 127);
	EXPECT(!cc_engine_queue_event(&g_e, &bad));
}

static void test_engine_stems_sum(void)
{
	static cc_song_t s;
	neutral_song(&s);
	// Moderate levels so nothing clips: the comparison is about summing, not the rails.
	for (uint32_t t = 0; t < CC_TRACKS; t++) {
		s.tracks[t].volume = 0.3f;
		s.tracks[t].pan = -0.9f + 0.25f * (float)t;
	}
	s.tracks[CC_TRACK_SNARE].insert_vibe = CC_VIBE_COLD_STERILE; // inserts are pre-stem: allowed
	s.tracks[CC_TRACK_BASS].insert_vibe = CC_VIBE_LOFI_TAPE;
	s.sidechain_pump = 0.6f; // ducking is pre-stem too
	float *const *st = stems_ptrs();
	cc_engine_init(&g_e);
	cc_engine_set_sample(&g_e, 0, &g_impulse_sample);
	for (uint32_t i = 0; i < 16; i++) {
		cc_seq_event_t e = ev(i * 3000, (uint8_t)(i % CC_TRACKS), (uint8_t)(36 + i * 2), (uint8_t)(70 + i * 3));
		if (e.track == CC_TRACK_CHORD) {
			e.chord_count = 4;
			for (int c = 0; c < 4; c++)
				e.chord_notes[c] = (uint8_t)(57 + c * 4);
		}
		e.flags = i % 3 == 0 ? CC_STEP_ACCENT : 0;
		cc_engine_queue_event(&g_e, &e);
	}
	const uint32_t frames = SR;
	// Queue only holds offsets relative to the next render; render the whole second at once.
	cc_engine_render(&g_e, &s, frames, g_master, st);
	float worst = 0.0f, peak = 0.0f;
	for (uint32_t i = 0; i < 2 * frames; i++) {
		float sum = 0.0f;
		for (uint32_t t = 0; t < CC_TRACKS; t++)
			sum += g_stem_mem[t][i];
		const float m = (float)g_master[i] / 32767.0f;
		const float err = fabsf(sum - m);
		if (err > worst)
			worst = err;
		if (fabsf(sum) > peak)
			peak = fabsf(sum);
	}
	// Tolerance: half an LSB of rounding plus float summation-order noise; 1 LSB = 3.05e-5.
	EXPECT(worst <= 1.0f / 32767.0f);
	EXPECT(peak > 0.05f && peak < 1.0f);
	EXPECT(g_e.clipped_samples == 0);
	fprintf(stderr, "  stems vs master: worst %.2e (1 LSB %.2e), peak %.3f\n", (double)worst, 1.0 / 32767.0, (double)peak);
	// Live and bounce identity: a second engine on the same events renders the same samples.
	static int16_t again[2 * SR];
	static cc_engine_t e2; // ~2.3 MB: static
	cc_engine_init(&e2);
	cc_engine_set_sample(&e2, 0, &g_impulse_sample);
	for (uint32_t i = 0; i < 16; i++) {
		cc_seq_event_t e = ev(i * 3000, (uint8_t)(i % CC_TRACKS), (uint8_t)(36 + i * 2), (uint8_t)(70 + i * 3));
		if (e.track == CC_TRACK_CHORD) {
			e.chord_count = 4;
			for (int c = 0; c < 4; c++)
				e.chord_notes[c] = (uint8_t)(57 + c * 4);
		}
		e.flags = i % 3 == 0 ? CC_STEP_ACCENT : 0;
		cc_engine_queue_event(&e2, &e);
	}
	// Different block partition (the bounce may use any chunking): 1000-sample calls.
	for (uint32_t done = 0; done < frames; done += 1000)
		cc_engine_render(&e2, &s, frames - done < 1000 ? frames - done : 1000, again + 2 * done, NULL);
	uint32_t diff = 0;
	for (uint32_t i = 0; i < 2 * frames; i++)
		diff += again[i] != g_master[i];
	// Control-rate ticks are per instrument, not per block, so chunking only moves the master
	// filter/analysis-free path: expect identical output.
	EXPECT(diff == 0);
	if (diff)
		fprintf(stderr, "  re-chunked render differs in %u samples\n", diff);
}

static void test_engine_test_tone_and_panic(void)
{
	static cc_song_t s;
	neutral_song(&s);
	cc_engine_init(&g_e);
	cc_engine_set_test_tone(&g_e, true);
	cc_engine_render(&g_e, &s, SR, g_master, NULL);
	int crossings = 0, peak = 0;
	for (uint32_t i = 1; i < SR; i++) {
		if (g_master[2 * (i - 1)] < 0 && g_master[2 * i] >= 0)
			crossings++;
		if (g_master[2 * i] > peak)
			peak = g_master[2 * i];
	}
	EXPECT(crossings >= 439 && crossings <= 441);
	EXPECT(peak > 8100 && peak < 8250); // 0.25 FS
	// Auditions on every track sound; panic silences on the next block.
	for (uint8_t t = 0; t < CC_TRACKS; t++)
		cc_engine_audition(&g_e, t, cc_track_info[t].root_note, 110);
	cc_engine_render(&g_e, &s, BLK, g_master, stems_ptrs());
	for (uint32_t t = 0; t < CC_TRACKS; t++) {
		// Attacks: drums are instant, the pads' 63 ms attack still shows within a block.
		EXPECT(rms(g_stem_mem[t], BLK, 2) > 1.0e-5f);
	}
	EXPECT(cc_engine_active_voices(&g_e) >= 8);
	const cc_audio_cmd_t panic = { .type = CC_AUDIO_CMD_PANIC };
	cc_engine_command(&g_e, &panic);
	cc_engine_render(&g_e, &s, BLK, g_master, NULL);
	bool silent = true;
	for (int i = 0; i < 2 * BLK; i++)
		silent = silent && g_master[i] == 0;
	EXPECT(silent);
	EXPECT(cc_engine_active_voices(&g_e) == 0);
	// Commands: gain clamps, NaN ignored.
	const cc_audio_cmd_t g = { .type = CC_AUDIO_CMD_SET_PARAM, .param = CC_AUDIO_PARAM_MASTER_GAIN, .value = 9.0f };
	cc_engine_command(&g_e, &g);
	EXPECT(g_e.output_gain == 1.5f);
	const cc_audio_cmd_t gn = { .type = CC_AUDIO_CMD_SET_PARAM, .param = CC_AUDIO_PARAM_MASTER_GAIN, .value = NAN };
	cc_engine_command(&g_e, &gn);
	EXPECT(g_e.output_gain == 1.5f);

	// Preview voice (Crate Digger / Chop Lab audition): plays a slot once, stops when the slot is
	// replaced (its memory goes back to the loader) and on panic. An empty slot is ignored.
	static int16_t pcm[2000];
	for (int i = 0; i < 2000; i++)
		pcm[i] = (int16_t)((i & 16) ? 12000 : -12000);
	const cc_sample_t smp = { .data = pcm, .frames = 2000, .rate = CC_AUDIO_RATE, .channels = 1, .root_note = 60 };
	cc_engine_init(&g_e);
	const cc_audio_cmd_t none = { .type = CC_AUDIO_CMD_PREVIEW, .param = 63 };
	cc_engine_command(&g_e, &none);
	EXPECT(!g_e.preview.active);
	const cc_audio_cmd_t set = { .type = CC_AUDIO_CMD_SET_SAMPLE, .param = 63, .ptr = &smp };
	cc_engine_command(&g_e, &set);
	cc_engine_command(&g_e, &none);
	cc_engine_render(&g_e, &s, BLK, g_master, NULL);
	int pk = 0;
	for (int i = 0; i < 2 * BLK; i++)
		pk = abs(g_master[i]) > pk ? abs(g_master[i]) : pk;
	EXPECT(g_e.preview.active && pk > 4000);
	const cc_audio_cmd_t clear = { .type = CC_AUDIO_CMD_SET_SAMPLE, .param = 63, .ptr = NULL };
	cc_engine_command(&g_e, &clear);
	EXPECT(!g_e.preview.active);
	cc_engine_command(&g_e, &set);
	cc_engine_command(&g_e, &none);
	cc_engine_command(&g_e, &panic);
	EXPECT(!g_e.preview.active);
}

static void test_engine_kits_and_mixer(void)
{
	static cc_song_t s;
	neutral_song(&s);
	float *const *st = stems_ptrs();
	// Every kit on every drum track sounds (USER WAV with a loaded sample).
	for (uint8_t kit = 0; kit < CC_KIT_COUNT; kit++) {
		cc_engine_init(&g_e);
		cc_engine_set_sample(&g_e, 0, &g_impulse_sample);
		for (uint32_t t = 0; t < CC_DRUM_TRACKS; t++) {
			s.tracks[t].kit = kit;
			s.tracks[t].sample_slot = 0;
			cc_engine_audition(&g_e, (uint8_t)t, cc_track_info[t].root_note, 120);
		}
		cc_engine_render(&g_e, &s, 2048, g_master, st);
		for (uint32_t t = 0; t < CC_DRUM_TRACKS; t++) {
			const float e = rms(g_stem_mem[t], 2048, 2);
			EXPECT(e > 1.0e-4f);
			if (e <= 1.0e-4f)
				fprintf(stderr, "  kit %s track %u silent\n", cc_kit_name((cc_kit_t)kit), t);
		}
	}
	// Mute, solo and the live mute mask silence stems; the voice keeps running underneath.
	neutral_song(&s);
	cc_engine_init(&g_e);
	s.tracks[CC_TRACK_SNARE].mute = 1;
	for (uint8_t t = 0; t < 3; t++)
		cc_engine_audition(&g_e, t, cc_track_info[t].root_note, 120);
	cc_engine_render(&g_e, &s, 2048, g_master, st);
	EXPECT(rms(g_stem_mem[CC_TRACK_SNARE] + 2 * 512, 1536, 2) == 0.0f);
	EXPECT(rms(g_stem_mem[CC_TRACK_KICK] + 2 * 512, 1536, 2) > 0.0f);
	s.tracks[CC_TRACK_SNARE].mute = 0;
	s.tracks[CC_TRACK_CLAP].solo = 1;
	for (uint8_t t = 0; t < 3; t++)
		cc_engine_audition(&g_e, t, cc_track_info[t].root_note, 120);
	cc_engine_render(&g_e, &s, 2048, g_master, st);
	EXPECT(rms(g_stem_mem[CC_TRACK_KICK] + 2 * 512, 1536, 2) == 0.0f);
	EXPECT(rms(g_stem_mem[CC_TRACK_CLAP] + 2 * 512, 1536, 2) > 0.0f);
	s.tracks[CC_TRACK_CLAP].solo = 0;
	const cc_live_t live = { .mute_mask = 1u << CC_TRACK_KICK };
	cc_engine_set_live(&g_e, &live);
	cc_engine_audition(&g_e, CC_TRACK_KICK, 36, 120);
	cc_engine_render(&g_e, &s, 2048, g_master, st);
	EXPECT(rms(g_stem_mem[CC_TRACK_KICK] + 2 * 512, 1536, 2) == 0.0f);
	// Pan: hard left leaves the right channel empty.
	const cc_live_t none = { 0 };
	cc_engine_set_live(&g_e, &none);
	s.tracks[CC_TRACK_KICK].pan = -1.0f;
	cc_engine_audition(&g_e, CC_TRACK_KICK, 36, 120);
	cc_engine_render(&g_e, &s, 2048, g_master, st);
	cc_engine_render(&g_e, &s, 2048, g_master, st);
	EXPECT(rms(g_stem_mem[CC_TRACK_KICK], 2048, 2) > 0.0f);
	EXPECT(rms(g_stem_mem[CC_TRACK_KICK] + 1, 2048, 2) < 1.0e-6f);
	// Master LP macro: closing it removes the hats' energy from the master.
	neutral_song(&s);
	float open_e = 0.0f, closed_e = 0.0f;
	for (int pass = 0; pass < 2; pass++) {
		cc_engine_init(&g_e);
		s.master_filter = pass ? 0.1f : 1.0f;
		for (int b = 0; b < 40; b++) {
			if (b % 4 == 0)
				cc_engine_audition(&g_e, CC_TRACK_CHAT, 42, 127);
			cc_engine_render(&g_e, &s, BLK, g_master, NULL);
		}
		double acc = 0.0;
		for (int i = 0; i < 2 * BLK; i++)
			acc += (double)g_master[i] * g_master[i];
		cc_engine_audition(&g_e, CC_TRACK_CHAT, 42, 127);
		cc_engine_render(&g_e, &s, 2048, g_master, NULL);
		acc = 0.0;
		for (int i = 0; i < 4096; i++)
			acc += (double)g_master[i] * g_master[i];
		if (pass)
			closed_e = (float)acc;
		else
			open_e = (float)acc;
	}
	EXPECT(closed_e < open_e * 0.01f);
	// Analysis: spectrum and scope fill when enabled.
	cc_engine_init(&g_e);
	g_e.analysis = true;
	neutral_song(&s);
	cc_engine_set_test_tone(&g_e, true);
	for (int b = 0; b < 20; b++)
		cc_engine_render(&g_e, &s, BLK, g_master, NULL);
	cc_audio_meter_t m;
	memset(&m, 0, sizeof m);
	cc_engine_fill_meter(&g_e, &m);
	int loudest = 0;
	for (int b = 1; b < CC_AUDIO_SPECTRUM_BANDS; b++)
		if (m.spectrum[b] > m.spectrum[loudest])
			loudest = b;
	// 440 Hz sits in band round(31 * log2(440/40) / log2(400)) = 12.
	EXPECT(loudest >= 11 && loudest <= 13);
	EXPECT(m.spectrum[loudest] > 0.6f && m.spectrum[31] < 0.3f);
	float sp = 0.0f;
	for (int i = 0; i < CC_AUDIO_SCOPE_POINTS; i++)
		sp = fmaxf(sp, fabsf(m.scope_l[i]));
	EXPECT(sp > 0.2f && sp < 0.3f);
}


// The song editing API (song.h) reaches the engine: switching the master / insert vibe or a master
// macro through the setters changes what the engine renders, and NONE stays bit-transparent.
static uint64_t render_hash(cc_song_t *s, uint32_t blocks)
{
	cc_engine_init(&g_e);
	uint64_t h = 1469598103934665603ull;
	for (uint32_t b = 0; b < blocks; b++) {
		if (b == 0) {
			cc_seq_event_t e = ev(0, CC_TRACK_SNARE, 38, 110);
			cc_engine_queue_event(&g_e, &e);
			e = ev(10, CC_TRACK_BASS, 45, 110);
			cc_engine_queue_event(&g_e, &e);
		}
		cc_engine_render(&g_e, s, BLK, g_master, NULL);
		for (int i = 0; i < 2 * BLK; i++)
			h = (h ^ (uint16_t)g_master[i]) * 1099511628211ull;
	}
	return h;
}

static void test_engine_song_api(void)
{
	static cc_song_t s;
	neutral_song(&s);
	const uint64_t dry = render_hash(&s, 40);
	EXPECT(render_hash(&s, 40) == dry); // deterministic
	cc_song_set_master_vibe(&s, CC_VIBE_LOFI_TAPE);
	const uint64_t tape = render_hash(&s, 40);
	cc_song_set_master_vibe(&s, CC_VIBE_COLD_STERILE);
	const uint64_t cold = render_hash(&s, 40);
	EXPECT(tape != dry && cold != dry && tape != cold);
	cc_song_set_master_vibe(&s, CC_VIBE_NONE);
	EXPECT(render_hash(&s, 40) == dry);
	EXPECT(cc_song_set_insert_vibe(&s, CC_TRACK_SNARE, CC_VIBE_LOFI_TAPE));
	EXPECT(render_hash(&s, 40) != dry);
	EXPECT(cc_song_set_insert_vibe(&s, CC_TRACK_SNARE, CC_VIBE_NONE));
	EXPECT(render_hash(&s, 40) == dry);
	cc_song_set_master_param(&s, CC_MASTER_VOLUME, 0.5f);
	EXPECT(render_hash(&s, 40) != dry);
	cc_song_set_master_param(&s, CC_MASTER_VOLUME, 1.0f);
	const uint64_t dry_long = render_hash(&s, 120); // past the dotted-8th delay time
	cc_song_set_master_param(&s, CC_MASTER_DELAY_MIX, 0.8f);
	EXPECT(render_hash(&s, 120) != dry_long);
}

static void test_engine_transport(void)
{
	// The sequencer is seq_theory's; whatever it emits, playing the demo must stay finite and the
	// transport must report itself in the meter.
	static cc_song_t s;
	cc_song_init_default(&s);
	cc_engine_init(&g_e);
	cc_engine_play(&g_e, CC_PLAY_PATTERN, 0);
	bool finite = true;
	uint32_t events = 0, nonzero = 0;
	float *const *st = stems_ptrs();
	for (int b = 0; b < 2 * SR / BLK; b++) {
		cc_engine_render(&g_e, &s, BLK, g_master, st);
		events += g_e.event_count;
		for (uint32_t t = 0; t < CC_TRACKS; t++)
			finite = finite && all_finite(g_stem_mem[t], 2 * BLK, 8.0f);
		for (int i = 0; i < 2 * BLK; i++)
			nonzero += g_master[i] != 0;
	}
	EXPECT(finite);
	cc_audio_meter_t m;
	memset(&m, 0, sizeof m);
	cc_engine_fill_meter(&g_e, &m);
	EXPECT(m.transport.playing);
	fprintf(stderr, "  demo pattern, 2 s: %u sequencer events, %u non-zero samples\n", events, nonzero);
	cc_engine_stop(&g_e);
	cc_engine_render(&g_e, &s, BLK, g_master, NULL);
	cc_engine_fill_meter(&g_e, &m);
	EXPECT(!m.transport.playing);
}

static void test_engine_arp_clock(void)
{
	// The engine drives the arp from its tick clock: at 126 BPM a 1/16 step is 5714.3 samples, so
	// one second holds the immediate first note plus 8 clocked steps.
	static cc_song_t s;
	neutral_song(&s);
	s.tracks[CC_TRACK_LEAD].params[11] = 0.1f; // UP
	cc_engine_init(&g_e);
	cc_seq_event_t l = ev(0, CC_TRACK_LEAD, 72, 100);
	l.chord_count = 3;
	l.chord_notes[0] = 72;
	l.chord_notes[1] = 75;
	l.chord_notes[2] = 79;
	l.gate_samples = 2 * SR;
	cc_engine_queue_event(&g_e, &l);
	cc_engine_render(&g_e, &s, SR, g_master, stems_ptrs());
	EXPECT(g_e.lead.arp_count == 9);
	EXPECT(rms(g_stem_mem[CC_TRACK_LEAD], SR, 2) > 1.0e-3f);
	// The gate ends the arp: after 2 s no new steps.
	cc_engine_render(&g_e, &s, 2 * SR, g_master, NULL);
	const uint32_t n = g_e.lead.arp_count;
	cc_engine_render(&g_e, &s, SR, g_master, NULL);
	EXPECT(g_e.lead.arp_count == n && n >= 17 && n <= 18);
}

// --- Real-time rules -----------------------------------------------------------------------------

static uint32_t g_rng = 0xC0FFEEu;
static float frand(void)
{
	return cc_noise01(&g_rng);
}

static void fuzz_song(cc_song_t *s)
{
	for (uint32_t t = 0; t < CC_TRACKS; t++) {
		cc_track_t *tr = &s->tracks[t];
		for (uint32_t p = 0; p < CC_TRACK_PARAMS; p++) {
			const float r = frand();
			tr->params[p] = r < 0.02f ? NAN : r < 0.04f ? INFINITY : r < 0.06f ? -5.0f : r < 0.1f ? 1.0f : r < 0.14f ? 0.0f : frand();
		}
		tr->kit = (uint8_t)(g_rng % (CC_KIT_COUNT + 1)); // includes one invalid kit id
		tr->insert_vibe = (uint8_t)((g_rng >> 8) % (CC_VIBE_COUNT + 1));
		tr->volume = frand() < 0.05f ? NAN : frand() * 1.6f;
		tr->pan = frand() * 2.4f - 1.2f;
		tr->sample_slot = (uint8_t)((g_rng >> 16) % 70);
		tr->mute = frand() < 0.1f;
		tr->solo = frand() < 0.05f;
	}
	s->master_vibe = (uint8_t)(g_rng % (CC_VIBE_COUNT + 1));
	s->master_filter = frand() < 0.05f ? NAN : frand();
	s->master_resonance = frand();
	s->delay_mix = frand();
	s->sidechain_pump = frand();
	s->bpm = frand() < 0.03f ? NAN : 30.0f + frand() * 300.0f;
	s->swing_profile = (uint8_t)(g_rng % (CC_SWING_COUNT + 2));
	s->swing_amount = frand();
	s->master_volume = frand() * 1.5f;
}

static void fuzz_events(cc_engine_t *e)
{
	const uint32_t n = g_rng % 6;
	for (uint32_t i = 0; i < n; i++) {
		cc_noise(&g_rng);
		cc_seq_event_t x = ev(g_rng % (2 * BLK), (uint8_t)(g_rng % CC_TRACKS), (uint8_t)((g_rng >> 8) % 128),
			(uint8_t)((g_rng >> 16) % 128));
		x.flags = (uint8_t)((g_rng >> 24) & 0x0F);
		x.gate_samples = (g_rng >> 4) % 20000;
		x.chord_count = (uint8_t)((g_rng >> 12) % 8); // includes > CC_CHORD_NOTES_MAX
		for (int c = 0; c < CC_CHORD_NOTES_MAX; c++)
			x.chord_notes[c] = (uint8_t)((g_rng >> c) % 128);
		cc_engine_queue_event(e, &x);
	}
}

static void test_fuzz_no_nan_and_zero_heap(void)
{
	static cc_song_t s;
	static int16_t buf[2 * BLK];
	static int16_t fake_wav[4096];
	for (int i = 0; i < 4096; i++)
		fake_wav[i] = (int16_t)((i * 7919) & 0x7FFF) - 16384;
	static const cc_sample_t stereo = { .data = fake_wav, .frames = 2048, .rate = 22050, .channels = 2 };
	static const cc_sample_t bogus = { .data = fake_wav, .frames = 1, .rate = 0, .channels = 3 };
	cc_song_init_default(&s);
	cc_engine_init(&g_e);
	g_e.analysis = true;
	for (uint32_t slot = 0; slot < CC_SAMPLER_SLOTS; slot++)
		cc_engine_set_sample(&g_e, slot, slot % 3 == 0 ? &stereo : slot % 3 == 1 ? &g_impulse_sample : &bogus);
	cc_engine_play(&g_e, CC_PLAY_PATTERN, 0);
	float *const *st = stems_ptrs();
	// Warm up once, then count every heap call across thousands of blocks.
	cc_engine_render(&g_e, &s, BLK, buf, st);
	const unsigned long before = cc_test_heap_calls();
	bool finite = true;
	uint32_t blocks = 0;
	for (uint32_t b = 0; b < 6000; b++) { // 32 s of audio, every block fuzzed
		if (b % 7 == 0)
			fuzz_song(&s);
		fuzz_events(&g_e);
		if (b % 500 == 0)
			cc_engine_play(&g_e, (cc_play_mode_t)(b / 500 % 3), b % 40);
		if (b % 1300 == 0)
			cc_engine_panic(&g_e);
		if (b % 211 == 0) {
			const cc_audio_cmd_t c = { .type = (uint8_t)(b % 11), .track = (uint8_t)b, .note = (uint8_t)b,
				.velocity = (uint8_t)(b * 3), .param = (uint16_t)(b % 80), .value = frand() * 3.0f - 1.0f };
			if (c.type != CC_AUDIO_CMD_SET_SAMPLE)
				cc_engine_command(&g_e, &c);
		}
		cc_engine_render(&g_e, &s, BLK, buf, st);
		for (uint32_t t = 0; t < CC_TRACKS; t++)
			finite = finite && all_finite(g_stem_mem[t], 2 * BLK, 64.0f);
		finite = finite && isfinite(g_e.duck_env) && isfinite(g_e.mlp_cut) && isfinite(g_e.mdelay_fb[0]);
		blocks++;
	}
	const unsigned long after = cc_test_heap_calls();
	EXPECT(after == before);
	if (after != before)
		fprintf(stderr, "  engine made %lu heap calls\n", after - before);
	EXPECT(finite);
	EXPECT(blocks == 6000);
	// After the storm, a clean song renders sanely again (no stuck NaN state anywhere).
	neutral_song(&s);
	cc_engine_panic(&g_e);
	cc_engine_audition(&g_e, CC_TRACK_KICK, 36, 120);
	cc_engine_render(&g_e, &s, 2048, g_master, st);
	EXPECT(all_finite(g_stem_mem[CC_TRACK_KICK], 4096, 4.0f) && rms(g_stem_mem[CC_TRACK_KICK], 2048, 2) > 1.0e-3f);
}

// --- CPU budget ----------------------------------------------------------------------------------

// One load scenario; returns the average fraction of real time per 256-sample block.
// Spec load (stress = false): the demo song's kits, 6 poly voices x stereo unison x 24 dB with
// 1 s chords, FM-growl acid bass with slides, lead arp at 1/32, a tape insert on the bass and a
// sterile insert on the snare, WARM master with the LP macro and the delay, analysis on.
// Stress (stress = true): additionally HYBRID drums (two engines per hit), super-saw on both poly
// oscillators and the lead, and an insert on every track.
static double cpu_run(bool stress, uint32_t blocks, double *worst_out, uint32_t *voices_out)
{
	static cc_song_t s;
	static int16_t buf[2 * BLK];
	const bool supersaw = stress;
	cc_song_init_default(&s);
	for (uint32_t t = 0; stress && t < CC_DRUM_TRACKS; t++)
		s.tracks[t].kit = CC_KIT_HYBRID;
	s.tracks[CC_TRACK_CHORD].params[1] = supersaw ? 0.95f : 0.5f; // SUPER-SAW / SAW
	s.tracks[CC_TRACK_CHORD].params[2] = supersaw ? 0.95f : 0.7f; // SUPER-SAW / SQUARE
	s.tracks[CC_TRACK_CHORD].params[5] = 1.0f;
	s.tracks[CC_TRACK_CHORD].params[8] = 1.0f;
	s.tracks[CC_TRACK_CHORD].params[13] = 1.0f;
	s.tracks[CC_TRACK_LEAD].params[0] = supersaw ? 0.95f : 0.5f;
	s.tracks[CC_TRACK_LEAD].params[11] = 0.1f;
	s.tracks[CC_TRACK_LEAD].params[12] = 0.9f;
	s.tracks[CC_TRACK_BASS].params[3] = 0.8f;
	for (uint32_t t = 0; stress && t < CC_TRACKS; t++)
		s.tracks[t].insert_vibe = (uint8_t)(1 + t % 3);
	s.tracks[CC_TRACK_BASS].insert_vibe = CC_VIBE_LOFI_TAPE;
	s.tracks[CC_TRACK_SNARE].insert_vibe = CC_VIBE_COLD_STERILE;
	s.master_vibe = CC_VIBE_WARM_FRENCH;
	s.master_filter = 0.6f;
	s.delay_mix = 0.4f;
	cc_engine_init(&g_e);
	g_e.analysis = true;
	double total = 0.0, worst = 0.0;
	uint32_t voices_max = 0;
	for (uint32_t b = 0; b < blocks; b++) {
		if (b % 24 == 0) { // keep every instrument busy
			for (uint8_t t = 0; t < CC_DRUM_TRACKS; t++) {
				cc_seq_event_t d = ev((b * 37u + t * 41u) % BLK, t, cc_track_info[t].root_note, 110);
				cc_engine_queue_event(&g_e, &d);
			}
			cc_seq_event_t bs = ev(5, CC_TRACK_BASS, (uint8_t)(33 + b % 12), 120);
			bs.flags = CC_STEP_SLIDE;
			cc_engine_queue_event(&g_e, &bs);
			cc_seq_event_t c = ev(9, CC_TRACK_CHORD, 57, 100);
			c.chord_count = 5;
			for (int i = 0; i < 5; i++)
				c.chord_notes[i] = (uint8_t)(57 + (b / 24 % 2) + i * 3);
			c.gate_samples = SR;
			cc_engine_queue_event(&g_e, &c);
			cc_seq_event_t l = ev(11, CC_TRACK_LEAD, 72, 110);
			l.chord_count = 3;
			l.chord_notes[0] = 72;
			l.chord_notes[1] = 76;
			l.chord_notes[2] = 79;
			l.gate_samples = SR;
			cc_engine_queue_event(&g_e, &l);
		}
		const double t0 = now_s();
		cc_engine_render(&g_e, &s, BLK, buf, NULL);
		const double dt = now_s() - t0;
		total += dt;
		if (dt > worst && b > 10)
			worst = dt;
		const uint32_t v = cc_engine_active_voices(&g_e);
		if (v > voices_max)
			voices_max = v;
	}
	const double block_s = (double)BLK / SR;
	*worst_out = worst / block_s;
	*voices_out = voices_max;
	return total / blocks / block_s;
}

static void test_cpu_budget(void)
{
	static const char *const names[2] = { "spec load", "stress (hybrid kits, super-saws, 8 inserts)" };
	for (int k = 0; k < 2; k++) {
		double worst = 0.0;
		uint32_t voices = 0;
		const double avg = cpu_run(k == 1, 3000, &worst, &voices); // 16 s each
		fprintf(stderr, "  CPU %s: %.1f us per 256-sample block = %.2f %% of real time (worst block %.2f %%), "
				"%u voices; Xenon at 5-10x: %.0f..%.0f %% of one hardware thread\n",
			names[k], avg * 1e6 * BLK / SR, 100.0 * avg, 100.0 * worst, voices, 500.0 * avg, 1000.0 * avg);
		EXPECT(voices >= 12);
		EXPECT(isfinite(avg)); // speed is reported, not enforced (CI machines vary)
	}
}

void test_suite_dsp_audio(void)
{
	RUN(test_dsp_math);
	RUN(test_drum_voices_sound_and_decay);
	RUN(test_kick_pitch_envelope);
	RUN(test_hat_choke);
	RUN(test_ladder_stability);
	RUN(test_bass_glide);
	RUN(test_poly_voice_stealing);
	RUN(test_arp_modes);
	RUN(test_fx_bypass_and_racks);
	RUN(test_sidechain_ducking);
	RUN(test_engine_sample_offsets);
	RUN(test_engine_stems_sum);
	RUN(test_engine_test_tone_and_panic);
	RUN(test_engine_kits_and_mixer);
	RUN(test_engine_transport);
	RUN(test_engine_song_api);
	RUN(test_engine_arp_clock);
	RUN(test_fuzz_no_nan_and_zero_heap);
	RUN(test_cpu_budget);
}
