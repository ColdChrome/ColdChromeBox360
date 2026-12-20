// Host tests for the Blades UI (ui_blades): text pipeline, renderer primitives, every screen and
// overlay in both themes, and the controller map end to end through cc_blades_input.
#include <math.h>
#include <string.h>

#include "audio/audio_thread.h"
#include "input/controllers.h"
#include "sequencer/history.h"
#include "sequencer/pattern.h"
#include "test_harness.h"
#include "ui/atlas.h"
#include "ui/blades.h"
#include "ui/font.h"
#include "ui/media_vault.h"
#include "ui/quick_menu.h"
#include "ui/renderer.h"
#include "ui/theme.h"
#include "ui/ui_data.h"

static cc_ui_t g_ui;
static cc_pad_state_t g_pad;

// One poll with `buttons` held (XInput bit layout = cc_button_t for the digital buttons).
static bool poll(uint32_t buttons)
{
	cc_xinput_raw_t raw;
	memset(&raw, 0, sizeof raw);
	raw.buttons = (uint16_t)buttons;
	cc_pad_apply_xinput(&g_pad, &raw, true);
	return cc_blades_input(&g_ui, &g_pad);
}

// Press and release.
static void tap(uint32_t buttons)
{
	poll(buttons);
	poll(0);
}

static void settle(void)
{
	cc_blades_update(&g_ui, 3.0f, NULL);
}

static void fresh(void)
{
	cc_theme_init(CC_THEME_LIGHT);
	cc_blades_init(&g_ui);
	memset(&g_pad, 0, sizeof g_pad);
	poll(0);
}

static const cc_r_stats_t *draw_frame(void)
{
	cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
	cc_blades_draw(&g_ui);
	cc_r_end_frame();
	return cc_r_stats();
}

// --- Text ------------------------------------------------------------------------------------------------

static void test_font_metrics(void)
{
	// Every face has glyphs and sensible metrics; wider text measures wider; tracking adds per gap.
	for (int f = 0; f < CC_FONT_COUNT; f++) {
		EXPECT(cc_text_cap((cc_font_id_t)f) > 4.0f);
		EXPECT(cc_text_line((cc_font_id_t)f) > cc_text_cap((cc_font_id_t)f));
	}
	const float a = cc_text_width(CC_FONT_R14, 0, "SEQUENCER");
	const float b = cc_text_width(CC_FONT_R14, 0, "SEQUENCER BLADE");
	EXPECT(a > 30.0f && b > a);
	EXPECT(fabsf(cc_text_width(CC_FONT_R14, 1.0f, "ABCD") - (cc_text_width(CC_FONT_R14, 0, "ABCD") + 3.0f)) < 1.01f);
	EXPECT(cc_text_width(CC_FONT_B18, 0, "QUICK") > cc_text_width(CC_FONT_R14, 0, "QUICK"));
	// The logo faces carry their letters; the arrows the renders use exist in the text faces.
	EXPECT(cc_text_width(CC_FONT_LOGO42, 0, "COLDCHROMEBOX 360") > 300.0f);
	EXPECT(cc_text_width(CC_FONT_R13, 0, "\xE2\x86\x90") > 3.0f);
	// Drawing counts glyphs (spaces excluded).
	cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
	cc_txt(CC_FONT_R14, 10, 10, cc_rgb_hex(0xFFFFFF, 1.0f), "AB CD");
	cc_r_end_frame();
	EXPECT(cc_r_stats()->glyphs == 4);
}

// --- Renderer --------------------------------------------------------------------------------------------

