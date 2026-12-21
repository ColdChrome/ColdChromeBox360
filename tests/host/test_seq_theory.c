// seq_theory host tests: clock/groove engine, theory engine, generator, undo/redo history.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "sequencer/clock.h"
#include "sequencer/history.h"
#include "sequencer/pattern.h"
#include "sequencer/song.h"
#include "sequencer/theory.h"
#include "test_harness.h"

// Songs are ~70 KB: static, never on the stack.
static cc_song_t g_song, g_song2;
static cc_sequencer_t g_seq, g_seq2;

typedef struct {
	uint64_t at; // absolute sample since play
	cc_seq_event_t e;
} rec_t;

enum { REC_MAX = 40000 };
static rec_t g_rec[REC_MAX], g_rec2[REC_MAX];

static void song_blank(cc_song_t *s, float bpm)
{
	cc_song_init_default(s);
	for (uint32_t i = 0; i < CC_PATTERN_SLOTS; i++) {
		char name[4];
		cc_song_slot_name(i, name);
		cc_pattern_clear(&s->patterns[i], name);
	}
	s->bpm = bpm;
	s->swing_profile = CC_SWING_LINEAR;
	s->swing_amount = 0.5f;
	s->energy = 0.5f;
	s->current_pattern = 0;
}

static void set_step(cc_song_t *s, uint32_t slot, uint32_t track, uint32_t step, uint8_t vel, int8_t pitch,
	uint8_t flags, uint8_t chord)
{
	cc_step_t *st = &s->patterns[slot].steps[track][step];
	st->velocity = vel;
	st->pitch = pitch;
	st->flags = flags;
	st->chord = chord;
}

// Runs the sequencer for `frames` samples in blocks, recording events with absolute positions.
// Also checks each block's events are sorted and inside the block.
static uint32_t run(cc_sequencer_t *seq, const cc_song_t *song, uint64_t frames, uint32_t block, rec_t *rec,
	uint32_t rec_max, uint64_t *clock, bool *sorted_ok)
{
	uint32_t count = 0;
	cc_seq_event_t ev[CC_SEQ_MAX_EVENTS];
	uint64_t done = 0;
	while (done < frames) {
		const uint32_t n = (uint32_t)(frames - done < block ? frames - done : block);
		const uint32_t k = cc_sequencer_process(seq, song, n, ev, CC_SEQ_MAX_EVENTS);
		for (uint32_t i = 0; i < k; i++) {
			if (sorted_ok && (ev[i].sample_offset >= n || (i && ev[i].sample_offset < ev[i - 1].sample_offset)))
				*sorted_ok = false;
			if (count < rec_max) {
				rec[count].at = *clock + ev[i].sample_offset;
				rec[count].e = ev[i];
			}
			count++;
		}
		done += n;
		*clock += n;
	}
	return count < rec_max ? count : rec_max;
}

static uint32_t count_track(const rec_t *rec, uint32_t n, uint32_t track)
{
	uint32_t c = 0;
	for (uint32_t i = 0; i < n; i++)
		c += rec[i].e.track == track;
	return c;
}

static double samples_per_tick(float bpm)
{
	return 48000.0 * 60.0 / ((double)bpm * CC_PPQN);
}

// --- Theory -----------------------------------------------------------------------------------

static void test_rng(void)
{
	cc_rng_t a, b;
	cc_rng_seed(&a, 42);
	cc_rng_seed(&b, 42);
	bool same = true, unit_ok = true, range_ok = true;
	for (int i = 0; i < 1000; i++)
		same &= cc_rng_next(&a) == cc_rng_next(&b);
	for (int i = 0; i < 1000; i++) {
		const float u = cc_rng_unit(&a);
		unit_ok &= u >= 0.0f && u < 1.0f;
		range_ok &= cc_rng_range(&a, 7) < 7;
	}
	EXPECT(same);
	EXPECT(unit_ok);
	EXPECT(range_ok);
	EXPECT(cc_rng_range(&a, 0) == 0);
	cc_rng_seed(&b, 43);
	EXPECT(cc_rng_next(&a) != cc_rng_next(&b));
	EXPECT(cc_hash64(1, 2) == cc_hash64(1, 2));
	EXPECT(cc_hash64(1, 2) != cc_hash64(2, 1));
	// Distribution sanity: 6 buckets within 10% of uniform over 60k draws.
	uint32_t buckets[6] = { 0 };
	for (int i = 0; i < 60000; i++)
		buckets[cc_rng_range(&a, 6)]++;
	bool flat = true;
	for (int i = 0; i < 6; i++)
		flat &= buckets[i] > 9000 && buckets[i] < 11000;
	EXPECT(flat);
}

static void test_scales(void)
{
	static const int8_t major[8] = { 0, 2, 4, 5, 7, 9, 11, 12 };
	static const int8_t minor[8] = { 0, 2, 3, 5, 7, 8, 10, 12 };
	static const int8_t dorian[8] = { 0, 2, 3, 5, 7, 9, 10, 12 };
	static const int8_t phryg[8] = { 0, 1, 3, 5, 7, 8, 10, 12 };
	static const int8_t lyd[8] = { 0, 2, 4, 6, 7, 9, 11, 12 };
	for (int d = 0; d < 8; d++) {
		EXPECT(cc_scale_degree_to_semitone(CC_SCALE_MAJOR, d) == major[d]);
		EXPECT(cc_scale_degree_to_semitone(CC_SCALE_MINOR, d) == minor[d]);
		EXPECT(cc_scale_degree_to_semitone(CC_SCALE_DORIAN, d) == dorian[d]);
		EXPECT(cc_scale_degree_to_semitone(CC_SCALE_PHRYGIAN, d) == phryg[d]);
		EXPECT(cc_scale_degree_to_semitone(CC_SCALE_LYDIAN, d) == lyd[d]);
	}
	EXPECT(cc_scale_degree_to_semitone(CC_SCALE_PENTATONIC_MAJOR, 5) == 12);
	EXPECT(cc_scale_degree_to_semitone(CC_SCALE_PENTATONIC_MINOR, 2) == 5);
	EXPECT(cc_scale_degree_to_semitone(CC_SCALE_MINOR, -1) == -2);
	EXPECT(cc_scale_degree_to_semitone(CC_SCALE_MINOR, -7) == -12);
	EXPECT(cc_scale_degree_to_semitone(CC_SCALE_PENTATONIC_MINOR, -1) == -2);
	EXPECT(cc_scale_size(CC_SCALE_PENTATONIC_MAJOR) == 5 && cc_scale_size(CC_SCALE_LYDIAN) == 7);
	// Inverse: every degree round-trips; off-scale semitones snap to a neighbour.
	bool rt = true;
	for (int s = 0; s < CC_SCALE_COUNT; s++)
		for (int d = -14; d <= 14; d++)
			rt &= cc_scale_semitone_to_degree((cc_scale_t)s, cc_scale_degree_to_semitone((cc_scale_t)s, d)) == d;
	EXPECT(rt);
	EXPECT(cc_scale_semitone_to_degree(CC_SCALE_MAJOR, 1) == 0); // C# -> C (ties go down)
	EXPECT(cc_scale_semitone_to_degree(CC_SCALE_PENTATONIC_MAJOR, 11) == 5); // B -> next C
	EXPECT(cc_scale_semitone_to_degree(CC_SCALE_PENTATONIC_MINOR, 11) == 4); // tie: down to Bb
	EXPECT(cc_theory_harmony_scale(CC_SCALE_PENTATONIC_MINOR) == CC_SCALE_MINOR);
	EXPECT(cc_theory_harmony_scale(CC_SCALE_PENTATONIC_MAJOR) == CC_SCALE_MAJOR);
	EXPECT(cc_theory_harmony_scale(CC_SCALE_DORIAN) == CC_SCALE_DORIAN);
	// Diatonic qualities: C major I maj7, ii m7, V7; A minor i m, VII maj.
	EXPECT(cc_theory_diatonic_quality(CC_SCALE_MAJOR, 0, true) == CC_CHORD_MAJ7);
	EXPECT(cc_theory_diatonic_quality(CC_SCALE_MAJOR, 1, true) == CC_CHORD_MIN7);
	EXPECT(cc_theory_diatonic_quality(CC_SCALE_MAJOR, 4, true) == CC_CHORD_DOM7);
	EXPECT(cc_theory_diatonic_quality(CC_SCALE_MINOR, 0, false) == CC_CHORD_MIN);
	EXPECT(cc_theory_diatonic_quality(CC_SCALE_MINOR, 6, false) == CC_CHORD_MAJ);
	EXPECT(cc_theory_diatonic_quality(CC_SCALE_MAJOR, 6, false) == CC_CHORD_SUS4); // vii dim stand-in
}

static void test_notes(void)
{
	song_blank(&g_song, 120.0f);
	g_song.root_key = 9; // A
	g_song.scale = CC_SCALE_MINOR;
	EXPECT(cc_theory_note(&g_song, CC_TRACK_BASS, 0) == 33);  // A1
	EXPECT(cc_theory_note(&g_song, CC_TRACK_CHORD, 0) == 57); // A3
	EXPECT(cc_theory_note(&g_song, CC_TRACK_LEAD, 0) == 69);  // A4
	EXPECT(cc_theory_note(&g_song, CC_TRACK_LEAD, 2) == 72);  // C5 (minor third)
	EXPECT(cc_theory_note(&g_song, CC_TRACK_BASS, 7) == 45);
	EXPECT(cc_theory_note(&g_song, CC_TRACK_KICK, 0) == 36);
	EXPECT(cc_theory_note(&g_song, CC_TRACK_KICK, -2) == 34); // drums: chromatic tuning
	g_song.root_key = 0;
	EXPECT(cc_theory_note(&g_song, CC_TRACK_CHORD, 0) == 60);
	g_song.root_key = 5; // F: bass folds to F2 41 (within +5 of 36)
	EXPECT(cc_theory_note(&g_song, CC_TRACK_BASS, 0) == 41);
	// Pentatonic songs: lead uses the pentatonic, bass/chords the parent minor.
	g_song.root_key = 9;
	g_song.scale = CC_SCALE_PENTATONIC_MINOR;
	EXPECT(cc_theory_note(&g_song, CC_TRACK_LEAD, 1) == 72);  // pent minor degree 1 = b3
	EXPECT(cc_theory_note(&g_song, CC_TRACK_CHORD, 1) == 59); // minor degree 1 = 2nd
	// Clamped to MIDI range.
	EXPECT(cc_theory_note(&g_song, CC_TRACK_LEAD, 100) == 127);
	EXPECT(cc_theory_note(&g_song, CC_TRACK_BASS, -100) == 0);
}

