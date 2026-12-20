// ColdChromeBox360 - drum-kit layer (dsp_audio).
//
// Maps each of the five drum tracks (01 KICK .. 05 OH.HAT) onto a voice of the track's kit
// (cc_track_t.kit): 808, 909, HYBRID (808 and 909 struck together, crossfaded by HYBRID BLEND),
// SYNTH (the FM percussion variants below) or USER WAV (a sampler voice on cc_track_t.sample_slot).
// Switching kit lets the old kit's tail ring out instead of cutting it.
//
// SYNTH kit (cc_fmdrum_t): two-operator FM percussion with a noise layer.
//   KICK/TOMS  sine carrier, 1:1 modulator whose index falls with the pitch envelope
//   SNARE      1:1.47 FM body + high-passed noise
//   CLAP       noise through a resonant band-pass that sweeps down ("zap" clap)
//   HATS/CYM   1:1.414 inharmonic FM at a high carrier, blended with noise, high-passed
//   COWBELL/RIM short 1:1.5 / 1:0.5 FM blips
// SYNTH VARIANT (param 13) is the FM index (0..8); the other parameters keep their dsp_drum.h
// meanings (tuning, decay, snap, pitch envelope, drive, noise, level).
//
// USER WAV units: TUNING -24..0..+24 semitones; DECAY below 0.5 fades the sample out over
// 30 ms..2 s, 0.5 and above plays it to the end marker; START (14) 0.5..1 moves the start marker
// over the first half (below 0.5 = from the beginning); END (13) 0..0.5 shortens the sample,
// 0.5..1 = to the end; LOOP when param 12 > 0.75.
#ifndef CC_DSP_DRUMKIT_H
#define CC_DSP_DRUMKIT_H

#include <stdbool.h>
#include <stdint.h>

#include "dsp_808.h"
#include "dsp_909.h"
#include "sampler.h"

enum {
	CC_DRUMKIT_TRACKS = 5,       // tracks 0..4
	CC_DRUMKIT_VOICE_CHOICES = 3, // per track, centre = the track's own voice
	CC_DRUMKIT_MAX_FRAMES = 256,  // largest render call (one engine block)
};

typedef struct {
	uint8_t voice;
	bool active;
	float p[CC_DP_COUNT];
	uint32_t noise_state;
	uint32_t ctl;
	float level;
	float amp, amp_mul, amp2, amp2_mul, click, click_mul, choke_mul;
	float base_hz, penv, penv_mul16, penv_depth;
	float index, ratio;
	float cph, mph, cdt, mdt;
	cc_svf_t f1, f2;
	float sweep, sweep_mul; // clap band-pass sweep
	cc_clap_env_t clap;
} cc_fmdrum_t;

void cc_fmdrum_init(cc_fmdrum_t *d, cc_drum_voice_t voice, uint32_t seed);
void cc_fmdrum_trigger(cc_fmdrum_t *d, const cc_drum_hit_t *hit);
void cc_fmdrum_choke(cc_fmdrum_t *d);
void cc_fmdrum_render(cc_fmdrum_t *d, float *out, uint32_t n); // adds mono

typedef struct {
	uint8_t role;        // cc_track_role_t (0..4)
	uint8_t kit;         // cc_kit_t
	uint8_t voice;       // cc_drum_voice_t currently selected
	uint8_t root_note;   // note that plays at the voice's nominal pitch
	float p[CC_DP_COUNT];
	float g808, g909;    // HYBRID crossfade captured at the last hit
	cc_808_t d808;
	cc_909_t d909;
	cc_fmdrum_t fm;
	cc_sample_voice_t smp;
	const cc_sample_t *sample; // USER WAV source (may be NULL: the track is silent)
} cc_drumkit_t;

void cc_drumkit_init(cc_drumkit_t *k, uint8_t role, uint8_t root_note);
void cc_drumkit_set_kit(cc_drumkit_t *k, uint8_t kit);
void cc_drumkit_set_param(cc_drumkit_t *k, uint32_t index, float value);
void cc_drumkit_set_sample(cc_drumkit_t *k, const cc_sample_t *sample);
// The voice parameter 15 selects for this track.
cc_drum_voice_t cc_drumkit_voice_for(uint8_t role, float voice_param);
void cc_drumkit_note_on(cc_drumkit_t *k, uint8_t note, uint8_t velocity, uint8_t flags);
void cc_drumkit_note_off(cc_drumkit_t *k); // drums are one-shots; only a looping sample listens
void cc_drumkit_choke(cc_drumkit_t *k);
void cc_drumkit_panic(cc_drumkit_t *k);
// Adds n (<= CC_DRUMKIT_MAX_FRAMES) samples into l and r (drums are mono; the mixer pans).
void cc_drumkit_render(cc_drumkit_t *k, float *l, float *r, uint32_t n);
bool cc_drumkit_active(const cc_drumkit_t *k);
void cc_drumkit_flush(cc_drumkit_t *k);

#endif