static void test_renderer_primitives(void)
{
	cc_grad_t g = cc_grad3(cc_rgb_hex(0x000000, 1.0f), 0.5f, cc_rgb_hex(0xFF0000, 1.0f), cc_rgb_hex(0xFFFFFF, 1.0f));
	const cc_color_t mid = cc_grad_eval(&g, 0.5f);
	EXPECT(mid.r > 0.99f && mid.g < 0.01f);
	const cc_color_t q = cc_grad_eval(&g, 0.25f);
	EXPECT(q.r > 0.45f && q.r < 0.55f);
	EXPECT(cc_grad_eval(&g, 2.0f).b > 0.99f); // clamps

	float clip[4];
	cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
	cc_r_push_clip(100, 100, 200, 200);
	cc_r_push_clip(150, 50, 500, 100);
	cc_r_current_clip(clip);
	EXPECT(clip[0] == 150.0f && clip[1] == 100.0f && clip[2] == 300.0f && clip[3] == 150.0f);
	cc_r_pop_clip();
	cc_r_current_clip(clip);
	EXPECT(clip[0] == 100.0f && clip[2] == 300.0f);
	cc_r_pop_clip();

	// Layer transform: scale about a pivot maps the pivot to itself.
	cc_r_set_layer_scaled(560, 352, 1.36f, 0, 0, 1.0f);
	float m[9];
	cc_r_get_transform(m);
	EXPECT(fabsf(m[0] * 560 + m[1] * 352 + m[2] - 560) < 0.01f);
	EXPECT(fabsf(m[3] * 560 + m[4] * 352 + m[5] - 352) < 0.01f);
	// Door swing: the hinge column stays put.
	cc_r_set_layer_swing(1280, -0.8f, 900, 0, 1.0f);
	cc_r_get_transform(m);
	const float w = m[6] * 1280 + m[7] * 300 + m[8];
	EXPECT(fabsf((m[0] * 1280 + m[1] * 300 + m[2]) / w - 1280) < 0.05f);
	cc_r_reset_layer();
	cc_r_get_transform(m);
	EXPECT(m[0] == 1.0f && m[4] == 1.0f && m[2] == 0.0f);
	EXPECT(cc_r_alpha() == 1.0f);

	const uint32_t before = cc_r_stats()->vertices;
	cc_r_rrect(10, 10, 100, 40, 8, cc_rgb_hex(0xFFFFFF, 1.0f), cc_rgb_hex(0x000000, 1.0f));
	cc_r_end_frame();
	EXPECT(cc_r_stats()->vertices > before);
	EXPECT(cc_r_stats()->overflows == 0);
}

// --- Every screen and overlay, both themes -------------------------------------------------------------------

static void test_all_views_draw(void)
{
	EXPECT(cc_quick_menu_init());
	EXPECT(cc_media_vault_init());
	for (int theme = 0; theme < 2; theme++) {
		for (int v = 0; v < CC_VIEW_COUNT; v++) {
			for (int overlay = 0; overlay < 3; overlay++) {
				cc_theme_init(theme ? CC_THEME_DARK : CC_THEME_LIGHT);
				cc_blades_init(&g_ui);
				cc_blades_demo_state(&g_ui);
				cc_blades_show(&g_ui, (cc_view_t)v);
				cc_ui_data_extraction_reset(true, 0.68f);
				if (overlay == 1) {
					g_ui.qm_open = true;
					g_ui.qm_t = 1.0f;
					g_ui.toast_t = 1.0f;
				} else if (overlay == 2) {
					g_ui.vault_open = true;
					g_ui.vault_t = 0.5f; // mid-swing: page and vault both drawn
				}
				const cc_r_stats_t *st = draw_frame();
				EXPECT(st->overflows == 0);
				EXPECT(st->vertices > 5000 && st->vertices < CC_R_MAX_VERTICES);
				EXPECT(st->glyphs > 150);
			}
		}
	}
	// Theme crossfade mid-way draws both Quick Menu compositions within budget.
	cc_theme_init(CC_THEME_LIGHT);
	cc_blades_init(&g_ui);
	cc_blades_demo_state(&g_ui);
	g_ui.qm_open = true;
	g_ui.qm_t = 1.0f;
	cc_theme_toggle();
	cc_theme_update(CC_THEME_FADE_SECONDS * 0.5f);
	EXPECT(cc_theme_blend() > 0.2f && cc_theme_blend() < 0.8f);
	EXPECT(draw_frame()->overflows == 0);
}

// --- Controls ----------------------------------------------------------------------------------------------