static bool pitch_classes_match(const uint8_t *notes, uint32_t n, uint8_t root, cc_chord_quality_t q)
{
	uint8_t iv[CC_CHORD_NOTES_MAX];
	const uint32_t m = cc_chord_intervals(q, iv);
	if (m != n)
		return false;
	for (uint32_t i = 0; i < m; i++) {
		bool found = false;
		for (uint32_t j = 0; j < n; j++)
			found |= (notes[j] % 12) == ((root + iv[i]) % 12);
		if (!found)
			return false;
	}
	return true;
}

static void test_chords(void)
{
	uint8_t out[CC_CHORD_NOTES_MAX];
	EXPECT(cc_theory_chord(57, CC_CHORD_MIN, NULL, 0, out, 5) == 3 && out[0] == 57 && out[1] == 60 && out[2] == 64);
	EXPECT(cc_theory_chord(60, CC_CHORD_MAJ7, NULL, 0, out, 5) == 4 && out[3] == 71);
	EXPECT(cc_theory_chord(60, CC_CHORD_DOM7, NULL, 0, out, 5) == 4 && out[3] == 70);
	EXPECT(cc_theory_chord(60, CC_CHORD_MIN7, NULL, 0, out, 5) == 4 && out[1] == 63 && out[3] == 70);
	EXPECT(cc_theory_chord(60, CC_CHORD_MIN9, NULL, 0, out, 5) == 5 && out[4] == 74);
	EXPECT(cc_theory_chord(60, CC_CHORD_SUS4, NULL, 0, out, 5) == 3 && out[1] == 65);
	EXPECT(cc_theory_chord(60, CC_CHORD_MAJ, NULL, 0, out, 5) == 3 && out[1] == 64);
	EXPECT(cc_theory_chord(60, CC_CHORD_MIN9, NULL, 0, out, 3) == 3); // respects max
	EXPECT(strcmp(cc_chord_name(CC_CHORD_MIN9), "m9") == 0);
	EXPECT(strcmp(cc_chord_name(CC_CHORD_DOM7), "7") == 0);

	// ii-V-I-vi in C: voice-led movement is far smaller than jumping between root positions.
	static const uint8_t roots[4] = { 62, 67, 60, 57 };
	static const cc_chord_quality_t qs[4] = { CC_CHORD_MIN7, CC_CHORD_DOM7, CC_CHORD_MAJ7, CC_CHORD_MIN7 };
	uint8_t prev[CC_CHORD_NOTES_MAX], cur[CC_CHORD_NOTES_MAX], rp_prev[CC_CHORD_NOTES_MAX], rp[CC_CHORD_NOTES_MAX];
	uint32_t pn = cc_theory_chord(roots[0], qs[0], NULL, 0, prev, 5);
	memcpy(rp_prev, prev, pn);
	uint32_t led = 0, plain = 0;
	bool pcs = true;
	for (int k = 1; k < 4; k++) {
		const uint32_t n = cc_theory_chord(roots[k], qs[k], prev, pn, cur, 5);
		const uint32_t rn = cc_theory_chord(roots[k], qs[k], NULL, 0, rp, 5);
		pcs &= pitch_classes_match(cur, n, roots[k], qs[k]);
		led += cc_theory_voice_distance(cur, n, prev, pn);
		plain += cc_theory_voice_distance(rp, rn, rp_prev, pn);
		memcpy(prev, cur, n);
		memcpy(rp_prev, rp, rn);
		pn = n;
	}
	EXPECT(pcs);
	EXPECT(led <= 12);  // textbook ii-V-I-vi voice leading moves a handful of semitones
	EXPECT(led < plain);
	EXPECT(cc_theory_voice_distance((const uint8_t[]){ 60, 64, 67 }, 3, (const uint8_t[]){ 60, 65, 69 }, 3) == 3);

	// Long random walks keep every chord's notes right and its register stable (no creep).
	cc_rng_t r;
	cc_rng_seed(&r, 7);
	pn = 0;
	bool stable = true, right = true, sorted = true;
	uint32_t worst = 0;
	for (int i = 0; i < 5000; i++) {
		const uint8_t root = (uint8_t)(55 + cc_rng_range(&r, 12));
		const cc_chord_quality_t q = (cc_chord_quality_t)cc_rng_range(&r, CC_CHORD_COUNT);
		const uint32_t n = cc_theory_chord(root, q, pn ? prev : NULL, pn, cur, 5);
		right &= pitch_classes_match(cur, n, root, q);
		stable &= cur[0] >= root - 12 && cur[0] <= root + 12;
		for (uint32_t j = 1; j < n; j++)
			sorted &= cur[j] > cur[j - 1];
		if (pn) {
			const uint32_t d = cc_theory_voice_distance(cur, n, prev, pn);
			worst = d > worst ? d : worst;
		}
		memcpy(prev, cur, n);
		pn = n;
	}
	EXPECT(right);
	EXPECT(stable);
	EXPECT(sorted);
	EXPECT(worst <= 24); // even a tritone root jump between 5-note chords stays smooth
}

// --- Swing ------------------------------------------------------------------------------------

static void test_swing(void)
{
	song_blank(&g_song, 120.0f);
	static const struct {
		uint8_t profile;
		int32_t odd;
	} k[] = {
		{ CC_SWING_LINEAR, 0 }, { CC_SWING_MPC_54, 19 }, { CC_SWING_MPC_58, 38 }, { CC_SWING_MPC_62, 58 },
		{ CC_SWING_MPC_66, 77 }, { CC_SWING_MPC_71, 101 }, { CC_SWING_SP1200, 40 },
	};
	for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
		g_song.swing_profile = k[i].profile;
		bool ok = true;
		for (uint32_t t = 0; t < CC_TRACKS; t++)
			for (uint32_t s = 0; s < 64; s++)
				ok &= cc_swing_offset_ticks(&g_song, t, s, s / 16) == ((s & 1) ? k[i].odd : 0);
		EXPECT(ok);
	}
	EXPECT(cc_swing_offset_ticks(&g_song, 0, 3, 0) % 10 == 0); // SP-1200 grid: 96 PPQN
	g_song.swing_profile = CC_SWING_MPC_CUSTOM;
	g_song.swing_amount = 0.56f;
	EXPECT(cc_swing_offset_ticks(&g_song, 0, 1, 0) == 29);
	g_song.swing_amount = 0.75f;
	EXPECT(cc_swing_offset_ticks(&g_song, 0, 1, 0) == 120);
	g_song.swing_amount = 0.95f; // clamped to the MPC's 75%
	EXPECT(cc_swing_offset_ticks(&g_song, 0, 1, 0) == 120);
	g_song.swing_amount = 0.51f;
	EXPECT(cc_swing_offset_ticks(&g_song, 0, 1, 0) == 5);
	EXPECT(cc_swing_offset_ticks(&g_song, 0, 2, 0) == 0);
	g_song.swing_profile = CC_SWING_PUSHED;
	g_song.swing_amount = 0.42f;
	EXPECT(cc_swing_offset_ticks(&g_song, 3, 1, 0) == -38);
	EXPECT(cc_swing_offset_ticks(&g_song, 3, 2, 0) == 0);
	g_song.swing_amount = 0.58f; // mirrored
	EXPECT(cc_swing_offset_ticks(&g_song, 3, 1, 0) == -38);
	g_song.swing_amount = 0.30f; // clamped to 40%
	EXPECT(cc_swing_offset_ticks(&g_song, 3, 1, 0) == -48);

	// Dilla: kick sits late, snare and hats early on average; reproducible; drift is smooth.
	g_song.swing_profile = CC_SWING_DILLA;
	int64_t kick = 0, snare = 0, hat = 0;
	bool bounded = true, smooth = true;
	for (uint64_t seed = 1; seed <= 200; seed++) {
		g_song.seed = seed * 0x9E3779B97F4A7C15ull;
		for (uint32_t bar = 0; bar < 8; bar++)
			for (uint32_t s = 0; s < 14; s += 2) {
				const int32_t k0 = cc_swing_offset_ticks(&g_song, CC_TRACK_KICK, s, bar);
				kick += k0;
				snare += cc_swing_offset_ticks(&g_song, CC_TRACK_SNARE, s, bar);
				hat += cc_swing_offset_ticks(&g_song, CC_TRACK_CHAT, s, bar);
				bounded &= k0 > -60 && k0 < 60;
				// Same track, adjacent even steps: only the per-hit jitter and the drift's slope.
				const int32_t k1 = cc_swing_offset_ticks(&g_song, CC_TRACK_KICK, s + 2, bar);
				smooth &= abs(k1 - k0) <= 10;
			}
	}
	EXPECT(kick > 0);
	EXPECT(snare < 0);
	EXPECT(hat < 0);
	EXPECT(kick > snare + 200 * 8 * 8 * 10);
	EXPECT(bounded);
	EXPECT(smooth);
	g_song.seed = 1234;
	const int32_t a = cc_swing_offset_ticks(&g_song, CC_TRACK_SNARE, 5, 3);
	EXPECT(a == cc_swing_offset_ticks(&g_song, CC_TRACK_SNARE, 5, 3));
	bool differs = false;
	for (uint64_t s = 1; s < 20; s++) {
		g_song.seed = 1234 + s;
		differs |= cc_swing_offset_ticks(&g_song, CC_TRACK_SNARE, 5, 3) != a;
	}
	EXPECT(differs);
}

// --- Clock timing -----------------------------------------------------------------------------

static void test_timing_at(float bpm, uint32_t block)
{
	song_blank(&g_song, bpm);
	for (uint32_t s = 0; s < 16; s += 4)
		set_step(&g_song, 0, CC_TRACK_KICK, s, 100, 0, 0, 0);
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	uint64_t clock = 0;
	bool sorted = true;
	const uint64_t frames = 48000ull * 10;
	const uint32_t n = run(&g_seq, &g_song, frames, block, g_rec, REC_MAX, &clock, &sorted);
	EXPECT(sorted);
	uint32_t k = 0;
	bool exact = true, close = true;
	for (uint32_t i = 0; i < n; i++) {
		if (g_rec[i].e.track != CC_TRACK_KICK)
			continue;
		const uint64_t tick = (uint64_t)k * 4 * CC_TICKS_PER_STEP;
		exact &= g_rec[i].at == cc_seq_tick_to_sample(tick, bpm, 48000);
		close &= fabs((double)g_rec[i].at - (double)tick * samples_per_tick(bpm)) <= 1.0;
		exact &= g_rec[i].e.velocity > 0 && g_rec[i].e.note == 36;
		k++;
	}
	const uint32_t beats = (uint32_t)((double)frames / (samples_per_tick(bpm) * CC_PPQN - 1e-9)) + 1;
	EXPECT(exact);
	EXPECT(close);
	EXPECT(k == beats || k + 1 == beats || k == beats + 1);
	// Transport reads the exact tick.
	const uint64_t milli = (uint64_t)(bpm * 1000.0f + 0.5f);
	EXPECT(g_seq.pos.tick == frames * milli * CC_PPQN / (48000ull * 60000ull));
}

