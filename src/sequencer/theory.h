// ColdChromeBox360 - 64-bit seed music theory engine (seq_theory). Phase 3 (scales used from Phase 2).
//
// Everything is a pure function of (seed, genre, key, scale, energy) so a seed reproduces a song
// bit-for-bit on any console. PRNG: splitmix64 to seed, xoshiro256** to draw.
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

bool cc_theory_init(void); // returns true

#endif
