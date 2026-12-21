// ColdChromeBox360 host unit tests: the platform-independent Phase 1 modules, built natively.
// Linked with --wrap=malloc/calloc/realloc/free so the audio tests can prove zero heap use.
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio/audio_thread.h"
#include "core/cc_endian.h"
#include "core/cc_pool.h"
#include "core/cc_spsc.h"
#include "input/controllers.h"
#include "ui/blades.h"
#include "ui/easing.h"
#include "ui/renderer.h"
#include "ui/theme.h"

// --- Allocation trap --------------------------------------------------------------------------
void *__real_malloc(size_t);
void *__real_calloc(size_t, size_t);
void *__real_realloc(void *, size_t);
void __real_free(void *);
static unsigned long g_allocs;
void *__wrap_malloc(size_t n)
{
	__atomic_add_fetch(&g_allocs, 1, __ATOMIC_RELAXED);
	return __real_malloc(n);
}
void *__wrap_calloc(size_t a, size_t b)
{
	__atomic_add_fetch(&g_allocs, 1, __ATOMIC_RELAXED);
	return __real_calloc(a, b);
}
void *__wrap_realloc(void *p, size_t n)
{
	__atomic_add_fetch(&g_allocs, 1, __ATOMIC_RELAXED);
	return __real_realloc(p, n);
}
void __wrap_free(void *p)
{
	if (p)
		__atomic_add_fetch(&g_allocs, 1, __ATOMIC_RELAXED);
	__real_free(p);
}

#include "test_harness.h"

int g_failed, g_passed;

unsigned long cc_test_heap_calls(void)
{
	return __atomic_load_n(&g_allocs, __ATOMIC_RELAXED);
}

// --- Endian -----------------------------------------------------------------------------------
static void test_endian(void)
{
	const uint8_t b[9] = { 0xEE, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08 };
	EXPECT(cc_rd_le16(b + 1) == 0x0201);
	EXPECT(cc_rd_be16(b + 1) == 0x0102);
	EXPECT(cc_rd_le32(b + 1) == 0x04030201u); // unaligned
	EXPECT(cc_rd_be32(b + 1) == 0x01020304u);
	EXPECT(cc_rd_le64(b + 1) == 0x0807060504030201ull);
	EXPECT(cc_rd_be64(b + 1) == 0x0102030405060708ull);
	uint8_t o[8];
	cc_wr_be32(o, 0x58333647u); // "X36G"
	EXPECT(memcmp(o, "X36G", 4) == 0);
	cc_wr_le32(o, CC_FOURCC('R', 'I', 'F', 'F'));
	EXPECT(memcmp(o, "FFIR", 4) == 0);
	cc_wr_le16(o, 0xBEEF);
	EXPECT(o[0] == 0xEF && o[1] == 0xBE);
	cc_wr_be64(o, 0x1122334455667788ull);
	EXPECT(o[0] == 0x11 && o[7] == 0x88);
	EXPECT(CC_BSWAP16(0x1234) == 0x3412);
	EXPECT(CC_BSWAP32(0x12345678u) == 0x78563412u);
	EXPECT(CC_BSWAP64(0x0102030405060708ull) == 0x0807060504030201ull);
	EXPECT(CC_LE32(CC_LE32(0xCAFEBABEu)) == 0xCAFEBABEu);
	// A RIFF/WAV fmt chunk parsed through the helpers.
	const uint8_t fmt[16] = { 0x01, 0x00, 0x02, 0x00, 0x80, 0xBB, 0x00, 0x00, 0x00, 0xEE, 0x02, 0x00, 0x04, 0x00,
		0x10, 0x00 };
	EXPECT(cc_rd_le16(fmt) == 1);
	EXPECT(cc_rd_le16(fmt + 2) == 2);
	EXPECT(cc_rd_le32(fmt + 4) == 48000);
	EXPECT(cc_rd_le32(fmt + 8) == 192000);
	EXPECT(cc_rd_le16(fmt + 14) == 16);
	const uint8_t pcm_le[4] = { 0x00, 0x80, 0xFF, 0x7F };
	int16_t pcm[2];
	cc_pcm16_le_to_host(pcm, pcm_le, 2);
	EXPECT(pcm[0] == -32768 && pcm[1] == 32767);
	uint8_t back[4];
	cc_pcm16_host_to_le(back, pcm, 2);
	EXPECT(memcmp(back, pcm_le, 4) == 0);
	uint8_t f[4];
	cc_wr_be_f32(f, 1.0f);
	EXPECT(f[0] == 0x3F && f[1] == 0x80 && cc_rd_be_f32(f) == 1.0f);
	cc_wr_le_f32(f, -2.5f);
	EXPECT(cc_rd_le_f32(f) == -2.5f);
}

