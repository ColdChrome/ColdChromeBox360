// ColdChromeBox360 - Trigger-Reverse Movie Sampler, engine-agnostic core (storage_crate).
// Media Vault "DVDs" -> movie player: LT analog reverse scrub, RT forward scrub, D-pad frame step,
// X IN marker, Y OUT marker, A bounces the IN-OUT audio to the sampler.
//
// What works in this release:
//   * MPEG program stream / DVD .VOB demux (2048-byte packs, PES packets, private stream 1): finds
//     the audio streams and decodes DVD LPCM (substreams 0xA0-0xA7, 16-bit, 48/96 kHz, 1-8 ch;
//     the front pair is kept) into a decoded-audio window in sample RAM (~43 s stereo at 48 kHz).
//     AC-3 (0x80-0x87), DTS (0x88-0x8F) and MPEG audio (0xC0-0xDF) streams are detected and
//     reported, not decoded: no permissively licensed decoder is bundled. Most commercial DVDs
//     carry AC-3 only; concert and music DVDs often carry LPCM.
//   * The scrub engine: variable-speed forward/reverse playback from analog trigger values with a
//     tape-like slew, D-pad steps of one video frame, IN/OUT markers, and the IN-OUT slice bounced
//     into a sampler slot (sample_mem.h) - reversed when OUT is before IN.
// Not in this release: MPEG-2 video decoding (no picture; the player is audio-only) and the
// "video loop for visualizer". cc_movie_render produces the scrubbed audio at 48 kHz; with
// cc_storage_movie_monitor(true) (peer_media.h) Core 0 feeds it into the engine's stream input
// (audio_thread.h, cc_audio_stream_write) every frame, ~50 ms ahead, so scrubbing is audible live.
// cc_storage_movie_assign bounces IN-OUT to a Groovebox track through the cached assign path.
// The path may be on a peer drive ("peer2:\1A2B3C4D.vob"): loading runs on the worker.
#ifndef CC_MOVIE_PLAYER_H
#define CC_MOVIE_PLAYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	CC_PS_PACK = 2048,
	CC_MOVIE_MAX_SPEED = 4, // full trigger = 4x
};

typedef struct {
	bool lpcm;            // a decodable LPCM stream was found
	uint8_t lpcm_stream;  // 0xA0..0xA7
	uint8_t channels;     // in the stream
	uint8_t bits;         // 16, 20, 24
	uint32_t rate;
	bool ac3, dts, mpeg_audio, video;
	uint32_t packs;
} cc_ps_info_t;

// Scans packs for streams. buf holds whole packs (or any MPEG-PS bytes).
bool cc_ps_probe(const uint8_t *buf, size_t len, cc_ps_info_t *info);

// Streaming LPCM extraction: feed whole packs; samples come out as host int16 (front pair).
typedef struct {
	uint8_t stream;
	uint8_t channels, out_channels;
	uint32_t rate;
	uint8_t carry[32];   // a sample frame split across two packets
	uint32_t carry_n;
} cc_lpcm_state_t;
void cc_lpcm_begin(cc_lpcm_state_t *s, const cc_ps_info_t *info);
// Returns frames appended to dst (at most max_frames).
uint32_t cc_lpcm_extract(cc_lpcm_state_t *s, const uint8_t *buf, size_t len, int16_t *dst, uint32_t max_frames);

typedef struct {
	int16_t *pcm;          // decoded window (interleaved)
	uint32_t cap_frames;
	uint32_t frames;
	uint32_t channels;     // 1 or 2
	uint32_t rate;
	double pos;            // playhead, frames
	float speed;           // current (slewed) speed; negative = reverse
	float target;          // from the triggers / play state
	bool playing;          // 1x when no trigger is held
	float fps;             // video frame rate for D-pad steps (29.97 NTSC, 25 PAL)
	uint32_t in, out;
	bool in_set, out_set;
	char name[64];
	char message[96];
} cc_movie_t;

void cc_movie_init(cc_movie_t *m, int16_t *buffer, uint32_t cap_samples);
// Uses already-decoded PCM (copied into the window).
bool cc_movie_set_pcm(cc_movie_t *m, const int16_t *pcm, uint32_t frames, uint32_t channels, uint32_t rate,
	const char *name);
// Decodes a .VOB/.MPG file's LPCM from start_seconds into the window. Synchronous (worker).
bool cc_movie_load_vob(cc_movie_t *m, const char *path, float start_seconds);
// Analog triggers 0..1: RT forward, LT reverse (both: they cancel). Response is squared, with a
// small dead zone, up to CC_MOVIE_MAX_SPEED.
void cc_movie_triggers(cc_movie_t *m, float lt, float rt);
void cc_movie_set_playing(cc_movie_t *m, bool playing);
void cc_movie_step(cc_movie_t *m, int32_t video_frames); // D-pad left/right
void cc_movie_seek(cc_movie_t *m, float seconds);
void cc_movie_mark_in(cc_movie_t *m);   // X
void cc_movie_mark_out(cc_movie_t *m);  // Y
// Renders `frames` stereo samples at out_rate (48000) from the playhead, advancing it. Real-time
// safe (no allocation, bounded work).
uint32_t cc_movie_render(cc_movie_t *m, int16_t *out_stereo, uint32_t frames, uint32_t out_rate);
// A: copies the IN-OUT slice into a sampler slot (Core 0). Reversed when OUT < IN.
bool cc_movie_bounce(cc_movie_t *m, uint32_t slot);
static inline float cc_movie_seconds(const cc_movie_t *m)
{
	return m->rate ? (float)(m->pos / m->rate) : 0.0f;
}

// Core 0 front end: one player using the sample-RAM movie window; loading runs on the worker.
cc_movie_t *cc_movie(void);
bool cc_movie_open(const char *path, float start_seconds);
bool cc_movie_busy(void);
bool cc_movie_poll(void); // true when a load finished

#endif
