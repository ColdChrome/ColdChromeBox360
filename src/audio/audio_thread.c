// ColdChromeBox360 - Core 1 real-time audio thread and engine (dsp_audio).
//
// REAL-TIME RULES for everything reachable from feeder_main()'s loop:
//   * no malloc/free/realloc/calloc, no printf/log, no file or network I/O, no locks, no syscalls
//     other than the xsdk audio wait itself;
//   * every loop is bounded by CC_AUDIO_BLOCK or CC_AUDIO_MAX_VOICES or a ring capacity.
// tests/host/test_audio.c renders thousands of blocks under a malloc trap to enforce the first.
#include "audio_thread.h"

#include <math.h>
#include <string.h>

#include "../core/cc_log.h"
#include "../core/cc_platform.h"
#include "../core/cc_spsc.h"
#include "../core/cc_thread.h"

#if CC_TARGET_XBOX360
#include "xsdk/audio.h"
#include "xsdk/kernel.h"
#endif

// --- Tables -----------------------------------------------------------------------------------

enum {
	SINE_BITS = 11,
	SINE_SIZE = 1 << SINE_BITS,
	SINE_SHIFT = 32 - SINE_BITS,
};

static float g_sine[SINE_SIZE + 1];
static uint32_t g_note_step[128];
static bool g_tables_ready;

static const float k_test_tone_hz = 440.0f;
static const float k_test_tone_gain = 0.25f; // -12 dBFS

static uint32_t hz_to_step(float hz)
{
	return (uint32_t)(hz / (float)CC_AUDIO_RATE * 4294967296.0);
}

void cc_audio_tables_init(void)
{
	if (g_tables_ready)
		return;
	for (uint32_t i = 0; i <= SINE_SIZE; i++)
		g_sine[i] = sinf(2.0f * (float)M_PI * (float)i / (float)SINE_SIZE);
	for (uint32_t n = 0; n < 128; n++)
		g_note_step[n] = hz_to_step(440.0f * powf(2.0f, ((float)n - 69.0f) / 12.0f));
	g_tables_ready = true;
}

static inline float sine_lookup(uint32_t phase)
{
	const uint32_t index = phase >> SINE_SHIFT;
	const float frac = (float)(phase & ((1u << SINE_SHIFT) - 1)) * (1.0f / (float)(1u << SINE_SHIFT));
	const float a = g_sine[index];
	return a + (g_sine[index + 1] - a) * frac;
}

static inline float wave_sample(uint8_t wave, uint32_t phase)
{
	const float unit = (float)phase * (1.0f / 4294967296.0f); // 0..1
	switch (wave) {
	case 1: // saw
		return 2.0f * unit - 1.0f;
	case 2: // square
		return unit < 0.5f ? 1.0f : -1.0f;
	case 3: // triangle
		return unit < 0.5f ? 4.0f * unit - 1.0f : 3.0f - 4.0f * unit;
	default:
		return sine_lookup(phase);
	}
}

// --- Engine -----------------------------------------------------------------------------------

static const float k_param_defaults[CC_AUDIO_PARAM_COUNT] = {
	[CC_AUDIO_PARAM_MASTER_GAIN] = 0.8f,
	[CC_AUDIO_PARAM_PREVIEW_DECAY] = 0.35f,
	[CC_AUDIO_PARAM_PREVIEW_WAVE] = 0.0f,
};
static const float k_param_min[CC_AUDIO_PARAM_COUNT] = { 0.0f, 0.02f, 0.0f };
static const float k_param_max[CC_AUDIO_PARAM_COUNT] = { 1.5f, 4.0f, 3.0f };

void cc_audio_engine_init(cc_audio_engine_t *engine)
{
	memset(engine, 0, sizeof *engine);
	memcpy(engine->params, k_param_defaults, sizeof engine->params);
}

static cc_voice_t *allocate_voice(cc_audio_engine_t *engine)
{
	cc_voice_t *oldest = &engine->voices[0];
	for (uint32_t i = 0; i < CC_AUDIO_MAX_VOICES; i++) {
		cc_voice_t *v = &engine->voices[i];
		if (!v->active)
			return v;
		if (v->age < oldest->age)
			oldest = v;
	}
	return oldest; // steal the oldest voice
}