// --- SPSC -------------------------------------------------------------------------------------
enum { STRESS_COUNT = 2000000 };
static cc_spsc_t g_stress_q;
static uint32_t g_stress_storage[256];

static void *stress_producer(void *arg)
{
	(void)arg;
	for (uint32_t i = 0; i < STRESS_COUNT;) {
		if (cc_spsc_push(&g_stress_q, &i))
			i++;
	}
	return NULL;
}

static void test_spsc(void)
{
	uint64_t storage[4];
	cc_spsc_t q;
	EXPECT(!cc_spsc_init(&q, storage, 3, 8)); // not a power of two
	EXPECT(cc_spsc_init(&q, storage, 4, 8));
	for (uint64_t i = 0; i < 4; i++)
		EXPECT(cc_spsc_push(&q, &i));
	uint64_t v = 7;
	EXPECT(!cc_spsc_push(&q, &v));
	EXPECT(cc_spsc_count(&q) == 4);
	for (uint64_t i = 0; i < 4; i++) {
		EXPECT(cc_spsc_pop(&q, &v));
		EXPECT(v == i);
	}
	EXPECT(!cc_spsc_pop(&q, &v));
	// Wrap-around across the 32-bit index boundary.
	q.head = q.tail = 0xFFFFFFFEu;
	for (uint64_t i = 0; i < 4; i++)
		EXPECT(cc_spsc_push(&q, &i));
	for (uint64_t i = 0; i < 4; i++) {
		EXPECT(cc_spsc_pop(&q, &v));
		EXPECT(v == i);
	}

	// Two-thread stress: every value arrives exactly once, in order.
	EXPECT(cc_spsc_init(&g_stress_q, g_stress_storage, 256, sizeof(uint32_t)));
	pthread_t producer;
	pthread_create(&producer, NULL, stress_producer, NULL);
	uint32_t expected = 0;
	bool in_order = true;
	while (expected < STRESS_COUNT) {
		uint32_t got;
		if (cc_spsc_pop(&g_stress_q, &got)) {
			if (got != expected)
				in_order = false;
			expected++;
		}
	}
	pthread_join(producer, NULL);
	EXPECT(in_order);
	EXPECT(expected == STRESS_COUNT);
}