static void test_timing(void)
{
	test_timing_at(126.0f, 256);
	test_timing_at(90.0f, 256);
	test_timing_at(140.0f, 64);
	test_timing_at(174.5f, 1000);
	test_timing_at(60.0f, 4096); // big blocks are sliced internally
}

static void test_swing_timing(void)
{
	song_blank(&g_song, 120.0f);
	g_song.swing_profile = CC_SWING_MPC_58;
	g_song.energy = 1.0f;
	for (uint32_t s = 0; s < 16; s++)
		set_step(&g_song, 0, CC_TRACK_BASS, s, 100, 0, 0, 0);
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	uint64_t clock = 0;
	const uint32_t n = run(&g_seq, &g_song, 48000 * 2, 256, g_rec, REC_MAX, &clock, NULL); // 1 bar at 120
	bool ok = true;
	uint32_t k = 0;
	for (uint32_t i = 0; i < n; i++) {
		if (g_rec[i].e.track != CC_TRACK_BASS)
			continue;
		const uint64_t tick = (uint64_t)k * CC_TICKS_PER_STEP + ((k & 1) ? 38 : 0);
		ok &= g_rec[i].at == cc_seq_tick_to_sample(tick, 120.0f, 48000);
		k++;
	}
	EXPECT(ok);
	EXPECT(k == 16);

	// Pushed swing pulls odd steps early, step 1 lands before its grid line.
	g_song.swing_profile = CC_SWING_PUSHED;
	g_song.swing_amount = 0.42f;
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	clock = 0;
	const uint32_t m = run(&g_seq, &g_song, 48000, 128, g_rec, REC_MAX, &clock, NULL);
	uint32_t bass_seen = 0;
	uint64_t second = 0;
	for (uint32_t i = 0; i < m; i++)
		if (g_rec[i].e.track == CC_TRACK_BASS && ++bass_seen == 2)
			second = g_rec[i].at;
	EXPECT(bass_seen >= 8 && second == cc_seq_tick_to_sample(240 - 38, 120.0f, 48000));
}

static void test_hour_drift(void)
{
	song_blank(&g_song, 126.0f);
	set_step(&g_song, 0, CC_TRACK_KICK, 0, 100, 0, 0, 0);
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	cc_seq_event_t ev[CC_SEQ_MAX_EVENTS];
	uint64_t clock = 0, last_kick = 0, kicks = 0;
	const uint64_t hour = 48000ull * 3600;
	while (clock < hour) {
		const uint32_t n = cc_sequencer_process(&g_seq, &g_song, 256, ev, CC_SEQ_MAX_EVENTS);
		for (uint32_t i = 0; i < n; i++)
			if (ev[i].track == CC_TRACK_KICK) {
				last_kick = clock + ev[i].sample_offset;
				kicks++;
			}
		clock += 256;
	}
	// 126 BPM for an hour: 7,257,600 ticks exactly, 1890 bars.
	EXPECT(g_seq.pos.tick == 7257600ull && g_seq.frac == 0);
	EXPECT(kicks == 1890);
	const double expect_last = (double)(kicks - 1) * 16 * CC_TICKS_PER_STEP * samples_per_tick(126.0f);
	EXPECT(fabs((double)last_kick - expect_last) <= 1.0);
}

static void test_tempo_change(void)
{
	song_blank(&g_song, 120.0f);
	for (uint32_t s = 0; s < 16; s++)
		set_step(&g_song, 0, CC_TRACK_KICK, s, 100, 0, 0, 0);
	g_song.energy = 1.0f;
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	cc_seq_event_t ev[CC_SEQ_MAX_EVENTS];
	uint32_t kicks = 0;
	bool monotonic = true;
	uint64_t clock = 0, last = 0;
	cc_rng_t r;
	cc_rng_seed(&r, 99);
	// Wild tempo moves every block: every 16th still fires exactly once, in order.
	for (int b = 0; b < 4000; b++) {
		g_song.bpm = 60.0f + (float)cc_rng_range(&r, 200) + 0.37f;
		const uint32_t n = cc_sequencer_process(&g_seq, &g_song, 128, ev, CC_SEQ_MAX_EVENTS);
		for (uint32_t i = 0; i < n; i++)
			if (ev[i].track == CC_TRACK_KICK) {
				const uint64_t at = clock + ev[i].sample_offset;
				monotonic &= kicks == 0 || at > last;
				last = at;
				kicks++;
			}
		clock += 128;
	}
	// Steps whose tick has passed: the last one at or before the playhead (fills drop pos 15 at
	// energy 1 every 4th bar, so count those out).
	const uint64_t steps = g_seq.pos.tick / CC_TICKS_PER_STEP + 1;
	uint32_t expected = 0;
	for (uint64_t s = 0; s < steps; s++)
		expected += !((s % 16) == 15 && ((s / 16) % 4) == 3);
	EXPECT(monotonic);
	EXPECT(kicks == expected || kicks + 1 == expected);
}

// --- Pattern loop and chain -------------------------------------------------------------------

static void test_pattern_loop(void)
{
	song_blank(&g_song, 120.0f);
	cc_pattern_set_length(&g_song.patterns[3], 32);
	set_step(&g_song, 3, CC_TRACK_KICK, 0, 100, 0, 0, 0);
	set_step(&g_song, 3, CC_TRACK_KICK, 20, 100, 0, 0, 0);
	set_step(&g_song, 5, CC_TRACK_SNARE, 4, 100, 0, 0, 0);
	EXPECT(cc_pattern_length(&g_song.patterns[3]) == 32);
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 3);
	g_song.current_pattern = 3;
	uint64_t clock = 0;
	// 4 bars at 120 BPM = 8 s: the 2-bar pattern plays twice -> kicks at steps 0,20,32,52.
	const uint32_t n = run(&g_seq, &g_song, 48000 * 8 - 1, 256, g_rec, REC_MAX, &clock, NULL);
	uint32_t k = 0;
	bool ok = true;
	static const uint32_t at_steps[4] = { 0, 20, 32, 52 };
	for (uint32_t i = 0; i < n; i++)
		if (g_rec[i].e.track == CC_TRACK_KICK) {
			ok &= k < 4 && g_rec[i].at == cc_seq_tick_to_sample(at_steps[k] * 240ull, 120.0f, 48000);
			k++;
		}
	EXPECT(ok && k == 4);
	EXPECT(g_seq.pos.pattern == 3);
	EXPECT(g_seq.pos.bar == 3);
	EXPECT(g_seq.pos.step == 31);

	// Playhead readout follows the exact tick.
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 3);
	clock = 0;
	run(&g_seq, &g_song, cc_seq_tick_to_sample(5 * 240 + 10, 120.0f, 48000), 256, g_rec, REC_MAX, &clock, NULL);
	EXPECT(g_seq.pos.step == 5 && g_seq.pos.playing && g_seq.pos.mode == CC_PLAY_PATTERN);

	// Selecting another pattern mid-bar switches at the next bar line, from its step 0.
	g_song.current_pattern = 5;
	clock = 0;
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 3);
	run(&g_seq, &g_song, 256, 256, g_rec, REC_MAX, &clock, NULL);   // first block sees current=5
	g_song.current_pattern = 3;
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 3);
	clock = 0;
	run(&g_seq, &g_song, 48000, 256, g_rec, REC_MAX, &clock, NULL); // half a bar of A4
	g_song.current_pattern = 5;
	const uint32_t m = run(&g_seq, &g_song, 48000 * 2, 256, g_rec, REC_MAX, &clock, NULL);
	bool switched = false;
	for (uint32_t i = 0; i < m; i++)
		if (g_rec[i].e.track == CC_TRACK_SNARE)
			switched = g_rec[i].at == cc_seq_tick_to_sample((16 + 4) * 240ull, 120.0f, 48000);
	EXPECT(switched);
	EXPECT(g_seq.pos.pattern == 5);

	cc_sequencer_stop(&g_seq);
	EXPECT(!g_seq.pos.playing && g_seq.pos.tick == 0);
	cc_seq_event_t ev[4];
	EXPECT(cc_sequencer_process(&g_seq, &g_song, 256, ev, 4) == 0);
}

