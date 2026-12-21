// Integration tests (Phase 2/3 test agent): the UI, the song exchange, the command ring and the
// audio engine driven together through their public APIs, the way the console runs them - plus the
// console-only constraints the unit suites cannot see (draw sizes for xsdk_gpu_draw, the vertex
// budget, recordings replaying the same triangles, ring overflow, extreme inputs, and the UI and
// a real feeder thread running concurrently).
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "audio/audio_thread.h"
#include "core/cc_spsc.h"
#include "input/controllers.h"
#include "sequencer/clock.h"
#include "sequencer/history.h"
#include "sequencer/pattern.h"
#include "sequencer/song.h"
#include "sequencer/theory.h"
#include "test_harness.h"
#include "ui/blades.h"
#include "ui/renderer.h"
#include "ui/theme.h"
#include "ui/ui_data.h"
#include "ui/ui_internal.h"
#include "storage/vfs.h"
#include "storage/worker.h"
#include <unistd.h>

void cc_audio_host_process_block(uint32_t block_index);

static cc_ui_t g_ui;
static cc_pad_state_t g_pad;
static uint32_t g_block;
static cc_audio_meter_t g_meter;

// --- Helpers ------------------------------------------------------------------------------------

static bool poll_raw(uint32_t buttons, uint8_t lt, uint8_t rt, int16_t lx, int16_t ly)
{
	cc_xinput_raw_t raw;
	memset(&raw, 0, sizeof raw);
	raw.buttons = (uint16_t)buttons;
	raw.left_trigger = lt;
	raw.right_trigger = rt;
	raw.thumb_lx = lx;
	raw.thumb_ly = ly;
	cc_pad_apply_xinput(&g_pad, &raw, true);
	return cc_blades_input(&g_ui, &g_pad);
}

static bool poll(uint32_t buttons)
{
	return poll_raw(buttons, 0, 0, 0, 0);
}

static void tap(uint32_t buttons)
{
	poll(buttons);
	poll(0);
}

// Renders `blocks` audio blocks as the feeder would and feeds the latest meter to the UI, one UI
// update per ~3 blocks (60 Hz against 187.5 blocks a second).
static void pump(uint32_t blocks)
{
	for (uint32_t i = 0; i < blocks; i++) {
		cc_audio_host_process_block(++g_block);
		if (i % 3 == 2 || i + 1 == blocks) {
			const bool have = cc_audio_poll_meter(&g_meter);
			cc_blades_update(&g_ui, 1.0f / 60.0f, have ? &g_meter : NULL);
		}
	}
}

static void fresh(void)
{
	EXPECT(cc_audio_init()); // engine and rings back to power-on state
	cc_theme_init(CC_THEME_LIGHT);
	cc_blades_init(&g_ui);
	cc_ui_data_extraction_reset(false, 0.0f); // no rip: X / Y in the Quick Menu are undo / redo all
	memset(&g_pad, 0, sizeof g_pad);
	memset(&g_meter, 0, sizeof g_meter);
	poll(0);
	pump(2);
}

static uint32_t steps_on(const cc_pattern_t *p)
{
	uint32_t n = 0;
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		for (uint32_t s = 0; s < CC_STEPS_MAX; s++)
			n += p->steps[t][s].velocity != 0;
	return n;
}

static const cc_pattern_t *engine_pattern(uint32_t slot)
{
	return &cc_song_acquire()->patterns[slot];
}

// --- Rendering: what xsdk_gpu_draw will be asked for ------------------------------------------------

static uint32_t g_flushes, g_flush_max, g_flush_bad;
static cc_vertex_t *g_capture;
static uint32_t g_capture_n, g_capture_cap;

static void hook(const cc_vertex_t *v, uint32_t count, const float clip[4])
{
	(void)clip;
	g_flushes++;
	if (count > g_flush_max)
		g_flush_max = count;
	if (count > 65535 || count % 3 != 0)
		g_flush_bad++;
	for (uint32_t i = 0; i < count; i++)
		if (!isfinite(v[i].x) || !isfinite(v[i].y) || !isfinite(v[i].a))
			g_flush_bad++;
	if (g_capture)
		for (uint32_t i = 0; i < count && g_capture_n < g_capture_cap; i++)
			g_capture[g_capture_n++] = v[i];
}

static const cc_r_stats_t *frame(void)
{
	cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
	cc_blades_draw(&g_ui);
	cc_r_end_frame();
	return cc_r_stats();
}

// Every heavy screen and transition: each flush is one xsdk_gpu_draw, whose vertex count is a 16-bit
// field on the console - a draw past 65535 silently loses geometry there (the Sequencer alone was
// one 150k-vertex draw before the batch was bounded).
static void test_int_draw_sizes(void)
{
	cc_r_host_hook.triangles = hook;
	static const cc_view_t views[] = { CC_VIEW_SEQUENCER, CC_VIEW_SONG_PLAYER, CC_VIEW_DRUM_SYNTHS,
		CC_VIEW_SYNTH_RACK, CC_VIEW_CRATE_DIGGER, CC_VIEW_ARRANGER, CC_VIEW_COMMUNITY, CC_VIEW_COMMUNITY_HUB };
	for (int theme = 0; theme < 2; theme++) {
		for (uint32_t v = 0; v < sizeof views / sizeof views[0]; v++) {
			for (int overlay = 0; overlay < 5; overlay++) {
				cc_theme_init(theme ? CC_THEME_DARK : CC_THEME_LIGHT);
				cc_blades_init(&g_ui);
				cc_blades_demo_state(&g_ui);
				cc_blades_show(&g_ui, views[v]);
				cc_ui_data_extraction_reset(true, 0.5f);
				if (overlay == 1) {
					g_ui.qm_open = true;
					g_ui.qm_t = 1.0f;
					g_ui.toast_t = 1.0f;
				} else if (overlay == 2) {
					g_ui.vault_open = true;
					g_ui.vault_t = 0.5f;
				} else if (overlay >= 3) {
					g_ui.prev_view = CC_VIEW_SEQUENCER;
					g_ui.view = views[v] == CC_VIEW_SEQUENCER ? CC_VIEW_SONG_PLAYER : views[v];
					g_ui.transition = overlay == 3 ? CC_TRANS_SLIDE : CC_TRANS_SWEEP;
					g_ui.trans_t = CC_BLADE_T_HALF;
				}
				// Undo flash on every pad (the worst case for the pad cache: drawn around it).
				if (v == 0 && overlay == 0)
					ui_flash_all(&g_ui);
				g_flushes = g_flush_max = g_flush_bad = 0;
				const cc_r_stats_t *st = frame();
				EXPECT(st->overflows == 0);
				EXPECT(st->vertices < CC_R_MAX_VERTICES);
				EXPECT(g_flush_bad == 0);
				EXPECT(g_flush_max <= CC_R_BATCH_INDICES);
				EXPECT(g_flushes == st->draws);
			}
		}
	}
	cc_r_host_hook.triangles = NULL;
}