// --- Pools ------------------------------------------------------------------------------------
static void test_pools(void)
{
	static uint8_t mem[1024];
	cc_arena_t a;
	cc_arena_init(&a, "test", mem, sizeof mem);
	uint8_t *p1 = cc_arena_alloc(&a, 10, 1);
	uint8_t *p2 = cc_arena_alloc(&a, 16, 64);
	EXPECT(p1 == mem);
	EXPECT(p2 && ((uintptr_t)p2 & 63) == 0);
	const size_t mark = cc_arena_mark(&a);
	EXPECT(cc_arena_alloc(&a, 2000, 1) == NULL);
	EXPECT(cc_arena_alloc(&a, 100, 3) == NULL); // bad alignment
	cc_arena_reset_to(&a, mark);
	EXPECT(cc_arena_mark(&a) == mark);

	static uint8_t blocks[8 * 32];
	static uint32_t links[8];
	cc_block_pool_t bp;
	EXPECT(cc_block_pool_init(&bp, blocks, 32, 8, links));
	void *got[9];
	for (int i = 0; i < 8; i++)
		got[i] = cc_block_pool_alloc(&bp);
	got[8] = cc_block_pool_alloc(&bp);
	EXPECT(got[8] == NULL);
	bool distinct = true;
	for (int i = 0; i < 8; i++)
		for (int j = i + 1; j < 8; j++)
			if (got[i] == got[j] || !got[i])
				distinct = false;
	EXPECT(distinct);
	EXPECT(bp.in_use == 8);
	cc_block_pool_free(&bp, got[3]);
	EXPECT(cc_block_pool_alloc(&bp) == got[3]);
	for (int i = 0; i < 8; i++)
		cc_block_pool_free(&bp, got[i]);
	EXPECT(bp.in_use == 0);
}

// --- Audio ------------------------------------------------------------------------------------
// (The instrument/engine suite is tests/host/test_dsp_audio.c; these cover the Phase 1 contract
// on the Phase 2 engine: silence, test tone, panic, auditions, parameter clamps, meter, and the
// feeder path under the allocation trap.)
void cc_audio_host_process_block(uint32_t block_index);

static void test_audio_engine(void)
{
	static cc_engine_t e; // static: engines live in pools, never on small stacks
	static cc_song_t song;
	static int16_t out[CC_AUDIO_BLOCK * 2];
	cc_song_init_default(&song);
	cc_engine_init(&e);
	cc_engine_render(&e, &song, CC_AUDIO_BLOCK, out, NULL);
	bool silent = true;
	for (int i = 0; i < CC_AUDIO_BLOCK * 2; i++)
		silent = silent && out[i] == 0;
	EXPECT(silent);

	// Test tone: 440 Hz at -12 dBFS after the master section -> peak 0.25 FS; stereo identical.
	const cc_audio_cmd_t tone = { .type = CC_AUDIO_CMD_TEST_TONE, .value = 1.0f };
	cc_engine_command(&e, &tone);
	int crossings = 0;
	int16_t peak = 0;
	bool identical = true;
	for (int b = 0; b < 375; b++) { // 2 s
		cc_engine_render(&e, &song, CC_AUDIO_BLOCK, out, NULL);
		for (int i = 1; i < CC_AUDIO_BLOCK; i++) {
			if (out[2 * (i - 1)] < 0 && out[2 * i] >= 0)
				crossings++;
			if (out[2 * i] > peak)
				peak = out[2 * i];
			identical = identical && out[2 * i] == out[2 * i + 1];
		}
	}
	EXPECT(crossings >= 878 && crossings <= 882); // 440 Hz over 2 s, minus block-boundary misses
	EXPECT(peak > 8100 && peak < 8250);           // 0.25 * 32767 = 8192
	EXPECT(identical);

	// Panic silences immediately.
	const cc_audio_cmd_t panic = { .type = CC_AUDIO_CMD_PANIC };
	cc_engine_command(&e, &panic);
	cc_engine_render(&e, &song, CC_AUDIO_BLOCK, out, NULL);
	EXPECT(out[0] == 0 && out[CC_AUDIO_BLOCK] == 0);

	// Auditions on every track allocate voices, stay within the voice budget, and all decay
	// and free themselves (the melodic auditions hold for 0.35 s, then release).
	for (int n = 0; n < CC_AUDIO_MAX_VOICES + 5; n++) {
		const cc_audio_cmd_t on = { .type = CC_AUDIO_CMD_NOTE_ON, .track = (uint8_t)(n & 7), .note = (uint8_t)(48 + n),
			.velocity = 100 };
		cc_engine_command(&e, &on);
	}
	cc_engine_render(&e, &song, CC_AUDIO_BLOCK, out, NULL);
	const uint32_t voices = cc_engine_active_voices(&e);
	EXPECT(voices >= 8 && voices <= CC_AUDIO_MAX_VOICES);
	for (int b = 0; b < 1200; b++) // 6.4 s: longer than every default decay and release
		cc_engine_render(&e, &song, CC_AUDIO_BLOCK, out, NULL);
	EXPECT(cc_engine_active_voices(&e) == 0);

	// Parameters clamp; NaN is ignored; unknown parameters are harmless.
	const cc_audio_cmd_t gain = { .type = CC_AUDIO_CMD_SET_PARAM, .param = CC_AUDIO_PARAM_MASTER_GAIN, .value = 99.0f };
	cc_engine_command(&e, &gain);
	EXPECT(e.output_gain == 1.5f);
	const cc_audio_cmd_t nan = { .type = CC_AUDIO_CMD_SET_PARAM, .param = CC_AUDIO_PARAM_MASTER_GAIN, .value = NAN };
	cc_engine_command(&e, &nan);
	EXPECT(e.output_gain == 1.5f);
	const cc_audio_cmd_t bad = { .type = CC_AUDIO_CMD_SET_PARAM, .param = 200, .value = 1.0f };
	cc_engine_command(&e, &bad); // must not write out of bounds

	// Clipping is counted, and samples stay on the rails.
	e.clipped_samples = 0;
	song.master_volume = 1.5f;
	for (int t = 0; t < CC_TRACKS; t++)
		song.tracks[t].volume = 1.5f;
	for (int t = 0; t < 5; t++) {
		const cc_audio_cmd_t on = { .type = CC_AUDIO_CMD_NOTE_ON, .track = (uint8_t)t, .note = 36, .velocity = 127 };
		cc_engine_command(&e, &on);
	}
	cc_engine_render(&e, &song, CC_AUDIO_BLOCK, out, NULL);
	cc_engine_render(&e, &song, CC_AUDIO_BLOCK, out, NULL);
	EXPECT(e.clipped_samples > 0);

	// Meter.
	cc_audio_meter_t m;
	memset(&m, 0, sizeof m);
	static int16_t full[CC_AUDIO_BLOCK * 2];
	for (int i = 0; i < CC_AUDIO_BLOCK; i++) {
		full[2 * i] = 16384;
		full[2 * i + 1] = -16384;
	}
	cc_audio_measure(full, CC_AUDIO_BLOCK, &m);
	EXPECT(fabsf(m.peak_l - 0.5f) < 1e-4f && fabsf(m.rms_r - 0.5f) < 1e-4f);
}