static void test_chain(void)
{
	song_blank(&g_song, 120.0f);
	// Block 0: A1 x1 bar, block 1: A2 x2 bars (energy 0 -> 1, filter 1 -> 0, clap muted), block 2: B1 x1.
	for (uint32_t slot = 0; slot < 3; slot++) {
		const uint32_t ps = slot == 2 ? 16 : slot;
		set_step(&g_song, ps, CC_TRACK_KICK, 0, 100, (int8_t)slot, 0, 0);
		set_step(&g_song, ps, CC_TRACK_CLAP, 4, 100, 0, 0, 0);
	}
	g_song.chain_length = 3;
	const uint8_t pats[3] = { 0, 1, 16 }, bars[3] = { 1, 2, 1 };
	for (int i = 0; i < 3; i++) {
		g_song.chain[i] = (cc_chain_block_t){ .pattern = pats[i], .bars = bars[i], .energy_start = 0.5f,
			.energy_end = 0.5f, .filter_start = 1.0f, .filter_end = 1.0f };
	}
	g_song.chain[1].energy_start = 0.0f;
	g_song.chain[1].energy_end = 1.0f;
	g_song.chain[1].filter_start = 1.0f;
	g_song.chain[1].filter_end = 0.0f;
	g_song.chain[1].mute_mask = 1u << CC_TRACK_CLAP;
	EXPECT(cc_song_chain_bars(&g_song) == 4);

	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_SONG, 0);
	uint64_t clock = 0;
	const uint64_t bar = 96000; // 2 s at 120 BPM
	uint32_t n = run(&g_seq, &g_song, bar + bar / 2, 256, g_rec, REC_MAX, &clock, NULL);
	EXPECT(g_seq.pos.chain_block == 1 && g_seq.pos.bar == 1 && g_seq.pos.pattern == 1);
	EXPECT(fabsf(g_seq.pos.energy - 0.25f) < 0.01f); // half a bar into a 2-bar 0->1 ramp
	EXPECT(fabsf(g_seq.pos.filter - 0.75f * g_song.master_filter) < 0.01f);
	EXPECT(g_seq.pos.block_mute_mask == (1u << CC_TRACK_CLAP));
	n += run(&g_seq, &g_song, bar * 4 + bar / 2 - (bar + bar / 2), 256, g_rec + n, REC_MAX - n, &clock, NULL);
	// 4.5 bars: blocks 0, 1, 1, 2 then loop to block 0.
	EXPECT(g_seq.pos.chain_block == 0 && g_seq.pos.bar == 0);
	uint32_t kicks = 0, claps = 0;
	bool order = true;
	static const int8_t kick_pitch[5] = { 0, 1, 1, 2, 0 };
	for (uint32_t i = 0; i < n; i++) {
		if (g_rec[i].e.track == CC_TRACK_KICK) {
			order &= kicks < 5 && g_rec[i].e.note == 36 + kick_pitch[kicks];
			order &= g_rec[i].at == kicks * bar;
			kicks++;
		}
		claps += g_rec[i].e.track == CC_TRACK_CLAP;
	}
	EXPECT(kicks == 5);
	EXPECT(order);
	EXPECT(claps == 3); // the two bars of block 1 are muted

	// Starting from a later block: bar counter starts at that block's place in the chain.
	cc_sequencer_play(&g_seq, CC_PLAY_SONG, 2);
	clock = 0;
	run(&g_seq, &g_song, 1000, 256, g_rec, REC_MAX, &clock, NULL);
	EXPECT(g_seq.pos.chain_block == 2 && g_seq.pos.bar == 3 && g_seq.pos.pattern == 16);

	// Empty chain in song mode falls back to looping the current pattern.
	g_song.chain_length = 0;
	g_song.current_pattern = 1;
	cc_sequencer_play(&g_seq, CC_PLAY_SONG, 0);
	clock = 0;
	n = run(&g_seq, &g_song, 1000, 256, g_rec, REC_MAX, &clock, NULL);
	EXPECT(n >= 1 && g_rec[0].e.note == 37 && g_seq.pos.pattern == 1);
}

// --- Mutes, stutter, fills, ratchets ----------------------------------------------------------

static void test_mutes(void)
{
	song_blank(&g_song, 120.0f);
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		for (uint32_t s = 0; s < 16; s += 4)
			set_step(&g_song, 0, t, s, 110, 0, 0, t == CC_TRACK_CHORD ? CC_CHORD_MIN : 0);
	g_song.energy = 0.0f; // skeleton: only weight-1000 steps (all on the beat with accent velocity)
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	uint64_t clock = 0;
	uint32_t n = run(&g_seq, &g_song, 96000 - 1, 256, g_rec, REC_MAX, &clock, NULL);
	uint32_t base[CC_TRACKS];
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		base[t] = count_track(g_rec, n, t);
	EXPECT(base[CC_TRACK_KICK] == 4); // one bar of four on the floor
	EXPECT(base[CC_TRACK_LEAD] == 0); // the lead is not part of the skeleton

	cc_live_t live = { .mute_mask = (1u << CC_TRACK_KICK) | (1u << CC_TRACK_BASS) };
	cc_sequencer_set_live(&g_seq, &live);
	g_song.tracks[CC_TRACK_SNARE].mute = 1;
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	clock = 0;
	n = run(&g_seq, &g_song, 96000 - 1, 256, g_rec, REC_MAX, &clock, NULL);
	EXPECT(count_track(g_rec, n, CC_TRACK_KICK) == 0);
	EXPECT(count_track(g_rec, n, CC_TRACK_BASS) == 0);
	EXPECT(count_track(g_rec, n, CC_TRACK_SNARE) == 0);
	EXPECT(count_track(g_rec, n, CC_TRACK_CHORD) == base[CC_TRACK_CHORD]);

	live.mute_mask = 0;
	cc_sequencer_set_live(&g_seq, &live);
	g_song.tracks[CC_TRACK_SNARE].mute = 0;
	g_song.tracks[CC_TRACK_CHAT].solo = 1;
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	clock = 0;
	n = run(&g_seq, &g_song, 96000 - 1, 256, g_rec, REC_MAX, &clock, NULL);
	EXPECT(n > 0 && count_track(g_rec, n, CC_TRACK_CHAT) == n);
	g_song.tracks[CC_TRACK_CHAT].solo = 0;
}

static void test_ratchet_flam(void)
{
	song_blank(&g_song, 120.0f);
	g_song.energy = 0.5f;
	set_step(&g_song, 0, CC_TRACK_SNARE, 4, 100, 0, 0, 3);            // 4 hits, 1/64 apart
	set_step(&g_song, 0, CC_TRACK_CLAP, 12, 100, 0, CC_STEP_FLAM, 0); // grace + main
	set_step(&g_song, 0, CC_TRACK_KICK, 8, 100, 0, 0, 1);             // 2 hits, 1/32 apart
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	uint64_t clock = 0;
	const uint32_t n = run(&g_seq, &g_song, 96000 - 1, 256, g_rec, REC_MAX, &clock, NULL);
	uint32_t sn = 0, kk = 0, cl = 0;
	bool sn_ok = true, kk_ok = true, cl_ok = true;
	for (uint32_t i = 0; i < n; i++) {
		const rec_t *r = &g_rec[i];
		if (r->e.track == CC_TRACK_SNARE) {
			sn_ok &= r->at == cc_seq_tick_to_sample(4 * 240 + sn * 60, 120.0f, 48000);
			sn_ok &= r->e.gate_samples <= (uint32_t)(60 * samples_per_tick(120.0f)) + 1;
			sn++;
		} else if (r->e.track == CC_TRACK_KICK) {
			kk_ok &= r->at == cc_seq_tick_to_sample(8 * 240 + kk * 120, 120.0f, 48000);
			kk++;
		} else if (r->e.track == CC_TRACK_CLAP) {
			cl_ok &= r->at == cc_seq_tick_to_sample(12 * 240 - (cl ? 0 : 18), 120.0f, 48000);
			cl_ok &= cl ? r->e.velocity > 60 : (r->e.velocity < 70 && (r->e.flags & CC_STEP_FLAM));
			cl++;
		}
	}
	EXPECT(sn == 4 && sn_ok);
	EXPECT(kk == 2 && kk_ok);
	EXPECT(cl == 2 && cl_ok);
}

static void test_stutter_fill(void)
{
	song_blank(&g_song, 120.0f);
	g_song.energy = 0.5f;
	for (uint32_t s = 0; s < 16; s += 4)
		set_step(&g_song, 0, CC_TRACK_KICK, s, 100, 0, 0, 0);
	set_step(&g_song, 0, CC_TRACK_SNARE, 4, 100, 0, 0, 0);
	set_step(&g_song, 0, CC_TRACK_SNARE, 12, 100, 0, 0, 0);
	for (uint32_t s = 0; s < 16; s += 2)
		set_step(&g_song, 0, CC_TRACK_BASS, s, 100, 0, 0, 0);
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	uint64_t clock = 0;
	// Play to just after step 4 (kick + snare), then hold stutter 1 (1/32 repeats).
	run(&g_seq, &g_song, cc_seq_tick_to_sample(4 * 240 + 5, 120.0f, 48000), 128, g_rec, REC_MAX, &clock, NULL);
	cc_live_t live = { .stutter = 1 };
	cc_sequencer_set_live(&g_seq, &live);
	const uint64_t t0 = clock;
	uint32_t n = run(&g_seq, &g_song, 48000, 128, g_rec, REC_MAX, &clock, NULL); // half a bar
	uint32_t kicks = 0, snares = 0, bass = 0;
	bool grid = true;
	for (uint32_t i = 0; i < n; i++) {
		const rec_t *r = &g_rec[i];
		if (r->e.track == CC_TRACK_KICK || r->e.track == CC_TRACK_SNARE) {
			// Engaged at tick 965: the repeats start on the next 1/32 line, 1080.
			const uint64_t tick = 1080 + (r->e.track == CC_TRACK_KICK ? kicks : snares) * 120;
			grid &= r->at == cc_seq_tick_to_sample(tick, 120.0f, 48000);
			r->e.track == CC_TRACK_KICK ? kicks++ : snares++;
		}
		bass += r->e.track == CC_TRACK_BASS;
	}
	// Half a bar = 8 steps = 16 thirty-seconds; the first repeat waits for the 1/32 line.
	EXPECT(kicks >= 15 && kicks <= 16 && kicks == snares);
	EXPECT(grid);
	EXPECT(bass == 4); // melodic tracks keep playing
	(void)t0;

	// Release: the groove resumes on the grid.
	live.stutter = 0;
	cc_sequencer_set_live(&g_seq, &live);
	n = run(&g_seq, &g_song, 96000, 128, g_rec, REC_MAX, &clock, NULL);
	EXPECT(count_track(g_rec, n, CC_TRACK_KICK) == 4);
	EXPECT(count_track(g_rec, n, CC_TRACK_SNARE) == 2);

	// Live fill: the snare builds a roll across the bar.
	live.fill = 1;
	cc_sequencer_set_live(&g_seq, &live);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	clock = 0;
	n = run(&g_seq, &g_song, 96000 - 1, 128, g_rec, REC_MAX, &clock, NULL);
	EXPECT(count_track(g_rec, n, CC_TRACK_SNARE) >= 10); // vs 2 without the fill
	EXPECT(count_track(g_rec, n, CC_TRACK_OHAT) == 0);
	live.fill = 0;
	cc_sequencer_set_live(&g_seq, &live);
}

