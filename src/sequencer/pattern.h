// ColdChromeBox360 - pattern data (seq_theory).
//
// Phase 1 provides the data model the Sequencer blade edits: 8 tracks x up to 64 steps (4 pages
// of 16), each step a velocity (0 = off) and a pitch offset. Phase 2 adds the 960 PPQN clock that
// plays it; Phase 6 adds the Song Chain Arranger over banks of these.
#ifndef CC_PATTERN_H
#define CC_PATTERN_H

#include <stdbool.h>
#include <stdint.h>

enum {
	CC_TRACKS = 8,
	CC_STEPS_MAX = 64,
	CC_STEPS_PER_PAGE = 16,
};

enum {
	CC_STEP_ACCENT = 1u << 0, // 303-style accent / drum accent
	CC_STEP_SLIDE = 1u << 1,  // glide into this note (bass, lead)
	CC_STEP_TIE = 1u << 2,    // hold from the previous step, no retrigger
	CC_STEP_FLAM = 1u << 3,   // drum flam / ratchet
};

typedef struct {
	uint8_t velocity; // 0 = off, 1..127
	int8_t pitch;     // melodic tracks: scale degree from the song key's root (chord track: chord root
	                  // degree); drum tracks: tuning in semitones. See sequencer/theory.h.
	uint8_t flags;    // CC_STEP_*
	uint8_t chord;    // chord track: quality index (theory.h); drum tracks: ratchet count 0..3
} cc_step_t;

typedef struct {
	char name[8]; // "A1".."B16"
	uint8_t length; // 16, 32, 48 or 64
	cc_step_t steps[CC_TRACKS][CC_STEPS_MAX];
} cc_pattern_t;

typedef struct {
	const char *label;   // "01: KICK"
	const char *engine;  // "808", "909", "SUB", "M9", "303" ...
	uint8_t root_note;   // MIDI note used for previews
} cc_track_info_t;

extern const cc_track_info_t cc_track_info[CC_TRACKS];

void cc_pattern_clear(cc_pattern_t *p, const char *name);
// The French House demo groove shown in ui_concepts/01_SEQUENCER_BLADE.png.
void cc_pattern_load_demo(cc_pattern_t *p);
// Toggles a step on (at default velocity 100) or off. Returns the new state.
bool cc_pattern_toggle(cc_pattern_t *p, uint32_t track, uint32_t step);
// Helpers (seq_theory).
// Playable length of a pattern in steps: 16, 32, 48 or 64 (a corrupt or zero length reads as 16,
// anything else rounds up to the next whole bar), so the sequencer never indexes past the data.
uint32_t cc_pattern_length(const cc_pattern_t *p);
// Sets the length (rounded up to whole bars, 16..64). Steps beyond it keep their data.
void cc_pattern_set_length(cc_pattern_t *p, uint32_t steps);
// Clears every step of one track (Quick Menu "Reset Track").
void cc_pattern_clear_track(cc_pattern_t *p, uint32_t track);
// Copies one bar (16 steps) of every track onto another bar of the same pattern.
void cc_pattern_copy_bar(cc_pattern_t *p, uint32_t from_bar, uint32_t to_bar);
static inline bool cc_pattern_on(const cc_pattern_t *p, uint32_t track, uint32_t step)
{
	return track < CC_TRACKS && step < CC_STEPS_MAX && p->steps[track][step].velocity > 0;
}

#endif
