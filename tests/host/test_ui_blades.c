// Host tests for the Blades UI (ui_blades): text pipeline, renderer primitives, every screen and
// overlay in both themes, and the controller map end to end through cc_blades_input.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
#include "storage/crate_digger.h"
#include "storage/project.h"
#include "storage/vfs.h"
#include "storage/vault.h"
#include "ui/peers_ui.h"
#include "ui/perf_hud.h"
#include "ui/ui_internal.h"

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

// Press and release a trigger (analog: past the threshold).
static void tap_trigger(bool lt, bool rt)
{
	cc_xinput_raw_t raw;
	memset(&raw, 0, sizeof raw);
	raw.left_trigger = lt ? 255 : 0;
	raw.right_trigger = rt ? 255 : 0;
	cc_pad_apply_xinput(&g_pad, &raw, true);
	cc_blades_input(&g_ui, &g_pad);
	poll(0);
}

static void settle(void)
{
	cc_blades_update(&g_ui, 3.0f, NULL);
}

static void fresh(void)
{
	// Earlier suites (storage) may leave a scanned catalogue behind: the UI tests use the placeholders.
	static cc_crate_index_t empty;
	memset(&empty, 0, sizeof empty);
	cc_vault_build(&empty);
	cc_ui_data_bind(NULL);
	cc_ui_peers_bind(NULL);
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
	// Rows wrap: up from Undo reaches the last row (Refresh Network Peers), scrolled into view.
	tap(CC_BTN_DPAD_UP);
	EXPECT(g_ui.qm_sel == CC_QM_REFRESH_PEERS && g_ui.qm_scroll == CC_QM_ROW_COUNT - 6);
	EXPECT(draw_frame()->overflows == 0);
	// Up from there to Toggle Theme (the seventh row).
	for (uint32_t i = CC_QM_REFRESH_PEERS; i > CC_QM_THEME; i--)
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

	// Quick Save writes game:\Projects\<song>.x360g through storage (into a scratch host root).
	{
		char root[] = "/tmp/cc_ui_qs_XXXXXX";
		EXPECT(mkdtemp(root) != NULL);
		cc_vfs_set_host_root(root);
		g_ui.qm_sel = CC_QM_QUICK_SAVE;
		tap(CC_BTN_A);
		EXPECT(cc_blades_io_wait(&g_ui, 5000)); // the save runs on the storage worker when it is up
		EXPECT(strncmp(g_ui.status, "Saved ", 6) == 0 && strstr(g_ui.status, ".x360g") != NULL);
		char path[96];
		EXPECT(cc_ui_quick_save(&g_ui.song, path, sizeof path));
		EXPECT(strncmp(path, "game:\\Projects\\", 15) == 0);
		EXPECT(cc_vfs_exists(path));
		cc_song_t loaded;
		EXPECT(cc_project_load(path, &loaded, false) == CC_PROJECT_OK);
		EXPECT(loaded.bpm == g_ui.song.bpm);
		cc_vfs_remove(path);
		char native[512];
		cc_vfs_native("game:\\Projects", native, sizeof native);
		rmdir(native);
		cc_vfs_native("game:\\", native, sizeof native);
		rmdir(native);
		rmdir(root);
		cc_vfs_set_host_root(NULL);
	}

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
	// X on a placeholder title (nothing scanned) says there is nothing to send, and stays.
	tap(CC_BTN_START);
	tap(CC_BTN_X);
	EXPECT(g_ui.vault_open && strstr(g_ui.status, "Nothing to send") != NULL);
}

