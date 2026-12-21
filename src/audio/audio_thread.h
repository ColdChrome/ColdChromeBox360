// ColdChromeBox360 - Core 1 real-time audio: the engine and its thread (dsp_audio).
//
// Data flow (all lock-free, all fixed-size, no allocation after cc_audio_init):
//
//   Core 0 (UI)  --cc_audio_cmd_t-->  [SPSC ring, 1024]  -->  Core 1 feeder thread (hw thread 2)
//   Core 0 (UI)  --cc_song_publish--> [song triple buffer] --> cc_song_acquire() once per block
//   Core 0 (UI)  <--cc_audio_meter_t-- [SPSC ring, 64]   <--  Core 1
//
// The feeder blocks in xsdk_audio_next_frame until the kernel has taken a frame (every 256
// samples = 5.33 ms at 48 kHz), drains pending commands, renders 256 stereo samples through the
// engine, and queues the frame. The engine's mix bus is stereo float; the final master is
// quantised to 16-bit stereo PCM (the spec's output format, and the same quantiser the offline
// bounce uses, so live playback and exported WAVs are sample-identical) before being expanded to
// the 6-channel big-endian float frame xsdk's driver takes (front L/R carry the mix; centre, LFE
// and rears are written as silence every frame because slots are reused).
//
// cc_engine_t is the whole instrument: sequencer, 8 track instruments (5 drum kits, mono bass,
// poly keys, lead/arp), mixer and master FX. It holds no hidden globals, so the Phase 6 offline
// bounce can run its own instance on another core with the same code and get the same samples.
#ifndef CC_AUDIO_THREAD_H
#define CC_AUDIO_THREAD_H

#include <stdbool.h>
#include <stdint.h>

#include "../core/cc_platform.h"
#include "../sequencer/clock.h"
#include "../sequencer/song.h"
#include "dsp_drumkit.h"
#include "fx_vibe.h"
#include "sampler.h"
#include "synth_lead_arp.h"
#include "synth_mono_bass.h"
#include "synth_poly_keys.h"

enum {
	CC_AUDIO_RATE = 48000,
	CC_AUDIO_BLOCK = 256,       // samples per xsdk frame and per engine sub-block
	CC_AUDIO_MAX_VOICES = 16,   // 5 drum voices (x2 in HYBRID) + 6 poly + bass + lead, upper bound
	CC_AUDIO_CMD_RING = 1024,
	CC_AUDIO_METER_RING = 64,
	CC_AUDIO_SPECTRUM_BANDS = 32,
	CC_AUDIO_SCOPE_POINTS = 128,
	CC_ENGINE_PENDING = 64,     // queued auditions / injected events per block
	CC_ENGINE_DELAY = 65536,    // master delay line, frames per channel (1.36 s)
	CC_DRUM_TRACKS = 5,
	CC_AUDIO_STREAM_FRAMES = 1u << 17, // stream input ring: 131072 frames = 2.73 s at 48 kHz
};

typedef enum {
	CC_AUDIO_CMD_NONE = 0,
	CC_AUDIO_CMD_NOTE_ON,     // track, note, velocity: audition on the track's instrument
	CC_AUDIO_CMD_NOTE_OFF,    // track, note
	CC_AUDIO_CMD_SET_PARAM,   // param (cc_audio_param_t), value
	CC_AUDIO_CMD_PANIC,       // stop the transport and silence everything immediately
	CC_AUDIO_CMD_TEST_TONE,   // value: 0 off, else on (440 Hz bring-up tone)
	CC_AUDIO_CMD_PLAY,        // track = cc_play_mode_t, param = start (pattern slot / chain block)
	CC_AUDIO_CMD_STOP,        // transport stop (notes release naturally)
	CC_AUDIO_CMD_SET_LIVE,    // track = mute_mask, note = stutter, velocity = fill
	CC_AUDIO_CMD_SET_SAMPLE,  // param = slot, ptr = const cc_sample_t * (or NULL)
	CC_AUDIO_CMD_PREVIEW,     // param = slot: plays the slot once on the preview voice (Crate / Chop Lab audition)
} cc_audio_cmd_type_t;