static void test_audio_zero_alloc(void)
{
	EXPECT(cc_audio_init());
	EXPECT(cc_audio_start());
	// Warm up once (first-touch of statics), then count.
	cc_audio_host_process_block(0);
	const unsigned long before = __atomic_load_n(&g_allocs, __ATOMIC_RELAXED);
	static cc_audio_meter_t m;
	for (uint32_t b = 1; b <= 20000; b++) { // ~107 s of audio
		if (b % 3 == 0)
			cc_audio_note_on((uint8_t)(b & 7), (uint8_t)(36 + b % 48), (uint8_t)(1 + b % 127));
		if (b % 7 == 0)
			cc_audio_note_off((uint8_t)(b & 7), (uint8_t)(36 + (b - 4) % 48));
		if (b % 97 == 0)
			cc_audio_set_param(CC_AUDIO_PARAM_MASTER_GAIN, (float)(b % 4) * 0.4f);
		if (b % 1000 == 0)
			cc_audio_test_tone(((b / 1000) & 1) != 0);
		if (b % 2500 == 0)
			cc_audio_play((cc_play_mode_t)(1 + (b / 2500) % 2), 0);
		if (b % 3300 == 0)
			cc_audio_stop();
		if (b % 1700 == 0) {
			const cc_live_t live = { .mute_mask = (uint8_t)b, .stutter = (uint8_t)(b % 5), .fill = (uint8_t)(b & 1) };
			cc_audio_set_live(&live);
		}
		if (b % 5000 == 0)
			cc_audio_panic();
		cc_audio_host_process_block(b);
		cc_audio_poll_meter(&m);
	}
	const unsigned long after = __atomic_load_n(&g_allocs, __ATOMIC_RELAXED);
	EXPECT(after == before);
	if (after != before)
		fprintf(stderr, "  audio path made %lu heap calls\n", after - before);
	EXPECT(m.blocks_rendered == 20000);
	EXPECT(m.meter_dropped == 0);
	cc_audio_shutdown();
}

