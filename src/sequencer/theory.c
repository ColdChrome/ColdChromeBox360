// ColdChromeBox360 - 64-bit seed music theory engine (seq_theory).
//
// Two halves:
//  * Real-time helpers the Core 1 sequencer calls inside the audio render (cc_theory_note,
//    cc_theory_chord, cc_theory_step_gate, cc_theory_fill_hit): pure functions, no allocation,
//    no loops longer than a chord's candidate voicings.
//  * The generator (Core 0, on Reroll / genre change): fills all 32 pattern slots from the seed.
//
// Determinism: every musical decision is an integer drawn from xoshiro256** or cc_hash64, compared
// against integer per-mille thresholds. Floats only appear in values written to the song (BPM,
// swing amount) and in the energy input, which is converted to per-mille once. That keeps a seed's
// song identical between the x86 host tests and the PowerPC console build.
#include "theory.h"

#include <string.h>

#include "../core/cc_platform.h"
#include "pattern.h"

// --- PRNG -------------------------------------------------------------------------------------

static inline uint64_t rotl64(uint64_t x, int k)
{
	return (x << k) | (x >> (64 - k));
}

static uint64_t splitmix64(uint64_t *x)
{
	uint64_t z = (*x += 0x9E3779B97F4A7C15ull);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
	return z ^ (z >> 31);
}

void cc_rng_seed(cc_rng_t *rng, uint64_t seed)
{
	for (int i = 0; i < 4; i++)
		rng->s[i] = splitmix64(&seed);
	// xoshiro's only forbidden state is all-zero; splitmix64 cannot produce four zeros in a row,
	// but guard anyway so a hand-built state can never wedge the generator.
	if (!(rng->s[0] | rng->s[1] | rng->s[2] | rng->s[3]))
		rng->s[0] = 0x9E3779B97F4A7C15ull;
}

uint64_t cc_rng_next(cc_rng_t *r)
{
	const uint64_t result = rotl64(r->s[1] * 5, 7) * 9;
	const uint64_t t = r->s[1] << 17;
	r->s[2] ^= r->s[0];
	r->s[3] ^= r->s[1];
	r->s[1] ^= r->s[2];
	r->s[0] ^= r->s[3];
	r->s[2] ^= t;
	r->s[3] = rotl64(r->s[3], 45);
	return result;
}

float cc_rng_unit(cc_rng_t *rng)
{
	return (float)(cc_rng_next(rng) >> 40) * (1.0f / 16777216.0f);
}

uint32_t cc_rng_range(cc_rng_t *rng, uint32_t n)
{
	// Lemire's multiply-shift on the top 32 bits: no division, bias below 2^-32.
	return n ? (uint32_t)(((cc_rng_next(rng) >> 32) * (uint64_t)n) >> 32) : 0;
}

uint64_t cc_hash64(uint64_t a, uint64_t b)
{
	uint64_t x = a ^ rotl64(b, 29) ^ 0xD6E8FEB86659FD93ull;
	const uint64_t h = splitmix64(&x);
	x = h ^ b;
	return splitmix64(&x);
}

// Per-mille draw from a hash, 0..999.
static inline uint32_t pm_of(uint64_t h)
{
	return (uint32_t)(((h >> 32) * 1000u) >> 32);
}

static inline uint32_t rng_pm(cc_rng_t *r)
{
	return cc_rng_range(r, 1000);
}

static inline bool rng_chance(cc_rng_t *r, uint32_t pm)
{
	return rng_pm(r) < pm;
}

// --- Scales -----------------------------------------------------------------------------------

static const uint8_t k_scale_tbl[CC_SCALE_COUNT][CC_SCALE_NOTES_MAX] = {
	{ 0, 2, 4, 5, 7, 9, 11 }, // major (ionian)
	{ 0, 2, 3, 5, 7, 8, 10 }, // natural minor (aeolian)
	{ 0, 2, 3, 5, 7, 9, 10 }, // dorian
	{ 0, 1, 3, 5, 7, 8, 10 }, // phrygian
	{ 0, 2, 4, 6, 7, 9, 11 }, // lydian
	{ 0, 2, 4, 7, 9, 0, 0 },  // pentatonic major
	{ 0, 3, 5, 7, 10, 0, 0 }, // pentatonic minor
};
static const uint8_t k_scale_size[CC_SCALE_COUNT] = { 7, 7, 7, 7, 7, 5, 5 };

static inline cc_scale_t scale_valid(cc_scale_t s)
{
	return (unsigned)s < CC_SCALE_COUNT ? s : CC_SCALE_MAJOR;
}

uint32_t cc_scale_size(cc_scale_t scale)
{
	return k_scale_size[scale_valid(scale)];
}

cc_scale_t cc_theory_harmony_scale(cc_scale_t scale)
{
	scale = scale_valid(scale);
	if (scale == CC_SCALE_PENTATONIC_MAJOR)
		return CC_SCALE_MAJOR;
	if (scale == CC_SCALE_PENTATONIC_MINOR)
		return CC_SCALE_MINOR;
	return scale;
}

static inline int32_t floor_div(int32_t a, int32_t b)
{
	int32_t q = a / b;
	if ((a % b) != 0 && ((a < 0) != (b < 0)))
		q--;
	return q;
}

int32_t cc_scale_degree_to_semitone(cc_scale_t scale, int32_t degree)
{
	scale = scale_valid(scale);
	const int32_t n = k_scale_size[scale];
	const int32_t oct = floor_div(degree, n);
	const int32_t idx = degree - oct * n;
	return oct * 12 + k_scale_tbl[scale][idx];
}

int32_t cc_scale_semitone_to_degree(cc_scale_t scale, int32_t semitone)
{
	scale = scale_valid(scale);
	const int32_t n = k_scale_size[scale];
	const int32_t oct = floor_div(semitone, 12);
	const int32_t rem = semitone - oct * 12;
	int32_t best = 0, best_d = 99;
	// Candidates: every degree of this octave plus the next octave's root (index n).
	for (int32_t i = 0; i <= n; i++) {
		const int32_t s = i < n ? k_scale_tbl[scale][i] : 12;
		const int32_t d = rem > s ? rem - s : s - rem;
		if (d < best_d) { // strict: ties keep the lower degree
			best_d = d;
			best = i;
		}
	}
	return oct * n + best;
}

cc_chord_quality_t cc_theory_diatonic_quality(cc_scale_t scale, int32_t degree, bool seventh)
{
	const cc_scale_t h = cc_theory_harmony_scale(scale);
	const int32_t r = cc_scale_degree_to_semitone(h, degree);
	const int32_t third = cc_scale_degree_to_semitone(h, degree + 2) - r;
	const int32_t fifth = cc_scale_degree_to_semitone(h, degree + 4) - r;
	const int32_t sev = cc_scale_degree_to_semitone(h, degree + 6) - r;
	if (fifth != 7)
		return CC_CHORD_SUS4; // diminished/augmented: no such quality here, sus4 is the neutral stand-in
	if (third == 4)
		return seventh ? (sev == 11 ? CC_CHORD_MAJ7 : CC_CHORD_DOM7) : CC_CHORD_MAJ;
	return seventh ? CC_CHORD_MIN7 : CC_CHORD_MIN;
}

static bool degree_is_diminished(cc_scale_t hscale, int32_t degree)
{
	const int32_t r = cc_scale_degree_to_semitone(hscale, degree);
	return cc_scale_degree_to_semitone(hscale, degree + 4) - r != 7;
}