typedef enum {
	CC_AUDIO_PARAM_MASTER_GAIN = 0, // output trim after the song's master volume, 0..1.5 linear
	CC_AUDIO_PARAM_PREVIEW_DECAY,   // Phase 1 preview voice: accepted and ignored (auditions use
	CC_AUDIO_PARAM_PREVIEW_WAVE,    //   the track instruments now)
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
	const void *ptr;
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
	// Phase 2.
	cc_transport_t transport;                         // position at the end of the block
	float track_peak[CC_TRACKS];                      // post-fader peak per track, 0..1+
	float spectrum[CC_AUDIO_SPECTRUM_BANDS];          // 40 Hz..16 kHz log-spaced bands, 0..1 (-60..0 dB)
	float scope_l[CC_AUDIO_SCOPE_POINTS];             // last block, decimated 2:1, -1..1
	float scope_r[CC_AUDIO_SCOPE_POINTS];
	float sidechain_gr;                               // current sidechain gain reduction, 0..1
	uint32_t arp_notes;                               // lead arp notes played (step light)
	uint8_t arp_note;                                 // last arp note
	uint8_t reserved[3];
} cc_audio_meter_t;

// --- Stream input (PCM from Core 0 or a worker into the live master) ----------------------------
// A lock-free single-producer / single-consumer ring of interleaved 16-bit stereo at 48 kHz that
// the engine mixes into the master after the master volume and before the quantiser (added by
// storage_crate for the Song Player's streamed music and the movie sampler's scrub audio). The
// producer (one thread at a time: a storage worker decoding ahead, or Core 0) pushes whole frames;
// the engine pulls on Core 1 with no allocation, no locks and bounded work. An empty ring is
// silence, never a stall. Positions are free-running frame counters (wrap-safe), so "clear" is a
// producer-side discard mark the consumer jumps to, without the producer touching the tail.
typedef struct {
	CC_ALIGNED(CC_CACHE_LINE) uint32_t head; // frames written (producer)
	uint32_t discard_to;                     // producer: the consumer skips everything before this
	float gain;                              // linear, set by Core 0 (default 1)
	CC_ALIGNED(CC_CACHE_LINE) uint32_t tail; // frames consumed (consumer)
	uint32_t underruns;                      // blocks that ran dry right after a full one (consumer)
	uint32_t frames_played;                  // (consumer)
	float level;                             // peak of the last pulled block, 0..1 (consumer)
	bool was_full;                           // consumer: the previous block had all its frames
	CC_ALIGNED(CC_CACHE_LINE) int16_t data[CC_AUDIO_STREAM_FRAMES * 2];
} cc_audio_stream_t;

void cc_audio_stream_init(cc_audio_stream_t *s);
// Producer: copies up to `frames` stereo frames; returns how many fitted (the rest is the caller's
// to retry later). Never blocks.
uint32_t cc_audio_stream_push(cc_audio_stream_t *s, const int16_t *stereo, uint32_t frames);
// Producer: drops everything buffered (stop / seek / switching source).
void cc_audio_stream_discard(cc_audio_stream_t *s);
// Either side: frames buffered / free (approximate while the other side runs).
uint32_t cc_audio_stream_buffered(const cc_audio_stream_t *s);
uint32_t cc_audio_stream_free(const cc_audio_stream_t *s);
// Consumer (Core 1, real-time): adds up to `frames` buffered frames x gain x extra_gain into l/r
// (float, -1..1 scale). Returns frames taken; the rest of the block is left untouched (silence).
uint32_t cc_audio_stream_pull(cc_audio_stream_t *s, float *l, float *r, uint32_t frames, float extra_gain);

// --- Engine (platform independent, used by the feeder and by the offline bounce) ---------------