static void test_ties_slides(void)
{
	song_blank(&g_song, 120.0f);
	g_song.genre = CC_GENRE_FRENCH_HOUSE;
	g_song.energy = 1.0f;
	g_song.tracks[CC_TRACK_BASS].kit = CC_KIT_SYNTH;
	set_step(&g_song, 0, CC_TRACK_BASS, 0, 100, 0, CC_STEP_ACCENT, 0);
	set_step(&g_song, 0, CC_TRACK_BASS, 1, 100, 0, CC_STEP_TIE, 0);
	set_step(&g_song, 0, CC_TRACK_BASS, 2, 100, 0, CC_STEP_TIE, 0);
	set_step(&g_song, 0, CC_TRACK_BASS, 4, 100, 2, 0, 0);
	set_step(&g_song, 0, CC_TRACK_BASS, 5, 100, 4, CC_STEP_SLIDE, 0);
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	uint64_t clock = 0;
	const uint32_t n = run(&g_seq, &g_song, 96000 - 1, 256, g_rec, REC_MAX, &clock, NULL);
	EXPECT(count_track(g_rec, n, CC_TRACK_BASS) == 3);
	const double spt = samples_per_tick(120.0f);
	const rec_t *bass[3] = { NULL, NULL, NULL };
	for (uint32_t i = 0, k = 0; i < n && k < 3; i++)
		if (g_rec[i].e.track == CC_TRACK_BASS)
			bass[k++] = &g_rec[i];
	if (!bass[2])
		return;
	const rec_t *a = bass[0], *b = bass[1], *c = bass[2];
	EXPECT(a->e.track == CC_TRACK_BASS && (a->e.flags & CC_STEP_TIE) && (a->e.flags & CC_STEP_ACCENT));
	EXPECT(fabs(a->e.gate_samples - (3 * 240 - 12) * spt) < 2.0);
	EXPECT(a->e.velocity == 116 || a->e.velocity > 100);
	EXPECT(b->at == cc_seq_tick_to_sample(4 * 240, 120.0f, 48000));
	EXPECT(b->at + b->e.gate_samples > c->at); // legato overlap into the slide
	EXPECT(c->e.flags & CC_STEP_SLIDE);
	EXPECT(c->e.note == cc_theory_note(&g_song, CC_TRACK_BASS, 4));
}

// --- Energy and generator ---------------------------------------------------------------------

static uint32_t drum_events(cc_song_t *s, float energy, uint32_t bars)
{
	s->energy = energy;
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, s->current_pattern);
	uint64_t clock = 0;
	const uint64_t frames = (uint64_t)(bars * 4 * 60.0 * 48000.0 / s->bpm);
	const uint32_t n = run(&g_seq, s, frames, 256, g_rec, REC_MAX, &clock, NULL);
	uint32_t d = 0;
	for (uint32_t i = 0; i < n; i++)
		d += g_rec[i].e.track < CC_TRACK_BASS;
	return d;
}

static void test_energy(void)
{
	cc_song_init_default(&g_song);
	g_song.seed = 0xC0FFEE;
	cc_theory_apply_genre(&g_song, CC_GENRE_FRENCH_HOUSE);
	cc_theory_generate_song(&g_song);
	g_song.current_pattern = 16; // B1 drop
	const uint32_t e0 = drum_events(&g_song, 0.0f, 8);
	const uint32_t e5 = drum_events(&g_song, 0.5f, 8);
	const uint32_t e1 = drum_events(&g_song, 1.0f, 8);
	EXPECT(e0 < e5 && e5 < e1);
	EXPECT(e0 > 0);

	// Skeleton keeps every downbeat kick; energy 1 adds ghost notes on empty steps.
	uint8_t v, rat;
	bool kicks = true;
	for (uint32_t bar = 0; bar < 16; bar++)
		for (uint32_t s = 0; s < 16; s += 4) {
			v = 100;
			kicks &= cc_theory_step_gate(&g_song, CC_TRACK_KICK, s, bar, 0.0f, &v, &rat) && v > 0;
		}
	EXPECT(kicks);
	uint32_t ghosts = 0, ratchets = 0, lead0 = 0;
	for (uint32_t bar = 0; bar < 16; bar++)
		for (uint32_t s = 0; s < 16; s++) {
			v = 0;
			ghosts += cc_theory_step_gate(&g_song, CC_TRACK_SNARE, s, bar, 1.0f, &v, &rat);
			v = 0;
			ghosts += cc_theory_step_gate(&g_song, CC_TRACK_CHAT, s, bar, 1.0f, &v, &rat);
			ratchets += rat > 0;
			v = 100;
			lead0 += cc_theory_step_gate(&g_song, CC_TRACK_LEAD, s, bar, 0.0f, &v, &rat);
			v = 0;
			EXPECT(!cc_theory_step_gate(&g_song, CC_TRACK_BASS, s, bar, 1.0f, &v, &rat));
			v = 0;
			EXPECT(!cc_theory_step_gate(&g_song, CC_TRACK_SNARE, s, bar, 0.2f, &v, &rat));
		}
	EXPECT(ghosts > 20);
	EXPECT(lead0 == 0);
	// Deterministic per (seed, track, step, bar).
	bool det = true;
	for (uint32_t i = 0; i < 500; i++) {
		uint8_t v1 = (uint8_t)(i % 128), v2 = v1, r1, r2;
		const bool h1 = cc_theory_step_gate(&g_song, i % 8, i % 64, i / 64, (float)(i % 11) / 10.0f, &v1, &r1);
		const bool h2 = cc_theory_step_gate(&g_song, i % 8, i % 64, i / 64, (float)(i % 11) / 10.0f, &v2, &r2);
		det &= h1 == h2 && v1 == v2 && r1 == r2;
	}
	EXPECT(det);

	// Trap at high energy rolls the hats.
	cc_theory_apply_genre(&g_song, CC_GENRE_TRAP);
	for (uint32_t bar = 0; bar < 16; bar++)
		for (uint32_t s = 0; s < 16; s++) {
			v = 90;
			if (cc_theory_step_gate(&g_song, CC_TRACK_CHAT, s, bar, 0.9f, &v, &rat))
				ratchets += rat > 0;
		}
	EXPECT(ratchets > 10);

	// Auto fills: the end of an 8-bar phrase at 85% energy rolls the snare.
	cc_theory_apply_genre(&g_song, CC_GENRE_FRENCH_HOUSE);
	uint32_t fill = 0, nofill = 0;
	for (uint32_t s = 12; s < 16; s++) {
		v = 0;
		fill += cc_theory_step_gate(&g_song, CC_TRACK_SNARE, s, 7, 0.85f, &v, &rat);
		v = 0;
		nofill += cc_theory_step_gate(&g_song, CC_TRACK_SNARE, s, 6, 0.5f, &v, &rat);
	}
	EXPECT(fill >= 3 && nofill == 0);
}

static void test_genres(void)
{
	for (int g = 0; g < CC_GENRE_COUNT; g++) {
		const cc_genre_profile_t *p = cc_theory_genre_profile((cc_genre_t)g);
		bool bpm_ok = true;
		for (uint64_t seed = 0; seed < 200; seed++) {
			cc_song_init_default(&g_song);
			g_song.seed = seed * 0x5851F42D4C957F2Dull;
			cc_theory_apply_genre(&g_song, (cc_genre_t)g);
			bpm_ok &= g_song.bpm >= p->bpm_min && g_song.bpm <= p->bpm_max && g_song.bpm == floorf(g_song.bpm);
		}
		EXPECT(bpm_ok);
		EXPECT(g_song.genre == g && g_song.master_vibe == p->vibe);
		EXPECT(g_song.tracks[CC_TRACK_KICK].kit == p->kits[CC_TRACK_KICK]);
		EXPECT(strcmp(p->name, cc_genre_name((cc_genre_t)g)) == 0);
	}
	const cc_genre_profile_t *fh = cc_theory_genre_profile(CC_GENRE_FRENCH_HOUSE);
	EXPECT(fh->bpm_min == 122 && fh->bpm_max == 126 && fh->kits[0] == CC_KIT_909 && fh->swing_amount == 0.56f);
	const cc_genre_profile_t *lf = cc_theory_genre_profile(CC_GENRE_LOFI_HIPHOP);
	EXPECT(lf->bpm_min == 72 && lf->bpm_max == 88 && lf->vibe == CC_VIBE_LOFI_TAPE && lf->jazz_extensions);
	EXPECT(lf->swing_profile == CC_SWING_DILLA && lf->alt_swing_profile == CC_SWING_MPC_62);
	const cc_genre_profile_t *mh = cc_theory_genre_profile(CC_GENRE_MINIMAL_HOUSE);
	EXPECT(mh->bpm_min == 124 && mh->bpm_max == 128 && mh->swing_amount == 0.51f && mh->vibe == CC_VIBE_COLD_STERILE);
	const cc_genre_profile_t *tr = cc_theory_genre_profile(CC_GENRE_TRAP);
	EXPECT(tr->bpm_min == 135 && tr->bpm_max == 145 && tr->kits[CC_TRACK_BASS] == CC_KIT_808 && tr->hat_rolls);
	EXPECT(cc_theory_genre_profile((cc_genre_t)99) == fh);
	// Lo-fi seeds pick Dilla most of the time and MPC 62% sometimes.
	uint32_t dilla = 0, mpc = 0;
	for (uint64_t seed = 0; seed < 400; seed++) {
		g_song.seed = seed;
		cc_theory_apply_genre(&g_song, CC_GENRE_LOFI_HIPHOP);
		dilla += g_song.swing_profile == CC_SWING_DILLA;
		mpc += g_song.swing_profile == CC_SWING_MPC_62 && g_song.swing_amount == 0.62f;
	}
	EXPECT(dilla > 200 && mpc > 40 && dilla + mpc == 400);
}

// Validates a generated song; returns false at the first problem.
static int g_why;
#define BAD(n) do { g_why = (n); return false; } while (0)
static bool song_valid(const cc_song_t *s)
{
	const cc_scale_t hs = cc_theory_harmony_scale((cc_scale_t)s->scale);
	for (uint32_t slot = 0; slot < CC_PATTERN_SLOTS; slot++) {
		const cc_pattern_t *p = &s->patterns[slot];
		if (p->length != 32 && p->length != 64)
			BAD(1);
		bool kick = false, chord0 = p->steps[CC_TRACK_CHORD][0].velocity > 0;
		if (!chord0)
			BAD(2);
		for (uint32_t t = 0; t < CC_TRACKS; t++)
			for (uint32_t i = 0; i < CC_STEPS_MAX; i++) {
				const cc_step_t *st = &p->steps[t][i];
				if (st->velocity > 127)
					BAD(3);
				if (i >= p->length && st->velocity)
					BAD(4);
				if (!st->velocity)
					continue;
				kick |= t == CC_TRACK_KICK;
				if (t < CC_TRACK_BASS && (st->chord > 3 || st->pitch != 0))
					BAD(5);
				if (t == CC_TRACK_CHORD && st->chord >= CC_CHORD_COUNT)
					BAD(6);
				if (t >= CC_TRACK_BASS) {
					const uint8_t note = cc_theory_note(s, t, st->pitch);
					if (note < 21 || note > 100) {
						fprintf(stderr, "note %u track %u pitch %d key %u scale %u genre %u\n", note, t, st->pitch, s->root_key, s->scale, s->genre);
						BAD(7);
					}
					const cc_step_t *pv = &p->steps[t][(i + p->length - 1) % p->length];
					if ((st->flags & CC_STEP_SLIDE) && !pv->velocity)
						BAD(8);
				}
				if (t == CC_TRACK_BASS || t == CC_TRACK_CHORD) {
					// Bass and chord roots are in key (the harmony scale).
					const int32_t semi = cc_scale_degree_to_semitone(hs, st->pitch);
					if (cc_scale_semitone_to_degree(hs, semi) != st->pitch)
						BAD(9);
				}
			}
		const uint8_t role_has_kick = !(slot == 3 || slot == 9 || slot == 19 || slot == 30);
		if (role_has_kick && !kick)
			BAD(10);
	}
	return true;
}

