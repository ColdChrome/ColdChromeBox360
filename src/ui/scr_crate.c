// ColdChromeBox360 - Crate Digger blade (ui_blades), ui_concepts/02_CRATE_DIGGER_BLADE.png.
//
// Browse the game library (left), the selected title's XWB banks / waves (right), and the slicer
// with start/end markers over the sample's waveform. Data comes from cc_ui_data() (the storage
// crawler and XWB parser bind there in Phase 4).
#include <stdio.h>
#include <string.h>

#include "ui_internal.h"

#include "../sequencer/history.h"
#include "../storage/chop.h"
#include "../storage/crate_digger.h"
#include "../storage/file_browser.h"
#include "../storage/storage.h"

enum {
	FOCUS_GAMES = 0,
	FOCUS_FILES,
	FOCUS_SLICER,
	FOCUS_COUNT,
};

// Slicer controls (D-pad up / down while the slicer has focus).
enum {
	CTL_START = 0,
	CTL_END,
	CTL_PITCH,
	CTL_TRIM,
	CTL_LOOP,
	CTL_ASSIGN,
	CTL_COUNT,
};

enum {
	GAME_ROWS = 6,
	FILE_ROWS = 6,
};

// The storage crawler's lists once it has titles; until then the placeholder window in cc_ui_data().
static bool live_games(void)
{
	return cc_storage_game_total() > 0;
}

static uint32_t games_total(void)
{
	return live_games() ? cc_storage_game_total() : cc_ui_data()->game_count;
}

static uint32_t games_first(void)
{
	return live_games() ? cc_storage_games_first() : 0;
}

static uint32_t files_total(void)
{
	return live_games() ? cc_storage_file_total() : cc_ui_data()->file_count;
}

static uint32_t files_first(void)
{
	return live_games() ? cc_storage_files_first() : 0;
}

// Scrolls a storage window so `sel` is one of the `rows` visible rows.
static uint32_t window_for(uint32_t sel, uint32_t first, uint32_t rows)
{
	if (sel < first)
		return sel;
	if (sel >= first + rows)
		return sel - (rows - 1);
	return first;
}

static void crate_assign(cc_ui_t *ui)
{
	char msg[96];
	const uint32_t track = ui->cursor_track % CC_TRACKS;
	if (!cc_crate_lab_ready() || cc_crate_busy()) {
		snprintf(msg, sizeof msg, "Slice assign: load a sample first (A on an AUDIO BANKS row)");
		ui_set_status(ui, msg);
		return;
	}
	cc_cmd_info_t info;
	memset(&info, 0, sizeof info);
	info.kind = CC_CMD_SONG;
	snprintf(info.label, sizeof info.label, "Assign Slice %s", cc_track_info[track].label + 4);
	cc_history_begin(&ui->song, &info);
	const int32_t slot = cc_crate_assign(&ui->song, track);
	cc_history_commit(&ui->song);
	ui_publish(ui);
	if (slot >= 0)
		snprintf(msg, sizeof msg, "Slice assigned to %s (slot %d)", cc_track_info[track].label, (int)slot);
	else
		snprintf(msg, sizeof msg, "Can't assign to %s (drum tracks 01-05, or no free slot)", cc_track_info[track].label);
	ui_set_status(ui, msg);
}

static void slicer_adjust(cc_ui_t *ui, int dir)
{
	if (!cc_crate_lab_ready() || cc_crate_busy())
		return;
	cc_chop_lab_t *lab = cc_crate_lab();
	switch (ui->crate_ctl) {
	case CTL_START:
	case CTL_END:
		cc_lab_nudge(lab, ui->crate_ctl == CTL_END, 0.01f * (float)dir);
		break;
	case CTL_PITCH:
		cc_lab_set_pitch(lab, lab->pitch + dir);
		break;
	default:
		break;
	}
}