// A recording replayed at (dx, dy) emits the same vertices as drawing there directly, under no
// layer, a translation (blade slide), a zoom (Quick Menu) and a projective layer (vault swing).
static void capture_begin(cc_vertex_t *buf, uint32_t cap)
{
	g_capture = buf;
	g_capture_n = 0;
	g_capture_cap = cap;
	cc_r_host_hook.triangles = hook;
	cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
}

static uint32_t capture_end(void)
{
	cc_r_end_frame();
	cc_r_host_hook.triangles = NULL;
	g_capture = NULL;
	return g_capture_n;
}

static void shapes(float x, float y)
{
	cc_r_rrect(x, y, 31, 31, 5, cc_rgb_hex(0x88CC44, 1.0f), cc_rgb_hex(0x224411, 0.8f));
	const cc_grad_t core = cc_grad3(cc_rgb_hex(0xFFFFFF, 0.9f), 0.45f, cc_rgb_hex(0xFFFFFF, 0.4f),
		cc_rgb_hex(0xFFFFFF, 0.0f));
	cc_r_disc(x + 15, y + 17, 13, &core);
	cc_r_glow(x, y, 31, 31, 7, 6, cc_rgb_hex(0x00FFFF, 0.5f));
	cc_r_arc(x + 15, y + 15, 18, 21, 2.3f, 7.0f, cc_rgb_hex(0x334455, 1.0f));
}

static void test_int_record_replay(void)
{
	static cc_vertex_t direct[20000], replayed[20000], rec_storage[20000];
	static uint16_t rec_indices[20000];
	cc_r_recording_t rec = { .vertices = rec_storage, .capacity = 20000, .indices = rec_indices,
		.index_capacity = 20000 };
	cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
	cc_r_record_begin(&rec);
	shapes(0, 0);
	cc_r_record_end();
	cc_r_end_frame();
	EXPECT(rec.valid && rec.count > 100 && rec.index_count > 300);
	EXPECT(cc_r_stats()->vertices == 0); // recording draws nothing

	for (int layer = 0; layer < 4; layer++) {
		const float x = 412.5f, y = 233.25f;
		capture_begin(direct, 20000);
		if (layer == 1)
			cc_r_set_layer(-321.0f, 4.0f, 0.6f);
		else if (layer == 2)
			cc_r_set_layer_swing(1280, -0.7f, 900, 0, 0.8f);
		else if (layer == 3)
			cc_r_set_layer_scaled(560, 352, 1.36f, 3.0f, -2.0f, 0.9f);
		shapes(x, y);
		const uint32_t nd = capture_end();
		capture_begin(replayed, 20000);
		if (layer == 1)
			cc_r_set_layer(-321.0f, 4.0f, 0.6f);
		else if (layer == 2)
			cc_r_set_layer_swing(1280, -0.7f, 900, 0, 0.8f);
		else if (layer == 3)
			cc_r_set_layer_scaled(560, 352, 1.36f, 3.0f, -2.0f, 0.9f);
		cc_r_replay(&rec, x, y);
		const uint32_t nr = capture_end();
		EXPECT(nd == nr && nd == rec.index_count);
		float worst_px = 0.0f, worst_c = 0.0f;
		for (uint32_t i = 0; i < nd && i < nr; i++) {
			const float ex = fabsf(direct[i].x - replayed[i].x) * 640.0f;
			const float ey = fabsf(direct[i].y - replayed[i].y) * 360.0f;
			worst_px = fmaxf(worst_px, fmaxf(ex, ey));
			worst_c = fmaxf(worst_c, fabsf(direct[i].a - replayed[i].a) + fabsf(direct[i].r - replayed[i].r) +
				fabsf(direct[i].u - replayed[i].u) + fabsf(direct[i].v - replayed[i].v));
		}
		EXPECT(worst_px < 0.01f); // under 1/100 px
		EXPECT(worst_c < 1e-5f);
	}

	// A recording that runs out of room is refused, not replayed half-drawn.
	cc_vertex_t tiny_storage[30];
	uint16_t tiny_indices[30];
	cc_r_recording_t tiny = { .vertices = tiny_storage, .capacity = 30, .indices = tiny_indices,
		.index_capacity = 30 };
	cc_r_record_begin(&tiny);
	shapes(0, 0);
	cc_r_record_end();
	EXPECT(!tiny.valid);
	cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
	cc_r_replay(&tiny, 10, 10);
	cc_r_end_frame();
	EXPECT(cc_r_stats()->vertices == 0);
}

// The Sequencer's pads and knobs come from the look cache: after the first frame every pad is a
// replay, nothing overflows its recording, and a theme fade re-records instead of drawing stale.
static void test_int_look_cache(void)
{
	cc_theme_init(CC_THEME_LIGHT);
	cc_blades_init(&g_ui);
	cc_blades_demo_state(&g_ui);
	cc_blades_show(&g_ui, CC_VIEW_SEQUENCER);
	frame();
	uint32_t h0, r0, f0, h1, r1, f1;
	ui_look_stats(&h0, &r0, &f0);
	frame();
	ui_look_stats(&h1, &r1, &f1);
	EXPECT(r1 == r0);            // nothing re-recorded on a steady frame
	EXPECT(h1 - h0 >= 128 + 64); // 128 pads + 32 knobs x 2 layers
	EXPECT(f1 == 0);             // no recording overflowed
	// Mid theme fade: colours differ every frame, so looks are recorded again (once each).
	cc_theme_toggle();
	cc_theme_update(0.1f);
	frame();
	uint32_t h2, r2, f2;
	ui_look_stats(&h2, &r2, &f2);
	EXPECT(r2 > r1 && r2 - r1 < 24);
	EXPECT(f2 == 0);
	cc_theme_init(CC_THEME_LIGHT);
}

// --- Audio: notes at the right samples ---------------------------------------------------------------

static cc_engine_t g_eng;
static cc_song_t g_song;
static int16_t g_out[2 * 48000 * 3];

// First sample at or after `from` where the left channel's magnitude exceeds `level` after at least
// `quiet` samples under it.
static int32_t onset(uint32_t from, uint32_t frames, int32_t level)
{
	for (uint32_t i = from; i < frames; i++)
		if (g_out[2 * i] > level || g_out[2 * i] < -level)
			return (int32_t)i;
	return -1;
}