static void note_on(cc_audio_engine_t *engine, const cc_audio_cmd_t *cmd)
{
	if (cmd->velocity == 0) {
		return;
	}
	cc_voice_t *v = allocate_voice(engine);
	const float decay_s = engine->params[CC_AUDIO_PARAM_PREVIEW_DECAY];
	v->active = true;
	v->track = cmd->track;
	v->note = cmd->note & 0x7F;
	v->wave = (uint8_t)engine->params[CC_AUDIO_PARAM_PREVIEW_WAVE];
	v->phase = 0;
	v->step = g_note_step[v->note];
	v->amp = 1.0f;
	// -60 dB over decay_s seconds.
	v->decay_mul = expf(logf(0.001f) / (decay_s * (float)CC_AUDIO_RATE));
	const float vel = (float)(cmd->velocity > 127 ? 127 : cmd->velocity) / 127.0f;
	v->gain = 0.3f * vel * vel;
	// Spread the 8 sequencer tracks across the stereo field, equal-power.
	const float pan = ((float)(cmd->track & 7) - 3.5f) / 3.5f * 0.6f; // -0.6..0.6
	const float angle = (pan + 1.0f) * 0.25f * (float)M_PI;
	v->pan_l = cosf(angle);
	v->pan_r = sinf(angle);
	v->age = ++engine->voice_clock;
}

void cc_audio_engine_command(cc_audio_engine_t *engine, const cc_audio_cmd_t *cmd)
{
	switch ((cc_audio_cmd_type_t)cmd->type) {
	case CC_AUDIO_CMD_NOTE_ON:
		note_on(engine, cmd);
		break;
	case CC_AUDIO_CMD_NOTE_OFF:
		for (uint32_t i = 0; i < CC_AUDIO_MAX_VOICES; i++) {
			cc_voice_t *v = &engine->voices[i];
			if (v->active && v->track == cmd->track && v->note == cmd->note) {
				// Fast release (~10 ms) rather than a click.
				v->decay_mul = 0.9857f;
			}
		}
		break;
	case CC_AUDIO_CMD_SET_PARAM:
		if (cmd->param < CC_AUDIO_PARAM_COUNT && isfinite(cmd->value)) {
			float value = cmd->value;
			if (value < k_param_min[cmd->param])
				value = k_param_min[cmd->param];
			if (value > k_param_max[cmd->param])
				value = k_param_max[cmd->param];
			engine->params[cmd->param] = value;
		}
		break;
	case CC_AUDIO_CMD_PANIC:
		for (uint32_t i = 0; i < CC_AUDIO_MAX_VOICES; i++)
			engine->voices[i].active = false;
		engine->test_tone = false;
		break;
	case CC_AUDIO_CMD_TEST_TONE:
		engine->test_tone = cmd->value != 0.0f;
		break;
	default:
		break;
	}
}

uint32_t cc_audio_engine_active_voices(const cc_audio_engine_t *engine)
{
	uint32_t n = 0;
	for (uint32_t i = 0; i < CC_AUDIO_MAX_VOICES; i++)
		n += engine->voices[i].active;
	return n;
}

static inline int16_t quantize(float x, uint32_t *clipped)
{
	float scaled = x * 32767.0f;
	if (scaled > 32767.0f) {
		(*clipped)++;
		scaled = 32767.0f;
	} else if (scaled < -32768.0f) {
		(*clipped)++;
		scaled = -32768.0f;
	}
	// Round half away from zero.
	return (int16_t)(scaled >= 0.0f ? scaled + 0.5f : scaled - 0.5f);
}

void cc_audio_engine_render_s16(cc_audio_engine_t *engine, int16_t *out, uint32_t frames)
{
	if (frames > CC_AUDIO_BLOCK)
		frames = CC_AUDIO_BLOCK;
	float *const bl = engine->bus_l;
	float *const br = engine->bus_r;
	memset(bl, 0, frames * sizeof *bl);
	memset(br, 0, frames * sizeof *br);

	for (uint32_t vi = 0; vi < CC_AUDIO_MAX_VOICES; vi++) {
		cc_voice_t *v = &engine->voices[vi];
		if (!v->active)
			continue;
		uint32_t phase = v->phase;
		float amp = v->amp;
		const float gl = v->gain * v->pan_l;
		const float gr = v->gain * v->pan_r;
		for (uint32_t i = 0; i < frames; i++) {
			const float s = wave_sample(v->wave, phase) * amp;
			bl[i] += s * gl;
			br[i] += s * gr;
			phase += v->step;
			amp *= v->decay_mul;
		}
		v->phase = phase;
		v->amp = amp;
		if (amp < 1.0e-4f)
			v->active = false;
	}

	if (engine->test_tone) {
		const uint32_t step = hz_to_step(k_test_tone_hz);
		for (uint32_t i = 0; i < frames; i++) {
			const float s = sine_lookup(engine->test_phase) * k_test_tone_gain;
			bl[i] += s;
			br[i] += s;
			engine->test_phase += step;
		}
	}

	const float master = engine->params[CC_AUDIO_PARAM_MASTER_GAIN];
	for (uint32_t i = 0; i < frames; i++) {
		out[2 * i] = quantize(bl[i] * master, &engine->clipped_samples);
		out[2 * i + 1] = quantize(br[i] * master, &engine->clipped_samples);
	}
}