static void test_generator(void)
{
	// Determinism: same seed and genre -> identical song; different seed -> different song.
	cc_song_init_default(&g_song);
	g_song.seed = 0x8C42F19E00005EEDull;
	cc_theory_apply_genre(&g_song, CC_GENRE_FRENCH_HOUSE);
	g_song2 = g_song;
	cc_theory_generate_song(&g_song);
	cc_theory_generate_song(&g_song2);
	EXPECT(memcmp(g_song.patterns, g_song2.patterns, sizeof g_song.patterns) == 0);
	EXPECT(song_valid(&g_song));
	EXPECT(strcmp(g_song.patterns[0].name, "A1") == 0 && strcmp(g_song.patterns[31].name, "B16") == 0);
	g_song2.seed ^= 1;
	cc_theory_generate_song(&g_song2);
	EXPECT(memcmp(g_song.patterns, g_song2.patterns, sizeof g_song.patterns) != 0);
	// One slot regenerates identically on its own.
	g_song2 = g_song;
	memset(&g_song2.patterns[17], 0, sizeof g_song2.patterns[17]);
	cc_theory_generate_pattern(&g_song2, 17);
	EXPECT(memcmp(&g_song.patterns[17], &g_song2.patterns[17], sizeof g_song.patterns[17]) == 0);
	// Variations differ from each other.
	EXPECT(memcmp(&g_song.patterns[1].steps, &g_song.patterns[4].steps, sizeof g_song.patterns[1].steps) != 0);
	EXPECT(memcmp(&g_song.patterns[16].steps, &g_song.patterns[18].steps, sizeof g_song.patterns[16].steps) != 0);

	// Drop vs intro density; break has no kick; build has a snare roll.
	uint32_t intro = 0, drop = 0, brk_kick = 0, build_snare = 0;
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		for (uint32_t i = 0; i < 64; i++) {
			intro += g_song.patterns[0].steps[t][i].velocity > 0;
			drop += g_song.patterns[16].steps[t][i].velocity > 0;
		}
	for (uint32_t i = 0; i < 64; i++) {
		brk_kick += g_song.patterns[3].steps[CC_TRACK_KICK][i].velocity > 0;
		build_snare += g_song.patterns[2].steps[CC_TRACK_SNARE][i].velocity > 0;
	}
	EXPECT(drop > intro);
	EXPECT(brk_kick == 0);
	EXPECT(build_snare >= 28);

	// Billions of seeds: sweep a few thousand across all genres and scales.
	bool all_valid = true;
	uint32_t bad_seed = 0;
	for (uint32_t i = 0; i < 2000 && all_valid; i++) {
		cc_song_init_default(&g_song2);
		g_song2.seed = cc_hash64(i, 0xABCDEF) ^ ((uint64_t)i << 61);
		g_song2.root_key = (uint8_t)(i % 12);
		cc_theory_apply_genre(&g_song2, (cc_genre_t)(i % CC_GENRE_COUNT));
		if (i % 5 == 0)
			g_song2.scale = (uint8_t)((i / 5) % CC_SCALE_COUNT);
		cc_theory_generate_song(&g_song2);
		all_valid &= song_valid(&g_song2);
		if (!all_valid)
			bad_seed = i;
	}
	EXPECT(all_valid);
	if (!all_valid)
		fprintf(stderr, "  invalid song for sweep index %u (check %d)\n", bad_seed, g_why);

	// Reroll honours the lock.
	cc_song_init_default(&g_song2);
	cc_theory_generate_song(&g_song2);
	const uint64_t seed = g_song2.seed;
	g_song2.seed_locked = 1;
	g_song = g_song2;
	cc_theory_reroll(&g_song2, 12345);
	EXPECT(g_song2.seed == seed && memcmp(&g_song, &g_song2, sizeof g_song) == 0);
	g_song2.seed_locked = 0;
	cc_theory_reroll(&g_song2, 12345);
	EXPECT(g_song2.seed != seed);
	EXPECT(memcmp(g_song.patterns, g_song2.patterns, sizeof g_song.patterns) != 0);
	EXPECT(song_valid(&g_song2));
}

// The generated song through the sequencer: chords voice-led, events in range, all deterministic.
static void test_playback_generated(void)
{
	for (int g = 0; g < CC_GENRE_COUNT; g++) {
		cc_song_init_default(&g_song);
		g_song.seed = 0x1234567ull + (uint64_t)g * 977;
		cc_theory_apply_genre(&g_song, (cc_genre_t)g);
		cc_theory_generate_song(&g_song);
		g_song.energy = 0.8f;
		cc_sequencer_init(&g_seq, 48000);
		cc_sequencer_play(&g_seq, CC_PLAY_SONG, 0);
		uint64_t clock = 0;
		bool sorted = true;
		const uint64_t frames = 48000ull * 60;
		const uint32_t n = run(&g_seq, &g_song, frames, 256, g_rec, REC_MAX, &clock, &sorted);
		EXPECT(sorted);
		EXPECT(n > 200);
		const uint8_t *prev = NULL;
		uint32_t prev_n = 0, chords = 0, worst = 0;
		bool in_range = true;
		for (uint32_t i = 0; i < n; i++) {
			const cc_seq_event_t *e = &g_rec[i].e;
			in_range &= e->velocity >= 1 && e->velocity <= 127 && e->note <= 127 && e->gate_samples > 0;
			in_range &= e->track < CC_TRACKS;
			if (e->track == CC_TRACK_CHORD) {
				in_range &= e->chord_count >= 3 && e->chord_count <= 5 && e->note == e->chord_notes[0];
				if (prev) {
					const uint32_t d = cc_theory_voice_distance(e->chord_notes, e->chord_count, prev, prev_n);
					worst = d > worst ? d : worst;
				}
				prev = e->chord_notes;
				prev_n = e->chord_count;
				chords++;
			} else {
				in_range &= e->chord_count == 0;
			}
		}
		EXPECT(in_range);
		EXPECT(chords > 8);
		EXPECT(worst <= 16);

		// Same song, same seed: identical event stream.
		cc_sequencer_init(&g_seq2, 48000);
		cc_sequencer_play(&g_seq2, CC_PLAY_SONG, 0);
		clock = 0;
		const uint32_t m = run(&g_seq2, &g_song, frames, 256, g_rec2, REC_MAX, &clock, NULL);
		EXPECT(m == n && memcmp(g_rec, g_rec2, n * sizeof g_rec[0]) == 0);
	}
}

static void test_realtime_no_heap(void)
{
	cc_song_init_default(&g_song);
	cc_theory_apply_genre(&g_song, CC_GENRE_TRAP);
	cc_theory_generate_song(&g_song);
	g_song.energy = 1.0f;
	g_song.swing_profile = CC_SWING_DILLA;
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_SONG, 0);
	cc_seq_event_t ev[CC_SEQ_MAX_EVENTS];
	uint32_t events = 0;
	const unsigned long before = cc_test_heap_calls();
	for (uint32_t b = 0; b < 20000; b++) {
		cc_live_t live = { .mute_mask = (uint8_t)((b / 500) & 0x81), .stutter = (uint8_t)((b / 700) % 5),
			.fill = (uint8_t)((b / 300) & 1) };
		cc_sequencer_set_live(&g_seq, &live);
		g_song.bpm = 135.0f + (float)(b % 7);
		events += cc_sequencer_process(&g_seq, &g_song, 256, ev, CC_SEQ_MAX_EVENTS);
	}
	EXPECT(cc_test_heap_calls() == before);
	EXPECT(events > 1000);
}

// --- History ----------------------------------------------------------------------------------

static void step_cmd(cc_song_t *s, uint32_t slot, uint32_t track, uint32_t step)
{
	cc_cmd_info_t info = { .kind = CC_CMD_STEP, .slot = (uint8_t)slot, .track = (uint8_t)track, .step = (uint8_t)step };
	cc_history_default_label(&info, "Toggle");
	cc_history_begin(s, &info);
	cc_pattern_toggle(&s->patterns[slot], track, step);
	cc_history_commit(s);
}

