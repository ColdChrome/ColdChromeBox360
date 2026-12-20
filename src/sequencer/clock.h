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
//
// Sample accuracy: the position is kept as an exact rational number of ticks, integer tick plus
// a numerator over (sample_rate * 60000), advanced per sample by (BPM x 1000, rounded) x 960. No
// floating point accumulates, so an hour (or a day) of playback lands on the exact sample. BPM is
// read from the song every block and takes effect from the first sample of that block; events
// already scheduled keep their musical (tick) position and move with the tempo.
//
// Event semantics (for dsp_audio):
//   * Every event is a note-on at sample_offset. gate_samples is the note length the instrument
//     should hold (drums are one-shots and may ignore it). Events are sorted by sample_offset.
//   * Ratchets and flams arrive as separate events on the same track. A tied note (CC_STEP_TIE in
//     flags) is one event whose gate already covers the tied steps; tie steps themselves emit
//     nothing. CC_STEP_SLIDE on an event means "glide from the previous note"; the previous note's
//     gate overlaps this one so a mono synth sees legato.
//   * Chord track: note == chord_notes[0] (lowest voice), chord_count voices, voice-led from the
//     previous chord.
//   * Muting: song track mute/solo, the chain block's mute_mask and the live mute_mask suppress
//     events here, so instruments never see them.
//
// Song mode walks song->chain[0..chain_length): each block loops its pattern for `bars` bars, then
// the next block starts at that pattern's step 0. After the last block the chain LOOPS to block 0
// (bar counter back to 0), like a groovebox arranger in loop mode; the UI stops if it wants a one-shot.
// Pattern mode loops the slot given to cc_sequencer_play(); when song->current_pattern changes the
// new slot takes over at the next bar line, from its first step.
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
	CC_SEQ_PENDING_MAX = 192, // scheduled-ahead events (one step of lookahead plus long swing delays)
	CC_SEQ_LOC_RING = 16,     // recent step locations (transport readout, stutter capture)
	CC_SEQ_DRUM_TRACKS = 5,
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

// Internal: an event scheduled ahead of the playhead (absolute tick time).
typedef struct {
	int64_t tick;
	uint32_t gate_ticks;
	uint8_t track, note, velocity, flags;
	uint8_t chord_count;
	uint8_t chord_notes[CC_CHORD_NOTES_MAX];
	uint8_t stutter; // generated by the stutter engine (survives the stutter's drum suppression)
	uint8_t reserved;
} cc_seq_pending_t;

// Internal: where an absolute 16th step sits in the song.
typedef struct {
	uint64_t step;           // absolute 16th since play; UINT64_MAX = empty
	uint8_t pattern, step_in_pattern, mute_mask, mode;
	uint16_t chain_block;
	uint16_t bar_in_block;
	uint32_t bar;
	uint64_t block_start_step; // song mode: absolute step where the chain block began
	uint32_t block_steps;
	float e0, e1, f0, f1;      // song mode automation endpoints of the block
	uint8_t drum_vel[CC_SEQ_DRUM_TRACKS], drum_note[CC_SEQ_DRUM_TRACKS];
	uint8_t reserved[2];
} cc_seq_loc_t;

typedef struct {
	uint32_t sample_rate;
	cc_transport_t pos;
	double samples_per_tick;  // from bpm (informational; timing itself is exact integer math)
	double tick_phase;        // fractional tick of the playhead, 0..1 (informational)
	uint32_t bar_in_block;    // bars elapsed in the current chain block
	uint64_t drift_state;     // Dilla drift: the knot index of the current bar
	float drift;              // current Dilla drift in ticks (UI readout)
	cc_live_t live;
	// Pending note-offs are the instruments' job (gate_samples); nothing else is stored here.

	// --- Exact transport (seq_theory) ---
	uint64_t frac;            // fractional tick numerator, 0 <= frac < den
	uint64_t den;             // sample_rate * 60000
	uint64_t inc;             // per-sample numerator: round(bpm * 1000) * 960
	uint64_t next_step;       // next absolute 16th to schedule
	// Scheduler cursor (where next_step sits in the song).
	uint8_t sched_pattern;
	uint8_t sched_step;       // pattern mode: step within the pattern
	uint8_t last_current;     // song->current_pattern last seen (0xFF before the first block)
	uint8_t need_base;        // song mode: chain_bar_base still to compute from the start block
	uint16_t sched_block;
	uint16_t reserved0;
	uint32_t sched_step_in_block;
	uint32_t chain_bar_base;  // bars of the chain before sched_block
	uint64_t block_start_step;
	// Voice leading memory for the chord track.
	uint8_t prev_chord[CC_CHORD_NOTES_MAX];
	uint8_t prev_chord_count;
	// Stutter (beat repeat) state.
	uint8_t stutter_code;     // live.stutter in effect (0 = off)
	uint8_t stutter_mask;     // drum tracks captured
	uint8_t stutter_vel[CC_SEQ_DRUM_TRACKS], stutter_note[CC_SEQ_DRUM_TRACKS];
	uint32_t stutter_len;     // ticks between repeats
	int64_t stutter_start, stutter_next;
	cc_seq_loc_t loc[CC_SEQ_LOC_RING];
	uint32_t pending_count;
	cc_seq_pending_t pending[CC_SEQ_PENDING_MAX]; // sorted by (tick, track)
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

// --- Additions (seq_theory) ---
// Note length in ticks the sequencer gives a drum voice (and the ratchet spacing cap).
uint32_t cc_seq_drum_gate_ticks(uint32_t track);
// Exact sample index (since play) at which an absolute tick is first reached at a constant BPM;
// the same rounding cc_sequencer_process uses. For tests, the bounce and the UI.
uint64_t cc_seq_tick_to_sample(uint64_t tick, float bpm, uint32_t sample_rate);

#endif
