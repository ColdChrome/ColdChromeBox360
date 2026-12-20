// ColdChromeBox360 - TR-909 clone (dsp_audio).
//
// One cc_909_t is one monophonic drum voice. Voices and models:
//   KICK     triangle VCO with a fast exponential pitch sweep, shaped towards a sine, plus the
//            909's click (band-limited noise burst + pulse) and an overdrive stage
//   SNARE    two pitch-dropping triangle VCOs (shell) + low/high-passed noise ("snappy")
//   CLAP     band-passed noise through a 4-burst envelope and a reverberant tail
//   CH/OH    hybrid metal: six detuned squares blended with noise (the 909's 6-bit hat samples
//            were recordings of exactly this kind of metal), high-passed; closed chokes open
//   CYMBAL   the hybrid metal with a long decay and lower band
//   TOMS     pitch-swept triangle VCOs + noise
//   RIM      two fast resonators through a highpass
//   COWBELL  two squares through a band-pass (not on the 909; provided so every kit has the set)
//
// Parameter units (index -> 0 .. 0.5 .. 1), shared layout in dsp_drum.h:
//   0 TONE        kick: click brightness 1..3.5..12 kHz | snare noise LP 3..7..16 kHz | hats HP 6..9..14 kHz
//   1 TUNING      kick 40..60..90 Hz (exp) | snare/toms x0.6..1..1.6 | metal x0.7..1..1.4
//   2 DECAY       kick 0.1..0.39..1.5 s | snare noise 50..170..600 ms | CH 20..63..200 ms |
//                 OH 0.15..0.47..1.5 s | clap tail 60..190..600 ms | cymbal 0.6..1.5..4 s
//   3 SNAP        click level 0..1
//   4 PENV DEPTH  kick sweep start x1..x4..x7 the base pitch; snare/toms a quarter of that
//   5 PENV DECAY  3..15..80 ms (exp)
//   6 DRIVE       overdrive gain x1..x3.5..x11
//   7 RESONANCE   decay stretch x0.7..x1..x1.3 / clap band-pass Q 0.7..3
//   8 ACCENT      0..+6..+12 dB on accented steps
//   9 VCF CUTOFF  kick/toms lowpass 40 Hz..16 kHz; others DJ filter (0.5 = bypass)
//   10 NOISE      snare snappy / hat noise share (0.5 = the hybrid blend)
//   11 LEVEL      0..1..2 linear
#ifndef CC_DSP_909_H
#define CC_DSP_909_H

#include <stdbool.h>
#include <stdint.h>

#include "dsp_drum.h"

typedef struct {
	uint8_t voice; // cc_drum_voice_t
	bool active;
	float p[CC_DP_COUNT];
	uint32_t noise_state;
	uint32_t ctl;
	float level;
	float amp, amp_mul;
	float amp2, amp2_mul;
	float click, click_mul;
	float choke_mul;
	float base_hz, penv, penv_mul16, penv_depth;
	float ph1, ph2, dt1, dt2;  // triangle VCOs
	cc_reso_t r1, r2;
	cc_metal_t metal;
	cc_svf_t f1, f2, f3, vcf;
	bool vcf_on;
	cc_clap_env_t clap;
} cc_909_t;

// Kept from the Phase 1 contract: always true now.
bool cc_dsp909_init(void);

void cc_909_init(cc_909_t *d, cc_drum_voice_t voice, uint32_t seed);
void cc_909_set_voice(cc_909_t *d, cc_drum_voice_t voice);
void cc_909_set_param(cc_909_t *d, uint32_t index, float value);
void cc_909_trigger(cc_909_t *d, const cc_drum_hit_t *hit);
void cc_909_choke(cc_909_t *d);
void cc_909_render(cc_909_t *d, float *out, uint32_t n); // adds mono
void cc_909_flush(cc_909_t *d);

#endif