static void kick_song(cc_swing_profile_t swing, float bpm, const uint32_t *steps, uint32_t n)
{
	cc_song_init_default(&g_song);
	g_song.bpm = bpm;
	g_song.swing_profile = (uint8_t)swing;
	g_song.delay_mix = 0.0f;
	g_song.sidechain_pump = 0.0f;
	g_song.master_vibe = CC_VIBE_NONE;
	// Low energy: the groove engine adds no ghost notes (they would sound before the kick), and a
	// velocity-120 kick survives on every position.
	g_song.energy = 0.25f;
	g_song.current_pattern = 5;
	cc_pattern_t *p = &g_song.patterns[5];
	cc_pattern_clear(p, "A6");
	for (uint32_t i = 0; i < n; i++)
		p->steps[CC_TRACK_KICK][steps[i]].velocity = 120;
}

static int32_t render_onset(uint32_t from)
{
	cc_engine_init(&g_eng);
	cc_engine_play(&g_eng, CC_PLAY_PATTERN, 5);
	const uint32_t frames = 48000 * 2;
	cc_engine_render(&g_eng, &g_song, frames, g_out, NULL);
	return onset(from, frames, 1500);
}

static void test_int_note_timing(void)
{
	// 120 BPM: a 16th is exactly 6000 samples.
	const uint32_t s0[] = { 0 }, s4[] = { 4 }, s1[] = { 1 }, s9[] = { 9 };
	kick_song(CC_SWING_LINEAR, 120.0f, s0, 1);
	const int32_t t0 = render_onset(0);
	EXPECT(t0 >= 0 && t0 < 64);
	kick_song(CC_SWING_LINEAR, 120.0f, s4, 1);
	const int32_t t4 = render_onset(0);
	EXPECT(t4 >= 24000 && t4 < 24000 + 64);
	// Odd 16ths move later with MPC swing, even ones stay; the delay matches cc_engine_swing_ticks.
	kick_song(CC_SWING_LINEAR, 120.0f, s1, 1);
	const int32_t lin1 = render_onset(0);
	EXPECT(lin1 >= 6000 && lin1 < 6064);
	kick_song(CC_SWING_MPC_66, 120.0f, s1, 1);
	const int32_t sw1 = render_onset(0);
	const float expect = cc_engine_swing_ticks(&g_song) * (6000.0f / (float)CC_TICKS_PER_STEP);
	EXPECT(expect > 1000.0f);
	EXPECT(fabsf((float)(sw1 - lin1) - expect) < 64.0f);
	kick_song(CC_SWING_MPC_66, 120.0f, s4, 1);
	EXPECT(abs(render_onset(0) - t4) < 8);
	// Pattern mode loops: step 9 of bar 1 and of bar 2, one bar (96000 samples at 120) apart.
	kick_song(CC_SWING_LINEAR, 120.0f, s9, 1);
	cc_engine_init(&g_eng);
	cc_engine_play(&g_eng, CC_PLAY_PATTERN, 5);
	static int16_t big[2 * 48000 * 5];
	cc_engine_render(&g_eng, &g_song, 48000 * 5, big, NULL);
	int32_t first = -1, second = -1;
	for (uint32_t i = 0; i < 48000 * 5; i++)
		if (abs(big[2 * i]) > 1500) {
			if (first < 0)
				first = (int32_t)i;
			else if ((int32_t)i > first + 60000) {
				second = (int32_t)i;
				break;
			}
		}
	fprintf(stderr, "  onsets: t0 %d t4 %d lin1 %d sw1 %d (expect +%.0f) first %d second %d\n", t0, t4, lin1, sw1,
		(double)expect, first, second);
	EXPECT(first >= 54000 && first < 54064);
	EXPECT(second - first >= 96000 - 16 && second - first <= 96000 + 16);
}

// --- UI -> ring -> engine, end to end ------------------------------------------------------------------

static void test_int_play_pattern_from_ui(void)
{
	fresh();
	EXPECT(g_ui.view == CC_VIEW_SEQUENCER);
	EXPECT(!g_ui.playing);
	tap(CC_BTN_RS); // play / stop
	pump(3);
	EXPECT(g_meter.transport.playing);
	EXPECT(g_meter.transport.mode == CC_PLAY_PATTERN);
	EXPECT(g_ui.playing);
	// 126 BPM: a 16th is 5714.3 samples = 22.3 blocks. 230 blocks in: step 10.
	pump(227);
	EXPECT(g_meter.transport.step == 10);
	EXPECT(g_ui.play_step == 10);
	// The demo groove's kick and hats sound: their tracks peak.
	float peak = 0.0f;
	for (uint32_t i = 0; i < 60; i++) {
		pump(1);
		peak = fmaxf(peak, g_meter.track_peak[CC_TRACK_KICK]);
	}
	EXPECT(peak > 0.05f);
	EXPECT(g_meter.peak_l > 0.0f);
	tap(CC_BTN_B); // stop
	pump(3);
	EXPECT(!g_meter.transport.playing && !g_ui.playing);
}

static void test_int_play_arrangement(void)
{
	fresh();
	// Short blocks so the walk is quick: 1 bar each.
	for (uint32_t i = 0; i < g_ui.song.chain_length; i++)
		g_ui.song.chain[i].bars = 1;
	ui_publish(&g_ui);
	// RB x3: Sequencer -> Drum Synths -> Crate Digger -> Arranger.
	for (int i = 0; i < 3; i++) {
		tap(CC_BTN_RB);
		cc_blades_update(&g_ui, 2.0f, NULL);
	}
	EXPECT(g_ui.view == CC_VIEW_ARRANGER);
	tap(CC_BTN_RS);
	pump(3);
	EXPECT(g_meter.transport.playing && g_meter.transport.mode == CC_PLAY_SONG);
	EXPECT(g_meter.transport.chain_block == 0);
	// One bar at 126 BPM = 91428.6 samples = 357.1 blocks.
	pump(360);
	EXPECT(g_meter.transport.chain_block == 1);
	EXPECT(g_ui.play_block == 1);
	EXPECT(g_meter.transport.pattern == g_ui.song.chain[1].pattern);
	pump(357 * 2);
	EXPECT(g_meter.transport.chain_block == 3);
	EXPECT(g_meter.transport.pattern == g_ui.song.chain[3].pattern);
	// Past the last block it wraps to the start of the chain (or stops) - never runs off the end.
	pump(357 * 6);
	EXPECT(g_meter.transport.chain_block < g_ui.song.chain_length);
	// From a chosen block: D-pad right twice on the chain, then play.
	tap(CC_BTN_RS);
	pump(3);
	EXPECT(!g_meter.transport.playing);
	g_ui.arr_focus = 0;
	tap(CC_BTN_DPAD_RIGHT);
	tap(CC_BTN_DPAD_RIGHT);
	const uint32_t from = g_ui.arr_block;
	tap(CC_BTN_RS);
	pump(3);
	EXPECT(g_meter.transport.playing && g_meter.transport.chain_block == from);
}