// --- Notes and chords -------------------------------------------------------------------------

static inline uint8_t clamp_note(int32_t n)
{
	return (uint8_t)(n < 0 ? 0 : n > 127 ? 127 : n);
}

uint8_t cc_theory_note(const cc_song_t *song, uint32_t track, int32_t pitch)
{
	if (track >= CC_TRACKS)
		return 60;
	const int32_t ref = cc_track_info[track].root_note;
	if (track < CC_TRACK_BASS)
		return clamp_note(ref + pitch); // drums: chromatic tuning around the voice's own note
	// The key root in the octave of the track's reference note, folded so it sits within
	// -6..+5 semitones of it (A minor bass = A1 33, not A2 45; chords around A3, lead around A4).
	int32_t base = ref - (ref % 12) + (int32_t)(song->root_key % 12);
	if (base > ref + 5)
		base -= 12;
	const cc_scale_t sc = track == CC_TRACK_LEAD ? scale_valid((cc_scale_t)song->scale)
	                                             : cc_theory_harmony_scale((cc_scale_t)song->scale);
	return clamp_note(base + cc_scale_degree_to_semitone(sc, pitch));
}

static const uint8_t k_chord_iv[CC_CHORD_COUNT][CC_CHORD_NOTES_MAX] = {
	{ 0, 4, 7 }, { 0, 3, 7 }, { 0, 4, 7, 11 }, { 0, 3, 7, 10 }, { 0, 4, 7, 10 }, { 0, 3, 7, 10, 14 }, { 0, 5, 7 },
};
static const uint8_t k_chord_n[CC_CHORD_COUNT] = { 3, 3, 4, 4, 4, 5, 3 };
static const char *const k_chord_names[CC_CHORD_COUNT] = { "maj", "m", "maj7", "m7", "7", "m9", "sus4" };

const char *cc_chord_name(cc_chord_quality_t q)
{
	return (unsigned)q < CC_CHORD_COUNT ? k_chord_names[q] : "?";
}

uint32_t cc_chord_intervals(cc_chord_quality_t q, uint8_t out[CC_CHORD_NOTES_MAX])
{
	if ((unsigned)q >= CC_CHORD_COUNT)
		q = CC_CHORD_MAJ;
	memcpy(out, k_chord_iv[q], CC_CHORD_NOTES_MAX);
	return k_chord_n[q];
}

static void sort_notes(uint8_t *a, uint32_t n)
{
	for (uint32_t i = 1; i < n; i++) {
		const uint8_t v = a[i];
		uint32_t j = i;
		while (j > 0 && a[j - 1] > v) {
			a[j] = a[j - 1];
			j--;
		}
		a[j] = v;
	}
}

uint32_t cc_theory_voice_distance(const uint8_t *a, uint32_t na, const uint8_t *b, uint32_t nb)
{
	enum { M = 8 };
	if (!na || !nb)
		return 0;
	if (na > M)
		na = M;
	if (nb > M)
		nb = M;
	uint8_t x[M], y[M];
	memcpy(x, a, na);
	memcpy(y, b, nb);
	sort_notes(x, na);
	sort_notes(y, nb);
	uint32_t sum = 0;
	if (na == nb) {
		// In one dimension, matching sorted voices pairwise is the minimal-movement assignment.
		for (uint32_t i = 0; i < na; i++)
			sum += (uint32_t)(x[i] > y[i] ? x[i] - y[i] : y[i] - x[i]);
		return sum;
	}
	// Different sizes: every voice moves to its nearest counterpart, both ways (voices split/merge).
	for (uint32_t pass = 0; pass < 2; pass++) {
		const uint8_t *p = pass ? y : x, *q = pass ? x : y;
		const uint32_t np = pass ? nb : na, nq = pass ? na : nb;
		for (uint32_t i = 0; i < np; i++) {
			uint32_t best = 255;
			for (uint32_t j = 0; j < nq; j++) {
				const uint32_t d = (uint32_t)(p[i] > q[j] ? p[i] - q[j] : q[j] - p[i]);
				if (d < best)
					best = d;
			}
			sum += best;
		}
	}
	return sum / 2 + (sum & 1);
}

uint32_t cc_theory_chord(uint8_t root_note, cc_chord_quality_t quality, const uint8_t *prev, uint32_t prev_count,
	uint8_t *out, uint32_t max)
{
	if (!max || !out)
		return 0;
	if ((unsigned)quality >= CC_CHORD_COUNT)
		quality = CC_CHORD_MAJ;
	uint32_t n = k_chord_n[quality];
	if (n > max)
		n = max;
	if (n > CC_CHORD_NOTES_MAX)
		n = CC_CHORD_NOTES_MAX;
	const uint8_t *iv = k_chord_iv[quality];
	if (!prev || !prev_count) {
		for (uint32_t i = 0; i < n; i++)
			out[i] = clamp_note(root_note + iv[i]);
		return n;
	}
	// Voice leading: try every inversion at a few octave placements and keep the voicing that
	// moves the voices least from the previous chord. A small pull toward the requested root's
	// register stops a long progression from creeping up or down the keyboard.
	const int32_t target_center = (int32_t)root_note + 6;
	uint32_t best_cost = UINT32_MAX;
	uint8_t best[CC_CHORD_NOTES_MAX] = { 0 };
	for (uint32_t inv = 0; inv < n; inv++) {
		int32_t v[CC_CHORD_NOTES_MAX];
		for (uint32_t i = 0; i < n; i++) {
			const uint32_t k = (inv + i) % n;
			v[i] = iv[k] + (k < inv ? 12 : 0);
		}
		for (int32_t oct = -2; oct <= 1; oct++) {
			uint8_t cand[CC_CHORD_NOTES_MAX];
			int32_t lo = 127, hi = 0;
			bool ok = true;
			for (uint32_t i = 0; i < n; i++) {
				const int32_t note = (int32_t)root_note + v[i] + oct * 12;
				if (note < 24 || note > 108) {
					ok = false;
					break;
				}
				cand[i] = (uint8_t)note;
				lo = note < lo ? note : lo;
				hi = note > hi ? note : hi;
			}
			if (!ok || lo < (int32_t)root_note - 12 || lo > (int32_t)root_note + 12)
				continue;
			const int32_t center = (lo + hi) / 2;
			const uint32_t pull = (uint32_t)(center > target_center ? center - target_center : target_center - center);
			const uint32_t cost = 4 * cc_theory_voice_distance(cand, n, prev, prev_count) + pull;
			if (cost < best_cost) {
				best_cost = cost;
				memcpy(best, cand, n);
			}
		}
	}
	if (best_cost == UINT32_MAX) { // nothing fit the range (extreme root): plain root position
		for (uint32_t i = 0; i < n; i++)
			out[i] = clamp_note(root_note + iv[i]);
		return n;
	}
	sort_notes(best, n);
	memcpy(out, best, n);
	return n;
}

// --- Genre Profiles (Mega Prompt section 4) ---------------------------------------------------

