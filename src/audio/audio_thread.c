// ColdChromeBox360 - Core 1 real-time audio thread: rings, live engine, xsdk feeder (dsp_audio).
//
// REAL-TIME RULES for everything reachable from feeder_main()'s loop (and so from
// cc_engine_render, engine.c, and every instrument/FX module it calls):
//   * no malloc/free/realloc/calloc, no printf/log, no file or network I/O, no locks, no syscalls
//     other than the xsdk audio wait itself;
//   * every loop is bounded by CC_AUDIO_BLOCK, a voice/track count or a ring capacity.
// tests/host renders tens of thousands of blocks under a malloc trap to enforce the first.
#include "audio_thread.h"

#include <string.h>

#include "../core/cc_log.h"
#include "../core/cc_platform.h"
#include "../core/cc_spsc.h"
#include "../core/cc_thread.h"

#if CC_TARGET_XBOX360
#include "xsdk/audio.h"
#include "xsdk/kernel.h"
#endif

// --- Rings and thread -------------------------------------------------------------------------

static cc_spsc_t g_cmd_ring;
static cc_spsc_t g_meter_ring;
static CC_ALIGNED(CC_CACHE_LINE) cc_audio_cmd_t g_cmd_storage[CC_AUDIO_CMD_RING];
static CC_ALIGNED(CC_CACHE_LINE) cc_audio_meter_t g_meter_storage[CC_AUDIO_METER_RING];
static cc_engine_t g_engine;
static cc_audio_stream_t g_stream; // 512 KB: the live engine's stream input
// Rendered when the UI has not published a song yet (the exchange's slots are still zero), so
// auditions and the test tone work from the first frame.
static cc_song_t g_fallback_song;
static CC_ALIGNED(CC_CACHE_LINE) int16_t g_block_s16[CC_AUDIO_BLOCK * 2];
static uint32_t g_cmd_dropped; // UI side only
static volatile bool g_running;

bool cc_audio_init(void)
{
	cc_engine_init(&g_engine);
	g_engine.analysis = true; // spectrum + scope for the visualizer
	cc_audio_stream_init(&g_stream);
	cc_engine_set_stream(&g_engine, &g_stream);
	cc_song_init_default(&g_fallback_song);
	if (!cc_spsc_init(&g_cmd_ring, g_cmd_storage, CC_AUDIO_CMD_RING, sizeof(cc_audio_cmd_t)) ||
		!cc_spsc_init(&g_meter_ring, g_meter_storage, CC_AUDIO_METER_RING, sizeof(cc_audio_meter_t))) {
		CC_LOGE("audio", "ring init failed");
		return false;
	}
	g_cmd_dropped = 0;
	return true;
}

bool cc_audio_send(const cc_audio_cmd_t *cmd)
{
	if (cc_spsc_push(&g_cmd_ring, cmd))
		return true;
	g_cmd_dropped++;
	return false;
}

static bool send_simple(uint8_t type, uint8_t track, uint8_t note, uint8_t velocity, uint16_t param, float value,
	const void *ptr)
{
	const cc_audio_cmd_t cmd = {
		.type = type, .track = track, .note = note, .velocity = velocity, .param = param, .value = value, .ptr = ptr,
	};
	return cc_audio_send(&cmd);
}

bool cc_audio_play(cc_play_mode_t mode, uint32_t start)
{
	return send_simple(CC_AUDIO_CMD_PLAY, (uint8_t)mode, 0, 0, (uint16_t)start, 0.0f, NULL);
}

bool cc_audio_stop(void)
{
	return send_simple(CC_AUDIO_CMD_STOP, 0, 0, 0, 0, 0.0f, NULL);
}

bool cc_audio_set_live(const cc_live_t *live)
{
	return send_simple(CC_AUDIO_CMD_SET_LIVE, live->mute_mask, live->stutter, live->fill, 0, 0.0f, NULL);
}