typedef struct {
	cc_sequencer_t seq;
	cc_drumkit_t drums[CC_DRUM_TRACKS];
	cc_bass_t bass;
	cc_poly_t poly;
	cc_lead_t lead;
	cc_vibe_rack_t inserts[CC_TRACKS];
	cc_vibe_rack_t master_rack;
	const cc_sample_t *samples[CC_SAMPLER_SLOTS];

	// Parameter sync cache (song -> instruments), refreshed when the song's values change.
	float param_cache[CC_TRACKS][CC_TRACK_PARAMS];
	uint8_t kit_cache[CC_TRACKS];
	uint8_t slot_cache[CC_TRACKS];
	bool cache_valid;

	// Events for the current sub-block: sequencer output merged with queued auditions/injections.
	cc_seq_event_t pending[CC_ENGINE_PENDING];
	uint32_t pending_count;
	cc_seq_event_t events[CC_SEQ_MAX_EVENTS + CC_ENGINE_PENDING];
	uint32_t event_count;
	uint32_t events_dropped;

	// Mixer state.
	float gain_l[CC_TRACKS], gain_r[CC_TRACKS]; // smoothed fader x pan x mute
	bool gains_primed;                           // first block jumps straight to the faders
	float track_peak[CC_TRACKS];
	float duck_env;
	uint32_t duck_hold;
	float duck_min_gain;                         // lowest sidechain gain in the last block
	float mlp_cut, mlp_res;                      // smoothed master LP macro
	uint32_t mlp_ctl;                            // samples to its next coefficient update
	cc_svf_t mlp[2][2];
	float mdelay[2][CC_ENGINE_DELAY];
	uint32_t mdelay_pos;
	float mdelay_fb[2];
	float output_gain;                           // CC_AUDIO_PARAM_MASTER_GAIN
	bool test_tone;
	float test_phase;
	double arp_tick;                             // transport tick at the next sample (arp clock)
	uint32_t clipped_samples;

	// Analysis (live engine only; the bounce leaves it off).
	bool analysis;
	cc_svf_t bands[CC_AUDIO_SPECTRUM_BANDS];
	float band_level[CC_AUDIO_SPECTRUM_BANDS];
	float dec2_acc, dec4_acc;
	uint32_t dec2_n, dec4_n;
	float scope_l[CC_AUDIO_SCOPE_POINTS], scope_r[CC_AUDIO_SCOPE_POINTS];

	// Scratch buses for one sub-block. Static with the engine: never allocated.
	float tl[CC_TRACKS][CC_AUDIO_BLOCK];
	float tr[CC_TRACKS][CC_AUDIO_BLOCK];
	float ml[CC_AUDIO_BLOCK], mr[CC_AUDIO_BLOCK];
	float duck[CC_AUDIO_BLOCK];

	// Stream input (NULL = none: the offline bounce never has one). Mixed after the master volume,
	// scaled by output_gain, before the quantiser.
	cc_audio_stream_t *stream;
	// Preview voice (Crate Digger "Preview Sound", Chop Lab "Preview Chop"): one sampler slot played
	// once at its own pitch straight into the master, after the master volume (like the stream).
	cc_sample_voice_t preview;
} cc_engine_t;

// Not real-time: call once per instance (about 2.3 MB; keep it static or in an arena).
void cc_engine_init(cc_engine_t *e);
// Transport. start = pattern slot (PATTERN) or chain block (SONG).
void cc_engine_play(cc_engine_t *e, cc_play_mode_t mode, uint32_t start);
void cc_engine_stop(cc_engine_t *e);
void cc_engine_set_live(cc_engine_t *e, const cc_live_t *live);
// Preview a note on a track's instrument at the start of the next rendered block.
void cc_engine_audition(cc_engine_t *e, uint8_t track, uint8_t note, uint8_t velocity);
void cc_engine_release(cc_engine_t *e, uint8_t track, uint8_t note);
// Queues an event for the next render call as if the sequencer had produced it; sample_offset is
// relative to the next rendered sample (events past the next sub-block wait their turn). Returns
// false when the queue is full. Used by tests, MIDI-in and the PermaLAN bridge.
bool cc_engine_queue_event(cc_engine_t *e, const cc_seq_event_t *ev);
void cc_engine_panic(cc_engine_t *e);
void cc_engine_set_test_tone(cc_engine_t *e, bool on);
void cc_engine_set_sample(cc_engine_t *e, uint32_t slot, const cc_sample_t *sample);
// Applies one UI command (the feeder drains the ring through this).
void cc_engine_command(cc_engine_t *e, const cc_audio_cmd_t *cmd);
// Renders exactly `frames` samples of `song` (any length; processed in CC_AUDIO_BLOCK pieces,
// each split at event offsets so notes start sample-accurately). master: interleaved s16 stereo,
// 2*frames. stems: NULL, or CC_TRACKS pointers (each may be NULL) to 2*frames interleaved floats
// receiving each track post-insert, post-fader, post-sidechain - before the master bus FX.
// Real-time safe: no allocation, no locks, no I/O, bounded time.
void cc_engine_render(cc_engine_t *e, const cc_song_t *song, uint32_t frames, int16_t *master_interleaved,
	float *const stems[CC_TRACKS]);