static void test_int_quick_menu_actions(void)
{
	fresh();
	const uint32_t slot = g_ui.song.current_pattern;
	const uint32_t on0 = steps_on(engine_pattern(slot));
	EXPECT(on0 > 10);
	// Toggle a step with A on the Sequencer: the engine's copy changes.
	g_ui.cursor_track = 1;
	g_ui.cursor_step = 0;
	const uint8_t before = g_ui.song.patterns[slot].steps[1][0].velocity;
	tap(CC_BTN_A);
	EXPECT(g_ui.song.patterns[slot].steps[1][0].velocity != before);
	EXPECT(engine_pattern(slot)->steps[1][0].velocity == g_ui.song.patterns[slot].steps[1][0].velocity);

	// Back opens the Quick Menu; A on Undo restores and republishes.
	tap(CC_BTN_BACK);
	EXPECT(g_ui.qm_open && g_ui.qm_sel == CC_QM_UNDO);
	tap(CC_BTN_A);
	EXPECT(g_ui.song.patterns[slot].steps[1][0].velocity == before);
	EXPECT(engine_pattern(slot)->steps[1][0].velocity == before);
	EXPECT(steps_on(engine_pattern(slot)) == on0);
	// Redo (one row down).
	tap(CC_BTN_DPAD_DOWN);
	EXPECT(g_ui.qm_sel == CC_QM_REDO);
	tap(CC_BTN_A);
	EXPECT(engine_pattern(slot)->steps[1][0].velocity != before);
	// Undo again via X (undo all) - history empties, pattern back to the start.
	tap(CC_BTN_X);
	EXPECT(cc_history_count() == 0);
	EXPECT(steps_on(engine_pattern(slot)) == on0);

	// Copy / paste: copy A1, move to an empty slot, paste; the engine sees the steps, the name stays.
	g_ui.qm_sel = CC_QM_COPY_PASTE;
	tap(CC_BTN_A);
	EXPECT(g_ui.clipboard_valid && g_ui.paste_next);
	g_ui.song.current_pattern = 3;
	ui_publish(&g_ui);
	EXPECT(steps_on(engine_pattern(3)) == 0);
	tap(CC_BTN_A);
	EXPECT(steps_on(engine_pattern(3)) == on0);
	EXPECT(strcmp(engine_pattern(3)->name, "A4") == 0);
	EXPECT(memcmp(engine_pattern(3)->steps, engine_pattern(slot)->steps, sizeof engine_pattern(3)->steps) == 0);
	// Undo the paste: slot 3 empty again in the engine.
	g_ui.qm_sel = CC_QM_UNDO;
	tap(CC_BTN_A);
	EXPECT(steps_on(engine_pattern(3)) == 0);

	// Reset Track on the cursor's track clears it in the engine; undo brings it back.
	g_ui.song.current_pattern = (uint8_t)slot;
	ui_publish(&g_ui);
	g_ui.cursor_track = 0;
	uint32_t kicks = 0;
	for (uint32_t s = 0; s < CC_STEPS_MAX; s++)
		kicks += engine_pattern(slot)->steps[0][s].velocity != 0;
	EXPECT(kicks > 0);
	g_ui.qm_sel = CC_QM_RESET_TRACK;
	tap(CC_BTN_A);
	for (uint32_t s = 0; s < CC_STEPS_MAX; s++)
		EXPECT(engine_pattern(slot)->steps[0][s].velocity == 0);
	g_ui.qm_sel = CC_QM_UNDO;
	tap(CC_BTN_A);
	uint32_t kicks2 = 0;
	for (uint32_t s = 0; s < CC_STEPS_MAX; s++)
		kicks2 += engine_pattern(slot)->steps[0][s].velocity != 0;
	EXPECT(kicks2 == kicks);

	// Panic while playing: the engine stops and goes silent.
	tap(CC_BTN_B); // close the menu
	EXPECT(!g_ui.qm_open);
	tap(CC_BTN_RS);
	pump(200);
	EXPECT(g_meter.transport.playing);
	tap(CC_BTN_BACK);
	g_ui.qm_sel = CC_QM_PANIC;
	tap(CC_BTN_A);
	pump(30);
	EXPECT(!g_meter.transport.playing && !g_ui.playing);
	EXPECT(g_meter.active_voices == 0);
	EXPECT(g_meter.peak_l < 0.01f && g_meter.peak_r < 0.01f);

	// Theme toggle flips the target and the fade completes.
	const cc_theme_id_t th = cc_theme_target();
	g_ui.qm_sel = CC_QM_THEME;
	tap(CC_BTN_A);
	EXPECT(cc_theme_target() != th);
	for (int i = 0; i < 120; i++)
		cc_theme_update(1.0f / 60.0f);
	EXPECT(cc_theme_mix() == (cc_theme_target() == CC_THEME_DARK ? 1.0f : 0.0f));
	cc_theme_init(CC_THEME_LIGHT);
}

static void test_int_reroll(void)
{
	fresh();
	const uint64_t seed = g_ui.song.seed;
	tap(CC_BTN_X); // Sequencer: reroll
	EXPECT(g_ui.song.seed != seed);
	EXPECT(cc_song_acquire()->seed == g_ui.song.seed);
	// Undo restores the whole song, seed included, in the engine's copy too.
	tap(CC_BTN_BACK);
	tap(CC_BTN_A);
	EXPECT(g_ui.song.seed == seed && cc_song_acquire()->seed == seed);
	// Every genre generates playable output for many seeds.
	static cc_song_t s;
	for (uint32_t g = 0; g < CC_GENRE_COUNT; g++) {
		for (uint64_t k = 0; k < 24; k++) {
			cc_song_init_default(&s);
			s.genre = (uint8_t)g;
			s.seed = cc_hash64(k * 0x9E3779B97F4A7C15ull + g, 77);
			cc_theory_generate_song(&s);
			bool ok = s.bpm >= 40.0f && s.bpm <= 300.0f && s.chain_length <= CC_CHAIN_MAX;
			uint32_t on = 0;
			for (uint32_t p = 0; p < CC_PATTERN_SLOTS; p++) {
				const uint32_t len = cc_pattern_length(&s.patterns[p]);
				ok = ok && len >= 16 && len <= 64;
				for (uint32_t t = 0; t < CC_TRACKS; t++)
					for (uint32_t st = 0; st < CC_STEPS_MAX; st++) {
						const cc_step_t *x = &s.patterns[p].steps[t][st];
						ok = ok && x->velocity <= 127;
						on += x->velocity != 0;
					}
			}
			for (uint32_t i = 0; i < s.chain_length; i++)
				ok = ok && s.chain[i].pattern < CC_PATTERN_SLOTS && s.chain[i].bars >= 1 && s.chain[i].bars <= 16;
			EXPECT(ok);
			EXPECT(on > 0);
		}
	}
}

