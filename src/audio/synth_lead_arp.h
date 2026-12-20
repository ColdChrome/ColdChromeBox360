// ColdChromeBox360 - lead synth + clock-synced arpeggiator (dsp_audio). Plays the LEAD track.
//
// Lead voice: one or two band-limited oscillators (+ super-saw), 12 dB/oct SVF lowpass with its
// own envelope, ADSR amp, LFO vibrato, portamento (always on legato notes when GLIDE > 0; on
// CC_STEP_SLIDE notes in any case).
//
// Arpeggiator: when ARP MODE is not OFF, a note-on does not play directly; it becomes the held
// set (the event's chord_notes when it carries a chord, else the note) spread over 1..3 octaves,
// and the arp steps through it at 1/8, 1/16 or 1/32 notes for as long as the source note's gate
// lasts. Steps are locked to the 960 PPQN transport: the engine calls cc_lead_set_clock() every
// block with the tick at the block's first sample, and steps land on ticks k * rate, moved by the
// song's swing exactly as the sequencer swings its 16ths (an 8th note is split at
// 240 + swing_ticks instead of 240), so arp and drums groove together.
//
// Parameters (cc_track_t.params of track 08 LEAD), 0 .. 0.5 .. 1:
//   0  WAVE         SINE, TRI, SAW, SQUARE, SUPER-SAW (fifths; 0.5 = SAW)
//   1  DETUNE       second oscillator detune 0..15..30 cents (below 0.02: single oscillator)
//   2  CUTOFF       100 Hz..1.3 kHz..16 kHz (exp)
//   3  RESONANCE    Q 0.5..2..8
//   4  ENV AMOUNT   filter envelope 0..2.5..5 octaves
//   5  ATTACK       1 ms..45 ms..2 s
//   6  DECAY        10 ms..0.2 s..4 s
//   7  SUSTAIN      0..0.5..1
//   8  RELEASE      5 ms..0.12 s..3 s
//   9  VIBRATO      depth 0..12.5..50 cents (square law)
//   10 VIB RATE     0.5..2.2..10 Hz
//   11 ARP MODE     UP, DOWN, OFF, UP/DOWN, RANDOM (fifths; 0.5 = OFF)
//   12 ARP RATE     1/8, 1/16, 1/32 (thirds; 0.5 = 1/16)
//   13 ARP OCTAVES  1, 2, 3 (thirds; 0.5 = 2)
//   14 ARP GATE     10..55..100 % of the step
//   15 GLIDE        portamento 0 (off below 0.02) ..60 ms..0.6 s
#ifndef CC_SYNTH_LEAD_ARP_H
#define CC_SYNTH_LEAD_ARP_H

#include <stdbool.h>
#include <stdint.h>

#include "dsp_common.h"

enum {
	CC_ARP_MAX_NOTES = 16,
};

typedef enum {
	CC_ARP_OFF = 0,
	CC_ARP_UP,
	CC_ARP_DOWN,
	CC_ARP_UPDOWN,
	CC_ARP_RANDOM,
} cc_arp_mode_t;

typedef struct {
	float p[CC_DSP_PARAMS];
	// Voice.
	bool active, gated;
	uint8_t note;
	uint32_t gate;
	uint32_t ctl;
	float vel;
	float pitch, target, glide_coef;
	cc_osc_t osc[2][3];
	float dt[2][3];
	cc_svf_t filt;
	cc_adsr_t amp, fenv;
	float lfo_phase;
	// Arpeggiator.
	uint8_t held[CC_ARP_MAX_NOTES];
	uint8_t held_count;
	uint8_t held_vel;
	uint8_t held_flags;
	bool hold_active;
	uint32_t hold_gate;     // samples until the source note ends (0 = until note_off)
	int32_t arp_pos;        // position in the current pattern cycle
	uint32_t arp_rng;
	uint64_t next_step;     // index of the next arp step (k * rate ticks, before swing)
	double tick;            // transport tick at the next sample to render
	double samples_per_tick;
	float swing_ticks;      // delay of the odd 16th in ticks (negative = pushed)
	uint32_t arp_count;     // arp notes played (tests and the UI's step light)
	uint8_t last_arp_note;
} cc_lead_t;

void cc_lead_init(cc_lead_t *s);
void cc_lead_set_param(cc_lead_t *s, uint32_t index, float value);
// Called by the engine before every render: transport tick at the block's first sample, the
// current tempo, and the swing delay of odd 16ths in ticks.
void cc_lead_set_clock(cc_lead_t *s, double tick, double samples_per_tick, float swing_ticks);
// chord/chord_count: optional note set for the arpeggiator (NULL/0 = just note).
void cc_lead_note_on(cc_lead_t *s, uint8_t note, uint8_t velocity, uint8_t flags, uint32_t gate_samples,
	const uint8_t *chord, uint8_t chord_count);
void cc_lead_note_off(cc_lead_t *s, uint8_t note);
void cc_lead_panic(cc_lead_t *s);
void cc_lead_render(cc_lead_t *s, float *l, float *r, uint32_t n); // adds (mono to both)
cc_arp_mode_t cc_lead_arp_mode(const cc_lead_t *s);
uint32_t cc_lead_arp_rate_ticks(const cc_lead_t *s); // 480, 240 or 120
// Swing time-warp of a straight tick position (exposed for tests).
double cc_arp_swing_warp(double tick, float swing_ticks);

#endif