uint32_t cc_engine_active_voices(const cc_engine_t *e);
// Attaches (or with NULL detaches) a stream input. Not real-time: between renders.
void cc_engine_set_stream(cc_engine_t *e, cc_audio_stream_t *stream);
// Copies transport, per-track peaks, spectrum, scope, sidechain and arp state into a meter.
void cc_engine_fill_meter(const cc_engine_t *e, cc_audio_meter_t *m);
// Fills peak/RMS from a block of interleaved s16.
void cc_audio_measure(const int16_t *interleaved, uint32_t frames, cc_audio_meter_t *meter);
// Swing delay of odd 16ths in ticks for a song (arp and anything else that follows the groove).
float cc_engine_swing_ticks(const cc_song_t *song);

// Knob labels and value text for the Drum Synths / Synth Rack blades (UI, Core 0, not real-time).
const char *cc_engine_param_name(uint32_t track, uint32_t index);
// As above, but follows the track's current mode (CHORD in FM E-PIANO renames knobs 1..4).
const char *cc_engine_param_name_for(const cc_track_t *track, uint32_t track_index, uint32_t index);
// Writes e.g. "36 Hz", "820ms", "42%", "SAW", "1/16" for a normalised value; returns out.
const char *cc_engine_param_format(const cc_track_t *track, uint32_t track_index, uint32_t index, float value,
	char *out, uint32_t out_size);

// --- Thread / driver (Core 0 API) -------------------------------------------------------------

// Sets up rings and the live engine. Allocates only from static storage.
bool cc_audio_init(void);
// Opens xsdk's audio client and starts the feeder on hardware thread 2 (Core 1).
bool cc_audio_start(void);
// Closes the client and joins the feeder (was cc_audio_stop in Phase 1).
void cc_audio_shutdown(void);

// UI side (Core 0). Each returns false if the command ring was full (the drop is counted).
bool cc_audio_send(const cc_audio_cmd_t *cmd);
bool cc_audio_play(cc_play_mode_t mode, uint32_t start);
bool cc_audio_stop(void); // transport stop
bool cc_audio_set_live(const cc_live_t *live);
bool cc_audio_audition(uint8_t track, uint8_t note, uint8_t velocity);
bool cc_audio_note_on(uint8_t track, uint8_t note, uint8_t velocity); // = cc_audio_audition
bool cc_audio_note_off(uint8_t track, uint8_t note);
bool cc_audio_set_param(cc_audio_param_t param, float value);
bool cc_audio_set_sample(uint32_t slot, const cc_sample_t *sample);
// Plays a sampler slot once on the preview voice (queued after any cc_audio_set_sample before it).
bool cc_audio_preview_slot(uint32_t slot);
bool cc_audio_test_tone(bool on);
bool cc_audio_panic(void);
// Drains meter frames, keeping the latest in *out. Returns false if none arrived.
bool cc_audio_poll_meter(cc_audio_meter_t *out);

// Live engine stream input (see cc_audio_stream_t). Producer calls: ONE producer at a time, from
// Core 0 or a worker (storage_crate arbitrates: the Song Player streamer or the movie scrub).
cc_audio_stream_t *cc_audio_stream(void);
uint32_t cc_audio_stream_write(const int16_t *stereo, uint32_t frames); // frames accepted
void cc_audio_stream_clear(void);                                       // producer side
uint32_t cc_audio_stream_fill(void);                                    // frames buffered
uint32_t cc_audio_stream_space(void);                                   // frames free
void cc_audio_stream_set_gain(float gain);                              // 0..2 linear, any thread
float cc_audio_stream_level(void);                                      // last block's peak
uint32_t cc_audio_stream_underruns(void);

#endif