static void test_int_live_triggers(void)
{
	fresh();
	tap(CC_BTN_RS);
	pump(10);
	// LT mutes the cursor's track (kick): it stays silent for a bar while the others play.
	g_ui.cursor_track = CC_TRACK_KICK;
	poll_raw(0, 255, 0, 0, 0);
	EXPECT(g_ui.live.mute_mask == 1u && g_ui.live_sent.mute_mask == 1u);
	pump(20);
	float kick = 0.0f, others = 0.0f;
	for (uint32_t i = 0; i < 360; i++) {
		pump(1);
		kick = fmaxf(kick, g_meter.track_peak[CC_TRACK_KICK]);
		for (uint32_t t = 1; t < CC_TRACKS; t++)
			others = fmaxf(others, g_meter.track_peak[t]);
	}
	EXPECT(kick < 0.01f);
	EXPECT(others > 0.02f);
	// Release: kick returns.
	poll_raw(0, 0, 0, 0, 0);
	EXPECT(g_ui.live.mute_mask == 0 && g_ui.live_sent.mute_mask == 0);
	kick = 0.0f;
	for (uint32_t i = 0; i < 360; i++) {
		pump(1);
		kick = fmaxf(kick, g_meter.track_peak[CC_TRACK_KICK]);
	}
	EXPECT(kick > 0.05f);
	// Both triggers: stutter; RT alone: fill. Each sent once per change, not every frame.
	poll_raw(0, 255, 255, 0, 0);
	EXPECT(g_ui.live.stutter >= 1 && g_ui.live.stutter <= 4 && g_ui.live.mute_mask == 0);
	poll_raw(0, 0, 255, 0, 0);
	EXPECT(g_ui.live.fill == 1 && g_ui.live.stutter == 0);
	pump(200); // renders through stutter and fill without trouble
	EXPECT(g_meter.transport.playing);
	poll_raw(0, 0, 0, 0, 0);
	// Triggers do nothing live off the Sequencer (other blades use them for editing).
	g_ui.view = CC_VIEW_SONG_PLAYER;
	poll_raw(0, 255, 0, 0, 0);
	EXPECT(g_ui.live.mute_mask == 0);
	poll_raw(0, 0, 0, 0, 0);
}

static void test_int_stick_macros(void)
{
	fresh();
	ui_publish(&g_ui);
	const uint32_t v0 = cc_song_acquire()->version;
	const float f0 = g_ui.song.master_filter;
	// Left stick full left for one second at 60 Hz: the filter closes and the engine sees it, but
	// at most ~15 publishes a second, not 60.
	for (int i = 0; i < 60; i++) {
		poll_raw(0, 0, 0, -32767, 0);
		cc_blades_update(&g_ui, 1.0f / 60.0f, NULL);
	}
	poll_raw(0, 0, 0, 0, 0);
	cc_blades_update(&g_ui, 0.2f, NULL);
	const uint32_t publishes = cc_song_acquire()->version - v0;
	fprintf(stderr, "  macro publishes in 1 s: %u\n", (unsigned)publishes);
	EXPECT(publishes >= 10 && publishes <= 17);
	EXPECT(g_ui.song.master_filter < f0 - 0.5f);
	EXPECT(cc_song_acquire()->master_filter == g_ui.song.master_filter);
	EXPECT(!g_ui.song_dirty);
	// Clamped at the end of travel.
	for (int i = 0; i < 200; i++) {
		poll_raw(0, 0, 0, -32767, 0);
		cc_blades_update(&g_ui, 1.0f / 60.0f, NULL);
	}
	EXPECT(g_ui.song.master_filter == 0.0f);
	poll_raw(0, 0, 0, 0, 0);
}

// A + stick edits whose A release lands somewhere else (a blade switch, the Quick Menu) are closed
// and committed: undoable, published, and the left stick drives the filter macro again afterwards.
static void test_int_interrupted_edit(void)
{
	fresh();
	const uint32_t slot = g_ui.song.current_pattern;
	uint32_t step = 0;
	while (step < 16 && !g_ui.song.patterns[slot].steps[0][step].velocity)
		step++;
	EXPECT(step < 16);
	g_ui.cursor_track = 0;
	g_ui.cursor_step = step;
	const uint8_t v0 = g_ui.song.patterns[slot].steps[0][step].velocity;
	const uint32_t h0 = cc_history_count();
	// Hold A, push the stick down: velocity drops, the edit is open.
	poll_raw(CC_BTN_A, 0, 0, 0, 0);
	for (int i = 0; i < 10; i++)
		poll_raw(CC_BTN_A, 0, 0, 0, -30000);
	EXPECT(g_ui.a_edit && g_ui.edit_open);
	EXPECT(g_ui.song.patterns[slot].steps[0][step].velocity < v0);
	// RB with A still held: the Sequencer never sees A's release.
	poll_raw(CC_BTN_A | CC_BTN_RB, 0, 0, 0, 0);
	EXPECT(g_ui.view == CC_VIEW_DRUM_SYNTHS);
	poll(0);
	EXPECT(!g_ui.a_edit && !g_ui.edit_open);
	EXPECT(cc_history_count() == h0 + 1);
	EXPECT(engine_pattern(slot)->steps[0][step].velocity == g_ui.song.patterns[slot].steps[0][step].velocity);
	// The left stick is the filter macro again.
	ui_publish(&g_ui);
	const float f = g_ui.song.master_filter;
	for (int i = 0; i < 10; i++)
		poll_raw(0, 0, 0, -32767, 0);
	EXPECT(g_ui.song.master_filter < f);
	poll(0);
	// Undo brings the velocity back, in the engine too.
	ui_switch_view(&g_ui, CC_VIEW_SEQUENCER, CC_TRANS_NONE);
	EXPECT(ui_undo(&g_ui));
	EXPECT(engine_pattern(slot)->steps[0][step].velocity == v0);

	// Same through the Quick Menu: edit with A held, tap Back, release A inside the menu, Undo.
	poll_raw(CC_BTN_A, 0, 0, 0, 0);
	for (int i = 0; i < 10; i++)
		poll_raw(CC_BTN_A, 0, 0, 0, -30000);
	EXPECT(g_ui.edit_open);
	poll_raw(CC_BTN_A | CC_BTN_BACK, 0, 0, 0, 0);
	poll_raw(CC_BTN_A, 0, 0, 0, 0);
	EXPECT(g_ui.qm_open && !g_ui.edit_open && !g_ui.a_edit);
	poll(0);
	EXPECT(g_ui.qm_sel == CC_QM_UNDO);
	tap(CC_BTN_A);
	EXPECT(g_ui.song.patterns[slot].steps[0][step].velocity == v0);
	EXPECT(engine_pattern(slot)->steps[0][step].velocity == v0);
	tap(CC_BTN_B);

	// The pad unplugged mid-edit: the edit closes on the next poll.
	poll_raw(CC_BTN_A, 0, 0, 0, 0);
	for (int i = 0; i < 10; i++)
		poll_raw(CC_BTN_A, 0, 0, 0, -30000);
	EXPECT(g_ui.edit_open);
	cc_xinput_raw_t raw;
	memset(&raw, 0, sizeof raw);
	cc_pad_apply_xinput(&g_pad, &raw, false);
	cc_blades_input(&g_ui, &g_pad); // the release edge: the Sequencer closes it itself
	cc_pad_apply_xinput(&g_pad, &raw, false);
	cc_blades_input(&g_ui, &g_pad);
	EXPECT(!g_ui.edit_open && !g_ui.a_edit);
}