static void slicer_press(cc_ui_t *ui)
{
	char msg[96];
	const bool ready = cc_crate_lab_ready() && !cc_crate_busy();
	switch (ui->crate_ctl) {
	case CTL_LOOP:
		if (ready) {
			cc_chop_lab_t *lab = cc_crate_lab();
			cc_lab_set_loop(lab, !lab->loop);
			ui_set_status(ui, lab->loop ? "Loop ON" : "Loop OFF");
		}
		break;
	case CTL_ASSIGN:
		crate_assign(ui);
		break;
	default: // TRIM / markers / pitch: audition the trimmed region
		if (ready && cc_crate_preview()) {
			snprintf(msg, sizeof msg, "Preview: %s", cc_crate_lab()->name);
			ui_set_status(ui, msg);
		} else {
			ui_set_status(ui, "Nothing to preview yet: A on an AUDIO BANKS row loads a sample");
		}
		break;
	}
}

void crate_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	const cc_ui_data_t *d = cc_ui_data();
	// LS: the left list switches between BROWSE GAMES and the NETWORK PEERS' shared samples.
	if (cc_pad_pressed(pad, CC_BTN_LS)) {
		ui->crate_net = !ui->crate_net;
		ui->crate_focus = FOCUS_GAMES;
		if (ui->crate_net)
			ui_peers_refresh_all();
		ui_set_status(ui, ui->crate_net ? "Crate Digger: NETWORK PEERS samples" : "Crate Digger: BROWSE GAMES");
	}
	const bool slicer = ui->crate_focus == FOCUS_SLICER;
	if (pad->repeat & CC_BTN_DPAD_LEFT) {
		if (slicer && ui->crate_ctl <= CTL_PITCH)
			slicer_adjust(ui, -1);
		else
			ui->crate_focus = ui->crate_focus ? ui->crate_focus - 1 : 0;
	}
	if (pad->repeat & CC_BTN_DPAD_RIGHT) {
		if (slicer && ui->crate_ctl <= CTL_PITCH)
			slicer_adjust(ui, +1);
		else if (!slicer)
			ui->crate_focus = ui->crate_focus + 1 < FOCUS_COUNT ? ui->crate_focus + 1 : ui->crate_focus;
	}
	const int dy = (pad->repeat & CC_BTN_DPAD_DOWN) ? 1 : (pad->repeat & CC_BTN_DPAD_UP) ? -1 : 0;
	const ui_peer_ref_t *refs;
	const uint32_t net_n = ui_peer_items(CC_SHARE_SAMPLES, &refs);
	if (dy && ui->crate_focus == FOCUS_GAMES) {
		if (ui->crate_net) {
			if (net_n)
				ui->crate_net_sel = (ui->crate_net_sel + net_n + (uint32_t)dy) % net_n;
		} else if (games_total()) {
			const uint32_t n = games_total();
			ui->crate_game = (ui->crate_game % n + n + (uint32_t)dy) % n;
			if (live_games())
				cc_storage_games_scroll(window_for(ui->crate_game, cc_storage_games_first(), GAME_ROWS));
		}
	}
	if (dy && ui->crate_focus == FOCUS_FILES && files_total()) {
		const uint32_t n = files_total();
		ui->crate_file = (ui->crate_file % n + n + (uint32_t)dy) % n;
		if (live_games())
			cc_storage_files_scroll(window_for(ui->crate_file, cc_storage_files_first(), FILE_ROWS));
	}
	if (dy && slicer)
		ui->crate_ctl = (ui->crate_ctl + CTL_COUNT + (uint32_t)dy) % CTL_COUNT;

	char msg[128];
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		if (ui->crate_focus == FOCUS_GAMES && ui->crate_net) {
			if (net_n) {
				const cc_peer_item_t *it = ui_peer_item(refs[ui->crate_net_sel % net_n]);
				char where[48];
				ui_peer_where(refs[ui->crate_net_sel % net_n].slot, where, sizeof where);
				const bool ok = it && cc_ui_peers()->preview_remote(refs[ui->crate_net_sel % net_n].slot, it->id);
				snprintf(msg, sizeof msg, ok ? "Preview: %s from %s" : "Can't preview %s from %s", it ? it->title : "?", where);
				ui_set_status(ui, msg);
			}
		} else if (ui->crate_focus == FOCUS_GAMES) {
			if (live_games()) {
				const cc_crate_item_t *it = cc_storage_game(ui->crate_game);
				if (cc_storage_select_game(ui->crate_game)) {
					ui->crate_file = 0;
					ui->crate_focus = FOCUS_FILES;
				}
				snprintf(msg, sizeof msg, "Browsing %s", it ? it->name : "title");
			} else {
				snprintf(msg, sizeof msg, "Browsing %s", d->games[ui->crate_game % CC_UI_MAX_GAMES].title);
			}
			ui_set_status(ui, msg);
		} else if (ui->crate_focus == FOCUS_FILES) {
			const cc_crate_bank_view_t *bv = cc_crate_bank();
			if (live_games() && bv->open && ui->crate_file < bv->count && !bv->entries[ui->crate_file].decodable) {
				// Decoding reuses the lab's source buffer: refuse up front so the loaded sample stays.
				const cc_xwb_entry_t *en = &bv->entries[ui->crate_file];
				snprintf(msg, sizeof msg, "%s: %s isn't supported in this build", en->name,
					cc_xwb_codec_name((cc_xwb_codec_t)en->codec));
			} else if (live_games()) {
				const uint32_t before = cc_crate_bank()->open;
				if (cc_storage_activate_file(ui->crate_file)) {
					if (!before && cc_crate_bank()->open)
						ui->crate_file = 0; // a bank opened: its entries are the rows now
					else
						ui->crate_autopreview = true; // decoding: audition when ready
				}
				snprintf(msg, sizeof msg, "Loading: %s", d->files[(ui->crate_file - files_first()) % CC_UI_MAX_FILES].name);
			} else {
				// No scanned library: audition on the cursor's track so A still sounds.
				cc_audio_audition((uint8_t)ui->cursor_track, cc_track_info[ui->cursor_track % CC_TRACKS].root_note, 110);
				snprintf(msg, sizeof msg, "Preview: %s", d->files[ui->crate_file % CC_UI_MAX_FILES].name);
			}
			ui_set_status(ui, msg);
		} else {
			slicer_press(ui);
		}
	}
	// LT / RT: zoom the slicer's waveform out to the whole sample / in on the trimmed region.
	if (cc_pad_pressed(pad, CC_BTN_RT) || cc_pad_pressed(pad, CC_BTN_LT)) {
		const uint32_t z = cc_pad_pressed(pad, CC_BTN_RT) ? 1u : 0u;
		if (!cc_crate_lab_ready())
			ui_set_status(ui, "Zoom Waveform: no sample loaded (A on an AUDIO BANKS row)");
		else if (z != ui->crate_zoom)
			ui_set_status(ui, z ? "Zoom Waveform: trimmed region" : "Zoom Waveform: whole sample");
		ui->crate_zoom = z;
	}
	if (cc_pad_pressed(pad, CC_BTN_X))
		crate_assign(ui);
	if (cc_pad_pressed(pad, CC_BTN_Y)) {
		if (ui->crate_net) {
			if (net_n)
				ui_peer_save(ui, refs[ui->crate_net_sel % net_n]);
		} else {
			if (cc_browser_scan())
				ui_set_status(ui, "Scanning storage for .xex / GOD / .xbe titles...");
			else
				ui_set_status(ui, cc_browser_busy() ? "A storage scan is already running" : "Storage scanner not running");
		}
	}
}