bool cc_audio_audition(uint8_t track, uint8_t note, uint8_t velocity)
{
	return send_simple(CC_AUDIO_CMD_NOTE_ON, track, note, velocity, 0, 0.0f, NULL);
}

bool cc_audio_note_on(uint8_t track, uint8_t note, uint8_t velocity)
{
	return cc_audio_audition(track, note, velocity);
}

bool cc_audio_note_off(uint8_t track, uint8_t note)
{
	return send_simple(CC_AUDIO_CMD_NOTE_OFF, track, note, 0, 0, 0.0f, NULL);
}

bool cc_audio_set_param(cc_audio_param_t param, float value)
{
	return send_simple(CC_AUDIO_CMD_SET_PARAM, 0, 0, 0, (uint16_t)param, value, NULL);
}

bool cc_audio_set_sample(uint32_t slot, const cc_sample_t *sample)
{
	return send_simple(CC_AUDIO_CMD_SET_SAMPLE, 0, 0, 0, (uint16_t)slot, 0.0f, sample);
}

bool cc_audio_preview_slot(uint32_t slot)
{
	return send_simple(CC_AUDIO_CMD_PREVIEW, 0, 0, 0, (uint16_t)slot, 0.0f, NULL);
}

bool cc_audio_test_tone(bool on)
{
	return send_simple(CC_AUDIO_CMD_TEST_TONE, 0, 0, 0, 0, on ? 1.0f : 0.0f, NULL);
}

bool cc_audio_panic(void)
{
	return send_simple(CC_AUDIO_CMD_PANIC, 0, 0, 0, 0, 0.0f, NULL);
}

bool cc_audio_poll_meter(cc_audio_meter_t *out)
{
	bool any = false;
	cc_audio_meter_t m;
	while (cc_spsc_pop(&g_meter_ring, &m)) {
		*out = m;
		any = true;
	}
	if (any)
		out->cmd_dropped = g_cmd_dropped;
	return any;
}

// --- Stream input ring ----------------------------------------------------------------------------

void cc_audio_stream_init(cc_audio_stream_t *s)
{
	s->head = s->tail = s->discard_to = 0;
	s->underruns = s->frames_played = 0;
	s->level = 0.0f;
	s->was_full = false;
	s->gain = 1.0f;
}

static uint32_t stream_tail(const cc_audio_stream_t *s)
{
	const uint32_t tail = __atomic_load_n(&s->tail, __ATOMIC_ACQUIRE);
	const uint32_t disc = __atomic_load_n(&s->discard_to, __ATOMIC_ACQUIRE);
	return (int32_t)(disc - tail) > 0 ? disc : tail;
}

uint32_t cc_audio_stream_push(cc_audio_stream_t *s, const int16_t *stereo, uint32_t frames)
{
	const uint32_t head = s->head; // own index
	const uint32_t used = head - stream_tail(s);
	const uint32_t space = used >= CC_AUDIO_STREAM_FRAMES ? 0 : CC_AUDIO_STREAM_FRAMES - used;
	const uint32_t n = frames < space ? frames : space;
	const uint32_t at = head & (CC_AUDIO_STREAM_FRAMES - 1);
	const uint32_t first = n < CC_AUDIO_STREAM_FRAMES - at ? n : CC_AUDIO_STREAM_FRAMES - at;
	memcpy(&s->data[2 * at], stereo, (size_t)first * 2 * sizeof(int16_t));
	if (n > first)
		memcpy(&s->data[0], stereo + 2 * first, (size_t)(n - first) * 2 * sizeof(int16_t));
	__atomic_store_n(&s->head, head + n, __ATOMIC_RELEASE);
	return n;
}

void cc_audio_stream_discard(cc_audio_stream_t *s)
{
	__atomic_store_n(&s->discard_to, s->head, __ATOMIC_RELEASE);
}