static const cc_genre_profile_t k_profiles[CC_GENRE_COUNT] = {
	[CC_GENRE_FRENCH_HOUSE] = {
		.name = "FRENCH HOUSE", .bpm_min = 122, .bpm_max = 126,
		.swing_profile = CC_SWING_MPC_CUSTOM, .alt_swing_profile = CC_SWING_MPC_CUSTOM, .swing_amount = 0.56f,
		.kits = { CC_KIT_909, CC_KIT_909, CC_KIT_909, CC_KIT_909, CC_KIT_909, CC_KIT_SYNTH, CC_KIT_SYNTH, CC_KIT_SYNTH },
		.vibe = CC_VIBE_WARM_FRENCH,
		.scales = { CC_SCALE_MINOR, CC_SCALE_DORIAN, CC_SCALE_MAJOR }, .scale_count = 3,
		.sidechain_pump = 0.70f, .half_time = 0, .hat_rolls = 0, .jazz_extensions = 1, .dusty = 0,
	},
	[CC_GENRE_LOFI_HIPHOP] = {
		.name = "LO-FI HIP-HOP", .bpm_min = 72, .bpm_max = 88,
		.swing_profile = CC_SWING_DILLA, .alt_swing_profile = CC_SWING_MPC_62, .swing_amount = 0.62f,
		.kits = { CC_KIT_808, CC_KIT_808, CC_KIT_808, CC_KIT_808, CC_KIT_808, CC_KIT_SYNTH, CC_KIT_SYNTH, CC_KIT_SYNTH },
		.vibe = CC_VIBE_LOFI_TAPE,
		.scales = { CC_SCALE_DORIAN, CC_SCALE_MINOR, CC_SCALE_MAJOR }, .scale_count = 3,
		.sidechain_pump = 0.10f, .half_time = 0, .hat_rolls = 0, .jazz_extensions = 1, .dusty = 1,
	},
	[CC_GENRE_MINIMAL_HOUSE] = {
		.name = "COLD MINIMAL HOUSE", .bpm_min = 124, .bpm_max = 128,
		.swing_profile = CC_SWING_MPC_CUSTOM, .alt_swing_profile = CC_SWING_LINEAR, .swing_amount = 0.51f,
		.kits = { CC_KIT_909, CC_KIT_909, CC_KIT_909, CC_KIT_909, CC_KIT_909, CC_KIT_SYNTH, CC_KIT_SYNTH, CC_KIT_SYNTH },
		.vibe = CC_VIBE_COLD_STERILE,
		.scales = { CC_SCALE_MINOR, CC_SCALE_PHRYGIAN, CC_SCALE_DORIAN }, .scale_count = 3,
		.sidechain_pump = 0.35f, .half_time = 0, .hat_rolls = 0, .jazz_extensions = 0, .dusty = 0,
	},
	[CC_GENRE_TRAP] = {
		.name = "TRAP / SOUTHERN 808", .bpm_min = 135, .bpm_max = 145,
		.swing_profile = CC_SWING_LINEAR, .alt_swing_profile = CC_SWING_MPC_54, .swing_amount = 0.50f,
		.kits = { CC_KIT_808, CC_KIT_808, CC_KIT_808, CC_KIT_808, CC_KIT_808, CC_KIT_808, CC_KIT_SYNTH, CC_KIT_SYNTH },
		.vibe = CC_VIBE_NONE,
		.scales = { CC_SCALE_MINOR, CC_SCALE_PHRYGIAN, CC_SCALE_PENTATONIC_MINOR }, .scale_count = 3,
		.sidechain_pump = 0.0f, .half_time = 1, .hat_rolls = 1, .jazz_extensions = 0, .dusty = 0,
	},
};

const cc_genre_profile_t *cc_theory_genre_profile(cc_genre_t genre)
{
	return &k_profiles[(unsigned)genre < CC_GENRE_COUNT ? genre : CC_GENRE_FRENCH_HOUSE];
}

void cc_theory_apply_genre(cc_song_t *song, cc_genre_t genre)
{
	if ((unsigned)genre >= CC_GENRE_COUNT)
		genre = CC_GENRE_FRENCH_HOUSE;
	const cc_genre_profile_t *p = &k_profiles[genre];
	song->genre = (uint8_t)genre;
	// Tempo, feel and scale are picked inside the profile from the seed, so a seed + genre always
	// lands on the same song while different seeds explore the whole range.
	const uint64_t h = cc_hash64(song->seed, 0x47454E5245000000ull | (uint64_t)genre);
	const uint32_t span = (uint32_t)(p->bpm_max - p->bpm_min) + 1;
	song->bpm = (float)(p->bpm_min + (uint32_t)((h & 0xFFFF) % span));
	const bool alt = ((h >> 16) & 3) == 0 && p->alt_swing_profile != p->swing_profile;
	song->swing_profile = alt ? p->alt_swing_profile : p->swing_profile;
	song->swing_amount = p->swing_amount;
	if (song->swing_profile == CC_SWING_MPC_62)
		song->swing_amount = 0.62f;
	else if (song->swing_profile == CC_SWING_MPC_54)
		song->swing_amount = 0.54f;
	else if (song->swing_profile == CC_SWING_LINEAR)
		song->swing_amount = 0.50f;
	song->scale = p->scales[(uint32_t)((h >> 24) & 0xFF) % p->scale_count];
	song->master_vibe = p->vibe;
	song->sidechain_pump = p->sidechain_pump;
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		song->tracks[t].kit = p->kits[t];
}

bool cc_theory_set_genre(cc_song_t *song, cc_genre_t genre, bool regenerate)
{
	cc_theory_apply_genre(song, genre);
	if (!regenerate || song->seed_locked)
		return false;
	cc_theory_generate_song(song);
	return true;
}

cc_genre_t cc_theory_cycle_genre(cc_song_t *song, int32_t dir, bool regenerate)
{
	const int32_t n = CC_GENRE_COUNT;
	const int32_t cur = song->genre < CC_GENRE_COUNT ? (int32_t)song->genre : 0;
	const cc_genre_t g = (cc_genre_t)(((cur + (dir < 0 ? -1 : 1)) % n + n) % n);
	(void)cc_theory_set_genre(song, g, regenerate);
	return g;
}

// --- Energy gate & fills (real time) ----------------------------------------------------------

static inline uint32_t energy_pm(float energy)
{
	if (!(energy > 0.0f)) // also catches NaN
		return 0;
	if (energy >= 1.0f)
		return 1000;
	return (uint32_t)(energy * 1000.0f);
}

static inline bool is_backbeat(const cc_genre_profile_t *p, uint32_t pos)
{
	return p->half_time ? pos == 8 : (pos == 4 || pos == 12);
}

static inline uint8_t clamp_vel(int32_t v)
{
	return (uint8_t)(v < 1 ? 1 : v > 127 ? 127 : v);
}

