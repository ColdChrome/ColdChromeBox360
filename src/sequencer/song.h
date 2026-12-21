// ColdChromeBox360 - the song model shared by every role (contract owned by the Lead Architect).
//
// Core 0 (UI) owns the authoritative cc_song_t and edits it freely. Whenever it changes, the UI
// calls cc_song_publish(), which copies it into a lock-free triple buffer. The Core 1 audio thread
// calls cc_song_acquire() once at the start of every block and renders from that immutable
// snapshot, so the two cores never share mutable song memory. The offline bounce (Phase 6) renders
// straight from a const cc_song_t.
//
// All multi-byte fields are host order in memory; storage/project.c serialises them big-endian.
#ifndef CC_SONG_H
#define CC_SONG_H

#include <stdbool.h>
#include <stdint.h>

#include "pattern.h"

enum {
	CC_PATTERN_SLOTS = 32,   // A1..A16, B1..B16
	CC_CHAIN_MAX = 128,      // arranger blocks
	CC_TRACK_PARAMS = 16,    // per-track synth/drum parameters (meaning set by the track's engine)
	CC_CHORD_NOTES_MAX = 5,
};

typedef enum {
	CC_SWING_LINEAR = 0, // 50%
	CC_SWING_MPC_54,
	CC_SWING_MPC_58,
	CC_SWING_MPC_62,
	CC_SWING_MPC_66,
	CC_SWING_MPC_71,
	CC_SWING_MPC_CUSTOM,  // swing_amount 0.50..0.75
	CC_SWING_SP1200,      // 12-bit crunch feel: MPC-style delay + quantised to SP-1200's 96 PPQN grid
	CC_SWING_DILLA,       // drunk: per-track micro offsets + correlated drift from the seed
	CC_SWING_PUSHED,      // reverse swing, < 50%: odd 16ths early
	CC_SWING_COUNT,
} cc_swing_profile_t;

typedef enum {
	CC_KIT_808 = 0,
	CC_KIT_909,
	CC_KIT_HYBRID,
	CC_KIT_SYNTH,
	CC_KIT_USER_WAV,
	CC_KIT_COUNT,
} cc_kit_t;

typedef enum {
	CC_GENRE_FRENCH_HOUSE = 0,
	CC_GENRE_LOFI_HIPHOP,
	CC_GENRE_MINIMAL_HOUSE,
	CC_GENRE_TRAP,
	CC_GENRE_COUNT,
} cc_genre_t;

typedef enum {
	CC_SCALE_MAJOR = 0,
	CC_SCALE_MINOR,
	CC_SCALE_DORIAN,
	CC_SCALE_PHRYGIAN,
	CC_SCALE_LYDIAN,
	CC_SCALE_PENTATONIC_MAJOR,
	CC_SCALE_PENTATONIC_MINOR,
	CC_SCALE_COUNT,
} cc_scale_t;

typedef enum {
	CC_VIBE_NONE = 0,
	CC_VIBE_LOFI_TAPE,
	CC_VIBE_COLD_STERILE,
	CC_VIBE_WARM_FRENCH,
	CC_VIBE_COUNT,
} cc_vibe_t;

// Track engines: tracks 0-4 are drum voices, 5 bass, 6 chords, 7 lead.
typedef enum {
	CC_TRACK_KICK = 0,
	CC_TRACK_SNARE,
	CC_TRACK_CLAP,
	CC_TRACK_CHAT,
	CC_TRACK_OHAT,
	CC_TRACK_BASS,
	CC_TRACK_CHORD,
	CC_TRACK_LEAD,
} cc_track_role_t;

typedef struct {
	uint8_t kit;          // cc_kit_t
	uint8_t mute;
	uint8_t solo;
	uint8_t sample_slot;  // CC_KIT_USER_WAV: index into the sampler's slots (Phase 4)
	float volume;         // 0..1.5
	float pan;            // -1..1
	float params[CC_TRACK_PARAMS]; // engine parameters, 0..1 normalised (see audio/*.h for meaning)
	uint8_t insert_vibe;  // per-channel insert, cc_vibe_t
	uint8_t reserved[3];
} cc_track_t;