uint32_t cc_audio_stream_buffered(const cc_audio_stream_t *s)
{
	const uint32_t tail = stream_tail(s);
	const uint32_t used = __atomic_load_n(&s->head, __ATOMIC_ACQUIRE) - tail;
	return used > CC_AUDIO_STREAM_FRAMES ? CC_AUDIO_STREAM_FRAMES : used;
}

uint32_t cc_audio_stream_free(const cc_audio_stream_t *s)
{
	return CC_AUDIO_STREAM_FRAMES - cc_audio_stream_buffered(s);
}

cc_audio_stream_t *cc_audio_stream(void)
{
	return &g_stream;
}

uint32_t cc_audio_stream_write(const int16_t *stereo, uint32_t frames)
{
	return cc_audio_stream_push(&g_stream, stereo, frames);
}

void cc_audio_stream_clear(void)
{
	cc_audio_stream_discard(&g_stream);
}

uint32_t cc_audio_stream_fill(void)
{
	return cc_audio_stream_buffered(&g_stream);
}

uint32_t cc_audio_stream_space(void)
{
	return cc_audio_stream_free(&g_stream);
}

void cc_audio_stream_set_gain(float gain)
{
	if (!(gain >= 0.0f))
		gain = 0.0f;
	if (gain > 2.0f)
		gain = 2.0f;
	__atomic_store(&g_stream.gain, &gain, __ATOMIC_RELAXED);
}

float cc_audio_stream_level(void)
{
	float v;
	__atomic_load(&g_stream.level, &v, __ATOMIC_RELAXED);
	return v;
}

uint32_t cc_audio_stream_underruns(void)
{
	return __atomic_load_n(&g_stream.underruns, __ATOMIC_RELAXED);
}

// One block: drain commands, render, meter. Shared by the console feeder and host tests.
static void process_block(uint32_t blocks, uint32_t meter_dropped, uint32_t driver_silent, uint64_t start_us,
	uint32_t *meter_dropped_out)
{
	cc_audio_cmd_t cmd;
	// Bounded: at most the ring's capacity per block.
	for (uint32_t n = 0; n < CC_AUDIO_CMD_RING && cc_spsc_pop(&g_cmd_ring, &cmd); n++)
		cc_engine_command(&g_engine, &cmd);
	const cc_song_t *song = cc_song_acquire();
	if (!song || !(song->bpm >= 1.0f))
		song = &g_fallback_song; // nothing published yet
	cc_engine_render(&g_engine, song, CC_AUDIO_BLOCK, g_block_s16, NULL);

	static cc_audio_meter_t meter; // 1.3 KB: kept off the feeder's stack
	memset(&meter, 0, sizeof meter);
	cc_audio_measure(g_block_s16, CC_AUDIO_BLOCK, &meter);
	cc_engine_fill_meter(&g_engine, &meter);
	const uint64_t elapsed = cc_time_us() - start_us;
	meter.dsp_load = (float)elapsed / (1.0e6f * (float)CC_AUDIO_BLOCK / (float)CC_AUDIO_RATE);
	meter.blocks_rendered = blocks;
	meter.meter_dropped = meter_dropped;
	meter.driver_silent = driver_silent;
	if (!cc_spsc_push(&g_meter_ring, &meter))
		*meter_dropped_out = meter_dropped + 1;
}

#if CC_TARGET_XBOX360

enum {
	FEED_WAIT_MS = 100,
	FEEDER_STACK_BYTES = 64 * 1024,
	JOIN_TIMEOUT_MS = 5000,
};

static const float k_s16_to_float = 1.0f / 32768.0f;
static cc_thread_t g_feeder;

