// ColdChromeBox360 - 64-bit seed music theory engine (seq_theory). Phase 3 (scales used from Phase 2).
//
// Everything is a pure function of (seed, genre, key, scale, energy) so a seed reproduces a song
// bit-for-bit on any console. PRNG: splitmix64 to seed, xoshiro256** to draw. Every musical
// decision in the generator and the energy gate is taken in integer arithmetic so the host build
// and the PowerPC build (which may fuse multiply-adds) agree on every note.
//
// Pitch convention: cc_step_t.pitch on the melodic tracks (bass, chord, lead) is a SCALE DEGREE
// relative to the song key (0 = root, 1 = second scale note, -1 = the note below the root ...).
// Bass and chord degrees use the song's harmony scale (pentatonic scales harmonise with their
// parent major/minor scale, so chords keep their thirds); the lead uses the song scale itself
// (a pentatonic lead over diatonic chords). Drum-track pitch is a chromatic tuning offset.
#ifndef CC_THEORY_H
#define CC_THEORY_H

#include <stdbool.h>
#include <stdint.h>

#include "song.h"

typedef enum {
	CC_CHORD_MAJ = 0, CC_CHORD_MIN, CC_CHORD_MAJ7, CC_CHORD_MIN7, CC_CHORD_DOM7, CC_CHORD_MIN9, CC_CHORD_SUS4,
	CC_CHORD_COUNT,
} cc_chord_quality_t;

typedef struct {
	uint64_t s[4];
} cc_rng_t;

void cc_rng_seed(cc_rng_t *rng, uint64_t seed);
uint64_t cc_rng_next(cc_rng_t *rng);
float cc_rng_unit(cc_rng_t *rng);              // [0, 1)
uint32_t cc_rng_range(cc_rng_t *rng, uint32_t n); // [0, n)
// Stateless hash for per-step decisions: same inputs, same answer.
uint64_t cc_hash64(uint64_t a, uint64_t b);

// Scale degree (any integer, wraps octaves) -> semitone offset from the root.
int32_t cc_scale_degree_to_semitone(cc_scale_t scale, int32_t degree);
// MIDI note for a step: key root (octave from the track), scale, step pitch.
uint8_t cc_theory_note(const cc_song_t *song, uint32_t track, int32_t pitch);
// Chord notes (root position, then voice-led toward prev if given): returns count.
uint32_t cc_theory_chord(uint8_t root_note, cc_chord_quality_t quality, const uint8_t *prev, uint32_t prev_count,
	uint8_t *out, uint32_t max);
const char *cc_chord_name(cc_chord_quality_t q); // "m9"

// Energy shaping used by the sequencer in real time: does this step sound at this energy, and at
// what velocity? Deterministic per (seed, track, step, bar). Energy 0 thins the groove to its
// skeleton; 1 adds ghost notes, open hats, ratchets and fills.
//   *velocity in:  the programmed velocity (0 = step off; drum tracks may then get a ghost note)
//   *velocity out: the shaped velocity 1..127 when the function returns true
//   *ratchet out:  extra evenly spaced hits inside the step (0..3) the energy adds
bool cc_theory_step_gate(const cc_song_t *song, uint32_t track, uint32_t step, uint32_t bar, float energy,
	uint8_t *velocity, uint8_t *ratchet);

// Generates every pattern slot (or one) from the seed and genre profile: drums, linked kick-synced
// bassline, voice-led chord progression, lead motif. Respects song->seed_locked for reroll.
void cc_theory_generate_song(cc_song_t *song);
void cc_theory_generate_pattern(cc_song_t *song, uint32_t slot);
// New random seed (from a time-mixed counter) unless locked; then regenerates.
void cc_theory_reroll(cc_song_t *song, uint64_t entropy);
// Applies a genre profile's BPM range, swing, kits, vibe and scale.
void cc_theory_apply_genre(cc_song_t *song, cc_genre_t genre);
// The UI's genre selector: applies the profile and, when regenerate is true and the seed isn't
// locked, regenerates every pattern from the seed in the new style (a locked seed keeps the notes
// and changes only the sound: tempo, swing, kits, vibe, scale). Returns true if patterns changed.
bool cc_theory_set_genre(cc_song_t *song, cc_genre_t genre, bool regenerate);
cc_genre_t cc_theory_cycle_genre(cc_song_t *song, int32_t dir, bool regenerate);

bool cc_theory_init(void); // returns true

// --- Additions (seq_theory) --------------------------------------------------------------------

enum {
	CC_SCALE_NOTES_MAX = 7,
	CC_GENRE_SCALES_MAX = 3,
};

// Genre Profiles (Mega Prompt section 4).
typedef struct {
	const char *name;
	uint16_t bpm_min, bpm_max;          // inclusive, whole BPM
	uint8_t swing_profile;              // cc_swing_profile_t
	uint8_t alt_swing_profile;          // a second feel the seed may pick (== swing_profile if none)
	float swing_amount;                 // for CUSTOM / PUSHED
	uint8_t kits[CC_TRACKS];            // cc_kit_t per track
	uint8_t vibe;                       // master cc_vibe_t
	uint8_t scales[CC_GENRE_SCALES_MAX];// preferred scales, first is the default
	uint8_t scale_count;
	float sidechain_pump;               // master pump macro 0..1
	float energy;                       // default energy
	uint8_t half_time;                  // backbeat on beat 3 (trap)
	uint8_t hat_rolls;                  // energy adds 1/32 and triplet hat rolls
	uint8_t jazz_extensions;            // chords favour 7ths/9ths
	uint8_t dusty;                      // wider velocity humanisation
} cc_genre_profile_t;

const cc_genre_profile_t *cc_theory_genre_profile(cc_genre_t genre); // never NULL (clamps)

// Number of notes in a scale (5 or 7) and its interval table.
uint32_t cc_scale_size(cc_scale_t scale);
// The scale chords and the bassline are built on: pentatonic major -> major, pentatonic minor ->
// minor, everything else unchanged.
cc_scale_t cc_theory_harmony_scale(cc_scale_t scale);
// Nearest scale degree (in [-inf, inf]) to a semitone offset from the root; ties go down.
int32_t cc_scale_semitone_to_degree(cc_scale_t scale, int32_t semitone);
// Chord quality built from stacked thirds on a degree of the (harmony) scale. seventh adds the 7th.
cc_chord_quality_t cc_theory_diatonic_quality(cc_scale_t scale, int32_t degree, bool seventh);
// Semitone intervals of a chord quality (root first); returns the count (3..5).
uint32_t cc_chord_intervals(cc_chord_quality_t q, uint8_t out[CC_CHORD_NOTES_MAX]);
// Sum of absolute semitone movement between two voicings (nearest-note matching both ways when
// the counts differ). Exposed for the tests and the UI's chord display.
uint32_t cc_theory_voice_distance(const uint8_t *a, uint32_t a_count, const uint8_t *b, uint32_t b_count);

// Drum fill: does a drum track hit on this step of a fill, and how? Used by the energy gate
// (automatic fills at high energy at the end of 4/8-bar phrases) and by the sequencer for the
// live fill trigger (live = true: the whole bar is a fill, building up to the next downbeat).
bool cc_theory_fill_hit(const cc_song_t *song, uint32_t track, uint32_t step, uint32_t bar, bool live,
	uint8_t *velocity, uint8_t *ratchet);

#endif