bool cc_theory_fill_hit(const cc_song_t *song, uint32_t track, uint32_t step, uint32_t bar, bool live,
	uint8_t *velocity, uint8_t *ratchet)
{
	const cc_genre_profile_t *p = cc_theory_genre_profile((cc_genre_t)song->genre);
	const uint32_t pos = step & 15;
	const uint8_t v = *velocity;
	const uint64_t h = cc_hash64(song->seed ^ ((uint64_t)bar << 40), 0xF111000000ull | (track << 8) | step);
	*ratchet = 0;
	// Crescendo across the fill toward the next downbeat.
	const int32_t cres = 58 + (int32_t)(pos * 64u / 15u);
	switch (track) {
	case CC_TRACK_SNARE: {
		bool hit;
		if (live) // the whole bar builds: quarters, eighths, sixteenths, then rolls
			hit = pos >= 8 || (pos >= 4 ? (pos & 1) == 0 : (pos & 3) == 0);
		else
			hit = true;
		// A few deterministic gaps keep consecutive fills from sounding identical.
		if (hit && pos < 14 && (pos & 3) != 0 && pm_of(h) < 180)
			hit = false;
		if (!hit)
			return false;
		if (pos >= 14 || (live && pos >= 12 && (pos & 1)))
			*ratchet = p->hat_rolls ? 2 : 1;
		*velocity = clamp_vel(cres);
		return true;
	}
	case CC_TRACK_CLAP:
		if (pos == 15 || (live && pos == 12)) {
			*velocity = clamp_vel(cres + 8);
			return true;
		}
		return false;
	case CC_TRACK_KICK:
		// Keep the pulse; drop the very last 16th so the downbeat after the fill lands clean.
		if (pos == 15)
			return false;
		if (v > 0) {
			*velocity = v;
			return true;
		}
		return false;
	case CC_TRACK_CHAT:
		if (v == 0 && !(p->hat_rolls && pos >= 12))
			return false;
		*velocity = v ? v : clamp_vel(cres - 10);
		if (p->hat_rolls && pos >= 12)
			*ratchet = (uint8_t)(1 + (pos >= 14) + (pm_of(h) < 300));
		return true;
	case CC_TRACK_OHAT:
		return false; // open hats choke for tension and open up again on the downbeat
	default: // melodic tracks are untouched by fills
		return v > 0;
	}
}

// Automatic fill at high energy: the end of every 8-bar phrase from 80%, every 4 bars from 92%.
static uint32_t auto_fill_start(uint32_t e, uint32_t bar)
{
	if ((e >= 920 && (bar & 3) == 3) || (e >= 800 && (bar & 7) == 7))
		return e >= 970 ? 8 : 12;
	return 16;
}

bool cc_theory_step_gate(const cc_song_t *song, uint32_t track, uint32_t step, uint32_t bar, float energy,
	uint8_t *velocity, uint8_t *ratchet)
{
	*ratchet = 0;
	if (track >= CC_TRACKS)
		return false;
	const cc_genre_profile_t *p = cc_theory_genre_profile((cc_genre_t)song->genre);
	const uint32_t e = energy_pm(energy);
	const uint32_t pos = step & 15;
	const bool drum = track < CC_TRACK_BASS;
	int32_t v = *velocity;
	// Stable per (seed, track, step): which programmed notes survive low energy stays the same
	// from bar to bar, so turning the slider down strips the groove instead of randomising it.
	const uint64_t hs = cc_hash64(song->seed, 0x6A7E000000ull | (track << 8) | step);
	// Per bar: ghost notes, humanisation and rolls breathe from bar to bar.
	const uint64_t hb = cc_hash64(song->seed ^ ((uint64_t)(bar + 1) * 0x9E3779B97F4A7C15ull), (track << 8) | step);

	if (drum) {
		const uint32_t fs = auto_fill_start(e, bar);
		if (pos >= fs) {
			uint8_t fv = (uint8_t)v;
			const bool hit = cc_theory_fill_hit(song, track, step, bar, false, &fv, ratchet);
			*velocity = fv;
			return hit;
		}
	}

	if (v == 0) {
		if (!drum)
			return false;
		// Ghost notes: only above a per-track energy threshold, more likely as energy rises.
		uint32_t thr = 1000, weight = 0;
		int32_t gv = 0;
		switch (track) {
		case CC_TRACK_SNARE:
			thr = 550;
			weight = (pos == 7 || pos == 9 || pos == 15) ? 700 : (pos & 1) ? 350 : 0;
			if (p->half_time)
				weight = (pos == 13 || pos == 15) ? 500 : (pos & 1) ? 150 : 0;
			gv = 26 + (int32_t)((hb >> 8) % 22);
			break;
		case CC_TRACK_CHAT:
			thr = (pos & 1) ? 500 : 300;
			weight = (pos & 1) ? 750 : 900;
			gv = 34 + (int32_t)((hb >> 8) % 24);
			break;
		case CC_TRACK_OHAT:
			thr = 750;
			weight = (pos & 3) == 2 ? (p->half_time ? 250 : 800) : 0;
			gv = 62 + (int32_t)((hb >> 8) % 20);
			break;
		case CC_TRACK_KICK:
			thr = 850;
			weight = (pos == 14 || pos == 10) ? 350 : 0;
			gv = 70 + (int32_t)((hb >> 8) % 20);
			break;
		default:
			break;
		}
		if (e <= thr || !weight)
			return false;
		const uint32_t chance = (e - thr) * weight / (1000 - thr);
		if (pm_of(hb) >= chance)
			return false;
		*velocity = clamp_vel(gv);
		if (track == CC_TRACK_CHAT && p->hat_rolls && e > 600 && pm_of(hb >> 3) < (e - 600) / 2)
			*ratchet = (uint8_t)(1 + ((hb >> 50) & 1));
		return true;
	}

	// Programmed step: survival weight by metric position and role, per-mille.
	uint32_t w;
	const bool beat = (pos & 3) == 0, eighth = (pos & 1) == 0;
	switch (track) {
	case CC_TRACK_KICK:
		w = beat ? 1000 : 600;
		if (p->half_time && pos == 0)
			w = 1000;
		break;
	case CC_TRACK_SNARE:
	case CC_TRACK_CLAP:
		w = is_backbeat(p, pos) ? 1000 : v < 60 ? 300 : 550;
		break;
	case CC_TRACK_CHAT:
		w = beat ? 850 : eighth ? 700 : 450;
		break;
	case CC_TRACK_OHAT:
		w = (pos & 3) == 2 ? 600 : 450;
		break;
	case CC_TRACK_BASS:
		w = ((pos & 1) == 0) ? 1000 : 700;
		break;
	case CC_TRACK_CHORD:
		w = eighth ? 1000 : 800;
		break;
	default: // lead: absent from the skeleton, arrives from ~30% energy
		w = beat ? 650 : eighth ? 450 : 350;
		break;
	}
	if (v >= 110 && track != CC_TRACK_LEAD)
		w = w + 200 > 1000 ? 1000 : w + 200;
	const uint32_t r = pm_of(hs);
	const uint32_t need = (1000 - w) * (250 + 750 * r / 1000) / 1000;
	if (e < need || (w < 1000 && e == 0))
		return false;

	// Velocity: quieter and flatter at low energy; humanised (more on dusty genres).
	const int32_t spread = p->dusty ? 10 : 4;
	const int32_t human = (int32_t)((hb >> 16) % (uint64_t)(2 * spread + 1)) - spread;
	v = v * (int32_t)(720 + 280 * e / 1000) / 1000 + human;
	*velocity = clamp_vel(v);

	if (track == CC_TRACK_CHAT) {
		if (p->hat_rolls) {
			if (e > 400 && pm_of(hb >> 5) < (e - 400) * 450 / 600) {
				*ratchet = (uint8_t)(1 + ((hb >> 40) & 1));
				if (e > 850 && pm_of(hb >> 7) < 250)
					*ratchet = 3;
			}
		} else if (e > 800 && (pos == 7 || pos == 15) && pm_of(hb >> 5) < (e - 800) * 2) {
			*ratchet = 1;
		}
	} else if (track == CC_TRACK_SNARE && e > 900 && pos == 15 && (bar & 1)) {
		*ratchet = 1;
	}
	return true;
}

