// ColdChromeBox360 - 960 PPQN clock, groove engine and sequencer (seq_theory). Phase 2.
//
// Runs INSIDE the Core 1 audio render (sample-accurate): the engine calls cc_sequencer_process()
// once per block with the current song snapshot and receives the note events that fall inside
// the block, each with its exact sample offset. Real-time rules apply: no allocation, no locks,
// no I/O, bounded loops.
//
// Timing: 960 ticks per quarter note, a 16th step = 240 ticks. Swing moves every odd 16th
// (the "and" of each 8th) later by (amount - 0.5) * 2 * 240 ticks, Roger Linn style:
//   MPC 54/58/62/66/71%  amount = 0.54 ... 0.71
//   SP-1200              58%-style delay, then event times quantised to a 96 PPQN grid (10 ticks)
//   J Dilla drunk        per-track micro offsets (kick late, snare/hats early, a few ms) plus a
//                        slow correlated random drift, all derived from song->seed (reproducible)
//   Pushed (<50%)        amount 0.40..0.50: odd 16ths early
#ifndef CC_CLOCK_H
#define CC_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

#include "song.h"

enum {
	CC_PPQN = 960,
	CC_TICKS_PER_STEP = CC_PPQN / 4,
	CC_STEPS_PER_BAR = 16,
	CC_SEQ_MAX_EVENTS = 64, // per block
};

typedef enum {
	CC_PLAY_STOPPED = 0,
	CC_PLAY_PATTERN, // loop song->current_pattern
	CC_PLAY_SONG,    // play the arranger chain from a block
} cc_play_mode_t;

// Live performance overrides from the triggers (LT/RT): applied on top of the song.
typedef struct {
	uint8_t mute_mask;  // bit per track: muted live
	uint8_t stutter;    // 0 off, else repeat length in 1/32 notes (1..4) for all drum tracks
	uint8_t fill;       // 1 = force a drum fill on the current bar
	uint8_t reserved;
} cc_live_t;

typedef struct {
	uint32_t sample_offset;  // within the block
	uint8_t track;
	uint8_t note;            // MIDI note (already transposed by key/scale/chord)
	uint8_t velocity;        // 1..127, after energy/accent shaping
	uint8_t flags;           // CC_STEP_* (accent, slide, tie)
	uint32_t gate_samples;   // note length
	uint8_t chord_count;     // chord track: number of notes in chord_notes (note == chord_notes[0])
	uint8_t chord_notes[CC_CHORD_NOTES_MAX];
	uint8_t reserved[2];
} cc_seq_event_t;

typedef struct {
	bool playing;
	uint8_t mode;          // cc_play_mode_t
	uint8_t pattern;       // slot playing
	uint8_t step;          // 0..63 within the pattern
	uint16_t chain_block;  // song mode
	uint32_t bar;          // bars since play (song mode: absolute bar in the chain)
	uint64_t tick;         // absolute tick since play
	float energy;          // effective energy now (song energy, or chain automation)
	float filter;          // effective master filter now (chain automation x live macro)
	uint8_t block_mute_mask; // chain block mutes in effect
} cc_transport_t;

typedef struct {
	uint32_t sample_rate;
	cc_transport_t pos;
	double samples_per_tick;  // from bpm
	double tick_phase;        // fractional ticks carried between blocks
	uint32_t bar_in_block;    // bars elapsed in the current chain block
	uint64_t drift_state;     // Dilla drift PRNG
	float drift;              // current drift in ticks
	cc_live_t live;
	// Pending note-offs are the instruments' job (gate_samples); nothing else is stored here.
} cc_sequencer_t;

void cc_sequencer_init(cc_sequencer_t *seq, uint32_t sample_rate);
void cc_sequencer_play(cc_sequencer_t *seq, cc_play_mode_t mode, uint32_t start);  // start: pattern slot or chain block
void cc_sequencer_stop(cc_sequencer_t *seq);
void cc_sequencer_set_live(cc_sequencer_t *seq, const cc_live_t *live);
// Advances by frames samples and writes the events that start inside them (sorted by offset).
uint32_t cc_sequencer_process(cc_sequencer_t *seq, const cc_song_t *song, uint32_t frames, cc_seq_event_t *out,
	uint32_t max_events);

// Pure helpers (unit tested): swing offset in ticks for a 16th step of a track at a bar.
int32_t cc_swing_offset_ticks(const cc_song_t *song, uint32_t track, uint32_t step, uint32_t bar);
double cc_samples_per_tick(float bpm, uint32_t sample_rate);

bool cc_clock_init(void); // kept for the Phase 1 stub contract; returns true

#endif