void crate_update(cc_ui_t *ui)
{
	// A started decode: audition it once the lab has it (A on an AUDIO BANKS row).
	if (ui->crate_autopreview && !cc_crate_busy()) {
		ui->crate_autopreview = false;
		if (cc_crate_lab_ready())
			cc_crate_preview();
	}
}

static void game_row(const cc_ui_game_t *g, float y, bool sel)
{
	const cc_theme_t *t = cc_theme();
	if (sel) {
		cc_r_glow(305, y - 1, 332, 63, 8, 8.0f, cc_color_alpha(t->accent_lime, 0.35f));
		cc_r_rrect(305, y - 1, 332, 63, 8, ui_tc(0xFFFFFF, 0.95f, 0x34404A, 0.95f), ui_tc(0xE4EEE0, 0.95f, 0x232B33, 0.95f));
		cc_r_rrect(307, y + 1, 328, 26, 7, rgba(0xFFFFFF, 0.6f * (1.0f - ui_dark())), rgba(0xFFFFFF, 0.0f));
		cc_r_rrect_stroke(305, y - 1, 332, 63, 8, 2.0f, cc_color_lerp(t->accent_lime, rgb(0xFFFFFF), 0.25f));
	}
	w_cover(313, y + 4, 49, 49, g->art_seed, g->art_color);
	ui_label(CC_FONT_M20, 372, y + 12, g->title);
	ui_label(CC_FONT_R15, 372, y + 36, g->path);
}