// --- Generator --------------------------------------------------------------------------------

typedef enum {
	R_INTRO = 0,
	R_VERSE,
	R_BUILD,
	R_BREAK,
	R_DROP,
	R_CHORUS,
	R_OUTRO,
} role_t;

// A1..A16 verse-side material, B1..B16 drop/chorus side. The default chain (song.c) plays
// A1 intro, A2 verse, A3 build, B1 drop, B2 chorus, B3 drop variation, B4 break, A1.
static const uint8_t k_roles[CC_PATTERN_SLOTS] = {
	R_INTRO, R_VERSE, R_BUILD, R_BREAK, R_VERSE, R_VERSE, R_BUILD, R_VERSE,
	R_VERSE, R_BREAK, R_VERSE, R_BUILD, R_VERSE, R_INTRO, R_VERSE, R_OUTRO,
	R_DROP, R_CHORUS, R_DROP, R_BREAK, R_DROP, R_CHORUS, R_DROP, R_CHORUS,
	R_DROP, R_BUILD, R_CHORUS, R_DROP, R_CHORUS, R_DROP, R_BREAK, R_OUTRO,
};

// Drum and rhythm templates, one bar of 16th notes:
// 'X' 127, 'x' 112, 'o' 92, 'g' 46 (ghost), '.' off; 'r' 92 + ratchet 1, 'R' 92 + ratchet 2.
enum { VARIANTS = 3 };
typedef struct {
	const char *kick[VARIANTS], *snare[VARIANTS], *clap[VARIANTS], *chat[VARIANTS], *ohat[VARIANTS];
	const char *bass[VARIANTS];  // bass rhythm (kick-linked genres: 'o' adds a pickup to the kick hits)
	const char *chord[VARIANTS]; // chord hits ('-' = tie, hold the chord)
	uint8_t lead_density;        // motif notes per bar (approx)
	uint8_t bass_follows_kick;
	uint8_t prog[4];             // indices into k_progs this genre favours
} genre_rhythm_t;

static const int8_t k_progs[][4] = {
	{ 0, 5, 2, 6 }, // i  VI  III VII
	{ 0, 3, 6, 2 }, // i  iv  VII III
	{ 0, 5, 3, 4 }, // i  VI  iv  v
	{ 0, 6, 5, 6 }, // i  VII VI  VII
	{ 0, 3, 4, 0 }, // i  iv  v   i
	{ 5, 6, 0, 0 }, // VI VII i   i
	{ 1, 4, 0, 0 }, // ii V   I   I
	{ 0, 2, 3, 1 }, // I  iii IV  ii
	{ 0, 3, 0, 4 }, // i  iv  i   v
	{ 3, 4, 2, 5 }, // IV V   iii vi
	{ 0, 0, 5, 5 }, // i  i   VI  VI (minimal: two-chord vamp)
	{ 0, 6, 0, 6 }, // i  VII i   VII
	{ 0, 5, 0, 5 }, // i  VI  i   VI
};

static const genre_rhythm_t k_rhythm[CC_GENRE_COUNT] = {
	[CC_GENRE_FRENCH_HOUSE] = {
		.kick = { "X...x...X...x...", "X...x...X...x..o", "X...x...X...x.g." },
		.snare = { "................", "....g.......g..g", "...........g...." },
		.clap = { "....x.......x...", "....x.......x...", "....x.......x..g" },
		.chat = { "o.x.o.x.o.x.o.x.", "gox.gox.gox.goxg", "o.o.o.o.o.o.o.o." },
		.ohat = { "..o...o...o...o.", "..o...o...o...o.", "..x...x...x...x." },
		.bass = { "..x...x...x...x.", "x..o..o.x..o.o..", "o.x.o.x.o.x.o.xo" },
		.chord = { "x..o..o...o.o..o", "x-.o..x-..o.x...", "..x..x....x..x.." },
		.lead_density = 5, .bass_follows_kick = 0, .prog = { 1, 6, 3, 9 },
	},
	[CC_GENRE_LOFI_HIPHOP] = {
		.kick = { "X......o..x.....", "X.....o...x.....", "X..o......x..o.." },
		.snare = { "....x.......x...", "....x..g....x.g.", "....x...g...x..." },
		.clap = { "................", "............g...", "....g..........." },
		.chat = { "o.o.o.o.o.o.o.o.", "o.ogo.o.o.ogo.o.", "o.o.o.oxo.o.o.og" },
		.ohat = { "................", "..............o.", "......o........." },
		.bass = { "k...............", "k........o......", "k.............o." },
		.chord = { "x---------------", "x---------o-----", "x-----o---------" },
		.lead_density = 4, .bass_follows_kick = 1, .prog = { 6, 7, 9, 1 },
	},
	[CC_GENRE_MINIMAL_HOUSE] = {
		.kick = { "X...x...X...x...", "X...x...X...x...", "X...x...X...x..g" },
		.snare = { "................", "...g.......g....", "..............g." },
		.clap = { "............o...", "....o.......o...", "....o......g.o.." },
		.chat = { "..o...o...o...o.", "g.o.g.o.g.o.g.o.", "gogogogogogogogo" },
		.ohat = { "..o...o...o...o.", "................", "......o.......o." },
		.bass = { "..x...x...x...x.", "...x..x....x..x.", "..x..x.x..x...x." },
		.chord = { "...x......x.....", "..x.....x...x...", "......x........." },
		.lead_density = 3, .bass_follows_kick = 0, .prog = { 10, 8, 11, 4 },
	},
	[CC_GENRE_TRAP] = {
		.kick = { "X......x..x.....", "X.....x...x...o.", "X..x......x....x" },
		.snare = { "........x.......", "........x.......", "........x......g" },
		.clap = { "........x.......", "........x.......", "........x......." },
		.chat = { "x.o.x.o.x.o.x.r.", "x.o.r.o.x.o.R.o.", "xooox.o.x.oor.R." },
		.ohat = { "................", "..............o.", "......o........." },
		.bass = { "k...............", "k.............o.", "k.......o......." },
		.chord = { "x---------------", "x-------x-------", "x---------------" },
		.lead_density = 6, .bass_follows_kick = 1, .prog = { 0, 3, 5, 12 },
	},
};

typedef struct {
	cc_song_t *song;
	const cc_genre_profile_t *prof;
	const genre_rhythm_t *rhy;
	cc_scale_t hscale;      // harmony scale (bass, chords)
	cc_scale_t lscale;      // lead scale
	// Song DNA shared by every slot so the variations sound like one song.
	int8_t prog[2][4];      // chord root degrees: [0] verse side, [1] drop side
	uint8_t qual[2][4];
	uint8_t kick_var, snare_var, clap_var, hat_var, ohat_var, bass_var, chord_var;
	uint16_t motif_rhythm;  // lead rhythm, one bar
	int8_t motif_steps[16]; // contour moves for weak positions
	uint8_t motif_slides;   // bit per position: glide into the note
	int32_t lead_lo, lead_hi; // lead degree range: about a fifth below to a tenth above the root
} gen_t;

static uint8_t tmpl_vel(char c, uint8_t *ratchet)
{
	*ratchet = 0;
	switch (c) {
	case 'X': return 127;
	case 'x': return 112;
	case 'o': return 92;
	case 'g': return 46;
	case 'r': *ratchet = 1; return 92;
	case 'R': *ratchet = 2; return 92;
	default: return 0;
	}
}