typedef struct {
	uint8_t pattern;      // slot index 0..31
	uint8_t bars;         // length of this block in bars (1..16)
	uint8_t mute_mask;    // bit per track: 1 = muted in this block
	uint8_t reserved;
	float energy_start, energy_end;   // automation ramp 0..1 over the block
	float filter_start, filter_end;   // master LP sweep, 0..1 (1 = open)
} cc_chain_block_t;

typedef struct {
	uint32_t version;     // bumped on every publish (lets consumers detect change)
	char name[32];
	float bpm;            // 40..300
	uint8_t swing_profile;   // cc_swing_profile_t
	uint8_t genre;           // cc_genre_t
	uint8_t root_key;        // 0 = C .. 11 = B
	uint8_t scale;           // cc_scale_t
	float swing_amount;      // 0.40..0.75 for CUSTOM / PUSHED; presets ignore it
	uint64_t seed;           // 64-bit theory seed
	float energy;            // 0..1
	uint8_t seed_locked;
	uint8_t master_vibe;     // cc_vibe_t
	uint8_t current_pattern; // slot being edited / looped in pattern mode
	uint8_t reserved;
	float master_volume;     // 0..1.5
	float master_filter;     // 0..1 live macro (left stick)
	float master_resonance;  // 0..1 live macro
	float delay_mix;         // 0..1 live macro (right stick)
	float sidechain_pump;    // 0..1 live macro
	cc_track_t tracks[CC_TRACKS];
	cc_pattern_t patterns[CC_PATTERN_SLOTS];
	cc_chain_block_t chain[CC_CHAIN_MAX];
	uint16_t chain_length;
	uint16_t reserved2;
} cc_song_t;

// Defaults: 126 BPM French House, MPC 58%, the demo pattern in A1, an 8-block demo chain.
void cc_song_init_default(cc_song_t *song);
// Name of a pattern slot: "A1".."B16".
void cc_song_slot_name(uint32_t slot, char out[4]);
const char *cc_swing_name(cc_swing_profile_t profile);   // "MPC 3000 (58%)"
const char *cc_genre_name(cc_genre_t genre);             // "FRENCH HOUSE"
const char *cc_kit_name(cc_kit_t kit);                   // "808"
const char *cc_scale_name(cc_scale_t scale);
// Total bars of the chain.
uint32_t cc_song_chain_bars(const cc_song_t *song);

// --- Editing API (Core 0) -----------------------------------------------------------------------
// Plain, validated edits of the UI's song. None of them publishes or records history: the UI wraps
// each user action as   cc_history_begin(song, &info); <edit>; cc_history_commit(song);
// cc_song_publish(song);   and the Core 1 engine picks the change up on its next block. What the
// engine does with each field (all verified by tests/host/test_seq_theory.c, test_song_edit_api):
//   bpm            step timing from the next tick (the clock re-reads it every block)
//   swing          16th offsets (clock.c cc_swing_offset_ticks) and the engine's groove
//   genre          cc_theory_set_genre: BPM range, swing, scale, kits, vibe; optional regenerate
//   energy         the energy gate (more/fewer hits, velocities) in pattern mode; in song mode the
//                  chain block's energy ramp wins
//   seed lock      cc_theory_reroll leaves a locked song untouched
//   current pattern pattern mode: the queued change lands on the next bar line
//   pattern length 16/32/48/64 steps; the playhead loops over it
//   vibes          the master rack and the per-track insert racks switch at the next block
//   master params  volume / filter / resonance / delay mix / sidechain pump, smoothed by the engine
//   block mutes    a muted track in a chain block emits no events while that block plays