static void file_row(const cc_ui_file_t *f, float y, bool sel)
{
	const cc_theme_t *t = cc_theme();
	float x = 675;
	if (sel) {
		cc_r_glow(668, y - 7, 515, 27, 6, 6.0f, rgba(0x000000, 0.15f));
		cc_r_rrect(668, y - 7, 515, 27, 6, ui_tc(0xFFFFFF, 0.97f, 0x3A4652, 0.95f), ui_tc(0xECF1F4, 0.97f, 0x28313A, 0.95f));
		cc_r_rrect_stroke(668, y - 7, 515, 27, 6, 1.0f, ui_tc(0xC2CDD4, 1.0f, 0x00F0FF, 0.6f));
		x += 5;
	}
	// Chevron, then a page icon for banks or a waveform glyph for single waves.
	cc_r_line(x, y + 1, x + 3.5f, y + 5.5f, 1.3f, t->text_secondary);
	cc_r_line(x + 3.5f, y + 5.5f, x, y + 10, 1.3f, t->text_secondary);
	w_icon(f->is_bank ? CC_ICON_FILE : CC_ICON_WAVE, x + 8, y - 3, 18, t->text_secondary);
	ui_label(CC_FONT_M18, x + 33, y, f->name);
	if (!sel)
		cc_r_rect(668, y + 21, 515, 1, cc_color_alpha(t->divider, 0.9f));
}

// A peer's shared sample in the BROWSE GAMES row style: cover, title, console and format.
static void peer_row(ui_peer_ref_t r, float y, bool focus, bool sel)
{
	const cc_theme_t *t = cc_theme();
	const cc_peer_item_t *it = ui_peer_item(r);
	if (!it)
		return;
	if (sel) {
		cc_r_glow(305, y - 1, 332, 63, 8, 8.0f, cc_color_alpha(t->accent_lime, focus ? 0.35f : 0.15f));
		cc_r_rrect(305, y - 1, 332, 63, 8, ui_tc(0xFFFFFF, 0.95f, 0x34404A, 0.95f), ui_tc(0xE4EEE0, 0.95f, 0x232B33, 0.95f));
		cc_r_rrect(307, y + 1, 328, 26, 7, rgba(0xFFFFFF, 0.6f * (1.0f - ui_dark())), rgba(0xFFFFFF, 0.0f));
		cc_r_rrect_stroke(305, y - 1, 332, 63, 8, 2.0f, cc_color_lerp(t->accent_lime, rgb(0xFFFFFF), 0.25f));
	}
	w_cover(313, y + 4, 49, 49, it->art_seed, it->art_color);
	cc_r_rect(313, y + 4, 49, 9, rgba(0xF2F4F5, 0.92f));
	cc_r_circle(318, y + 8.5f, 3.0f, rgb(0x8EE03A), rgb(0x4E9A1E));
	cc_r_push_clip(370, y, 262, 62);
	ui_label(CC_FONT_M20, 372, y + 12, it->title);
	char line[96], where[48];
	ui_peer_where(r.slot, where, sizeof where);
	if (it->size)
		cc_fmt(line, sizeof line, "[%s] %.1f MB", where, (double)it->size / (1024.0 * 1024.0));
	else
		cc_fmt(line, sizeof line, "[%s]", where);
	ui_label(CC_FONT_R15, 372, y + 36, line);
	cc_r_pop_clip();
}

// The narrow list's empty state (two short lines).
static void empty_narrow(float cx, float y)
{
	char title[96], sub[128];
	if (!ui_peer_state(CC_SHARE_SAMPLES, title, sizeof title, sub, sizeof sub))
		return;
	const bool offline = strncmp(title, "NETWORK OFFLINE", 15) == 0;
	w_icon(offline ? CC_ICON_WARNING : CC_ICON_GLOBE, cx - 14, y - 44, 28, offline ? rgb(0xE8A030) : cc_theme()->text_secondary);
	ui_label_al(CC_FONT_M16, cx, y, CC_ALIGN_CENTER, title);
	// The narrow panel gets the short form of the hint.
	cc_txt_al(CC_FONT_R13, cx, y + 26, cc_theme()->text_secondary, CC_ALIGN_CENTER,
		offline ? "Connect to the LAN / Wi-Fi" : strncmp(title, "No consoles", 11) == 0 ? "Back > Add Console by IP" : sub);
}