static cc_chord_quality_t pick_quality(gen_t *g, cc_rng_t *r, int32_t degree)
{
	const cc_chord_quality_t tri = cc_theory_diatonic_quality(g->hscale, degree, false);
	const cc_chord_quality_t sev = cc_theory_diatonic_quality(g->hscale, degree, true);
	const uint32_t pm = rng_pm(r);
	switch (g->song->genre) {
	case CC_GENRE_LOFI_HIPHOP: // jazz extensions: sevenths everywhere, minor chords often as m9
		if (sev == CC_CHORD_MIN7)
			return pm < 550 ? CC_CHORD_MIN9 : CC_CHORD_MIN7;
		return sev;
	case CC_GENRE_FRENCH_HOUSE: // filter-disco: m7/m9 and maj7 colour, the odd dominant
		if (sev == CC_CHORD_MIN7)
			return pm < 300 ? CC_CHORD_MIN9 : pm < 800 ? CC_CHORD_MIN7 : CC_CHORD_MIN;
		if (sev == CC_CHORD_MAJ7)
			return pm < 650 ? CC_CHORD_MAJ7 : CC_CHORD_MAJ;
		return sev;
	case CC_GENRE_MINIMAL_HOUSE: // cold and open: plain triads, m7, sus4 ambiguity
		if (tri == CC_CHORD_MIN)
			return pm < 350 ? CC_CHORD_MIN7 : pm < 550 ? CC_CHORD_SUS4 : CC_CHORD_MIN;
		return pm < 300 ? CC_CHORD_SUS4 : tri;
	default: // trap: dark triads, the occasional sus4
		return pm < 150 ? CC_CHORD_SUS4 : tri;
	}
}

static void build_progression(gen_t *g, cc_rng_t *r, uint32_t side, uint32_t avoid)
{
	uint32_t idx;
	uint32_t guard = 0;
	do {
		idx = g->rhy->prog[cc_rng_range(r, 4)];
		if (rng_chance(r, 250)) // sometimes borrow from the whole table for variety
			idx = cc_rng_range(r, (uint32_t)CC_ARRAY_COUNT(k_progs));
	} while (idx == avoid && ++guard < 8);
	for (uint32_t i = 0; i < 4; i++) {
		int32_t d = k_progs[idx][i];
		// Diminished degrees have no quality here: substitute the chord a third below (vii -> V,
		// ii in minor -> VII), which shares two of its notes.
		if (degree_is_diminished(g->hscale, d))
			d = (d + 5) % 7;
		g->prog[side][i] = (int8_t)d;
		g->qual[side][i] = (uint8_t)pick_quality(g, r, d);
	}
}

static void gen_init(gen_t *g, cc_song_t *song)
{
	memset(g, 0, sizeof *g);
	g->song = song;
	if (song->genre >= CC_GENRE_COUNT)
		song->genre = CC_GENRE_FRENCH_HOUSE;
	if (song->scale >= CC_SCALE_COUNT)
		song->scale = CC_SCALE_MINOR;
	song->root_key %= 12;
	g->prof = cc_theory_genre_profile((cc_genre_t)song->genre);
	g->rhy = &k_rhythm[song->genre];
	g->hscale = cc_theory_harmony_scale((cc_scale_t)song->scale);
	g->lscale = (cc_scale_t)song->scale;
	// The range is set in semitones so 5- and 7-note scales cover the same register.
	g->lead_lo = cc_scale_semitone_to_degree(g->lscale, -5);
	g->lead_hi = cc_scale_semitone_to_degree(g->lscale, 15);
	cc_rng_t r;
	cc_rng_seed(&r, cc_hash64(song->seed, 0x444E410000000000ull | song->genre));
	build_progression(g, &r, 0, 99);
	uint32_t first = 99;
	for (uint32_t i = 0; i < CC_ARRAY_COUNT(k_progs); i++)
		if (memcmp(k_progs[i], g->prog[0], 4) == 0)
			first = i;
	build_progression(g, &r, 1, first);
	g->kick_var = (uint8_t)cc_rng_range(&r, VARIANTS);
	g->snare_var = (uint8_t)cc_rng_range(&r, VARIANTS);
	g->clap_var = (uint8_t)cc_rng_range(&r, VARIANTS);
	g->hat_var = (uint8_t)cc_rng_range(&r, VARIANTS);
	g->ohat_var = (uint8_t)cc_rng_range(&r, VARIANTS);
	g->bass_var = (uint8_t)cc_rng_range(&r, VARIANTS);
	g->chord_var = (uint8_t)cc_rng_range(&r, VARIANTS);
	// Lead motif: always a note on the downbeat, then density-weighted positions, favouring 8ths.
	uint16_t m = 1;
	const uint32_t want = g->rhy->lead_density;
	uint32_t have = 1, guard = 0;
	while (have < want && guard++ < 64) {
		const uint32_t pos = 1 + cc_rng_range(&r, 15);
		if ((pos & 1) && rng_chance(&r, 500))
			continue;
		if (!(m & (1u << pos))) {
			m |= (uint16_t)(1u << pos);
			have++;
		}
	}
	g->motif_rhythm = m;
	for (uint32_t i = 0; i < 16; i++) {
		static const int8_t moves[] = { -2, -1, -1, 1, 1, 2, 0, 3 };
		g->motif_steps[i] = moves[cc_rng_range(&r, (uint32_t)CC_ARRAY_COUNT(moves))];
	}
	g->motif_slides = (uint8_t)cc_rng_next(&r);
}

static void put(cc_pattern_t *pat, uint32_t track, uint32_t step, uint8_t vel, int8_t pitch, uint8_t flags,
	uint8_t chord)
{
	cc_step_t *s = &pat->steps[track][step];
	s->velocity = vel > 127 ? 127 : vel;
	s->pitch = pitch;
	s->flags = flags;
	s->chord = chord;
}

static int8_t bass_root(int32_t degree)
{
	return (int8_t)(degree >= 5 ? degree - 7 : degree); // keep the sub in its octave
}

// Lead degree nearest to prev_deg that is a tone of the chord (snapped into the lead scale).
static int32_t lead_chord_tone(const gen_t *g, int32_t chord_deg, cc_chord_quality_t q, int32_t prev_deg,
	cc_rng_t *r)
{
	uint8_t iv[CC_CHORD_NOTES_MAX];
	const uint32_t n = cc_chord_intervals(q, iv);
	const int32_t root_semi = cc_scale_degree_to_semitone(g->hscale, chord_deg);
	const int32_t prev_semi = cc_scale_degree_to_semitone(g->lscale, prev_deg);
	int32_t best = prev_deg, best_d = 1000;
	const uint32_t skip = cc_rng_range(r, 4); // occasionally ignore the closest tone for a leap
	uint32_t k = 0;
	for (int32_t oct = -12; oct <= 12; oct += 12)
		for (uint32_t i = 0; i < n && i < 4; i++) {
			const int32_t deg = cc_scale_semitone_to_degree(g->lscale, root_semi + iv[i] + oct);
			if (deg < g->lead_lo || deg > g->lead_hi)
				continue;
			const int32_t semi = cc_scale_degree_to_semitone(g->lscale, deg);
			int32_t d = semi > prev_semi ? semi - prev_semi : prev_semi - semi;
			if (skip == 0 && k++ == 0)
				d += 5;
			if (d < best_d) {
				best_d = d;
				best = deg;
			}
		}
	return best;
}

