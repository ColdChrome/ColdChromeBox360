// ColdChromeBox360 - sampler voices (dsp_audio; Phase 4 adds decoding and the Chop Lab).
//
// Phase 2 provides the real-time half: a sample is an immutable block of 16-bit PCM owned by
// whoever loaded it (storage_crate, Phase 4), and a voice plays it at a pitch between start/end
// markers, optionally looping. The engine keeps CC_SAMPLER_SLOTS pointers; cc_track_t.sample_slot
// picks one for the USER WAV kit. A slot's memory must stay valid and unmodified until the slot is
// replaced and one audio block has passed (cc_audio_set_sample is applied at a block boundary).
#ifndef CC_SAMPLER_H
#define CC_SAMPLER_H

#include <stdbool.h>
#include <stdint.h>

enum {
	CC_SAMPLER_SLOTS = 64,
};

typedef struct {
	const int16_t *data; // interleaved when channels == 2; host byte order
	uint32_t frames;     // sample frames
	uint32_t rate;       // source rate in Hz (resampled on playback)
	uint8_t channels;    // 1 or 2
	uint8_t root_note;   // MIDI note that plays at the original pitch (default 60)
	uint8_t reserved[2];
} cc_sample_t;

typedef struct {
	const cc_sample_t *sample;
	uint32_t idx;    // integer frame position ...
	float frac;      // ... and its fraction 0..1 (kept apart: no per-sample float<->int moves)
	uint32_t step_i; // frames per output sample, integer part ...
	float step_f;    // ... and fraction
	uint32_t start;  // first frame
	uint32_t end;    // one past the last frame
	bool loop;
	bool active;
	float gain;
	float amp;       // envelope value
	float decay_mul; // per-sample amp multiplier (1 = hold to end)
	float release_mul;
	bool releasing;
} cc_sample_voice_t;

// Kept from the Phase 1 contract: always true now (nothing to set up).
bool cc_sampler_init(void);

void cc_sample_voice_init(cc_sample_voice_t *v);
// Starts playback. pitch_semitones transposes relative to the sample's own rate (0 = original),
// start/end are frame markers (end 0 or past the data = to the end), gain is linear,
// decay_seconds <= 0 holds the level to the end marker.
void cc_sample_voice_play(cc_sample_voice_t *v, const cc_sample_t *sample, float pitch_semitones, uint32_t start,
	uint32_t end, bool loop, float gain, float decay_seconds);
// Short release (no click); a looping voice stops after it.
void cc_sample_voice_release(cc_sample_voice_t *v);
void cc_sample_voice_stop(cc_sample_voice_t *v);
// Adds n samples of the voice into l/r (mono samples go to both). Real-time safe.
void cc_sample_voice_render(cc_sample_voice_t *v, float *l, float *r, uint32_t n);

#endif
