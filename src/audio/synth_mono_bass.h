// ColdChromeBox360 - expansive monophonic bass synth (dsp_audio). Plays the BASS track.
//
// Signal path: main oscillator (PolyBLEP saw <-> square morph) + sub oscillator (sine, -1 or -2
// octaves) + FM growl operator (2-op FM at a 1/2, 1 or 2 ratio) -> drive -> 24 dB/oct resonant
// ladder lowpass (TB-303 acid) -> amp envelope.
//
// The ladder is Zavalishin's zero-delay-feedback (TPT) four-pole: the feedback loop is solved
// per sample (u = (x - k*S) / (1 + k*G^4)), so it tracks cutoff modulation without the unit-delay
// detuning of naive ladders and stays stable for any cutoff. The solved input goes through a soft
// clipper (the transistor ladder's tanh), which bounds the loop: at maximum resonance (k = 4.2,
// past self-oscillation) the filter sings at a fixed amplitude instead of blowing up.
//
// SLIDE (CC_STEP_SLIDE) glides from the current pitch to the new note with GLIDE time and, while
// the previous note is still gated, does not retrigger the envelopes (303 legato). ACCENT boosts
// level, shortens the filter decay and adds the 303's accent sweep to the cutoff; velocity scales
// level and envelope depth.
//
// Parameters (cc_track_t.params of track 06 BASS), 0 .. 0.5 .. 1:
//   0  WAVE        saw .. 50/50 .. square
//   1  SUB LEVEL   0..0.5..1
//   2  SUB OCTAVE  <= 0.5 one octave down, above two octaves down
//   3  FM GROWL    growl level 0..0.4..0.8 and FM index 0..1.5..6
//   4  DRIVE       pre-filter gain x1..x2.5..x7
//   5  CUTOFF      30 Hz..600 Hz..12 kHz (exp)
//   6  RESONANCE   ladder feedback k 0..2.1..4.2 (self-oscillates near the top)
//   7  ENV MOD     filter envelope depth 0..3..6 octaves
//   8  DECAY       filter envelope decay 30 ms..245 ms..2 s
//   9  ACCENT      accent strength 0..1
//   10 GLIDE       slide time 5 ms..50 ms..0.5 s
//   11 AMP DECAY   amp decay while held 50 ms..0.63 s..8 s; 1.0 = organ-style hold
//   12 TUNE        -12..0..+12 semitones (steps)
//   13 FINE        -50..0..+50 cents
//   14 KEY TRACK   filter key tracking 0..50..100 %
//   15 GROWL RATIO FM modulator ratio 1/2, 1, 2 (thirds; 0.5 = 1)
#ifndef CC_SYNTH_MONO_BASS_H
#define CC_SYNTH_MONO_BASS_H

#include <stdbool.h>
#include <stdint.h>

#include "dsp_common.h"

typedef struct {
	float p[CC_DSP_PARAMS];
	bool active;
	bool gated;
	uint8_t note;
	uint32_t gate;
	uint32_t ctl;
	float vel;
	bool accent;
	float pitch, target;     // semitones (MIDI note units)
	float glide_coef;        // per control tick; 1 = jump
	cc_osc_t osc;
	float sub_ph, fm_cph, fm_mph;
	float dt, sub_dt, fm_cdt, fm_mdt;
	float s[4];              // ladder stage states
	float G, k, inv;         // ladder coefficients for this control tick
	cc_adsr_t amp;
	float fenv, fenv_mul;    // filter envelope (decays from 1), multiplier per control tick
	float accent_env;        // 303 accent "sweep" capacitor
	cc_svf_t dc;             // DC blocker on the output
} cc_bass_t;

void cc_bass_init(cc_bass_t *b);
void cc_bass_set_param(cc_bass_t *b, uint32_t index, float value);
void cc_bass_note_on(cc_bass_t *b, uint8_t note, uint8_t velocity, uint8_t flags, uint32_t gate_samples);
void cc_bass_note_off(cc_bass_t *b, uint8_t note);
void cc_bass_panic(cc_bass_t *b);
void cc_bass_render(cc_bass_t *b, float *l, float *r, uint32_t n); // adds (mono to both)
// Current oscillator pitch in MIDI note units (tests: glide).
float cc_bass_pitch(const cc_bass_t *b);

#endif