void cc_theory_generate_pattern(cc_song_t *song, uint32_t slot)
{
	if (slot >= CC_PATTERN_SLOTS)
		return;
	gen_t g;
	gen_init(&g, song);
	cc_pattern_t *pat = &song->patterns[slot];
	char name[4];
	cc_song_slot_name(slot, name);
	cc_pattern_clear(pat, name);

	const role_t role = (role_t)k_roles[slot];
	const uint32_t var = slot & 15;
	const uint32_t side = slot >= 16 ? 1 : 0;
	cc_rng_t r;
	cc_rng_seed(&r, cc_hash64(song->seed ^ ((uint64_t)song->genre << 56), 0x510700000000ull | slot));

	// Most slots carry the 4-chord progression over 4 bars; later variations are 2-bar loops
	// with the chords every half bar so the arranger has short pieces to work with too.
	const uint32_t len = (var >= 8 && (var & 1)) ? 32 : 64;
	cc_pattern_set_length(pat, len);
	const uint32_t bars = len / 16;
	const uint32_t chord_span = len / 4;
	const genre_rhythm_t *rh = g.rhy;
	const cc_genre_profile_t *pr = g.prof;

	// Variation: later slots drift further from the song's base templates.
	const uint32_t mutate_pm = 30 + var * 22;
	const uint32_t kv = (g.kick_var + (var >= 4 && rng_chance(&r, 400) ? 1 : 0)) % VARIANTS;
	const uint32_t sv = (g.snare_var + (rng_chance(&r, 300) ? 1 : 0)) % VARIANTS;
	const uint32_t cv = (g.clap_var + (rng_chance(&r, 250) ? 1 : 0)) % VARIANTS;
	const uint32_t hv = (g.hat_var + (role == R_DROP || role == R_CHORUS ? 1 : 0) + (rng_chance(&r, 300) ? 1 : 0))
		% VARIANTS;
	const uint32_t ov = (g.ohat_var + (rng_chance(&r, 300) ? 1 : 0)) % VARIANTS;
	const uint32_t bv = (g.bass_var + (role == R_DROP && rng_chance(&r, 500) ? 1 : 0)) % VARIANTS;
	const uint32_t chv = (g.chord_var + (var >= 2 && rng_chance(&r, 350) ? 1 : 0)) % VARIANTS;
	const bool drop_side = role == R_DROP || role == R_CHORUS;
	const uint32_t prog_side = role == R_CHORUS ? 0 : side; // the chorus sings the verse changes, bigger

	int32_t lead_deg = (int32_t)cc_rng_range(&r, 3) * 2; // start on 1, 3 or 5
	const int32_t lead_shift = role == R_CHORUS ? 2 : 0;

	for (uint32_t b = 0; b < bars; b++) {
		const bool last_bar = b + 1 == bars;
		const bool first_half = b < bars / 2;
		for (uint32_t pos = 0; pos < 16; pos++) {
			const uint32_t s = b * 16 + pos;
			const uint32_t ci = s / chord_span;
			const int32_t cdeg = g.prog[prog_side][ci];
			const cc_chord_quality_t cq = (cc_chord_quality_t)g.qual[prog_side][ci];
			uint8_t rat, v;

			// ---- Drums
			// Kick
			v = tmpl_vel(rh->kick[kv][pos], &rat);
			if (v && (pos & 3) && rng_chance(&r, mutate_pm))
				v = 0;
			else if (!v && (pos == 14 || pos == 10) && last_bar && drop_side && rng_chance(&r, 250 + mutate_pm))
				v = 84;
			if (role == R_BREAK)
				v = 0;
			if (role == R_BUILD && last_bar && pos >= 14)
				v = 0; // drop out before the drop
			if (role == R_OUTRO && (pos & 3))
				v = 0;
			if (v)
				put(pat, CC_TRACK_KICK, s, v, 0, v >= 120 ? CC_STEP_ACCENT : 0, 0);

			// Snare
			v = tmpl_vel(rh->snare[sv][pos], &rat);
			if (role == R_BUILD) {
				// Classic build roll: quarters, eighths, sixteenths, then 32nd ratchets.
				const uint32_t stage = b * 4 / bars;
				const bool hit = stage == 0 ? (pos & 3) == 0 : stage == 1 ? (pos & 1) == 0 : true;
				v = hit ? (uint8_t)(54 + (s * 70) / len) : 0;
				rat = (stage == 3 && pos >= 8) ? 1 : 0;
				if (stage == 3 && pos >= 14)
					rat = 2;
			} else if (role == R_BREAK || role == R_OUTRO || (role == R_INTRO && first_half)) {
				v = 0;
			} else if (v == 46 && rng_chance(&r, mutate_pm * 2)) {
				v = 0;
			}
			if (v) {
				uint8_t fl = 0;
				if (role != R_BUILD && pr->dusty && v > 100 && rng_chance(&r, 120))
					fl = CC_STEP_FLAM;
				put(pat, CC_TRACK_SNARE, s, v, 0, fl, rat);
			}

			// Clap
			v = tmpl_vel(rh->clap[cv][pos], &rat);
			if (role == R_BREAK)
				v = (uint8_t)(is_backbeat(pr, pos) && (b & 1) ? 70 : 0);
			if (role == R_INTRO && first_half)
				v = 0;
			if (v)
				put(pat, CC_TRACK_CLAP, s, v, 0, 0, 0);

			// Closed hat
			v = tmpl_vel(rh->chat[hv][pos], &rat);
			if (role == R_BREAK || role == R_INTRO)
				v = (pos & 1) ? 0 : (uint8_t)(v ? v * 3 / 4 : 0);
			if (v && (pos & 1) && rng_chance(&r, mutate_pm))
				v = 0;
			else if (!v && (pos & 1) && drop_side && rng_chance(&r, mutate_pm / 2))
				v = 40;
			if (pr->hat_rolls && v && !rat && (pos & 1) && rng_chance(&r, 80 + mutate_pm))
				rat = (uint8_t)(1 + cc_rng_range(&r, 2));
			if (v)
				put(pat, CC_TRACK_CHAT, s, v, 0, 0, rat);

			// Open hat: drop and chorus sections open up
			v = tmpl_vel(rh->ohat[ov][pos], &rat);
			if (!(drop_side || (role == R_VERSE && var >= 4)))
				v = 0;
			if (v)
				put(pat, CC_TRACK_OHAT, s, v, 0, 0, 0);

			// ---- Bass, linked to the kick
			const char bc = rh->bass[bv][pos];
			bool bass_on;
			if (rh->bass_follows_kick) // every kick gets the bass; the template adds pickups ('o')
				bass_on = pat->steps[CC_TRACK_KICK][s].velocity > 0 || bc == 'o' || (bc == 'k' && pos == 0);
			else
				bass_on = bc != '.' && pat->steps[CC_TRACK_KICK][s].velocity < 120; // house: dodge the kick
			if (role == R_INTRO && first_half)
				bass_on = false;
			if (role == R_BREAK)
				bass_on = (s % chord_span) == 0;
			if (role == R_OUTRO)
				bass_on = pos == 0;
			if (bass_on) {
				const int8_t root = bass_root(cdeg);
				int8_t deg = root;
				uint8_t fl = 0;
				const uint32_t pm = rng_pm(&r);
				const uint32_t octave = cc_scale_size(g.hscale);
				if (song->genre == CC_GENRE_FRENCH_HOUSE && bv == 2 && (pos & 2))
					deg = (int8_t)(root + (int8_t)octave); // disco octave bounce
				else if (pm < 120 && pos != 0)
					deg = (int8_t)(root + 4); // the fifth
				else if (pm < 200 && pos != 0)
					deg = (int8_t)(root + (int8_t)octave);
				if (song->genre == CC_GENRE_TRAP && pos != 0 && rng_chance(&r, 350))
					fl |= CC_STEP_SLIDE; // pitched 808 glide
				else if (song->genre == CC_GENRE_MINIMAL_HOUSE && rng_chance(&r, 120))
					fl |= CC_STEP_SLIDE;
				if (bc == 'x' || pos == 0)
					fl |= rng_chance(&r, 400) ? CC_STEP_ACCENT : 0;
				// Approach note into the next chord on the last 16th before a change (lo-fi walk).
				if (song->genre == CC_GENRE_LOFI_HIPHOP && (s + 1) % chord_span == 0 && ci + 1 < 4)
					deg = (int8_t)(bass_root(g.prog[prog_side][ci + 1]) - 1);
				put(pat, CC_TRACK_BASS, s, (uint8_t)(96 + cc_rng_range(&r, 24)), deg, fl, 0);
			} else if (s > 0 && (pr->half_time || song->genre == CC_GENRE_LOFI_HIPHOP)) {
				// Long 808s and upright-ish lo-fi bass: tie through the gap, up to 3 steps.
				const cc_step_t *pv = &pat->steps[CC_TRACK_BASS][s - 1];
				uint32_t back = 0;
				for (uint32_t k = s; k > 0 && back < 4; k--, back++) {
					if (!(pat->steps[CC_TRACK_BASS][k - 1].flags & CC_STEP_TIE))
						break;
				}
				if (pv->velocity && back < 3 && (s % chord_span) != 0)
					put(pat, CC_TRACK_BASS, s, pv->velocity, pv->pitch, CC_STEP_TIE, 0);
			}

			// ---- Chords
			const char cc = rh->chord[chv][pos];
			const bool chord_start = (s % chord_span) == 0;
			if (role == R_BREAK || role == R_OUTRO) {
				// Pads: one hit per chord, held.
				if (chord_start)
					put(pat, CC_TRACK_CHORD, s, 88, (int8_t)cdeg, 0, (uint8_t)cq);
				else if (pat->steps[CC_TRACK_CHORD][s - 1].velocity)
					put(pat, CC_TRACK_CHORD, s, 88, (int8_t)cdeg, CC_STEP_TIE, (uint8_t)cq);
			} else if (cc == 'x' || cc == 'o' || (chord_start && cc != '-')) {
				uint8_t cv2 = cc == 'x' ? 108 : 92;
				if (role == R_INTRO)
					cv2 = (uint8_t)(cv2 - 20);
				put(pat, CC_TRACK_CHORD, s, cv2, (int8_t)cdeg, cc == 'x' && drop_side ? CC_STEP_ACCENT : 0,
					(uint8_t)cq);
			} else if (cc == '-' && s > 0 && pat->steps[CC_TRACK_CHORD][s - 1].velocity && !chord_start) {
				const cc_step_t *pv = &pat->steps[CC_TRACK_CHORD][s - 1];
				put(pat, CC_TRACK_CHORD, s, pv->velocity, pv->pitch, CC_STEP_TIE, pv->chord);
			} else if (cc == '-' && chord_start) {
				put(pat, CC_TRACK_CHORD, s, 96, (int8_t)cdeg, 0, (uint8_t)cq);
			}

			// ---- Lead motif
			bool lead_on = (g.motif_rhythm >> pos) & 1;
			if (role == R_INTRO || role == R_OUTRO || (role == R_BUILD && first_half))
				lead_on = false;
			if (role == R_VERSE && ((b & 1) || (pos & 1)))
				lead_on = false; // the verse leaves space: call on odd bars only
			if (role == R_BUILD && (pos & 3))
				lead_on = false;
			if (lead_on && pos != 0 && last_bar && b > 0 && rng_chance(&r, 250 + mutate_pm))
				lead_on = false; // answer phrase: thinner
			if (lead_on && rng_chance(&r, mutate_pm / 2))
				lead_on = false;
			if (lead_on) {
				if ((pos & 3) == 0)
					lead_deg = lead_chord_tone(&g, cdeg, cq, lead_deg, &r);
				else
					lead_deg += g.motif_steps[(pos + b * 3) & 15];
				if (last_bar && pos >= 12) // cadence: settle toward a chord tone
					lead_deg = lead_chord_tone(&g, cdeg, cq, lead_deg, &r);
				if (lead_deg < g.lead_lo)
					lead_deg += (int32_t)cc_scale_size(g.lscale);
				if (lead_deg + lead_shift > g.lead_hi)
					lead_deg -= (int32_t)cc_scale_size(g.lscale);
				uint8_t fl = 0;
				if (song->genre != CC_GENRE_LOFI_HIPHOP && ((g.motif_slides >> (pos & 7)) & 1) && (pos & 3)
					&& rng_chance(&r, 300))
					fl |= CC_STEP_SLIDE;
				if ((pos & 3) == 0 && rng_chance(&r, 350))
					fl |= CC_STEP_ACCENT;
				put(pat, CC_TRACK_LEAD, s, (uint8_t)(90 + cc_rng_range(&r, 28)), (int8_t)(lead_deg + lead_shift), fl,
					0);
			} else if (song->genre == CC_GENRE_LOFI_HIPHOP && s > 0) {
				const cc_step_t *pv = &pat->steps[CC_TRACK_LEAD][s - 1];
				if (pv->velocity && !(pv->flags & CC_STEP_TIE) && rng_chance(&r, 450))
					put(pat, CC_TRACK_LEAD, s, pv->velocity, pv->pitch, CC_STEP_TIE, 0); // held lo-fi keys
			}
		}
	}
	// A slide needs a note to glide from: clear slides that follow a rest.
	for (uint32_t t = CC_TRACK_BASS; t < CC_TRACKS; t++)
		for (uint32_t s = 0; s < len; s++) {
			cc_step_t *st = &pat->steps[t][s];
			const cc_step_t *pv = &pat->steps[t][(s + len - 1) % len];
			if ((st->flags & CC_STEP_SLIDE) && !pv->velocity)
				st->flags &= (uint8_t)~CC_STEP_SLIDE;
		}
}

void cc_theory_generate_song(cc_song_t *song)
{
	for (uint32_t s = 0; s < CC_PATTERN_SLOTS; s++)
		cc_theory_generate_pattern(song, s);
}

void cc_theory_reroll(cc_song_t *song, uint64_t entropy)
{
	// A locked seed is the user's "keep this song" switch: Reroll leaves everything as it is.
	if (song->seed_locked)
		return;
	static uint64_t s_counter;
	s_counter += 0x9E3779B97F4A7C15ull;
	uint64_t next = cc_hash64(song->seed ^ s_counter, entropy);
	if (next == song->seed)
		next = cc_hash64(next, s_counter + 1);
	song->seed = next;
	cc_theory_generate_song(song);
}

bool cc_theory_init(void)
{
	return true;
}