// --- Input ------------------------------------------------------------------------------------
static void test_input(void)
{
	cc_stick_t s = cc_stick_normalize(5000, 0, CC_LS_DEADZONE);
	EXPECT(s.x == 0.0f && s.y == 0.0f);
	s = cc_stick_normalize(32767, 0, CC_LS_DEADZONE);
	EXPECT(fabsf(s.x - 1.0f) < 1e-4f);
	s = cc_stick_normalize(-32768, -32768, CC_LS_DEADZONE);
	EXPECT(s.x >= -1.0f && s.y >= -1.0f && s.x < -0.6f);

	cc_pad_state_t pad;
	memset(&pad, 0, sizeof pad);
	cc_xinput_raw_t raw;
	memset(&raw, 0, sizeof raw);
	raw.buttons = 0x1000 | 0x0200; // A + RB
	raw.right_trigger = 255;
	cc_pad_apply_xinput(&pad, &raw, true);
	EXPECT(pad.connected && pad.source == CC_PAD_SOURCE_XINPUT);
	EXPECT(cc_pad_pressed(&pad, CC_BTN_A) && cc_pad_pressed(&pad, CC_BTN_RB) && cc_pad_held(&pad, CC_BTN_RT));
	EXPECT(pad.rt == 1.0f);
	cc_pad_apply_xinput(&pad, &raw, true);
	EXPECT(!cc_pad_pressed(&pad, CC_BTN_A) && cc_pad_held(&pad, CC_BTN_A));
	raw.buttons = 0;
	cc_pad_apply_xinput(&pad, &raw, true);
	EXPECT(pad.released & CC_BTN_A);
	// Auto-repeat is time based: press, first repeat after CC_REPEAT_DELAY_MS, then every
	// CC_REPEAT_RATE_MS - the same at 60 Hz and at 30 Hz.
	for (int hz = 60; hz >= 30; hz -= 30) {
		const uint64_t frame_us = 1000000u / (uint64_t)hz;
		uint64_t t = 1000000;
		raw.buttons = 0;
		cc_pad_apply_xinput_at(&pad, &raw, true, t);
		raw.buttons = 0x0008; // right
		int repeats = 0, all = 0;
		const uint64_t end = t + (CC_REPEAT_DELAY_MS + 4 * CC_REPEAT_RATE_MS) * 1000u + frame_us / 2;
		for (t += frame_us; t <= end; t += frame_us) {
			cc_pad_apply_xinput_at(&pad, &raw, true, t);
			repeats += (pad.repeat & CC_BTN_DPAD_RIGHT) != 0;
			all += cc_pad_repeated(&pad, CC_BTN_DPAD_RIGHT);
		}
		EXPECT(repeats == 1 + 4 + 1 || repeats == 1 + 4); // press + repeats at 300, 360, 420, 480 (540 at the edge)
		EXPECT(all == repeats);
		EXPECT(cc_pad_held_ms(&pad, CC_BTN_DPAD_RIGHT) >= CC_REPEAT_DELAY_MS + 4 * CC_REPEAT_RATE_MS - 80);
	}
	// Any button can repeat through repeat_all; only the mask (D-pad by default) goes into repeat.
	{
		uint64_t t = 5000000;
		raw.buttons = 0;
		cc_pad_apply_xinput_at(&pad, &raw, true, t);
		raw.buttons = 0x0200; // RB
		int rb_all = 0, rb_masked = 0;
		for (int i = 0; i <= 30; i++, t += 16667) { // 0.5 s at 60 Hz
			cc_pad_apply_xinput_at(&pad, &raw, true, t);
			rb_all += cc_pad_repeated(&pad, CC_BTN_RB);
			rb_masked += (pad.repeat & CC_BTN_RB) != 0;
		}
		EXPECT(rb_masked == 1 && rb_all >= 1 + 3);
		// A 250 ms hitch gives one pulse, not four.
		const int before = rb_all;
		t += 250000;
		cc_pad_apply_xinput_at(&pad, &raw, true, t);
		EXPECT(pad.repeat_all & CC_BTN_RB);
		t += 16667;
		cc_pad_apply_xinput_at(&pad, &raw, true, t);
		EXPECT(!(pad.repeat_all & CC_BTN_RB) && before > 0);
		cc_input_set_repeat_mask(CC_REPEAT_DEFAULT_MASK | CC_BTN_RB);
		t += 60000;
		cc_pad_apply_xinput_at(&pad, &raw, true, t);
		EXPECT(pad.repeat & CC_BTN_RB);
		cc_input_set_repeat_mask(CC_REPEAT_DEFAULT_MASK);
		raw.buttons = 0x0008;
		cc_pad_apply_xinput_at(&pad, &raw, true, t + 16667);
	}
	cc_pad_apply_xinput(&pad, &raw, false);
	EXPECT(!pad.connected && pad.buttons == 0 && (pad.released & CC_BTN_DPAD_RIGHT));
}