void cc_audio_measure(const int16_t *in, uint32_t frames, cc_audio_meter_t *m)
{
	float pl = 0.0f, pr = 0.0f, sl = 0.0f, sr = 0.0f;
	for (uint32_t i = 0; i < frames; i++) {
		const float l = (float)in[2 * i] * (1.0f / 32768.0f);
		const float r = (float)in[2 * i + 1] * (1.0f / 32768.0f);
		const float al = fabsf(l), ar = fabsf(r);
		if (al > pl)
			pl = al;
		if (ar > pr)
			pr = ar;
		sl += l * l;
		sr += r * r;
	}
	m->peak_l = pl;
	m->peak_r = pr;
	m->rms_l = frames ? sqrtf(sl / (float)frames) : 0.0f;
	m->rms_r = frames ? sqrtf(sr / (float)frames) : 0.0f;
}

// --- Rings and thread -------------------------------------------------------------------------

static cc_spsc_t g_cmd_ring;
static cc_spsc_t g_meter_ring;
static CC_ALIGNED(CC_CACHE_LINE) cc_audio_cmd_t g_cmd_storage[CC_AUDIO_CMD_RING];
static CC_ALIGNED(CC_CACHE_LINE) cc_audio_meter_t g_meter_storage[CC_AUDIO_METER_RING];
static cc_audio_engine_t g_engine;
static CC_ALIGNED(CC_CACHE_LINE) int16_t g_block_s16[CC_AUDIO_BLOCK * 2];
static uint32_t g_cmd_dropped; // UI side only
static volatile bool g_running;

bool cc_audio_init(void)
{
	cc_audio_tables_init();
	cc_audio_engine_init(&g_engine);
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

bool cc_audio_note_on(uint8_t track, uint8_t note, uint8_t velocity)
{
	const cc_audio_cmd_t cmd = { .type = CC_AUDIO_CMD_NOTE_ON, .track = track, .note = note, .velocity = velocity };
	return cc_audio_send(&cmd);
}

bool cc_audio_set_param(cc_audio_param_t param, float value)
{
	const cc_audio_cmd_t cmd = { .type = CC_AUDIO_CMD_SET_PARAM, .param = (uint16_t)param, .value = value };
	return cc_audio_send(&cmd);
}

bool cc_audio_panic(void)
{
	const cc_audio_cmd_t cmd = { .type = CC_AUDIO_CMD_PANIC };
	return cc_audio_send(&cmd);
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

// One block: drain commands, render, meter. Shared by the console feeder and host tests.
static void process_block(uint32_t blocks, uint32_t meter_dropped, uint32_t driver_silent, uint64_t start_us,
	uint32_t *meter_dropped_out)
{
	cc_audio_cmd_t cmd;
	// Bounded: at most the ring's capacity per block.
	for (uint32_t n = 0; n < CC_AUDIO_CMD_RING && cc_spsc_pop(&g_cmd_ring, &cmd); n++)
		cc_audio_engine_command(&g_engine, &cmd);
	cc_audio_engine_render_s16(&g_engine, g_block_s16, CC_AUDIO_BLOCK);

	cc_audio_meter_t meter;
	memset(&meter, 0, sizeof meter);
	cc_audio_measure(g_block_s16, CC_AUDIO_BLOCK, &meter);
	const uint64_t elapsed = cc_time_us() - start_us;
	meter.dsp_load = (float)elapsed / (1.0e6f * (float)CC_AUDIO_BLOCK / (float)CC_AUDIO_RATE);
	meter.blocks_rendered = blocks;
	meter.active_voices = cc_audio_engine_active_voices(&g_engine);
	meter.meter_dropped = meter_dropped;
	meter.driver_silent = driver_silent;
	meter.clipped_samples = g_engine.clipped_samples;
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

void cc_audio_stop(void)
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

void cc_audio_stop(void)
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
