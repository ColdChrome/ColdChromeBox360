// ColdChromeBox360 - 6-voice polyphonic keyboard synth (dsp_audio). Plays the CHORD track.
//
// Two engines:
//   VA       two band-limited oscillators per voice (PolyBLEP saw/square, integrated-BLEP
//            triangle, polynomial sine, 3-saw SUPER-SAW), detuned against each other, optional
//            stereo unison (two sub-voices detuned and panned apart), a 12 or 24 dB/oct
//            zero-delay-feedback state-variable lowpass with its own envelope, ADSR amp.
//   FM EP    a 2-operator FM electric piano (Rhodes-style): 1:1 modulator whose index decays
//            ("bark" on hard hits), a 14:1 tine transient, suitcase tremolo/auto-pan.
// Both run through the filter and a stereo chorus. Voice stealing: a free voice, else the oldest
// released voice, else the oldest voice.
//
// Parameters (cc_track_t.params of track 07 CHORD), 0 .. 0.5 .. 1:
//   0  ENGINE        <= 0.55 VA, above FM E-PIANO
//   1  OSC1 WAVE     SINE, TRI, SAW, SQUARE, SUPER-SAW (fifths of the range; 0.5 = SAW)
//                    FM EP: MOD INDEX (hardness) 0..1.5..3
//   2  OSC2 WAVE     as OSC1                       | FM EP: TREMOLO depth 0..1
//   3  DETUNE        osc2 detune 0..12..50 cents, super-saw spread | FM EP: modulator ratio fine-tune
//   4  OSC MIX       osc1 .. osc2                  | FM EP: TINE (bell transient) level
//   5  UNISON        0 = mono voice; above: two sub-voices, detune 0..15 cents, width 0..100 %
//   6  CUTOFF        80 Hz..1.2 kHz..18 kHz (exp), 50 % key tracking
//   7  RESONANCE     Q 0.5..2.5..10
//   8  SLOPE         < 0.5 12 dB/oct, >= 0.5 24 dB/oct
//   9  FENV AMOUNT   -5..0..+5 octaves (bipolar, 0.5 = none)
//   10 FENV DECAY    filter-envelope decay 10 ms..0.2 s..4 s (attack/sustain/release follow the amp)
//   11 ATTACK        1 ms..63 ms..4 s
//   12 DECAY         10 ms..0.2 s..4 s
//   13 SUSTAIN       0..0.5..1
//   14 RELEASE       5 ms..0.17 s..6 s
//   15 CHORUS        wet mix 0..25 %..50 %
#ifndef CC_SYNTH_POLY_KEYS_H
#define CC_SYNTH_POLY_KEYS_H

#include <stdbool.h>
#include <stdint.h>

#include "dsp_common.h"

enum {
	CC_POLY_VOICES = 6,
	CC_POLY_UNISON = 2,
	CC_POLY_SUPER = 3,
	CC_POLY_CHORUS_LEN = 2048, // 42 ms: the longest chorus tap is 10 ms
};

typedef struct {
	bool active;
	bool gated;
	uint8_t note;
	float vel;
	uint32_t age;
	uint32_t gate; // samples left until release (0 = held until note_off)
	cc_osc_t osc[CC_POLY_UNISON][2][CC_POLY_SUPER];
	float dt[CC_POLY_UNISON][2][CC_POLY_SUPER];
	cc_svf_t filt[CC_POLY_UNISON][2];
	cc_adsr_t amp, fenv;
	// FM electric piano
	float cph, mph, tph, cdt, mdt, tdt;
	float idx, idx_mul, tine, tine_mul;
} cc_poly_voice_t;

typedef struct {
	float p[CC_DSP_PARAMS];
	cc_poly_voice_t v[CC_POLY_VOICES];
	uint32_t clock;
	uint32_t ctl;
	// Derived from p by cc_poly_set_param.
	bool fm;
	uint8_t wave[2];
	float detune_cents, mix, unison;
	float cutoff_hz, q, fenv_oct;
	bool slope24;
	float attack, decay, sustain, release, fdecay;
	float chorus;
	// Chorus and tremolo.
	float chorus_buf[2][CC_POLY_CHORUS_LEN];
	uint32_t chorus_pos;
	float chorus_phase, trem_phase;
	float chorus_d0, chorus_d1; // delays in samples at the current control tick
	uint32_t chorus_i0, chorus_i1;
	float chorus_f0, chorus_f1;
	float trem_l, trem_r;
} cc_poly_t;

void cc_poly_init(cc_poly_t *s);
void cc_poly_set_param(cc_poly_t *s, uint32_t index, float value);
// gate_samples 0 = hold until note_off. CC_STEP_TIE on a sounding note extends its gate instead.
void cc_poly_note_on(cc_poly_t *s, uint8_t note, uint8_t velocity, uint8_t flags, uint32_t gate_samples);
void cc_poly_note_off(cc_poly_t *s, uint8_t note);
void cc_poly_all_off(cc_poly_t *s); // release everything
void cc_poly_panic(cc_poly_t *s);   // silence now
// Adds n samples into l and r. Real-time safe.
void cc_poly_render(cc_poly_t *s, float *l, float *r, uint32_t n);
uint32_t cc_poly_active_voices(const cc_poly_t *s);

#endif