static void test_history(void)
{
	cc_history_init();
	EXPECT(cc_history_init_ok());
	song_blank(&g_song, 120.0f);
	EXPECT(cc_history_count() == 0 && !cc_history_peek(0) && !cc_history_peek_redo());
	cc_history_flash_t fl;
	EXPECT(!cc_history_undo(&g_song, &fl) && !cc_history_redo(&g_song, &fl));

	step_cmd(&g_song, 0, 2, 7);
	EXPECT(cc_history_count() == 1);
	EXPECT(strcmp(cc_history_peek(0)->label, "Step 08 Toggle") == 0);
	EXPECT(cc_pattern_on(&g_song.patterns[0], 2, 7));
	EXPECT(cc_history_undo(&g_song, &fl));
	EXPECT(!cc_pattern_on(&g_song.patterns[0], 2, 7));
	EXPECT(fl.kind == CC_CMD_STEP && fl.slot == 0 && fl.track == 2 && fl.step == 7 && !fl.whole_pattern);
	EXPECT(cc_history_count() == 0 && cc_history_redo_count() == 1);
	EXPECT(strcmp(cc_history_peek_redo()->label, "Step 08 Toggle") == 0);
	EXPECT(cc_history_redo(&g_song, &fl));
	EXPECT(cc_pattern_on(&g_song.patterns[0], 2, 7));
	EXPECT(cc_history_count() == 1 && cc_history_redo_count() == 0);

	// A new commit clears redo.
	EXPECT(cc_history_undo(&g_song, &fl));
	step_cmd(&g_song, 0, 3, 0);
	EXPECT(cc_history_redo_count() == 0 && cc_history_count() == 1);
	EXPECT(!cc_history_redo(&g_song, &fl));

	// No-op commands are not recorded; begin without commit is discarded.
	cc_cmd_info_t noop = { .kind = CC_CMD_STEP, .slot = 0, .track = 0, .step = 0 };
	cc_history_begin(&g_song, &noop);
	cc_history_commit(&g_song);
	EXPECT(cc_history_count() == 1);
	cc_history_begin(&g_song, &noop);
	cc_history_begin(&g_song, &noop);
	g_song.patterns[0].steps[0][0].velocity = 55;
	cc_history_commit(&g_song);
	EXPECT(cc_history_count() == 2);
	EXPECT(strcmp(cc_history_peek(0)->label, "Step 01 Edit") == 0); // default label
	cc_history_commit(&g_song); // a second commit without begin does nothing
	EXPECT(cc_history_count() == 2);

	// Overflow: 70 commands keep the newest 64; undoing them all lands after command 6.
	cc_history_clear();
	song_blank(&g_song, 120.0f);
	for (uint32_t i = 0; i < 70; i++)
		step_cmd(&g_song, 1, i % 8, i % 64);
	EXPECT(cc_history_count() == 64);
	char want[40];
	snprintf(want, sizeof want, "Step %02u Toggle", 69 % 64 + 1);
	EXPECT(strcmp(cc_history_peek(0)->label, want) == 0);
	EXPECT(strcmp(cc_history_peek(63)->label, "Step 07 Toggle") == 0);
	EXPECT(cc_history_peek(64) == NULL);
	uint32_t undone = 0;
	while (cc_history_undo(&g_song, &fl))
		undone++;
	EXPECT(undone == 64);
	uint32_t on = 0;
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		for (uint32_t s = 0; s < 64; s++)
			on += cc_pattern_on(&g_song.patterns[1], t, s);
	EXPECT(on == 6); // commands 0..5 fell off the end and stay applied
	while (cc_history_redo(&g_song, &fl))
		undone--;
	EXPECT(undone == 0 && cc_history_count() == 64);

	// Pattern, track, settings and chain commands.
	cc_history_clear();
	song_blank(&g_song, 120.0f);
	g_song2 = g_song;
	cc_cmd_info_t pc = { .kind = CC_CMD_PATTERN, .slot = 2 };
	cc_history_default_label(&pc, "Paste");
	EXPECT(strcmp(pc.label, "Paste Pattern A3") == 0);
	cc_history_begin(&g_song, &pc);
	cc_pattern_load_demo(&g_song.patterns[2]);
	cc_history_commit(&g_song);
	cc_cmd_info_t tc = { .kind = CC_CMD_TRACK_PARAMS, .track = 4 };
	cc_history_begin(&g_song, &tc);
	g_song.tracks[4].params[3] = 0.9f;
	g_song.tracks[4].kit = CC_KIT_HYBRID;
	cc_history_commit(&g_song);
	EXPECT(strcmp(cc_history_peek(0)->label, "Track 05 Edit") == 0);
	cc_cmd_info_t sc = { .kind = CC_CMD_SONG_SETTINGS };
	cc_history_begin(&g_song, &sc);
	g_song.bpm = 90.0f;
	g_song.swing_profile = CC_SWING_DILLA;
	g_song.seed = 77;
	cc_history_commit(&g_song);
	cc_cmd_info_t cc = { .kind = CC_CMD_CHAIN };
	cc_history_begin(&g_song, &cc);
	g_song.chain[2].bars = 3;
	g_song.chain_length = 5;
	cc_history_commit(&g_song);
	EXPECT(cc_history_count() == 4);
	EXPECT(cc_history_undo(&g_song, &fl) && fl.kind == CC_CMD_CHAIN);
	EXPECT(g_song.chain_length == g_song2.chain_length && g_song.chain[2].bars == g_song2.chain[2].bars);
	EXPECT(cc_history_undo(&g_song, &fl) && g_song.bpm == 120.0f && g_song.seed == g_song2.seed);
	EXPECT(cc_history_undo(&g_song, &fl) && g_song.tracks[4].kit == g_song2.tracks[4].kit);
	EXPECT(cc_history_undo(&g_song, &fl) && fl.whole_pattern && fl.slot == 2);
	EXPECT(memcmp(&g_song.patterns[2], &g_song2.patterns[2], sizeof g_song.patterns[2]) == 0);
	for (int i = 0; i < 4; i++)
		EXPECT(cc_history_redo(&g_song, &fl));
	EXPECT(g_song.chain_length == 5 && g_song.bpm == 90.0f && g_song.tracks[4].kit == CC_KIT_HYBRID);
	EXPECT(g_song.patterns[2].steps[0][0].velocity == 127);

	// Whole-song commands (Reroll): undo restores every pattern; the pool trims old history.
	cc_history_clear();
	cc_song_init_default(&g_song);
	g_song2 = g_song;
	cc_cmd_info_t rc = { .kind = CC_CMD_SONG };
	cc_history_default_label(&rc, "Reroll");
	cc_history_begin(&g_song, &rc);
	cc_theory_reroll(&g_song, 1);
	cc_history_commit(&g_song);
	EXPECT(strcmp(cc_history_peek(0)->label, "Reroll Song") == 0);
	g_song.version = 99;
	EXPECT(cc_history_undo(&g_song, &fl) && fl.whole_pattern && fl.kind == CC_CMD_SONG);
	EXPECT(g_song.version == 99 && g_song.seed == g_song2.seed);
	EXPECT(memcmp(g_song.patterns, g_song2.patterns, sizeof g_song.patterns) == 0);
	EXPECT(cc_history_redo(&g_song, &fl) && g_song.seed != g_song2.seed);
	step_cmd(&g_song, 0, 0, 1);
	for (uint64_t i = 2; i < 12; i++) { // 10 more rerolls: only 8 whole-song commands fit
		cc_history_begin(&g_song, &rc);
		cc_theory_reroll(&g_song, i);
		cc_history_commit(&g_song);
	}
	EXPECT(cc_history_count() == CC_HISTORY_SONG_SLOTS);
	undone = 0;
	while (cc_history_undo(&g_song, &fl))
		undone++;
	EXPECT(undone == CC_HISTORY_SONG_SLOTS);
	cc_history_clear();
	EXPECT(cc_history_count() == 0 && cc_history_redo_count() == 0);
}


// --- Song editing API (song.h): every setter the UI uses, checked against what the clock plays -----
static uint32_t kicks_at(const rec_t *rec, uint32_t n, uint64_t *first, uint64_t *second)
{
	uint32_t k = 0;
	for (uint32_t i = 0; i < n; i++)
		if (rec[i].e.track == CC_TRACK_KICK) {
			if (k == 0 && first)
				*first = rec[i].at;
			if (k == 1 && second)
				*second = rec[i].at;
			k++;
		}
	return k;
}