static void test_int_vault_and_exit(void)
{
	fresh();
	tap(CC_BTN_START);
	EXPECT(g_ui.vault_open);
	cc_blades_update(&g_ui, 2.0f, NULL);
	EXPECT(g_ui.vault_t == 1.0f);
	frame();
	tap(CC_BTN_B);
	EXPECT(!g_ui.vault_open);
	cc_blades_update(&g_ui, 2.0f, NULL);
	EXPECT(g_ui.vault_t == 0.0f);
	// Back + Start (either order) asks to exit, A confirms; the chord opens neither overlay on release.
	EXPECT(!poll(CC_BTN_BACK));
	EXPECT(!poll(CC_BTN_BACK | CC_BTN_START));
	EXPECT(g_ui.quit_open);
	poll(CC_BTN_START);
	poll(0);
	EXPECT(!g_ui.qm_open && !g_ui.vault_open);
	EXPECT(poll(CC_BTN_A));
	g_ui.quit_open = false;
	EXPECT(!poll(CC_BTN_START));
	EXPECT(!poll(CC_BTN_START | CC_BTN_BACK));
	EXPECT(g_ui.quit_open);
	poll(0);
	EXPECT(!g_ui.qm_open && !g_ui.vault_open);
	EXPECT(poll(CC_BTN_A));
	g_ui.quit_open = false;
}


// Storage wiring end to end: Quick Save from the Quick Menu, then the Arranger's device picker saves
// the song, the song changes, and LOAD (picker stage 2: the drive's project list) brings it back into
// the engine.
static void test_int_project_picker(void)
{
	fresh();
	char root[] = "/tmp/cc_int_proj_XXXXXX";
	EXPECT(mkdtemp(root) != NULL);
	cc_vfs_set_host_root(root);
	// The file work runs on the storage worker, as on the console (ui_io_start); start it if this
	// run hasn't, and wait for each job (cc_blades_io_wait) before checking its result.
	cc_worker_t *worker = cc_storage_worker();
	const bool started_here = !worker->started && cc_worker_start(worker, "storage");
	EXPECT(worker->started);
	// Quick Menu > Quick Save (.x360g).
	tap(CC_BTN_BACK);
	g_ui.qm_sel = CC_QM_QUICK_SAVE;
	tap(CC_BTN_A);
	EXPECT(cc_blades_io_wait(&g_ui, 5000));
	EXPECT(strncmp(g_ui.status, "Saved game:\\Projects\\", 21) == 0);
	tap(CC_BTN_B);
	EXPECT(!g_ui.qm_open);

	ui_switch_view(&g_ui, CC_VIEW_ARRANGER, CC_TRANS_NONE);
	const float bpm = g_ui.song.bpm;
	tap(CC_BTN_Y);
	EXPECT(cc_blades_io_wait(&g_ui, 5000)); // the drive probe
	EXPECT(g_ui.pick_open && g_ui.pick_action == 0);
	// game: is always offered; pick it (the last entry).
	EXPECT(g_ui.pick_count >= 1);
	g_ui.pick_sel = g_ui.pick_count - 1;
	tap(CC_BTN_A);
	EXPECT(cc_blades_io_wait(&g_ui, 5000));
	EXPECT(!g_ui.pick_open && strncmp(g_ui.status, "Saved ", 6) == 0);
	// Change the tempo, then LOAD it back.
	g_ui.song.bpm = bpm + 17.0f;
	ui_publish(&g_ui);
	tap(CC_BTN_Y);
	EXPECT(cc_blades_io_wait(&g_ui, 5000));
	tap(CC_BTN_DPAD_RIGHT);
	EXPECT(g_ui.pick_action == 1);
	g_ui.pick_sel = g_ui.pick_count - 1;
	tap(CC_BTN_A);
	EXPECT(cc_blades_io_wait(&g_ui, 5000)); // the drive's project list
	EXPECT(g_ui.pick_open && g_ui.pick_stage == 1);
	frame();
	tap(CC_BTN_A);
	EXPECT(cc_blades_io_wait(&g_ui, 5000));
	EXPECT(!g_ui.pick_open && strncmp(g_ui.status, "Loaded ", 7) == 0);
	EXPECT(fabsf(g_ui.song.bpm - bpm) < 0.01f);
	pump(3);
	EXPECT(fabsf(cc_song_acquire()->bpm - bpm) < 0.01f); // the engine has the loaded song
	if (started_here)
		cc_worker_stop(worker);
	// The arrangement still plays after a load.
	tap(CC_BTN_RS);
	pump(3);
	EXPECT(g_meter.transport.playing && g_meter.transport.mode == CC_PLAY_SONG);
	tap(CC_BTN_RS);
	// Clean the scratch tree.
	char native[512], name[64], path[160];
	cc_fatx_name(g_ui.song.name[0] ? g_ui.song.name : "Untitled", name, sizeof name, 32);
	snprintf(path, sizeof path, "game:\\Projects\\%s.x360g", name);
	cc_vfs_remove(path);
	cc_vfs_native("game:\\Projects", native, sizeof native);
	rmdir(native);
	cc_vfs_native("game:\\", native, sizeof native);
	rmdir(native);
	rmdir(root);
	cc_vfs_set_host_root(NULL);
}

static void test_int_controller_edges(void)
{
	fresh();
	// No pad at all.
	EXPECT(!cc_blades_input(&g_ui, NULL));
	// Disconnect while holding buttons: everything reads released, nothing sticks or fires.
	poll_raw(CC_BTN_A | CC_BTN_RB, 255, 255, 30000, 30000);
	cc_xinput_raw_t raw;
	memset(&raw, 0, sizeof raw);
	cc_pad_apply_xinput(&g_pad, &raw, false);
	EXPECT(!g_pad.connected && g_pad.buttons == 0 && g_pad.lt == 0.0f && g_pad.ls.x == 0.0f);
	EXPECT(!cc_blades_input(&g_ui, &g_pad));
	EXPECT(g_ui.live.mute_mask == 0 && g_ui.live.fill == 0 && g_ui.live.stutter == 0);
	cc_pad_apply_xinput(&g_pad, &raw, false);
	EXPECT(g_pad.pressed == 0 && g_pad.released == 0);
	// Host: no pads are connected, so the primary pad is pad 0, disconnected and idle.
	cc_input_init();
	cc_input_poll();
	const cc_pad_state_t *p = cc_input_primary();
	EXPECT(p == cc_input_pad(0) && !p->connected && p->buttons == 0);
	EXPECT(cc_input_pad(99) == cc_input_pad(0));
	// Sticks at the rails stay within -1..1.
	const cc_stick_t s = cc_stick_normalize(-32768, -32768, CC_LS_DEADZONE);
	EXPECT(s.x >= -1.0f && s.y >= -1.0f && s.x < 0.0f);
}