// --- Theme and easing -------------------------------------------------------------------------
static void test_theme(void)
{
	EXPECT(cc_ease_out(0.0f) == 0.0f && cc_ease_out(1.0f) == 1.0f && fabsf(cc_ease_out(0.5f) - 0.75f) < 1e-6f);
	EXPECT(cc_ease_out_cubic(0.5f) > cc_ease_out(0.5f));
	EXPECT(cc_ease_out(2.0f) == 1.0f && cc_ease_out(-1.0f) == 0.0f);

	const cc_theme_t *light = cc_theme_palette(CC_THEME_LIGHT);
	const cc_theme_t *dark = cc_theme_palette(CC_THEME_DARK);
	EXPECT(cc_color_argb(light->accent_lime) == 0xFF7CC818u);
	EXPECT(cc_color_argb(light->accent_cyan) == 0xFF2CD4E8u);
	EXPECT(cc_color_argb(dark->accent_lime) == 0xFF8EFF1Au);
	EXPECT(cc_color_argb(dark->accent_cyan) == 0xFF00F0FFu);
	EXPECT(cc_color_argb(dark->accent_amber) == 0xFFFFA826u);
	EXPECT(cc_color_argb(dark->glass_border) == 0xFF3A424Fu);
	EXPECT((cc_color_argb(dark->glass_top) & 0xFFFFFFu) == 0x1E242Eu && fabsf(dark->glass_top.a - 0.82f) < 1e-6f);

	cc_theme_init(CC_THEME_LIGHT);
	EXPECT(cc_color_argb(cc_theme()->accent_lime) == 0xFF7CC818u);
	cc_theme_toggle();
	cc_theme_update(CC_THEME_FADE_SECONDS * 0.5f);
	const uint32_t mid = cc_color_argb(cc_theme()->accent_lime);
	EXPECT(mid != 0xFF7CC818u && mid != 0xFF8EFF1Au); // mid-fade: neither palette
	cc_theme_update(CC_THEME_FADE_SECONDS);
	EXPECT(cc_color_argb(cc_theme()->accent_lime) == 0xFF8EFF1Au);
	EXPECT(cc_theme_blend() == 1.0f);
	// Reversal mid-fade goes back smoothly without snapping.
	cc_theme_toggle();
	cc_theme_update(CC_THEME_FADE_SECONDS * 0.25f);
	EXPECT(cc_theme_blend() > 0.7f && cc_theme_blend() < 0.8f);
}