static void test_song_edit_api(void)
{
	uint64_t clock, a = 0, b = 0;
	uint32_t n;
	// BPM: clamped, rounded, and the clock follows it.
	song_blank(&g_song, 120.0f);
	EXPECT(cc_song_set_bpm(&g_song, 1000.0f) == 300.0f && cc_song_set_bpm(&g_song, 10.0f) == 40.0f);
	EXPECT(cc_song_set_bpm(&g_song, NAN) == 40.0f);
	EXPECT(fabsf(cc_song_set_bpm(&g_song, 127.04f) - 127.0f) < 1e-4f);
	EXPECT(fabsf(cc_song_nudge_bpm(&g_song, 13.0f) - 140.0f) < 1e-4f);
	set_step(&g_song, 0, CC_TRACK_KICK, 0, 100, 0, 0, 0);
	set_step(&g_song, 0, CC_TRACK_KICK, 4, 100, 0, 0, 0);
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	clock = 0;
	n = run(&g_seq, &g_song, 48000, 256, g_rec, REC_MAX, &clock, NULL);
	EXPECT(kicks_at(g_rec, n, &a, &b) >= 2 && a == 0 && b == cc_seq_tick_to_sample(4 * 240ull, 140.0f, 48000));

	// Swing: a preset moves the odd 16ths late; LINEAR leaves them on the grid; CUSTOM keeps its amount.
	cc_song_set_swing(&g_song, CC_SWING_LINEAR, -1.0f);
	EXPECT(cc_swing_offset_ticks(&g_song, CC_TRACK_CHAT, 1, 0) == 0);
	cc_song_set_swing(&g_song, CC_SWING_MPC_66, -1.0f);
	EXPECT(g_song.swing_profile == CC_SWING_MPC_66 && cc_swing_offset_ticks(&g_song, CC_TRACK_CHAT, 1, 0) > 0);
	cc_song_set_swing(&g_song, CC_SWING_MPC_CUSTOM, 0.9f);
	EXPECT(fabsf(g_song.swing_amount - 0.75f) < 1e-6f);
	cc_song_set_swing(&g_song, CC_SWING_PUSHED, -1.0f);
	EXPECT(g_song.swing_amount >= 0.40f && g_song.swing_amount <= 0.50f &&
		cc_swing_offset_ticks(&g_song, CC_TRACK_CHAT, 1, 0) < 0);
	cc_song_set_swing(&g_song, (cc_swing_profile_t)99, 0.6f);
	EXPECT(g_song.swing_profile == CC_SWING_PUSHED);
	EXPECT(cc_song_cycle_swing(&g_song, 1) == CC_SWING_LINEAR && cc_song_cycle_swing(&g_song, -1) == CC_SWING_PUSHED);
	// Swing reaches the events: a hat on step 1 plays later under MPC 66%.
	song_blank(&g_song, 120.0f);
	set_step(&g_song, 0, CC_TRACK_CHAT, 1, 100, 0, 0, 0);
	uint64_t straight = 0, swung = 0;
	for (int pass = 0; pass < 2; pass++) {
		cc_song_set_swing(&g_song, pass ? CC_SWING_MPC_66 : CC_SWING_LINEAR, -1.0f);
		cc_sequencer_init(&g_seq, 48000);
		cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
		clock = 0;
		n = run(&g_seq, &g_song, 24000, 256, g_rec, REC_MAX, &clock, NULL);
		for (uint32_t i = 0; i < n; i++)
			if (g_rec[i].e.track == CC_TRACK_CHAT)
				*(pass ? &swung : &straight) = g_rec[i].at;
	}
	EXPECT(straight == cc_seq_tick_to_sample(240, 120.0f, 48000) && swung > straight);

	// Energy: clamped; more energy, more drum hits.
	cc_song_init_default(&g_song);
	g_song.seed = 0xC0FFEE;
	EXPECT(!cc_theory_set_genre(&g_song, CC_GENRE_FRENCH_HOUSE, false));
	cc_theory_generate_song(&g_song);
	EXPECT(cc_song_select_pattern(&g_song, 16) && g_song.current_pattern == 16 && !cc_song_select_pattern(&g_song, 32));
	EXPECT(cc_song_set_energy(&g_song, 2.0f) == 1.0f && cc_song_set_energy(&g_song, -1.0f) == 0.0f);
	EXPECT(cc_song_set_energy(&g_song, NAN) == 0.0f);
	const uint32_t lo = drum_events(&g_song, cc_song_set_energy(&g_song, 0.1f), 8);
	const uint32_t hi = drum_events(&g_song, cc_song_set_energy(&g_song, 1.0f), 8);
	EXPECT(lo < hi);

	// Genre: profile applied (BPM inside its range); regenerate rewrites the patterns unless locked.
	static cc_pattern_t before;
	before = g_song.patterns[16];
	EXPECT(cc_theory_set_genre(&g_song, CC_GENRE_TRAP, true));
	const cc_genre_profile_t *tp = cc_theory_genre_profile(CC_GENRE_TRAP);
	EXPECT(g_song.genre == CC_GENRE_TRAP && g_song.bpm >= tp->bpm_min && g_song.bpm <= tp->bpm_max);
	EXPECT(memcmp(&before, &g_song.patterns[16], sizeof before) != 0);
	cc_song_set_seed_lock(&g_song, true);
	before = g_song.patterns[16];
	const uint64_t seed = g_song.seed;
	EXPECT(!cc_theory_set_genre(&g_song, CC_GENRE_LOFI_HIPHOP, true) && g_song.genre == CC_GENRE_LOFI_HIPHOP);
	EXPECT(memcmp(&before, &g_song.patterns[16], sizeof before) == 0);
	cc_theory_reroll(&g_song, 1234);
	EXPECT(g_song.seed == seed && memcmp(&before, &g_song.patterns[16], sizeof before) == 0);
	cc_song_set_seed_lock(&g_song, false);
	cc_theory_reroll(&g_song, 1234);
	EXPECT(g_song.seed != seed);
	EXPECT(cc_theory_cycle_genre(&g_song, 1, false) == CC_GENRE_MINIMAL_HOUSE);
	EXPECT(cc_theory_cycle_genre(&g_song, -1, false) == CC_GENRE_LOFI_HIPHOP);

	// 64-step patterns: a kick on step 63 plays once the pattern is 4 pages long.
	song_blank(&g_song, 120.0f);
	set_step(&g_song, 2, CC_TRACK_KICK, 63, 100, 0, 0, 0);
	EXPECT(cc_song_select_pattern(&g_song, 2));
	EXPECT(cc_song_set_pattern_length(&g_song, 2, 64) == 64 && cc_song_set_pattern_length(&g_song, 40, 64) == 0);
	EXPECT(cc_song_step_pattern_pages(&g_song, 2, 1) == 64 && cc_song_step_pattern_pages(&g_song, 2, -1) == 48);
	EXPECT(cc_song_step_pattern_pages(&g_song, 2, 1) == 64);
	for (int pass = 0; pass < 2; pass++) {
		cc_sequencer_init(&g_seq, 48000);
		cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 2);
		clock = 0;
		n = run(&g_seq, &g_song, 48000 * 8, 256, g_rec, REC_MAX, &clock, NULL); // 4 bars at 120
		const uint32_t k = kicks_at(g_rec, n, &a, NULL);
		if (pass == 0)
			EXPECT(k == 1 && a == cc_seq_tick_to_sample(63 * 240ull, 120.0f, 48000));
		else
			EXPECT(k == 0);
		cc_song_set_pattern_length(&g_song, 2, 33); // rounds up to 48: step 63 is past the end
		EXPECT(cc_pattern_length(&g_song.patterns[2]) == 48 || pass == 1);
	}

	// Pattern switching while playing: lands on the next bar line.
	song_blank(&g_song, 120.0f);
	set_step(&g_song, 5, CC_TRACK_SNARE, 0, 100, 0, 0, 0);
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_PATTERN, 0);
	clock = 0;
	run(&g_seq, &g_song, 24000, 256, g_rec, REC_MAX, &clock, NULL);
	EXPECT(cc_song_select_pattern(&g_song, 5));
	n = run(&g_seq, &g_song, 96000, 256, g_rec, REC_MAX, &clock, NULL);
	EXPECT(count_track(g_rec, n, CC_TRACK_SNARE) >= 1 && g_seq.pos.pattern == 5);

	// Arranger: block mutes silence that track only while the block plays; insert / delete.
	song_blank(&g_song, 120.0f);
	g_song.chain_length = 0;
	EXPECT(cc_song_block_insert(&g_song, 0, 0, 1) && cc_song_block_insert(&g_song, 1, 0, 1) && g_song.chain_length == 2);
	EXPECT(!cc_song_block_insert(&g_song, 5, 0, 1) && !cc_song_block_insert(&g_song, 0, 99, 1));
	set_step(&g_song, 0, CC_TRACK_KICK, 0, 100, 0, 0, 0);
	set_step(&g_song, 0, CC_TRACK_SNARE, 4, 100, 0, 0, 0);
	EXPECT(cc_song_block_toggle_mute(&g_song, 1, CC_TRACK_KICK) && cc_song_block_muted(&g_song, 1, CC_TRACK_KICK));
	EXPECT(!cc_song_block_muted(&g_song, 0, CC_TRACK_KICK) && !cc_song_block_set_mute(&g_song, 2, 0, true));
	cc_sequencer_init(&g_seq, 48000);
	cc_sequencer_play(&g_seq, CC_PLAY_SONG, 0);
	clock = 0;
	n = run(&g_seq, &g_song, 48000 * 4 - 1, 256, g_rec, REC_MAX, &clock, NULL); // 2 bars: block 0, block 1
	EXPECT(count_track(g_rec, n, CC_TRACK_KICK) == 1 && count_track(g_rec, n, CC_TRACK_SNARE) == 2);
	EXPECT(cc_song_block_toggle_mute(&g_song, 1, CC_TRACK_KICK) && !cc_song_block_muted(&g_song, 1, CC_TRACK_KICK));
	EXPECT(cc_song_block_set_energy(&g_song, 0, 0.2f, 3.0f) && g_song.chain[0].energy_end == 1.0f);
	EXPECT(cc_song_block_set_filter(&g_song, 1, -1.0f, 0.5f) && g_song.chain[1].filter_start == 0.0f);
	EXPECT(cc_song_block_set_bars(&g_song, 1, 40) && g_song.chain[1].bars == 16);
	EXPECT(cc_song_block_set_pattern(&g_song, 1, 17) && g_song.chain[1].pattern == 17);
	EXPECT(cc_song_block_delete(&g_song, 0) && g_song.chain_length == 1 && g_song.chain[0].pattern == 17);
	EXPECT(!cc_song_block_delete(&g_song, 1));

	// Vibe FX and master macros (the engine's reaction is checked in test_dsp_audio).
	cc_song_set_master_vibe(&g_song, CC_VIBE_LOFI_TAPE);
	cc_song_set_master_vibe(&g_song, (cc_vibe_t)9);
	EXPECT(g_song.master_vibe == CC_VIBE_LOFI_TAPE);
	EXPECT(cc_song_cycle_master_vibe(&g_song, -1) == CC_VIBE_NONE && cc_song_cycle_master_vibe(&g_song, -1) == CC_VIBE_WARM_FRENCH);
	EXPECT(cc_song_set_insert_vibe(&g_song, 3, CC_VIBE_COLD_STERILE) && g_song.tracks[3].insert_vibe == CC_VIBE_COLD_STERILE);
	EXPECT(!cc_song_set_insert_vibe(&g_song, 8, CC_VIBE_COLD_STERILE));
	EXPECT(cc_song_cycle_insert_vibe(&g_song, 3, 1) == CC_VIBE_WARM_FRENCH);
	EXPECT(!strcmp(cc_vibe_display_name(CC_VIBE_NONE), "OFF"));
	EXPECT(cc_song_set_master_param(&g_song, CC_MASTER_VOLUME, 2.0f) == 1.5f);
	EXPECT(cc_song_set_master_param(&g_song, CC_MASTER_DELAY_MIX, 0.3f) == 0.3f && g_song.delay_mix == 0.3f);
	EXPECT(cc_song_set_master_param(&g_song, CC_MASTER_FILTER, -2.0f) == 0.0f && g_song.master_filter == 0.0f);
	EXPECT(cc_song_master_param(&g_song, CC_MASTER_SIDECHAIN) == g_song.sidechain_pump);
	EXPECT(cc_song_set_master_param(&g_song, CC_MASTER_PARAM_COUNT, 1.0f) == 0.0f);
	EXPECT(cc_song_set_track_volume(&g_song, 2, 9.0f) && g_song.tracks[2].volume == 1.5f);
	EXPECT(cc_song_set_track_pan(&g_song, 2, -0.25f) && g_song.tracks[2].pan == -0.25f && !cc_song_set_track_pan(&g_song, 9, 0));
}

static void test_pattern_helpers(void)
{
	cc_pattern_t p;
	cc_pattern_clear(&p, "A1");
	EXPECT(cc_pattern_length(&p) == 16);
	p.length = 0;
	EXPECT(cc_pattern_length(&p) == 16);
	p.length = 200;
	EXPECT(cc_pattern_length(&p) == 16);
	p.length = 20;
	EXPECT(cc_pattern_length(&p) == 32);
	cc_pattern_set_length(&p, 48);
	EXPECT(p.length == 48);
	cc_pattern_set_length(&p, 100);
	EXPECT(p.length == 64);
	cc_pattern_load_demo(&p);
	cc_pattern_copy_bar(&p, 0, 2);
	EXPECT(memcmp(&p.steps[0][0], &p.steps[0][32], 16 * sizeof(cc_step_t)) == 0);
	cc_pattern_clear_track(&p, 0);
	EXPECT(!cc_pattern_on(&p, 0, 0) && cc_pattern_on(&p, 1, 2));
}

void test_suite_seq_theory(void)
{
	RUN(test_rng);
	RUN(test_scales);
	RUN(test_notes);
	RUN(test_chords);
	RUN(test_swing);
	RUN(test_timing);
	RUN(test_swing_timing);
	RUN(test_hour_drift);
	RUN(test_tempo_change);
	RUN(test_pattern_loop);
	RUN(test_chain);
	RUN(test_mutes);
	RUN(test_ratchet_flam);
	RUN(test_stutter_fill);
	RUN(test_ties_slides);
	RUN(test_energy);
	RUN(test_genres);
	RUN(test_generator);
	RUN(test_playback_generated);
	RUN(test_realtime_no_heap);
	RUN(test_history);
	RUN(test_pattern_helpers);
	RUN(test_song_edit_api);
}