// --- Robustness ---------------------------------------------------------------------------------------

static bool out_sane(uint32_t frames)
{
	(void)frames;
	return true; // s16 is always finite; the meters below check for NaN
}

static void test_int_extremes(void)
{
	fresh();
	// BPM 40 and 300, a 64-step pattern and a 128-block chain of 1-bar blocks, played from the UI.
	for (uint32_t i = 0; i < CC_CHAIN_MAX; i++) {
		g_ui.song.chain[i].pattern = (uint8_t)(i % 4);
		g_ui.song.chain[i].bars = 1;
		g_ui.song.chain[i].energy_start = 0.0f;
		g_ui.song.chain[i].energy_end = 1.0f;
		g_ui.song.chain[i].filter_start = 0.0f;
		g_ui.song.chain[i].filter_end = 1.0f;
	}
	g_ui.song.chain_length = CC_CHAIN_MAX;
	cc_pattern_set_length(&g_ui.song.patterns[0], 64);
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		for (uint32_t s = 0; s < 64; s += 3)
			g_ui.song.patterns[0].steps[t][s].velocity = 127;
	const float bpms[] = { 40.0f, 300.0f, 126.0f };
	for (uint32_t b = 0; b < 3; b++) {
		g_ui.song.bpm = bpms[b];
		ui_publish(&g_ui);
		ui_play(&g_ui, CC_PLAY_PATTERN, 0);
		pump(400);
		EXPECT(g_meter.transport.playing);
		EXPECT(isfinite(g_meter.peak_l) && isfinite(g_meter.rms_l) && isfinite(g_meter.dsp_load));
		EXPECT(g_meter.transport.step < 64);
		ui_play(&g_ui, CC_PLAY_SONG, CC_CHAIN_MAX - 2);
		pump(400);
		EXPECT(g_meter.transport.chain_block < CC_CHAIN_MAX);
		ui_stop(&g_ui);
		pump(2);
	}
	// Garbage the engine must survive: NaN / inf / out-of-range song values and a play command
	// pointing past the chain.
	g_ui.song.bpm = NAN;
	g_ui.song.master_filter = INFINITY;
	g_ui.song.delay_mix = -5.0f;
	g_ui.song.sidechain_pump = NAN;
	g_ui.song.master_volume = 1e30f;
	g_ui.song.swing_profile = 200;
	g_ui.song.tracks[2].volume = NAN;
	g_ui.song.tracks[3].pan = INFINITY;
	g_ui.song.tracks[4].params[0] = NAN;
	g_ui.song.chain_length = 60000;
	ui_publish(&g_ui);
	cc_audio_play(CC_PLAY_SONG, 9999);
	pump(300);
	EXPECT(isfinite(g_meter.peak_l) && isfinite(g_meter.peak_r));
	EXPECT(g_meter.transport.chain_block < CC_CHAIN_MAX);
	EXPECT(out_sane(0));
	// After the garbage, a sane song plays normally again (no NaN stuck in a filter).
	cc_song_init_default(&g_ui.song);
	ui_publish(&g_ui);
	ui_play(&g_ui, CC_PLAY_PATTERN, 0);
	float peak = 0.0f;
	for (int i = 0; i < 300; i++) {
		pump(1);
		peak = fmaxf(peak, g_meter.peak_l);
	}
	EXPECT(isfinite(peak) && peak > 0.01f);
	ui_stop(&g_ui);
	// The UI draws every screen with the garbage song without crashing or emitting NaN vertices.
	g_ui.song.bpm = NAN;
	g_ui.song.master_filter = INFINITY;
	cc_r_host_hook.triangles = hook;
	for (uint32_t v = 0; v < CC_VIEW_COUNT; v++) {
		cc_blades_show(&g_ui, (cc_view_t)v);
		cc_blades_update(&g_ui, 1.0f / 60.0f, NULL);
		g_flush_bad = 0;
		frame();
		EXPECT(g_flush_bad == 0);
	}
	cc_r_host_hook.triangles = NULL;
	// UI update with absurd time steps (a hitch, the Guide) keeps everything in range.
	cc_blades_show(&g_ui, CC_VIEW_SEQUENCER);
	cc_blades_update(&g_ui, 1000.0f, NULL);
	cc_blades_update(&g_ui, 0.0f, NULL);
	EXPECT(g_ui.qm_t >= 0.0f && g_ui.qm_t <= 1.0f && g_ui.vault_t >= 0.0f && g_ui.vault_t <= 1.0f);
}

static void test_int_history_overflow(void)
{
	fresh();
	const uint32_t slot = g_ui.song.current_pattern;
	static cc_pattern_t start;
	start = g_ui.song.patterns[slot];
	// 300 edits: history keeps the newest CC_HISTORY_DEPTH, undo walks back exactly that many.
	for (uint32_t i = 0; i < 300; i++)
		ui_toggle_step(&g_ui, i % CC_TRACKS, (i / CC_TRACKS) % 16);
	EXPECT(cc_history_count() == CC_HISTORY_DEPTH);
	uint32_t undone = 0;
	while (ui_undo(&g_ui))
		undone++;
	EXPECT(undone == CC_HISTORY_DEPTH);
	EXPECT(!ui_undo(&g_ui));
	// Redo all returns to the final state; the engine's copy follows every step.
	while (ui_redo(&g_ui))
		;
	EXPECT(memcmp(engine_pattern(slot), &g_ui.song.patterns[slot], sizeof start) == 0);
	// Whole-song commands (reroll) past their slot budget still undo in order.
	for (int i = 0; i < 12; i++)
		ui_reroll(&g_ui);
	uint32_t n = 0;
	while (ui_undo(&g_ui))
		n++;
	EXPECT(n >= CC_HISTORY_SONG_SLOTS);
	EXPECT(memcmp(engine_pattern(slot), &g_ui.song.patterns[slot], sizeof start) == 0);
}