static void test_exit_chord(void)
{
	fresh();
	poll(CC_BTN_BACK);
	// The chord asks first (no autosave: the song would be lost).
	EXPECT(!poll(CC_BTN_BACK | CC_BTN_START));
	EXPECT(g_ui.quit_open);
	// Releasing the chord opens neither overlay and keeps the question up.
	poll(CC_BTN_START);
	poll(0);
	EXPECT(!g_ui.qm_open && !g_ui.vault_open && g_ui.quit_open);
	EXPECT(draw_frame()->overflows == 0);
	// B cancels (with a toast), nothing else reacts to it.
	EXPECT(!poll(CC_BTN_B));
	poll(0);
	EXPECT(!g_ui.quit_open && g_ui.status_t > 0.0f && strstr(g_ui.status, "cancel"));
	// Again, and A exits.
	poll(CC_BTN_BACK);
	EXPECT(!poll(CC_BTN_BACK | CC_BTN_START));
	poll(0);
	EXPECT(poll(CC_BTN_A));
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

// --- NETWORK PEERS ---------------------------------------------------------------------------------------
// A recording fake network: two online consoles with libraries, share toggles that remember, and every
// action the UI takes logged so the tests can check the calls (peer_stream.c may still be a stub).
static struct {
	bool online, share, cat[CC_SHARE_COUNT], playing;
	uint32_t refreshes, saves, opens, previews, plays, stops, adds, share_calls, cat_calls;
	uint32_t last_slot, last_id;
	char added[32];
} g_net;
static cc_peer_catalog_t g_net_lib[2];

static void net_view(cc_peer_view_t *v)
{
	memset(v, 0, sizeof *v);
	v->online = g_net.online;
	if (!v->online)
		return;
	v->my_ip = (10u << 24) | (0u << 16) | (0u << 8) | 5u;
	strcpy(v->my_ip_text, "10.0.0.5");
	strcpy(v->my_handle, "TESTER");
	for (uint32_t i = 0; i < 2; i++) {
		cc_peer_info_t *p = &v->peers[i];
		p->slot = i + 3; // slots need not be dense
		p->state = CC_PEER_ST_ONLINE;
		p->library_generation = 1;
		snprintf(p->handle, sizeof p->handle, "PEER%u", (unsigned)i);
		snprintf(p->ip_text, sizeof p->ip_text, "10.0.0.%u", (unsigned)(20 + i));
	}
	v->peer_count = 2;
}
static const cc_peer_catalog_t *net_library(uint32_t slot)
{
	return g_net.online && slot >= 3 && slot < 5 ? &g_net_lib[slot - 3] : NULL;
}
static uint32_t net_filter(uint32_t slot, cc_share_cat_t cat, uint32_t *idx, uint32_t max)
{
	const cc_peer_catalog_t *c = net_library(slot);
	uint32_t n = 0;
	for (uint32_t i = 0; c && i < c->count && n < max; i++)
		if (c->items[i].category == cat)
			idx[n++] = i;
	return n;
}
static bool net_share(void) { return g_net.share; }
static void net_set_share(bool on) { g_net.share = on; g_net.share_calls++; }
static bool net_cat(cc_share_cat_t c) { return g_net.cat[c]; }
static void net_set_cat(cc_share_cat_t c, bool on) { g_net.cat[c] = on; g_net.cat_calls++; }
static bool net_add(const char *ip) { snprintf(g_net.added, sizeof g_net.added, "%s", ip); g_net.adds++; return true; }
static void net_refresh(uint32_t slot) { (void)slot; g_net.refreshes++; }
static bool net_save(uint32_t slot, uint32_t id, const char *d) { (void)d; g_net.saves++; g_net.last_slot = slot; g_net.last_id = id; return true; }
static void net_save_status(cc_peer_save_status_t *st) { memset(st, 0, sizeof *st); }
static bool net_open(uint32_t slot, uint32_t id) { g_net.opens++; g_net.last_slot = slot; g_net.last_id = id; return true; }
static bool net_preview(uint32_t slot, uint32_t id) { g_net.previews++; g_net.last_slot = slot; g_net.last_id = id; return true; }
static bool net_play(uint32_t slot, uint32_t id) { g_net.plays++; g_net.playing = true; g_net.last_slot = slot; g_net.last_id = id; return true; }
static void net_stop(void) { g_net.stops++; g_net.playing = false; }
static bool net_playing(void) { return g_net.playing; }
static void net_status(char *out, size_t n) { snprintf(out, n, "STREAMING"); }

static const cc_ui_peer_source_t k_net = {
	net_view, net_library, net_filter, net_share, net_set_share, net_cat, net_set_cat, net_add, net_refresh, net_save,
	net_save_status, net_open, net_preview, net_play, net_stop, net_playing, net_status,
};

static void net_fresh(bool online)
{
	memset(&g_net, 0, sizeof g_net);
	g_net.online = online;
	g_net.cat[0] = g_net.cat[1] = g_net.cat[2] = g_net.cat[3] = true;
	for (uint32_t k = 0; k < 2; k++) {
		cc_peer_catalog_t *c = &g_net_lib[k];
		memset(c, 0, sizeof *c);
		for (uint32_t i = 0; i < 12; i++) {
			cc_peer_item_t *it = &c->items[c->count++];
			it->id = 1000u * (k + 1) + i;
			it->category = (uint8_t)(i % CC_SHARE_COUNT);
			it->art_seed = i;
			it->art_color = 0x406080;
			it->duration_ms = 61000;
			it->size = 1u << 20;
			snprintf(it->title, sizeof it->title, "Item %u-%u", (unsigned)k, (unsigned)i);
			strcpy(it->ext, ".wav");
		}
	}
	fresh();
	cc_ui_peers_bind(&k_net);
}

static void test_peers_vault(void)
{
	net_fresh(true);
	const unsigned long heap = cc_test_heap_calls();
	tap(CC_BTN_START);
	settle();
	EXPECT(g_ui.vault_open && !g_ui.vault_net);
	// LS toggles LOCAL -> NETWORK PEERS and asks every peer for a fresh library.
	tap(CC_BTN_LS);
	EXPECT(g_ui.vault_net && g_net.refreshes == 2);
	EXPECT(draw_frame()->overflows == 0);
	// GAMES shows the peers' SAMPLES: 3 per console. Right, Down -> the 4th; A opens it remotely.
	tap(CC_BTN_DPAD_RIGHT);
	tap(CC_BTN_DPAD_DOWN);
	EXPECT(g_ui.vault_sel == 3);
	tap(CC_BTN_A);
	EXPECT(g_net.opens == 1 && g_net.last_slot == 4 && g_net.last_id == 2002); // 2nd console, its 1st sample
	// X: Save to Local HDD.
	tap(CC_BTN_X);
	EXPECT(g_net.saves == 1 && g_net.last_id == 2002);
	// CDs blade -> MUSIC; A on a track follows it to the Song Player.
	tap(CC_BTN_LB);
	tap(CC_BTN_LB);
	EXPECT(g_ui.vault_cat == 0);
	EXPECT(draw_frame()->overflows == 0);
	tap(CC_BTN_A);
	EXPECT(g_net.opens == 2 && g_net.last_id == 1000 && !g_ui.vault_open && g_ui.view == CC_VIEW_SONG_PLAYER);
	// Y in the peers view opens the manual IP editor.
	tap(CC_BTN_START);
	tap(CC_BTN_Y);
	EXPECT(g_ui.ip_open);
	tap(CC_BTN_B);
	EXPECT(!g_ui.ip_open && g_ui.vault_open);
	// LS back to LOCAL.
	tap(CC_BTN_LS);
	EXPECT(!g_ui.vault_net);
	EXPECT(cc_test_heap_calls() == heap);
	// Offline: the empty state draws, nothing is listed and A does nothing.
	g_net.online = false;
	tap(CC_BTN_LS);
	settle();
	tap(CC_BTN_A);
	EXPECT(g_net.opens == 2);
	char title[96], sub[128];
	EXPECT(ui_peer_state(CC_SHARE_SAMPLES, title, sizeof title, sub, sizeof sub));
	EXPECT(strcmp(title, "NETWORK OFFLINE") == 0);
	EXPECT(draw_frame()->overflows == 0);
	// Online but nobody found.
	g_net.online = true;
	cc_ui_peers_bind(&k_net);
	cc_peer_view_t none;
	memset(&none, 0, sizeof none);
	EXPECT(ui_peer_state(CC_SHARE_MUSIC, title, sizeof title, sub, sizeof sub) == false); // items listed
	cc_ui_peers_bind(NULL);
}

static void test_peers_share_toggles(void)
{
	net_fresh(true);
	const unsigned long heap = cc_test_heap_calls();
	tap(CC_BTN_BACK);
	EXPECT(g_ui.qm_open);
	// Walk down to "Share My Library on LAN" with the D-pad.
	while (g_ui.qm_sel != CC_QM_SHARE)
		tap(CC_BTN_DPAD_DOWN);
	EXPECT(g_ui.qm_scroll == CC_QM_SHARE - 5);
	EXPECT(draw_frame()->overflows == 0);
	tap(CC_BTN_A);
	EXPECT(g_net.share && g_net.share_calls == 1);
	EXPECT(strstr(g_ui.status, "ON") != NULL);
	tap(CC_BTN_A);
	EXPECT(!g_net.share && g_net.share_calls == 2);
	// Per-category rows: Music, Videos, Samples, Projects.
	for (uint32_t c = 0; c < CC_SHARE_COUNT; c++) {
		tap(CC_BTN_DPAD_DOWN);
		EXPECT(g_ui.qm_sel == CC_QM_SHARE_MUSIC + c);
		tap(CC_BTN_A);
		EXPECT(!g_net.cat[c] && g_net.cat_calls == c + 1);
	}
	EXPECT(draw_frame()->overflows == 0);
	// Refresh row asks both consoles.
	tap(CC_BTN_DPAD_DOWN);
	tap(CC_BTN_DPAD_DOWN);
	EXPECT(g_ui.qm_sel == CC_QM_REFRESH_PEERS);
	tap(CC_BTN_A);
	EXPECT(g_net.refreshes == 2);
	EXPECT(cc_test_heap_calls() == heap);
	cc_ui_peers_bind(NULL);
}

static void test_peers_manual_ip(void)
{
	net_fresh(true);
	const unsigned long heap = cc_test_heap_calls();
	tap(CC_BTN_BACK);
	g_ui.qm_sel = CC_QM_ADD_PEER;
	tap(CC_BTN_A);
	EXPECT(g_ui.ip_open);
	// Prefilled from this console's subnet, the last octet selected.
	char ip[20];
	ui_ip_text(&g_ui, ip, sizeof ip);
	EXPECT(strcmp(ip, "10.0.0.1") == 0 && g_ui.ip_field == 3);
	// D-pad editor: RT +10 twice, Up x3 -> 24; Left to the third octet, Down wraps 0 -> 255, Up -> 0,
	// LT clamps at 0; Left twice to the first octet, X zeroes it, Up x192.
	tap_trigger(false, true);
	tap_trigger(false, true);
	for (int i = 0; i < 3; i++)
		tap(CC_BTN_DPAD_UP);
	tap(CC_BTN_DPAD_LEFT);
	tap(CC_BTN_DPAD_DOWN);
	EXPECT(g_ui.ip_oct[2] == 255);
	tap(CC_BTN_DPAD_UP);
	tap_trigger(true, false);
	tap(CC_BTN_DPAD_LEFT);
	tap(CC_BTN_DPAD_LEFT);
	EXPECT(g_ui.ip_field == 0);
	tap(CC_BTN_X);
	for (int i = 0; i < 192; i++)
		tap(CC_BTN_DPAD_UP);
	tap(CC_BTN_DPAD_RIGHT);
	for (int i = 0; i < 168; i++)
		tap(CC_BTN_DPAD_UP);
	ui_ip_text(&g_ui, ip, sizeof ip);
	EXPECT(strcmp(ip, "192.168.0.24") == 0);
	EXPECT(draw_frame()->overflows == 0);
	// Y: the on-screen keyboard is console-only; the host says so and keeps the editor.
	tap(CC_BTN_Y);
	EXPECT(g_ui.ip_open && g_ui.ip_msg[0] != 0);
	// A adds exactly that string.
	tap(CC_BTN_A);
	EXPECT(!g_ui.ip_open && g_net.adds == 1 && strcmp(g_net.added, "192.168.0.24") == 0);
	// Left from the first octet wraps to the last.
	ui_ip_open(&g_ui);
	g_ui.ip_field = 0;
	tap(CC_BTN_DPAD_LEFT);
	EXPECT(g_ui.ip_field == 3);
	tap(CC_BTN_B);
	EXPECT(!g_ui.ip_open && g_net.adds == 1);
	EXPECT(cc_test_heap_calls() == heap);
	cc_ui_peers_bind(NULL);
}

static void test_peers_crate_and_song(void)
{
	net_fresh(true);
	const unsigned long heap = cc_test_heap_calls();
	cc_blades_show(&g_ui, CC_VIEW_CRATE_DIGGER);
	tap(CC_BTN_LS);
	EXPECT(g_ui.crate_net && g_ui.crate_focus == 0);
	EXPECT(draw_frame()->overflows == 0);
	tap(CC_BTN_DPAD_DOWN);
	EXPECT(g_ui.crate_net_sel == 1);
	tap(CC_BTN_A);
	EXPECT(g_net.previews == 1 && g_net.last_slot == 3 && g_net.last_id == 1006);
	tap(CC_BTN_Y); // Save to Local HDD
	EXPECT(g_net.saves == 1 && g_net.last_id == 1006);
	// Six samples: down wraps.
	for (int i = 0; i < 5; i++)
		tap(CC_BTN_DPAD_DOWN);
	EXPECT(g_ui.crate_net_sel == 0);
	tap(CC_BTN_LS);
	EXPECT(!g_ui.crate_net);

	cc_blades_show(&g_ui, CC_VIEW_SONG_PLAYER);
	tap(CC_BTN_LS);
	EXPECT(g_ui.song_net);
	EXPECT(draw_frame()->overflows == 0);
	tap(CC_BTN_A); // stream the first track
	EXPECT(g_net.plays == 1 && g_net.playing && g_net.last_id == 1000);
	tap(CC_BTN_A); // again: stop
	EXPECT(g_net.stops == 1 && !g_net.playing);
	tap(CC_BTN_DPAD_DOWN);
	tap(CC_BTN_X);
	EXPECT(g_net.saves == 2 && g_net.last_id == 1004);
	tap(CC_BTN_Y);
	EXPECT(g_ui.ip_open);
	tap(CC_BTN_B);
	tap(CC_BTN_LS);
	EXPECT(!g_ui.song_net);
	// Movie sampler: B leaves it (without leaving the blade).
	g_ui.movie_mode = true;
	EXPECT(draw_frame()->overflows == 0);
	tap(CC_BTN_B);
	EXPECT(!g_ui.movie_mode && g_ui.view == CC_VIEW_SONG_PLAYER);
	EXPECT(cc_test_heap_calls() == heap);
	cc_ui_peers_bind(NULL);
}

static void test_storage_controls(void)
{
	// Crate Digger slicer controls are reachable: Right twice to the slicer, Up / Down pick the control.
	fresh();
	const unsigned long heap = cc_test_heap_calls();
	cc_blades_show(&g_ui, CC_VIEW_CRATE_DIGGER);
	tap(CC_BTN_DPAD_RIGHT);
	tap(CC_BTN_DPAD_RIGHT);
	EXPECT(g_ui.crate_focus == 2 && g_ui.crate_ctl == 3); // TRIM
	tap(CC_BTN_DPAD_DOWN);
	tap(CC_BTN_DPAD_DOWN);
	EXPECT(g_ui.crate_ctl == 5); // ASSIGN
	tap(CC_BTN_DPAD_DOWN);
	EXPECT(g_ui.crate_ctl == 0); // START (wraps)
	EXPECT(draw_frame()->overflows == 0);
	tap(CC_BTN_DPAD_UP);
	tap(CC_BTN_DPAD_UP);
	tap(CC_BTN_DPAD_UP); // TRIM
	tap(CC_BTN_DPAD_LEFT); // leaves the slicer from a button
	EXPECT(g_ui.crate_focus == 1);
	// Arranger: Y and X open the device picker (SAVE / BOUNCE); Left / Right switch the action; B closes.
	cc_blades_show(&g_ui, CC_VIEW_ARRANGER);
	tap(CC_BTN_Y);
	EXPECT(g_ui.pick_open && g_ui.pick_action == 0 && g_ui.pick_count >= 1);
	tap(CC_BTN_DPAD_RIGHT);
	EXPECT(g_ui.pick_action == 1);
	tap(CC_BTN_DPAD_RIGHT);
	EXPECT(g_ui.pick_action == 2);
	EXPECT(draw_frame()->overflows == 0);
	tap(CC_BTN_B);
	EXPECT(!g_ui.pick_open && g_ui.view == CC_VIEW_ARRANGER); // B closed the picker only
	tap(CC_BTN_X);
	EXPECT(g_ui.pick_open && g_ui.pick_action == 2);
	tap(CC_BTN_B);
	// The arrangement still plays from the selected block (RS).
	g_ui.arr_block = 1;
	tap(CC_BTN_RS);
	EXPECT(g_ui.playing && g_ui.play_mode == CC_PLAY_SONG && g_ui.play_block == 1);
	tap(CC_BTN_RS);
	// Vault placeholder entries: A reports why it can't launch; Y needs the scanned library.
	tap(CC_BTN_START);
	tap(CC_BTN_A);
	EXPECT(strstr(g_ui.status, "Can't launch") != NULL);
	tap(CC_BTN_Y);
	EXPECT(!g_ui.meta_open && strstr(g_ui.status, "Metadata") != NULL);
	tap(CC_BTN_B);
	(void)heap; // the picker stats drives (host file system): not a heap-free path
}

// Back held + RS click toggles the perf HUD and nothing else: play doesn't toggle and Back's
// release doesn't open the Quick Menu.
static void test_perf_hud_chord(void)
{
	fresh();
	const bool before = cc_perf_hud_visible();
	poll(CC_BTN_BACK);
	poll(CC_BTN_BACK | CC_BTN_RS);
	EXPECT(g_ui.perf_hud_toggled);
	poll(CC_BTN_BACK);
	poll(0);
	EXPECT(cc_perf_hud_visible() != before);
	EXPECT(!g_ui.qm_open && !g_ui.playing);
	// The HUD draws (one frame's breakdown) without overflowing, then goes away again.
	cc_perf_frame_end();
	EXPECT(draw_frame()->overflows == 0);
	poll(CC_BTN_BACK);
	poll(CC_BTN_BACK | CC_BTN_RS);
	poll(0);
	EXPECT(cc_perf_hud_visible() == before);
	EXPECT(!g_ui.qm_open);
	// A plain Back tap still opens the Quick Menu.
	tap(CC_BTN_BACK);
	EXPECT(g_ui.qm_open);
}

// Motion runs on measured time: a blade slide, the Quick Menu and the vault reach the same point
// after the same seconds at 60, 30 or 20 frames a second, and every move settles within a quarter
// second or so (dashboard pace).
static void test_motion_frame_rate_independent(void)
{
	static const float rates[3] = { 60.0f, 30.0f, 20.0f };
	float trans[3], qm[3];
	for (int r = 0; r < 3; r++) {
		fresh();
		ui_switch_view(&g_ui, CC_VIEW_SONG_PLAYER, CC_TRANS_SLIDE);
		g_ui.qm_open = true;
		const int frames = (int)(rates[r] * 0.1f + 0.5f); // 0.1 s
		for (int f = 0; f < frames; f++)
			cc_blades_update(&g_ui, 1.0f / rates[r], NULL);
		trans[r] = g_ui.trans_t;
		qm[r] = g_ui.qm_t;
	}
	EXPECT(fabsf(trans[0] - trans[1]) < 1e-3f && fabsf(trans[0] - trans[2]) < 1e-3f);
	EXPECT(fabsf(qm[0] - qm[1]) < 1e-3f && fabsf(qm[0] - qm[2]) < 1e-3f);
	EXPECT(CC_BLADE_SLIDE_SECONDS <= 0.25f && CC_BLADE_SWEEP_SECONDS <= 0.3f && CC_QM_POP_SECONDS <= 0.25f &&
		CC_VAULT_SECONDS <= 0.35f);
	EXPECT(fabsf(cc_blade_ease(CC_BLADE_T_HALF) - 0.5f) < 1e-4f);
	// Settled after the slide's duration.
	fresh();
	ui_switch_view(&g_ui, CC_VIEW_SONG_PLAYER, CC_TRANS_SLIDE);
	for (int f = 0; f < 16; f++)
		cc_blades_update(&g_ui, 1.0f / 60.0f, NULL);
	EXPECT(g_ui.transition == CC_TRANS_NONE);
	// A held stick moves a macro by time: one 1/30 s poll does what two 1/60 s polls do.
	fresh();
	const float f0 = g_ui.song.master_filter;
	g_pad.ls.x = 0.0f;
	cc_pad_state_t pad;
	memset(&pad, 0, sizeof pad);
	pad.connected = true;
	pad.ls.x = -0.5f;
	g_ui.frame_dt = 1.0f / 60.0f;
	cc_blades_input(&g_ui, &pad);
	cc_blades_input(&g_ui, &pad);
	const float two = g_ui.song.master_filter;
	g_ui.song.master_filter = f0;
	g_ui.frame_dt = 1.0f / 30.0f;
	cc_blades_input(&g_ui, &pad);
	EXPECT(fabsf(g_ui.song.master_filter - two) < 1e-5f && two != f0);
}

// The caches behind the frame budget: a steady frame replays every text run and chrome block it drew
// the frame before (nothing re-recorded), and drawing with them matches drawing without them.
static void test_ui_caches_steady(void)
{
	fresh();
	cc_blades_show(&g_ui, CC_VIEW_SONG_PLAYER);
	draw_frame();
	uint32_t th0, tr0, tz0, bh0, br0;
	cc_text_cache_stats(&th0, &tr0, &tz0);
	ui_block_stats(&bh0, &br0);
	const uint32_t glyphs = draw_frame()->glyphs;
	uint32_t th1, tr1, tz1, bh1, br1;
	cc_text_cache_stats(&th1, &tr1, &tz1);
	ui_block_stats(&bh1, &br1);
	EXPECT(th1 > th0 && tr1 == tr0);
	EXPECT(bh1 > bh0 && br1 == br0);
	// Replays count their glyphs like direct drawing.
	cc_text_cache_reset();
	EXPECT(draw_frame()->glyphs == glyphs);
	EXPECT(draw_frame()->glyphs == glyphs);
}


// --- Pass-2 QA fixes ---------------------------------------------------------------------------------------

// Nothing ever vanishes for lack of vertex room: the heaviest combination (Sequencer + all-steps
// flash + a blade transition + the vault swinging in, every view pair, both states) draws with zero
// dropped primitives, and a frame far past the region's size wraps instead of dropping.
static void test_no_dropped_geometry(void)
{
	uint32_t worst = 0;
	for (int demo = 0; demo < 2; demo++) {
		for (int from = 0; from < CC_VIEW_COUNT; from++) {
			for (int how = 0; how < 2; how++) {
				for (int extra = 0; extra < 3; extra++) {
					cc_theme_init(CC_THEME_LIGHT);
					cc_blades_init(&g_ui);
					if (demo)
						cc_blades_demo_state(&g_ui);
					cc_blades_show(&g_ui, (cc_view_t)from);
					ui_flash_all(&g_ui);
					g_ui.prev_view = (cc_view_t)from;
					g_ui.view = CC_VIEW_SEQUENCER;
					g_ui.transition = how ? CC_TRANS_SWEEP : CC_TRANS_SLIDE;
					g_ui.trans_t = 0.5f;
					if (extra == 1) {
						g_ui.vault_open = true;
						g_ui.vault_t = 0.5f;
					} else if (extra == 2) {
						ui_ip_open(&g_ui);
					}
					ui_set_status(&g_ui, "Pasted into Pattern A1");
					g_ui.status_t = g_ui.status_dur * 0.5f;
					const cc_r_stats_t *st = draw_frame();
					EXPECT(st->overflows == 0);
					worst = st->vertices > worst ? st->vertices : worst;
				}
			}
		}
	}
	fprintf(stderr, "  heaviest flash + transition + overlay frame: %u vertices (region %u)\n", (unsigned)worst,
		(unsigned)CC_R_MAX_VERTICES);
	// Stress: 1.5x the region in one frame. Every quad is drawn (the region wraps after a GPU wait).
	const uint32_t quads = CC_R_MAX_VERTICES * 3 / 8;
	cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
	for (uint32_t i = 0; i < quads; i++)
		cc_r_rect((float)(i % 1200), (float)(i % 700), 4, 4, cc_rgb_hex(0xFFFFFF, 1.0f));
	cc_r_end_frame();
	const cc_r_stats_t *st = cc_r_stats();
	EXPECT(st->overflows == 0);
	EXPECT(st->wraps >= 1);
	EXPECT(st->vertices == quads * 4);
	// The clip stays the full screen at the start of every frame.
	float clip[4];
	cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
	cc_r_current_clip(clip);
	EXPECT(clip[0] == 0.0f && clip[1] == 0.0f && clip[2] == (float)CC_SCREEN_W && clip[3] == (float)CC_SCREEN_H);
	cc_r_end_frame();
}

// Every action's result is drawn: a 160-character message survives whole, the toast draws over
// everything in both themes, fades by time, and the extraction toast stays docked while a rip runs.
static void test_status_toast(void)
{
	fresh();
	char longmsg[200];
	memset(longmsg, 'x', sizeof longmsg);
	for (int i = 10; i < 150; i += 11)
		longmsg[i] = ' ';
	longmsg[155] = 0;
	ui_set_status(&g_ui, longmsg);
	EXPECT(strlen(g_ui.status) == 155);
	EXPECT(g_ui.status_t > 2.0f && g_ui.status_t <= 6.0f);
	for (int theme = 0; theme < 2; theme++) {
		cc_theme_init(theme ? CC_THEME_DARK : CC_THEME_LIGHT);
		const uint32_t g0 = draw_frame()->glyphs;
		EXPECT(g0 > 150);
	}
	cc_theme_init(CC_THEME_LIGHT);
	// Undo with nothing to undo says so.
	fresh();
	EXPECT(!ui_undo(&g_ui));
	EXPECT(strstr(g_ui.status, "Nothing to undo") != NULL && g_ui.status_t > 0.0f);
	for (int i = 0; i < 70; i++)
		cc_blades_update(&g_ui, 0.1f, NULL);
	EXPECT(g_ui.status_t <= 0.0f);
	// The extraction toast is docked for the whole rip (not only after the menu closes).
	cc_ui_data_extraction_reset(true, 0.3f);
	for (int i = 0; i < 40; i++)
		cc_blades_update(&g_ui, 0.25f, NULL);
	EXPECT(g_ui.toast_t > 0.99f);
	cc_ui_data_extraction_reset(false, 0.0f);
	// The step cursor is visible at boot.
	fresh();
	EXPECT(g_ui.cursor_idle < 1.0f);
}

// A fresh console (no demo state, nothing scanned, no disc, no lab sample) draws an explanation in
// every panel instead of an empty frame, and the Community pages say OFFLINE.
static void test_fresh_console_pages(void)
{
	for (int theme = 0; theme < 2; theme++) {
		for (int v = 0; v < CC_VIEW_COUNT; v++) {
			fresh();
			cc_theme_init(theme ? CC_THEME_DARK : CC_THEME_LIGHT);
			cc_blades_show(&g_ui, (cc_view_t)v);
			const cc_r_stats_t *st = draw_frame();
			EXPECT(st->overflows == 0);
			EXPECT(st->glyphs > 150);
		}
	}
	cc_theme_init(CC_THEME_LIGHT);
	fresh();
	cc_blades_show(&g_ui, CC_VIEW_COMMUNITY);
	tap(CC_BTN_A);
	EXPECT(strstr(g_ui.status, "OFFLINE") != NULL);
	// Song Player: Y (Chop & Slice), LT / RT (stretch) and RS (preview) explain the empty lab;
	// RS with no lab sample stays play / pause.
	fresh();
	cc_blades_show(&g_ui, CC_VIEW_SONG_PLAYER);
	tap(CC_BTN_Y);
	EXPECT(strstr(g_ui.status, "Chop & Slice") != NULL);
	tap_trigger(false, true);
	EXPECT(strstr(g_ui.status, "Time Stretch") != NULL);
	tap(CC_BTN_X);
	EXPECT(strstr(g_ui.status, "rip") != NULL || strstr(g_ui.status, "Rip") != NULL || strstr(g_ui.status, "Ripping") != NULL);
	// Crate Digger LT / RT zoom.
	cc_blades_show(&g_ui, CC_VIEW_CRATE_DIGGER);
	tap_trigger(false, true);
	EXPECT(strstr(g_ui.status, "Zoom") != NULL);
}

static void qm_row(uint32_t row)
{
	g_ui.qm_open = true;
	g_ui.qm_t = 1.0f;
	g_ui.qm_sel = row;
}

// SONG SETTINGS in the Quick Menu: every value changes by D-pad, each change is one undo step.
static void test_song_settings(void)
{
	fresh();
	const float bpm = g_ui.song.bpm;
	qm_row(CC_QM_TEMPO);
	tap(CC_BTN_DPAD_RIGHT);
	EXPECT(fabsf(g_ui.song.bpm - ((float)(int)(bpm + 0.5f) + 1.0f)) < 0.01f);
	EXPECT(strstr(g_ui.status, "Tempo") != NULL);
	EXPECT(draw_frame()->overflows == 0);
	EXPECT(ui_undo(&g_ui));
	EXPECT(fabsf(g_ui.song.bpm - bpm) < 0.01f);
	qm_row(CC_QM_LENGTH);
	tap(CC_BTN_DPAD_RIGHT);
	EXPECT(cc_pattern_length(&g_ui.song.patterns[g_ui.song.current_pattern]) == 32);
	tap(CC_BTN_DPAD_RIGHT);
	tap(CC_BTN_DPAD_RIGHT);
	EXPECT(cc_pattern_length(&g_ui.song.patterns[g_ui.song.current_pattern]) == CC_STEPS_MAX);
	qm_row(CC_QM_PATTERN);
	tap(CC_BTN_DPAD_RIGHT);
	EXPECT(g_ui.song.current_pattern == 1);
	const uint8_t genre = g_ui.song.genre;
	qm_row(CC_QM_GENRE);
	tap(CC_BTN_A);
	EXPECT(g_ui.song.genre != genre);
	qm_row(CC_QM_SEED_LOCK);
	const bool lock = g_ui.song.seed_locked;
	tap(CC_BTN_A);
	EXPECT(g_ui.song.seed_locked != lock);
	qm_row(CC_QM_VIBE);
	const uint8_t vibe = g_ui.song.master_vibe;
	tap(CC_BTN_DPAD_RIGHT);
	EXPECT(g_ui.song.master_vibe == (vibe + 1) % CC_VIBE_COUNT);
	for (uint32_t r = 0; r < CC_QM_ROW_COUNT; r++) {
		qm_row(r);
		EXPECT(draw_frame()->overflows == 0);
	}
	// LB / RB switch blades from the menu (its legend).
	qm_row(CC_QM_UNDO);
	const cc_view_t v = g_ui.view;
	tap(CC_BTN_RB);
	EXPECT(!g_ui.qm_open && g_ui.view != v);
}

// Drum Synths: Y cycles the five kits, LT solos and RT mutes (the legend's order).
static void test_drum_controls(void)
{
	fresh();
	cc_blades_show(&g_ui, CC_VIEW_DRUM_SYNTHS);
	const uint8_t k0 = g_ui.song.tracks[g_ui.drum_voice].kit;
	for (int i = 0; i < CC_KIT_COUNT; i++) {
		tap(CC_BTN_Y);
		EXPECT(i == CC_KIT_COUNT - 1 || g_ui.song.tracks[g_ui.drum_voice].kit != k0);
	}
	EXPECT(g_ui.song.tracks[g_ui.drum_voice].kit == k0);
	tap_trigger(true, false);
	EXPECT(g_ui.song.tracks[g_ui.drum_voice].solo && !g_ui.song.tracks[g_ui.drum_voice].mute);
	tap_trigger(false, true);
	EXPECT(g_ui.song.tracks[g_ui.drum_voice].mute);
}

// Arranger: the TEMPO / MUTES row mutes a track in a block, the ENERGY row ramps it, both undoable.
static void test_arranger_mutes(void)
{
	fresh();
	cc_blades_show(&g_ui, CC_VIEW_ARRANGER);
	EXPECT(g_ui.song.chain_length > 0);
	tap(CC_BTN_DPAD_DOWN); // blocks -> mutes
	tap(CC_BTN_DPAD_RIGHT); // track 2
	tap(CC_BTN_A);
	EXPECT(g_ui.song.chain[g_ui.arr_block].mute_mask == 2u);
	EXPECT(draw_frame()->overflows == 0);
	EXPECT(ui_undo(&g_ui));
	EXPECT(g_ui.song.chain[g_ui.arr_block].mute_mask == 0u);
	tap(CC_BTN_DPAD_DOWN); // energy
	const float e = g_ui.song.chain[g_ui.arr_block].energy_end;
	tap_trigger(false, true);
	EXPECT(g_ui.song.chain[g_ui.arr_block].energy_end > e || e >= 1.0f);
	EXPECT(draw_frame()->overflows == 0);
}

// MIDI over the LAN drives the transport and the tempo.
static void test_midi_transport(void)
{
	fresh();
	cc_midi_msg_t m;
	memset(&m, 0, sizeof m);
	m.status = 0xFA;
	cc_blades_midi(&g_ui, &m, 1, NULL);
	EXPECT(g_ui.playing);
	m.status = 0xFC;
	cc_blades_midi(&g_ui, &m, 1, NULL);
	EXPECT(!g_ui.playing);
	cc_midi_clock_t c;
	memset(&c, 0, sizeof c);
	c.running = true;
	c.bpm = 133.0f;
	cc_blades_midi(&g_ui, NULL, 0, &c);
	EXPECT(fabsf(g_ui.song.bpm - 133.0f) < 0.01f);
}


// The Chop Lab with a real sample (left loaded by the storage suite's Crate Digger flow when it ran
// first): the Song Player chops it (transients, then the 16th grid), picks slices, and both the
// slicer and the lab panel draw its real waveform.
static void test_chop_lab_live(void)
{
	if (!cc_crate_lab_ready() || cc_crate_busy() || !cc_crate_lab()->src) {
		fprintf(stderr, "  (no lab sample loaded by an earlier suite: skipped)\n");
		return;
	}
	fresh();
	cc_blades_show(&g_ui, CC_VIEW_SONG_PLAYER);
	EXPECT(draw_frame()->overflows == 0);
	tap(CC_BTN_Y); // transients
	EXPECT(strstr(g_ui.status, "Chop & Slice") != NULL);
	tap(CC_BTN_Y); // 16th grid
	EXPECT(cc_crate_lab()->slice_count > 0);
	const uint32_t sel = cc_crate_lab()->selected;
	tap(CC_BTN_DPAD_RIGHT);
	EXPECT(cc_crate_lab()->slice_count == 1 || cc_crate_lab()->selected != sel);
	EXPECT(ui_lab_wave(true, 200) != NULL && ui_lab_wave(true, 200)->n == 200);
	for (int theme = 0; theme < 2; theme++) {
		cc_theme_init(theme ? CC_THEME_DARK : CC_THEME_LIGHT);
		EXPECT(draw_frame()->overflows == 0);
		cc_blades_show(&g_ui, CC_VIEW_CRATE_DIGGER);
		EXPECT(draw_frame()->overflows == 0);
		g_ui.crate_zoom = 1;
		EXPECT(draw_frame()->overflows == 0);
		cc_blades_show(&g_ui, CC_VIEW_SONG_PLAYER);
	}
	cc_theme_init(CC_THEME_LIGHT);
	// LT / RT set a stretch target from the song's tempo.
	tap_trigger(false, true);
	EXPECT(g_ui.stretch_bpm >= 40.0f && g_ui.stretch_due > 0.0f);
}

void test_suite_ui_blades(void)
{
	RUN(test_font_metrics);
	RUN(test_perf_hud_chord);
	RUN(test_motion_frame_rate_independent);
	RUN(test_ui_caches_steady);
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
	RUN(test_peers_vault);
	RUN(test_peers_share_toggles);
	RUN(test_peers_manual_ip);
	RUN(test_peers_crate_and_song);
	RUN(test_storage_controls);
	RUN(test_no_dropped_geometry);
	RUN(test_status_toast);
	RUN(test_fresh_console_pages);
	RUN(test_song_settings);
	RUN(test_drum_controls);
	RUN(test_arranger_mutes);
	RUN(test_midi_transport);
	RUN(test_chop_lab_live);
	cc_theme_init(CC_THEME_LIGHT);
}
