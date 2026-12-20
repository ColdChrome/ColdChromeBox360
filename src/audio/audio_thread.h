// ColdChromeBox360 - Core 1 real-time audio (dsp_audio).
//
// Data flow (all lock-free, all fixed-size, no allocation after cc_audio_init):
//
//   Core 0 (UI)  --cc_audio_cmd_t-->  [SPSC ring, 1024]  -->  Core 1 feeder thread (hw thread 2)
//   Core 0 (UI)  <--cc_audio_meter_t-- [SPSC ring, 64]   <--  Core 1
//
// The feeder blocks in xsdk_audio_next_frame until the kernel has taken a frame (every 256
// samples = 5.33 ms at 48 kHz), drains pending commands, renders 256 stereo samples through the
// engine, and queues the frame. The engine's mix bus is stereo float; the final master is
// quantised to 16-bit stereo PCM (the spec's output format, and the same quantiser the offline
// bounce uses, so live playback and exported WAVs are sample-identical) before being expanded to
// the 6-channel big-endian float frame xsdk's driver takes (front L/R carry the mix; centre, LFE
// and rears are written as silence every frame because slots are reused).
#ifndef CC_AUDIO_THREAD_H
#define CC_AUDIO_THREAD_H

#include <stdbool.h>
#include <stdint.h>

enum {
	CC_AUDIO_RATE = 48000,
	CC_AUDIO_BLOCK = 256, // samples per xsdk frame
	CC_AUDIO_MAX_VOICES = 16,
	CC_AUDIO_CMD_RING = 1024,
	CC_AUDIO_METER_RING = 64,
};

typedef enum {
	CC_AUDIO_CMD_NONE = 0,
	CC_AUDIO_CMD_NOTE_ON,     // track, note, velocity
	CC_AUDIO_CMD_NOTE_OFF,    // track, note
	CC_AUDIO_CMD_SET_PARAM,   // param, value
	CC_AUDIO_CMD_PANIC,       // silence everything immediately
	CC_AUDIO_CMD_TEST_TONE,   // value: 0 off, else on (440 Hz bring-up tone)
} cc_audio_cmd_type_t;

typedef enum {
	CC_AUDIO_PARAM_MASTER_GAIN = 0, // 0..1.5 linear
	CC_AUDIO_PARAM_PREVIEW_DECAY,   // seconds, 0.02..4
	CC_AUDIO_PARAM_PREVIEW_WAVE,    // 0 sine, 1 saw, 2 square, 3 triangle
	CC_AUDIO_PARAM_COUNT,
} cc_audio_param_t;

typedef struct {
	uint8_t type;
	uint8_t track;
	uint8_t note;
	uint8_t velocity;
	uint16_t param;
	uint16_t reserved;
	float value;
} cc_audio_cmd_t;

typedef struct {
	float peak_l, peak_r;     // 0..1, per block
	float rms_l, rms_r;       // 0..1, per block
	float dsp_load;           // render time / block time, 0..1+
	uint32_t blocks_rendered;
	uint32_t active_voices;
	uint32_t cmd_dropped;     // commands the UI could not push (ring full) - set on the UI side
	uint32_t meter_dropped;   // meter frames the audio thread could not push
	uint32_t driver_silent;   // xsdk: frames the kernel played as silence (underruns)
	uint32_t clipped_samples; // samples that hit the 16-bit rails
} cc_audio_meter_t;

// --- Engine (platform independent, used by the feeder and by the offline bounce) ---------------

typedef struct {
	bool active;
	uint8_t track;
	uint8_t note;
	uint8_t wave;
	uint32_t phase;      // 32-bit fixed-point phase, wraps per cycle
	uint32_t step;       // phase increment per sample
	float amp;           // current envelope level
	float decay_mul;     // per-sample multiplier
	float gain;          // velocity gain
	float pan_l, pan_r;  // equal-power pan
	uint32_t age;        // for voice stealing
} cc_voice_t;

typedef struct {
	cc_voice_t voices[CC_AUDIO_MAX_VOICES];
	float params[CC_AUDIO_PARAM_COUNT];
	bool test_tone;
	uint32_t test_phase;
	uint32_t voice_clock;
	// Scratch mix buses, sized for one block: static, never allocated.
	float bus_l[CC_AUDIO_BLOCK];
	float bus_r[CC_AUDIO_BLOCK];
	uint32_t clipped_samples;
} cc_audio_engine_t;

// One-time table setup (sine table, note->phase step). Not real-time safe; call before starting.
void cc_audio_tables_init(void);
void cc_audio_engine_init(cc_audio_engine_t *engine);
void cc_audio_engine_command(cc_audio_engine_t *engine, const cc_audio_cmd_t *cmd);
// Renders frames (<= CC_AUDIO_BLOCK) of interleaved 16-bit stereo. Real-time safe: no allocation,
// no locks, no I/O, bounded time.
void cc_audio_engine_render_s16(cc_audio_engine_t *engine, int16_t *interleaved, uint32_t frames);
uint32_t cc_audio_engine_active_voices(const cc_audio_engine_t *engine);
// Fills a meter from a block of interleaved s16.
void cc_audio_measure(const int16_t *interleaved, uint32_t frames, cc_audio_meter_t *meter);

// --- Thread / driver --------------------------------------------------------------------------

// Sets up rings, tables and the engine. Allocates only from static storage.
bool cc_audio_init(void);
// Opens xsdk's audio client and starts the feeder on hardware thread 2 (Core 1).
bool cc_audio_start(void);
// Closes the client and joins the feeder.
void cc_audio_stop(void);

// UI side (Core 0). Returns false if the command ring was full (the drop is counted).
bool cc_audio_send(const cc_audio_cmd_t *cmd);
bool cc_audio_note_on(uint8_t track, uint8_t note, uint8_t velocity);
bool cc_audio_set_param(cc_audio_param_t param, float value);
bool cc_audio_panic(void);
// Drains meter frames, keeping the latest in *out. Returns false if none arrived.
bool cc_audio_poll_meter(cc_audio_meter_t *out);

#endif