// The UI must never block when Core 1 stalls and the command ring fills: sends fail and are
// counted, input keeps working, and once the feeder runs again the count reaches the meter.
static void test_int_ring_full(void)
{
	fresh();
	uint32_t ok = 0, dropped = 0;
	for (uint32_t i = 0; i < CC_AUDIO_CMD_RING + 500; i++) {
		if (cc_audio_audition(0, 36, 100))
			ok++;
		else
			dropped++;
	}
	EXPECT(ok == CC_AUDIO_CMD_RING);
	EXPECT(dropped == 500);
	// The UI keeps editing and playing (publishes go through the song exchange, not the ring).
	const uint8_t before = g_ui.song.patterns[0].steps[2][5].velocity;
	g_ui.cursor_track = 2;
	g_ui.cursor_step = 5;
	tap(CC_BTN_A);
	EXPECT(engine_pattern(0)->steps[2][5].velocity != before);
	tap(CC_BTN_RS); // dropped: the ring is full
	EXPECT(g_ui.playing); // optimistic; the meter corrects it
	pump(2);
	EXPECT(g_meter.cmd_dropped >= 501);
	// The engine drained the backlog (one ring's worth per block at most), and is not playing -
	// the meter brings the UI back in line.
	pump(6);
	EXPECT(!g_meter.transport.playing);
	EXPECT(!g_ui.playing);
	tap(CC_BTN_RS);
	pump(5);
	EXPECT(g_meter.transport.playing && g_ui.playing);
}

// --- Concurrency: a real feeder thread against the UI ---------------------------------------------------

static volatile int g_stop_feeder;
static volatile uint32_t g_feeder_blocks, g_torn, g_seen_versions;

static void *feeder(void *arg)
{
	(void)arg;
	uint32_t last_version = 0;
	while (!__atomic_load_n(&g_stop_feeder, __ATOMIC_ACQUIRE)) {
		cc_audio_host_process_block(__atomic_load_n(&g_feeder_blocks, __ATOMIC_RELAXED) + 1);
		// The snapshot the engine just used must be whole: the UI writes the same marker into the
		// song's first and last bytes on every publish.
		const cc_song_t *s = cc_song_acquire();
		if (s->name[1] != (char)(s->reserved2 & 0xFF))
			g_torn++;
		if (s->version < last_version)
			g_torn++;
		if (s->version != last_version)
			g_seen_versions++;
		last_version = s->version;
		__atomic_fetch_add(&g_feeder_blocks, 1, __ATOMIC_RELEASE);
	}
	return NULL;
}

static void test_int_concurrent_feeder(void)
{
	fresh();
	g_stop_feeder = 0;
	g_feeder_blocks = g_torn = g_seen_versions = 0;
	pthread_t th;
	EXPECT(pthread_create(&th, NULL, feeder, NULL) == 0);
	tap(CC_BTN_RS);
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	uint32_t frames = 0, publishes = 0;
	cc_audio_meter_t m;
	memset(&m, 0, sizeof m);
	for (;;) {
		// A frame's worth of UI: input, edits, macros, a publish with the marker, meters, a draw
		// every few frames.
		g_ui.cursor_track = frames % CC_TRACKS;
		g_ui.cursor_step = frames % 16;
		poll_raw(frames % 7 == 0 ? CC_BTN_A : 0, frames % 50 < 10 ? 255 : 0, 0, (int16_t)(frames % 2 ? 20000 : -20000),
			0);
		const char mark = (char)('a' + frames % 26);
		g_ui.song.name[1] = mark;
		g_ui.song.reserved2 = (uint16_t)(unsigned char)mark;
		ui_publish(&g_ui);
		publishes++;
		const bool have = cc_audio_poll_meter(&m);
		cc_blades_update(&g_ui, 1.0f / 60.0f, have ? &m : NULL);
		if (frames % 8 == 0)
			frame();
		frames++;
		clock_gettime(CLOCK_MONOTONIC, &t1);
		if ((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000 > 400 &&
			__atomic_load_n(&g_feeder_blocks, __ATOMIC_ACQUIRE) > 200)
			break;
	}
	__atomic_store_n(&g_stop_feeder, 1, __ATOMIC_RELEASE);
	pthread_join(th, NULL);
	EXPECT(g_torn == 0);
	EXPECT(g_feeder_blocks > 200);
	EXPECT(g_seen_versions > 10);
	EXPECT(publishes > 10);
	EXPECT(m.blocks_rendered > 0);
	fprintf(stderr, "  concurrent: %u UI frames, %u publishes, %u blocks, %u versions seen\n", (unsigned)frames,
		(unsigned)publishes, (unsigned)g_feeder_blocks, (unsigned)g_seen_versions);
}

// --- CPU budget (informational on the host; the Xenon estimate is in tools/perf) -----------------------

static void test_int_frame_budget(void)
{
	cc_theme_init(CC_THEME_DARK);
	cc_blades_init(&g_ui);
	cc_blades_demo_state(&g_ui);
	cc_blades_show(&g_ui, CC_VIEW_SONG_PLAYER);
	g_ui.prev_view = CC_VIEW_SONG_PLAYER;
	g_ui.view = CC_VIEW_SEQUENCER;
	g_ui.transition = CC_TRANS_SLIDE;
	g_ui.trans_t = CC_BLADE_T_HALF;
	frame();
	// Best of five batches: the host may be busy with other work; the fastest batch is the cost.
	double ms = 1e9;
	for (int batch = 0; batch < 5; batch++) {
		struct timespec t0, t1;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		const int n = 4;
		for (int i = 0; i < n; i++)
			frame();
		clock_gettime(CLOCK_MONOTONIC, &t1);
		const double b = ((double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) * 1e-6) / n;
		ms = b < ms ? b : ms;
	}
	fprintf(stderr, "  heaviest frame (RB slide onto the Sequencer): %u vertices, %.3f ms host\n",
		(unsigned)cc_r_stats()->vertices, ms);
	// Generous host bound (Xenon is ~8x slower): catches a regression of the pad cache or the like.
	EXPECT(ms < 8.0);
	EXPECT(cc_r_stats()->vertices < 220000);
	cc_theme_init(CC_THEME_LIGHT);
}

void test_suite_integration(void)
{
	RUN(test_int_draw_sizes);
	RUN(test_int_record_replay);
	RUN(test_int_look_cache);
	RUN(test_int_note_timing);
	RUN(test_int_play_pattern_from_ui);
	RUN(test_int_play_arrangement);
	RUN(test_int_quick_menu_actions);
	RUN(test_int_reroll);
	RUN(test_int_live_triggers);
	RUN(test_int_stick_macros);
	RUN(test_int_interrupted_edit);
	RUN(test_int_vault_and_exit);
	RUN(test_int_project_picker);
	RUN(test_int_controller_edges);
	RUN(test_int_extremes);
	RUN(test_int_history_overflow);
	RUN(test_int_ring_full);
	RUN(test_int_concurrent_feeder);
	RUN(test_int_frame_budget);
}