static uint32_t feeder_main(void *context)
{
	CC_UNUSED(context);
	uint32_t blocks = 0;
	uint32_t meter_dropped = 0;
	while (g_running) {
		float *frame = NULL;
		const NTSTATUS status = xsdk_audio_next_frame(FEED_WAIT_MS, &frame);
		if (status == STATUS_IO_TIMEOUT)
			continue;
		if (status != STATUS_SUCCESS)
			break; // closed
		const uint64_t start = cc_time_us();
		XsdkAudioStats stats;
		xsdk_audio_stats(&stats);
		process_block(++blocks, meter_dropped, stats.silent, start, &meter_dropped);

		// Expand 16-bit interleaved stereo into xsdk's planar 6-channel float frame. Floats are in
		// the CPU's own (big-endian) order, which is what the driver expects (xsdk GUIDE.md, "Audio").
		float *const fl = frame + XSDK_AUDIO_FRONT_LEFT * XSDK_AUDIO_FRAME_SAMPLES;
		float *const fr = frame + XSDK_AUDIO_FRONT_RIGHT * XSDK_AUDIO_FRAME_SAMPLES;
		for (uint32_t i = 0; i < XSDK_AUDIO_FRAME_SAMPLES; i++) {
			fl[i] = (float)g_block_s16[2 * i] * k_s16_to_float;
			fr[i] = (float)g_block_s16[2 * i + 1] * k_s16_to_float;
		}
		// Slots are reused: write silence on the other four channels every time.
		for (uint32_t ch = XSDK_AUDIO_CENTER; ch < XSDK_AUDIO_CHANNELS; ch++)
			memset(frame + ch * XSDK_AUDIO_FRAME_SAMPLES, 0, XSDK_AUDIO_FRAME_SAMPLES * sizeof(float));
		xsdk_audio_queue_frame();
	}
	return 0;
}

CC_STATIC_ASSERT((int)CC_AUDIO_BLOCK == (int)XSDK_AUDIO_FRAME_SAMPLES, "engine block must match the xsdk frame");
CC_STATIC_ASSERT((int)CC_AUDIO_RATE == (int)XSDK_AUDIO_RATE_HZ, "engine rate must match the driver");

bool cc_audio_start(void)
{
	const NTSTATUS status = xsdk_audio_open(0);
	if (!NT_SUCCESS(status)) {
		CC_LOG_STATUS("audio", "xsdk_audio_open", status);
		return false;
	}
	g_running = true;
	if (!cc_thread_start(&g_feeder, "audio feeder", feeder_main, NULL, CC_HW_THREAD_AUDIO, CC_PRIORITY_AUDIO,
			FEEDER_STACK_BYTES)) {
		g_running = false;
		(void)xsdk_audio_close();
		return false;
	}
	XsdkAudioSpeakers speakers;
	if (NT_SUCCESS(xsdk_audio_speakers(&speakers)))
		CC_LOGI("audio", "dashboard output: %s", speakers == XSDK_AUDIO_SPEAKERS_SURROUND ? "5.1" : "stereo");
	return true;
}

void cc_audio_shutdown(void)
{
	if (!g_running)
		return;
	g_running = false;
	const NTSTATUS status = xsdk_audio_close();
	if (!NT_SUCCESS(status))
		CC_LOG_STATUS("audio", "xsdk_audio_close", status);
	cc_thread_join(&g_feeder, JOIN_TIMEOUT_MS);
	XsdkAudioStats stats;
	xsdk_audio_stats(&stats);
	CC_LOGI("audio", "played %u frames, %u silent, fewest queued %u, longest wait %u us", (unsigned)stats.played,
		(unsigned)stats.silent, (unsigned)stats.fewest_queued, (unsigned)stats.longest_wait_us);
}

#else // host: no driver; tests drive blocks directly.

bool cc_audio_start(void)
{
	g_running = true;
	return true;
}

void cc_audio_shutdown(void)
{
	g_running = false;
}

// Host-only hook for tests: renders one block exactly as the console feeder does.
void cc_audio_host_process_block(uint32_t block_index);
void cc_audio_host_process_block(uint32_t block_index)
{
	static uint32_t meter_dropped;
	process_block(block_index, meter_dropped, 0, cc_time_us(), &meter_dropped);
}

#endif