// --- UI smoke: a full blades frame tessellates within budget in both themes -----------------
static void test_blades_frame(void)
{
	static cc_ui_t ui;
	cc_theme_init(CC_THEME_LIGHT);
	cc_blades_init(&ui);
	EXPECT(ui.view == CC_VIEW_SEQUENCER);
	cc_pad_state_t pad;
	memset(&pad, 0, sizeof pad);
	cc_xinput_raw_t raw;
	memset(&raw, 0, sizeof raw);
	raw.buttons = 0x0200; // RB
	cc_pad_apply_xinput(&pad, &raw, true);
	cc_blades_input(&ui, &pad);
	EXPECT(ui.view == CC_VIEW_DRUM_SYNTHS && ui.trans_t == 0.0f);
	cc_blades_update(&ui, 2.0f, NULL);
	EXPECT(ui.trans_t == 1.0f);
	raw.buttons = 0;
	cc_pad_apply_xinput(&pad, &raw, true);
	cc_blades_input(&ui, &pad);
	raw.buttons = 0x0100; // LB
	cc_pad_apply_xinput(&pad, &raw, true);
	cc_blades_input(&ui, &pad);
	EXPECT(ui.view == CC_VIEW_SEQUENCER);
	for (int theme = 0; theme < 2; theme++) {
		cc_theme_init(theme ? CC_THEME_DARK : CC_THEME_LIGHT);
		for (int v = 0; v < CC_VIEW_COUNT; v++) {
			cc_blades_show(&ui, (cc_view_t)v);
			ui.prev_view = (cc_view_t)((v + 1) % CC_VIEW_COUNT);
			ui.transition = CC_TRANS_SLIDE;
			ui.trans_t = 0.5f;
			cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
			cc_blades_draw(&ui);
			cc_r_end_frame();
			const cc_r_stats_t *st = cc_r_stats();
			EXPECT(st->overflows == 0);
			EXPECT(st->vertices > 1000 && st->vertices < CC_R_MAX_VERTICES);
			EXPECT(st->glyphs > 20);
		}
	}
	// Exit chord: Back + Start opens the "Exit?" dialog (the song isn't autosaved); A confirms.
	raw.buttons = 0x0020 | 0x0010;
	cc_pad_apply_xinput(&pad, &raw, true);
	EXPECT(!cc_blades_input(&ui, &pad));
	raw.buttons = 0;
	cc_pad_apply_xinput(&pad, &raw, true);
	EXPECT(!cc_blades_input(&ui, &pad));
	raw.buttons = 0x1000; // A
	cc_pad_apply_xinput(&pad, &raw, true);
	EXPECT(cc_blades_input(&ui, &pad));
}

int main(void)
{
	RUN(test_endian);
	RUN(test_spsc);
	RUN(test_pools);
	RUN(test_audio_engine);
	RUN(test_audio_zero_alloc);
	RUN(test_input);
	RUN(test_theme);
	RUN(test_blades_frame);
	// Role suites (each tests/host/test_<role>.c defines one; missing ones are skipped).
	if (test_suite_seq_theory)
		RUN(test_suite_seq_theory);
	if (test_suite_dsp_audio)
		RUN(test_suite_dsp_audio);
	if (test_suite_storage_crate)
		RUN(test_suite_storage_crate);
	if (test_suite_ui_blades)
		RUN(test_suite_ui_blades);
	if (test_suite_io_net)
		RUN(test_suite_io_net);
	if (test_suite_integration)
		RUN(test_suite_integration);
	fprintf(stderr, "\n%d checks passed, %d failed\n", g_passed, g_failed);
	return g_failed ? 1 : 0;
}