static void test_blade_navigation(void)
{
	fresh();
	EXPECT(g_ui.view == CC_VIEW_SEQUENCER);
	tap(CC_BTN_RB);
	EXPECT(g_ui.view == CC_VIEW_DRUM_SYNTHS && g_ui.transition == CC_TRANS_SLIDE);
	settle();
	tap(CC_BTN_LS); // sub-view
	EXPECT(g_ui.view == CC_VIEW_SYNTH_RACK);
	settle();
	tap(CC_BTN_LS);
	EXPECT(g_ui.view == CC_VIEW_DRUM_SYNTHS);
	settle();
	tap(CC_BTN_LB);
	EXPECT(g_ui.view == CC_VIEW_SEQUENCER && g_ui.transition == CC_TRANS_SWEEP);
	settle();
	// The carousel wraps both ways through all six blades.
	for (int i = 0; i < 6; i++) {
		tap(CC_BTN_RB);
		settle();
	}
	EXPECT(g_ui.view == CC_VIEW_SEQUENCER);
	tap(CC_BTN_LB);
	settle();
	EXPECT(g_ui.view == CC_VIEW_SONG_PLAYER);
	// Y on the Sequencer opens the Crate Digger.
	cc_blades_show(&g_ui, CC_VIEW_SEQUENCER);
	tap(CC_BTN_Y);
	EXPECT(g_ui.view == CC_VIEW_CRATE_DIGGER);
	// Community feed <-> producer hub.
	cc_blades_show(&g_ui, CC_VIEW_COMMUNITY);
	tap(CC_BTN_LS);
	EXPECT(g_ui.view == CC_VIEW_COMMUNITY_HUB);
}

static void test_step_edit_undo(void)
{
	fresh();
	cc_pattern_t *p = &g_ui.song.patterns[g_ui.song.current_pattern];
	g_ui.cursor_track = 2;
	g_ui.cursor_step = 0;
	tap(CC_BTN_DPAD_RIGHT);
	tap(CC_BTN_DPAD_RIGHT);
	tap(CC_BTN_DPAD_DOWN);
	EXPECT(g_ui.cursor_step == 2 && g_ui.cursor_track == 3);
	const uint8_t was = p->steps[3][2].velocity;
	const uint32_t version = g_ui.song.version;
	tap(CC_BTN_A);
	EXPECT((p->steps[3][2].velocity != 0) != (was != 0));
	EXPECT(g_ui.song.version > version); // published
	EXPECT(cc_history_count() == 1);

	// Back (released alone) opens the Quick Menu; A on its first row undoes the toggle.
	tap(CC_BTN_BACK);
	EXPECT(g_ui.qm_open && g_ui.qm_sel == CC_QM_UNDO);
	cc_blades_update(&g_ui, 1.0f, NULL);
	EXPECT(g_ui.qm_t == 1.0f);
	tap(CC_BTN_A);
	EXPECT(p->steps[3][2].velocity == was);
	EXPECT(cc_history_redo_count() == 1);
	// Down to Redo, A redoes.
	tap(CC_BTN_DPAD_DOWN);
	tap(CC_BTN_A);
	EXPECT((p->steps[3][2].velocity != 0) != (was != 0));
	// Back closes it again; B also closes.
	tap(CC_BTN_BACK);
	EXPECT(!g_ui.qm_open);
	tap(CC_BTN_BACK);
	tap(CC_BTN_B);
	EXPECT(!g_ui.qm_open);
}

static void test_hold_a_edit(void)
{
	// Hold A + left stick: up raises the velocity, right raises the pitch; one undo restores both.
	fresh();
	cc_pattern_t *p = &g_ui.song.patterns[g_ui.song.current_pattern];
	g_ui.cursor_track = 0;
	g_ui.cursor_step = 0;
	p->steps[0][0].velocity = 64;
	p->steps[0][0].pitch = 0;
	cc_xinput_raw_t raw;
	memset(&raw, 0, sizeof raw);
	raw.buttons = CC_BTN_A;
	raw.thumb_ly = 32000;
	raw.thumb_lx = 32000;
	for (int i = 0; i < 30; i++) {
		cc_pad_apply_xinput(&g_pad, &raw, true);
		cc_blades_input(&g_ui, &g_pad);
	}
	poll(0);
	EXPECT(p->steps[0][0].velocity > 64);
	EXPECT(p->steps[0][0].pitch > 0);
	EXPECT(cc_history_count() == 1); // one command, and no toggle on release
	EXPECT(p->steps[0][0].velocity != 0);
	tap(CC_BTN_BACK);
	tap(CC_BTN_A);
	EXPECT(p->steps[0][0].velocity == 64 && p->steps[0][0].pitch == 0);
}

