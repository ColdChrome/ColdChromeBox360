// ColdChromeBox360 - TR-808 clone (dsp_audio).
//
// One cc_808_t is one monophonic drum voice (as on the hardware: retriggering a voice restarts it).
// Voices and the circuits they model:
//   KICK     bridged-T resonator struck by the trigger pulse, pitch envelope on the resonance,
//            output VCF, soft-clip drive; SLIDE glides from the previous pitch (trap 808 slides)
//   SNARE    two resonators (~180 / ~330 Hz) for the shell + high-passed noise ("snappy")
//   CLAP     band-passed noise through a 3-burst + reverb-tail envelope
//   CH/OH    six square oscillators (205.3, 304.4, 369.6, 522.7, 540, 800 Hz) through the 808's
//            band-pass and high-pass; closed is choked by open via cc_808_choke()
//   COWBELL  the 540 / 800 Hz pair through a band-pass, two-stage envelope
//   TOMS     resonator with a short pitch drop + a breath of noise (low / mid / high)
//   CYMBAL   the six-square bank through three bands with different decays
//   RIM      two fast resonators (rim shot / clave)
//
// Parameter units (index -> meaning at 0 .. 0.5 .. 1), see dsp_drum.h for the shared layout:
//   0 TONE        kick: harmonic shaping 0..1; snare/clap/hats: noise filter 1.5..12 kHz
//   1 TUNING      kick 30..44..110 Hz (exp) | snare/toms x0.6..1..1.6 | metal x0.7..1..1.4
//   2 DECAY       kick 50 ms..320 ms..2 s | snare noise 40..140..500 ms | CH 15..48..150 ms |
//                 OH 120 ms..0.38 s..1.2 s | clap tail 60..190..600 ms | cymbal 0.4..1.1..3 s
//   3 SNAP        click/transient level 0..1
//   4 PENV DEPTH  kick start pitch x1..x2.5..x4 above base; toms/snare a quarter of that
//   5 PENV DECAY  4 ms..28 ms..200 ms (exp)
//   6 DRIVE       soft clip, gain x1..x5..x9
//   7 RESONANCE   bridged-T Q: decay x0.6..x1..x1.4 and a purer ring; noise band-pass Q 0.7..3
//   8 ACCENT      accent boost 0..+6 dB..+12 dB (and kick pitch / click)
//   9 VCF CUTOFF  output lowpass 40 Hz..800 Hz..16 kHz (exp); 1.0 = open
//   10 NOISE      snare snappy / clap tail / hat noise share 0..1
//   11 LEVEL      0..1..2 linear
#ifndef CC_DSP_808_H
#define CC_DSP_808_H

#include <stdbool.h>
#include <stdint.h>

#include "dsp_drum.h"

typedef struct {
	uint8_t voice; // cc_drum_voice_t
	bool active;
	bool choked;
	float p[CC_DP_COUNT];
	uint32_t noise_state;
	uint32_t ctl;          // samples to the next control tick
	float level;           // velocity * level * accent
	float amp, amp_mul;    // body envelope
	float amp2, amp2_mul;  // second component (noise / second stage)
	float click, click_mul;
	float choke_mul;
	float base_hz, target_hz, glide_coef;
	float penv, penv_mul16, penv_depth;
	cc_reso_t r1, r2;
	cc_metal_t metal;
	cc_svf_t f1, f2, f3;   // noise / metal filters
	cc_svf_t vcf;          // output lowpass
	bool vcf_on;
	cc_clap_env_t clap;
} cc_808_t;

// Kept from the Phase 1 contract: always true now.
bool cc_dsp808_init(void);

void cc_808_init(cc_808_t *d, cc_drum_voice_t voice, uint32_t seed);
void cc_808_set_voice(cc_808_t *d, cc_drum_voice_t voice);
void cc_808_set_param(cc_808_t *d, uint32_t index, float value);
void cc_808_trigger(cc_808_t *d, const cc_drum_hit_t *hit);
// Fast (~5 ms) fade: an open hat choked by a closed hat.
void cc_808_choke(cc_808_t *d);
// Adds n mono samples into out. Real-time safe.
void cc_808_render(cc_808_t *d, float *out, uint32_t n);
void cc_808_flush(cc_808_t *d); // denormal flush, once per block

#endif