// BROWSE GAMES with nothing indexed: scanning (with its live count), or how to start one.
static void games_empty(float cx, float y)
{
	const cc_theme_t *t = cc_theme();
	const cc_scan_progress_t *p = cc_browser_progress();
	char line[128];
	if (cc_browser_busy()) {
		w_icon(CC_ICON_DISC, cx - 14, y - 46, 28, t->text_secondary);
		ui_label_al(CC_FONT_M16, cx, y, CC_ALIGN_CENTER, "Scanning storage...");
		snprintf(line, sizeof line, "%u found in %u folders", (unsigned)(p ? p->items : 0), (unsigned)(p ? p->dirs : 0));
		cc_txt_al(CC_FONT_R13, cx, y + 26, t->text_secondary, CC_ALIGN_CENTER, line);
		if (p && p->current[0]) {
			cc_r_push_clip(cx - 160, y + 40, 320, 22);
			cc_txt_al(CC_FONT_R13, cx, y + 46, t->text_secondary, CC_ALIGN_CENTER, p->current);
			cc_r_pop_clip();
		}
	} else {
		w_icon(CC_ICON_GRID, cx - 14, y - 46, 28, t->text_secondary);
		ui_label_al(CC_FONT_M16, cx, y, CC_ALIGN_CENTER, "No titles found");
		cc_txt_al(CC_FONT_R13, cx, y + 26, t->text_secondary, CC_ALIGN_CENTER, "Games, rips and .wav folders on any drive");
		w_legend(cx - 62, y + 56, GLYPH_Y, "Scan Storage", CC_FONT_M14, ui_ink(), ui_ink_shadow());
	}
}

// AUDIO BANKS with nothing listed: why, and what to press.
static void files_empty(const cc_ui_t *ui, float cx, float y)
{
	const cc_theme_t *t = cc_theme();
	const char *st = cc_crate_status();
	w_icon(CC_ICON_FILE, cx - 14, y - 46, 28, t->text_secondary);
	if (cc_crate_busy()) {
		ui_label_al(CC_FONT_M16, cx, y, CC_ALIGN_CENTER, "Reading the title's audio...");
	} else if (ui->demo || cc_storage_game_total() == 0) {
		ui_label_al(CC_FONT_M16, cx, y, CC_ALIGN_CENTER, "No audio listed yet");
		cc_txt_al(CC_FONT_R13, cx, y + 26, t->text_secondary, CC_ALIGN_CENTER, "Scan storage (Y), then A on a title in BROWSE GAMES");
		return;
	} else {
		ui_label_al(CC_FONT_M16, cx, y, CC_ALIGN_CENTER, "No .xwb / .wav banks here");
	}
	cc_r_push_clip(cx - 255, y + 16, 510, 24);
	cc_txt_al(CC_FONT_R13, cx, y + 26, t->text_secondary, CC_ALIGN_CENTER,
		st && st[0] ? st : "A on a title in BROWSE GAMES lists its banks and waves");
	cc_r_pop_clip();
}

// Slicer readout; the control the D-pad edits gets a lit plate.
static void ctl_label(float x, float y, const char *text, bool sel)
{
	if (sel) {
		const float w = cc_text_width(CC_FONT_M13, 0, text);
		cc_r_rrect(x - 4, y - 4, w + 8, 18, 4, rgba(0xF4A050, 0.85f), rgba(0xC87A30, 0.85f));
		cc_r_rrect_stroke(x - 4, y - 4, w + 8, 18, 4, 1.0f, rgba(0xFFE0B8, 0.9f));
	}
	cc_txt(CC_FONT_M13, x, y, rgb(0xF4F4F0), text);
}