static void test_quick_menu_actions(void)
{
	fresh();
	cc_pattern_t *p = &g_ui.song.patterns[g_ui.song.current_pattern];
	tap(CC_BTN_BACK);
	EXPECT(g_ui.qm_open);
	// Rows wrap: up from Undo reaches Toggle Theme (the seventh, scrolled-in row).
	tap(CC_BTN_DPAD_UP);
	EXPECT(g_ui.qm_sel == CC_QM_THEME);
	const cc_theme_id_t before = cc_theme_target();
	tap(CC_BTN_A);
	EXPECT(cc_theme_target() != before);
	EXPECT(draw_frame()->overflows == 0); // seventh row visible

	// Reset Track clears the cursor track and is undoable.
	g_ui.cursor_track = 0;
	uint32_t hits = 0;
	for (uint32_t s = 0; s < CC_STEPS_PER_PAGE; s++)
		hits += p->steps[0][s].velocity ? 1u : 0u;
	EXPECT(hits > 0); // the default groove has a kick
	g_ui.qm_sel = CC_QM_RESET_TRACK;
	tap(CC_BTN_A);
	uint32_t after = 0;
	for (uint32_t s = 0; s < CC_STEPS_PER_PAGE; s++)
		after += p->steps[0][s].velocity ? 1u : 0u;
	EXPECT(after == 0);
	g_ui.qm_sel = CC_QM_UNDO;
	tap(CC_BTN_A);
	after = 0;
	for (uint32_t s = 0; s < CC_STEPS_PER_PAGE; s++)
		after += p->steps[0][s].velocity ? 1u : 0u;
	EXPECT(after == hits);

	// Copy, then paste into another slot.
	g_ui.qm_sel = CC_QM_COPY_PASTE;
	tap(CC_BTN_A);
	EXPECT(g_ui.clipboard_valid && g_ui.paste_next);
	g_ui.song.current_pattern = 5;
	cc_pattern_t *dst = &g_ui.song.patterns[5];
	tap(CC_BTN_A);
	EXPECT(!g_ui.paste_next);
	EXPECT(memcmp(dst->steps, p->steps, sizeof p->steps) == 0);
	g_ui.song.current_pattern = 0;

	// Quick Save logs its .x360g path.
	g_ui.qm_sel = CC_QM_QUICK_SAVE;
	tap(CC_BTN_A);
	EXPECT(strstr(g_ui.status, ".x360g") != NULL);
	char path[96];
	EXPECT(cc_ui_quick_save_stub(&g_ui.song, path, sizeof path));
	EXPECT(strncmp(path, "game:\\Projects\\", 15) == 0);

	// Panic stops the transport.
	g_ui.playing = true;
	g_ui.qm_sel = CC_QM_PANIC;
	tap(CC_BTN_A);
	EXPECT(!g_ui.playing);

	// Extraction card: X pauses, Y cancels.
	cc_ui_data_extraction_reset(true, 0.5f);
	tap(CC_BTN_X);
	EXPECT(cc_ui_data()->extraction.paused);
	tap(CC_BTN_X);
	EXPECT(!cc_ui_data()->extraction.paused);
	tap(CC_BTN_Y);
	EXPECT(!cc_ui_data()->extraction.active);
	cc_ui_data_extraction_reset(true, 0.68f);
	tap(CC_BTN_B);
	EXPECT(!g_ui.qm_open);
	EXPECT(g_ui.toast_hold > 0.0f); // the toast lingers after closing while a rip runs
}