// 40..300 BPM, rounded to 0.1. Returns the value set. NaN leaves it unchanged.
float cc_song_set_bpm(cc_song_t *song, float bpm);
float cc_song_nudge_bpm(cc_song_t *song, float delta);
// amount < 0: the profile's own amount (CUSTOM keeps its current one, clamped 0.50..0.75; PUSHED
// 0.40..0.50). Out-of-range profiles are ignored.
void cc_song_set_swing(cc_song_t *song, cc_swing_profile_t profile, float amount);
// Next/previous profile (dir +1 / -1, wraps). Returns the new one.
cc_swing_profile_t cc_song_cycle_swing(cc_song_t *song, int32_t dir);
// 0..1. Returns the value set.
float cc_song_set_energy(cc_song_t *song, float energy);
void cc_song_set_seed_lock(cc_song_t *song, bool locked);
// Pattern being edited / looped in pattern mode (0..31 = A1..B16). False if out of range.
bool cc_song_select_pattern(cc_song_t *song, uint32_t slot);
// Length of a slot in steps, rounded up to whole bars, 16..64. Returns the length set (0 = bad slot).
uint32_t cc_song_set_pattern_length(cc_song_t *song, uint32_t slot, uint32_t steps);
// Adds (+1) or removes (-1) a 16-step page, 16..64 (no wrap). Returns the new length.
uint32_t cc_song_step_pattern_pages(cc_song_t *song, uint32_t slot, int32_t dir);

// Vibe FX. Out-of-range values are ignored; cycle wraps over NONE..WARM.
void cc_song_set_master_vibe(cc_song_t *song, cc_vibe_t vibe);
cc_vibe_t cc_song_cycle_master_vibe(cc_song_t *song, int32_t dir);
bool cc_song_set_insert_vibe(cc_song_t *song, uint32_t track, cc_vibe_t vibe);
cc_vibe_t cc_song_cycle_insert_vibe(cc_song_t *song, uint32_t track, int32_t dir);
const char *cc_vibe_display_name(cc_vibe_t vibe); // "OFF", "LO-FI TAPE", "COLD STERILE", "WARM FRENCH"

// Master macros (the Vibe FX master plate / live sticks).
typedef enum {
	CC_MASTER_VOLUME = 0,   // 0..1.5
	CC_MASTER_FILTER,       // 0..1 (1 = open)
	CC_MASTER_RESONANCE,    // 0..1
	CC_MASTER_DELAY_MIX,    // 0..1
	CC_MASTER_SIDECHAIN,    // 0..1 pump depth
	CC_MASTER_PARAM_COUNT,
} cc_master_param_t;
float cc_song_master_param(const cc_song_t *song, cc_master_param_t p);
// Clamped to the range above; returns the value set (0 for a bad p).
float cc_song_set_master_param(cc_song_t *song, cc_master_param_t p, float value);
const char *cc_master_param_name(cc_master_param_t p); // "MASTER VOL", "FILTER", ...

// Per-track mixer (any track). Volume 0..1.5, pan -1..1. False for a bad track.
bool cc_song_set_track_volume(cc_song_t *song, uint32_t track, float volume);
bool cc_song_set_track_pan(cc_song_t *song, uint32_t track, float pan);

// Arranger blocks (index < chain_length). False for a bad block/track.
bool cc_song_block_set_mute(cc_song_t *song, uint32_t block, uint32_t track, bool muted);
bool cc_song_block_toggle_mute(cc_song_t *song, uint32_t block, uint32_t track);
bool cc_song_block_muted(const cc_song_t *song, uint32_t block, uint32_t track);
bool cc_song_block_set_energy(cc_song_t *song, uint32_t block, float start, float end); // 0..1 ramp
bool cc_song_block_set_filter(cc_song_t *song, uint32_t block, float start, float end); // 0..1 sweep
bool cc_song_block_set_bars(cc_song_t *song, uint32_t block, uint32_t bars);            // 1..16
bool cc_song_block_set_pattern(cc_song_t *song, uint32_t block, uint32_t slot);
// Inserts a block at index (<= chain_length): pattern slot, bars 1..16, energy = song energy, filter
// open, no mutes. False when the chain is full.
bool cc_song_block_insert(cc_song_t *song, uint32_t index, uint32_t slot, uint32_t bars);
// Removes a block; later blocks move up. False for a bad index.
bool cc_song_block_delete(cc_song_t *song, uint32_t index);

// --- Snapshot handover (lock-free triple buffer, one writer: Core 0, one reader: Core 1) --------
void cc_song_exchange_init(const cc_song_t *initial);
// Copies *song into the free slot and publishes it. Core 0 only.
void cc_song_publish(const cc_song_t *song);
// Returns the newest published snapshot; valid until the next acquire. Core 1 only. Never NULL
// after cc_song_exchange_init.
const cc_song_t *cc_song_acquire(void);

#endif