// The reference's slicer (preview screenshots): the placeholder sample with its markers.
static void slicer_demo(const cc_ui_t *ui, const cc_ui_data_t *d, float wx, float wy, float ww, float wh)
{
	const float span = d->slice_len_s > 0.0f ? d->slice_len_s : 1.0f;
	// Time axis: the sample's length over the display (0.12 s lands at x 733, 0.84 s at 1072 as in
	// the render); the orange part is what has been auditioned so far.
	const float pps = (ww - 12.0f) / (span * 1.08f);
	const float xs = wx + 6 + d->slice_start_s * pps, xend = wx + 6 + d->slice_end_s * pps;
	const float xe = wx + 6 + 0.44f * pps;
	cc_r_push_clip(wx, wy, xe - wx, wh);
	w_wave_bars(wx + 6, wy + 8, ww - 12, wh - 16, 21, rgb(0xF4A050), 1.0f);
	cc_r_pop_clip();
	cc_r_push_clip(xe, wy, wx + ww - xe, wh);
	w_wave_bars(wx + 6, wy + 8, ww - 12, wh - 16, 21, rgb(0x9CE4F4), 1.0f);
	cc_r_pop_clip();
	cc_r_rect(xs, wy + 2, 2, wh - 4, rgb(0xF4A050));
	cc_r_rect(xe, wy + 2, 2, wh - 4, rgb(0xF4A050));
	cc_r_rect(xend, wy + 2, 2, wh - 4, rgb(0x9CE4F4));
	cc_r_rect(xs, wy + 2, xe - xs, wh - 4, rgba(0xF4A050, 0.10f));
	char buf[64];
	const bool slicer = ui->crate_focus == FOCUS_SLICER;
	snprintf(buf, sizeof buf, "START: %.2fs", (double)d->slice_start_s);
	ctl_label(xs + 4, 488, buf, slicer && ui->crate_ctl == CTL_START);
	snprintf(buf, sizeof buf, "END: %.2fs", (double)d->slice_end_s);
	ctl_label(xend + 6, 488, buf, slicer && ui->crate_ctl == CTL_END);
}

// The live slicer: the Chop Lab's real waveform (whole sample, or the region when zoomed with RT),
// the trimmed region in orange, START / END markers whose labels never overlap.
static void slicer_live(const cc_ui_t *ui, float wx, float wy, float ww, float wh)
{
	const bool slicer = ui->crate_focus == FOCUS_SLICER;
	const bool ready = cc_crate_lab_ready();
	const bool zoom = ui->crate_zoom != 0;
	const ui_wave_t *wv = ready ? ui_lab_wave(!zoom, 200) : NULL;
	char sbuf[32], ebuf[32];
	if (!wv) {
		w_icon(CC_ICON_WAVE, wx + ww * 0.5f - 12, wy + 12, 24, rgba(0x9CE4F4, 0.8f));
		cc_txt_al(CC_FONT_M14, wx + ww * 0.5f, wy + 44, rgb(0xF0F6F8), CC_ALIGN_CENTER,
			cc_crate_busy() ? "DECODING SAMPLE..." : "NO SAMPLE LOADED");
		cc_txt_al(CC_FONT_R13, wx + ww * 0.5f, wy + 66, rgb(0x9AB2BE), CC_ALIGN_CENTER,
			"A on a .wav or a bank entry in AUDIO BANKS loads it here");
		snprintf(sbuf, sizeof sbuf, "START: --");
		snprintf(ebuf, sizeof ebuf, "END: --");
		ctl_label(wx + 8, 488, sbuf, slicer && ui->crate_ctl == CTL_START);
		ctl_label(wx + ww - 8 - cc_text_width(CC_FONT_M13, 0, ebuf), 488, ebuf, slicer && ui->crate_ctl == CTL_END);
		return;
	}
	const cc_chop_lab_t *lab = cc_crate_lab();
	const float x0 = wx + 6, w = ww - 12;
	const float xs = ui_wave_x(wv, x0, w, lab->start), xe = ui_wave_x(wv, x0, w, lab->end);
	cc_r_push_clip(wx, wy, ww, wh);
	cc_r_rect(xs, wy + 2, xe - xs, wh - 4, rgba(0xF4A050, 0.12f));
	// Outside the region in cyan, inside in orange.
	cc_r_push_clip(wx, wy, xs - wx, wh);
	ui_wave_draw(wv, x0, wy + 22, w, wh - 30, rgb(0x9CE4F4), 1.0f);
	cc_r_pop_clip();
	cc_r_push_clip(xs, wy, xe - xs, wh);
	ui_wave_draw(wv, x0, wy + 22, w, wh - 30, rgb(0xF4A050), 1.0f);
	cc_r_pop_clip();
	cc_r_push_clip(xe, wy, wx + ww - xe, wh);
	ui_wave_draw(wv, x0, wy + 22, w, wh - 30, rgb(0x9CE4F4), 1.0f);
	cc_r_pop_clip();
	cc_r_rect(xs - 1, wy + 2, 2, wh - 4, rgb(0xF4A050));
	cc_r_rect(xe - 1, wy + 2, 2, wh - 4, rgb(0xF4A050));
	cc_r_pop_clip();
	snprintf(sbuf, sizeof sbuf, "START: %.2fs", (double)cc_lab_seconds(lab, lab->start));
	snprintf(ebuf, sizeof ebuf, "END: %.2fs", (double)cc_lab_seconds(lab, lab->end));
	const float sw = cc_text_width(CC_FONT_M13, 0, sbuf), ew = cc_text_width(CC_FONT_M13, 0, ebuf);
	// START right of its marker (kept inside), END left of its marker; if they would meet, END goes
	// right of its marker instead, and if there is no room there either, on a second row.
	float sx = xs + 5;
	if (sx + sw > wx + ww - 6)
		sx = wx + ww - 6 - sw;
	float ex = xe - 5 - ew, ey = 488;
	if (ex < sx + sw + 10) {
		ex = xe + 6;
		if (ex + ew > wx + ww - 6) {
			ex = wx + ww - 6 - ew;
			ey = 508;
		}
	}
	ctl_label(sx, 488, sbuf, slicer && ui->crate_ctl == CTL_START);
	ctl_label(ex, ey, ebuf, slicer && ui->crate_ctl == CTL_END);
	if (zoom)
		cc_txt_al(CC_FONT_M12, wx + ww - 8, wy + wh - 16, rgba(0xF4F4F0, 0.8f), CC_ALIGN_RIGHT, "ZOOM: REGION");
}