static void test_play_arrangement(void)
{
	fresh();
	cc_blades_demo_state(&g_ui);
	g_ui.playing = false;
	cc_blades_show(&g_ui, CC_VIEW_ARRANGER);
	g_ui.arr_block = 2;
	tap(CC_BTN_RS);
	EXPECT(g_ui.playing && g_ui.play_mode == CC_PLAY_SONG && g_ui.play_block == 2);
	tap(CC_BTN_RS);
	EXPECT(!g_ui.playing);
	// Elsewhere RS plays the current pattern.
	cc_blades_show(&g_ui, CC_VIEW_SEQUENCER);
	tap(CC_BTN_RS);
	EXPECT(g_ui.playing && g_ui.play_mode == CC_PLAY_PATTERN);
	tap(CC_BTN_B); // B stops
	EXPECT(!g_ui.playing);
}

static void test_media_vault(void)
{
	fresh();
	tap(CC_BTN_START);
	EXPECT(g_ui.vault_open && g_ui.vault_cat == 2);
	cc_blades_update(&g_ui, 2.0f, NULL);
	EXPECT(g_ui.vault_t == 1.0f);
	tap(CC_BTN_DPAD_RIGHT);
	EXPECT(g_ui.vault_sel == 1);
	tap(CC_BTN_DPAD_DOWN);
	tap(CC_BTN_DPAD_DOWN);
	EXPECT(g_ui.vault_sel == 5 && g_ui.vault_scroll == 1);
	tap(CC_BTN_A);
	EXPECT(strstr(g_ui.status, "Grand Theft Auto IV") != NULL);
	EXPECT(draw_frame()->overflows == 0);
	tap(CC_BTN_RB);
	EXPECT(g_ui.vault_cat == 3 && g_ui.vault_sel == 0);
	EXPECT(draw_frame()->overflows == 0); // empty state
	tap(CC_BTN_LB);
	tap(CC_BTN_BACK); // Return to Groovebox
	EXPECT(!g_ui.vault_open);
	// X sends the title's audio to the Crate Digger.
	tap(CC_BTN_START);
	tap(CC_BTN_X);
	EXPECT(!g_ui.vault_open && g_ui.view == CC_VIEW_CRATE_DIGGER);
}

static void test_exit_chord(void)
{
	fresh();
	poll(CC_BTN_BACK);
	EXPECT(poll(CC_BTN_BACK | CC_BTN_START));
	// Releasing the chord opens neither overlay.
	poll(CC_BTN_START);
	poll(0);
	EXPECT(!g_ui.qm_open && !g_ui.vault_open);
}

static void test_live_and_macros(void)
{
	fresh();
	// Triggers on the Sequencer drive live mute / fill.
	cc_xinput_raw_t raw;
	memset(&raw, 0, sizeof raw);
	raw.left_trigger = 255;
	cc_pad_apply_xinput(&g_pad, &raw, true);
	cc_blades_input(&g_ui, &g_pad);
	cc_blades_update(&g_ui, 0.016f, NULL);
	EXPECT(g_ui.live.mute_mask != 0 || g_ui.live.fill || g_ui.live.stutter);
	raw.left_trigger = 0;
	cc_pad_apply_xinput(&g_pad, &raw, true);
	cc_blades_input(&g_ui, &g_pad);
	// Left stick sweeps a macro and the song republishes (rate-limited).
	const float before = g_ui.song.master_filter;
	raw.thumb_lx = -32000; // the default cutoff is fully open
	const uint32_t v0 = g_ui.song.version;
	for (int i = 0; i < 30; i++) {
		cc_pad_apply_xinput(&g_pad, &raw, true);
		cc_blades_input(&g_ui, &g_pad);
		cc_blades_update(&g_ui, 1.0f / 60.0f, NULL);
	}
	EXPECT(g_ui.song.master_filter != before);
	EXPECT(g_ui.song.version > v0);
	EXPECT(g_ui.song.version - v0 < 30); // fewer publishes than frames
}

void test_suite_ui_blades(void)
{
	RUN(test_font_metrics);
	RUN(test_renderer_primitives);
	RUN(test_all_views_draw);
	RUN(test_blade_navigation);
	RUN(test_step_edit_undo);
	RUN(test_hold_a_edit);
	RUN(test_quick_menu_actions);
	RUN(test_play_arrangement);
	RUN(test_media_vault);
	RUN(test_exit_chord);
	RUN(test_live_and_macros);
	cc_theme_init(CC_THEME_LIGHT);
}