void scr_crate_draw(const cc_ui_t *ui, bool content_only)
{
	(void)content_only;
	const cc_ui_data_t *d = cc_ui_data();
	const cc_theme_t *t = cc_theme();
	w_glass(262, 143, 953, 497, 14, 0.85f, 0.6f);
	ui_label(CC_FONT_B24, 298, 160, "CRATE DIGGER"); // fitted: bold 25 px

	// Browse games.
	w_panel_titled(297, 200, 348, 417, 10, 29, NULL, CC_FONT_M18);
	ui_label(CC_FONT_M18, 311, 210, ui->crate_net ? "NETWORK PEERS" : "BROWSE GAMES");
	ui_peer_toggle_hint(636, 215, ui->crate_net, "Browse Games", false);
	cc_r_push_clip(297, 229, 348, 386);
	if (ui->crate_net) {
		const ui_peer_ref_t *refs;
		const uint32_t n = ui_peer_items(CC_SHARE_SAMPLES, &refs);
		if (n == 0)
			empty_narrow(471, 410);
		const uint32_t sel = ui->crate_net_sel % (n ? n : 1);
		const uint32_t first = sel >= GAME_ROWS ? sel - (GAME_ROWS - 1) : 0;
		for (uint32_t i = 0; i < GAME_ROWS && first + i < n; i++) {
			const float y = 233 + (float)i * 63;
			const bool is_sel = first + i == sel;
			peer_row(refs[first + i], y, is_sel && ui->crate_focus == FOCUS_GAMES, is_sel);
			if (!is_sel && first + i + 1 != sel && first + i + 1 < n)
				w_divider(306, y + 60, 330);
		}
	} else {
		const uint32_t first = games_first();
		for (uint32_t i = 0; i < d->game_count && i < GAME_ROWS; i++) {
			const float y = 233 + (float)i * 63;
			const bool sel = first + i == ui->crate_game;
			game_row(&d->games[i], y, sel);
			if (!sel && first + i + 1 != ui->crate_game && i + 1 < d->game_count)
				w_divider(306, y + 60, 330);
		}
		if (d->game_count == 0)
			games_empty(471, 410);
	}
	cc_r_pop_clip();

	// Audio banks.
	w_panel_titled(661, 200, 532, 228, 10, 29, NULL, CC_FONT_M18);
	ui_label(CC_FONT_M18, 675, 210, "AUDIO BANKS / XWB CONTENTS");
	const uint32_t ffirst = files_first();
	for (uint32_t i = 0; i < d->file_count && i < FILE_ROWS; i++)
		file_row(&d->files[i], 243 + (float)i * 31.5f, ffirst + i == ui->crate_file);
	if (d->file_count == 0)
		files_empty(ui, 927, 320);

	// Slicer.
	w_panel_titled(661, 445, 532, 172, 10, 29, NULL, CC_FONT_M18);
	ui_label(CC_FONT_M18, 675, 455, "SAMPLE SLICER & TRIM");
	const float wx = 670, wy = 482, ww = 515, wh = 95;
	cc_r_rrect(wx, wy, ww, wh, 6, rgb(0x34505C), rgb(0x1C2C34));
	cc_r_rrect_stroke(wx, wy, ww, wh, 6, 1.0f, rgba(0x0A1418, 0.8f));
	cc_r_rect(wx + 2, wy + wh * 0.5f, ww - 4, 1, rgba(0x8FD8F0, 0.25f));
	char buf[64];
	const bool slicer = ui->crate_focus == FOCUS_SLICER;
	if (ui->demo) {
		slicer_demo(ui, d, wx, wy, ww, wh);
	} else {
		slicer_live(ui, wx, wy, ww, wh);
	}
	const bool ready = cc_crate_lab_ready();
	const cc_chop_lab_t *lab = cc_crate_lab();
	if (ui->demo)
		snprintf(buf, sizeof buf, "PITCH: %+dst", (int)d->slice_pitch);
	else
		snprintf(buf, sizeof buf, "PITCH: %+dst", ready ? (int)lab->pitch : 0);
	ctl_label(677, 563, buf, slicer && ui->crate_ctl == CTL_PITCH);
	if (ui->demo)
		snprintf(buf, sizeof buf, "SAMPLE RATE: %.1fkHz (SWAPPED BIG-ENDIAN)", (double)d->sample_rate_khz);
	else if (ready && lab->rate)
		snprintf(buf, sizeof buf, "SAMPLE RATE: %.1fkHz %s", (double)lab->rate / 1000.0, lab->channels == 1 ? "MONO" : "STEREO");
	else
		snprintf(buf, sizeof buf, "SAMPLE RATE: --");
	cc_txt_al(CC_FONT_M13, 1177, 563, rgb(0xF4F4F0), CC_ALIGN_RIGHT, buf);
	w_button(670, 583, 120, 24, 5, "TRIM", CC_FONT_M14, slicer && ui->crate_ctl == CTL_TRIM);
	const bool loop = cc_crate_lab_ready() && cc_crate_lab()->loop;
	w_button(800, 583, 120, 24, 5, loop ? "LOOP ON" : "LOOP OFF", CC_FONT_M14, slicer && ui->crate_ctl == CTL_LOOP);
	snprintf(buf, sizeof buf, "ASSIGN TO TRACK %02u (%s)", (unsigned)(ui->cursor_track % CC_TRACKS + 1),
		cc_track_info[ui->cursor_track % CC_TRACKS].label + 4);
	w_button(930, 583, 255, 24, 5, buf, CC_FONT_M14, slicer && ui->crate_ctl == CTL_ASSIGN);
	(void)t;
}

// RS on the Crate Digger ("Play Track"): auditions the lab's sample once one is loaded.
bool crate_rs_preview(cc_ui_t *ui)
{
	if (ui->view != CC_VIEW_CRATE_DIGGER || !cc_crate_lab_ready())
		return false;
	char msg[96];
	if (cc_crate_busy())
		snprintf(msg, sizeof msg, "Busy - the Chop Lab is still decoding");
	else if (cc_crate_preview())
		snprintf(msg, sizeof msg, "Preview: %s", cc_crate_lab()->name);
	else
		snprintf(msg, sizeof msg, "Couldn't preview the sample");
	ui_set_status(ui, msg);
	return true;
}
