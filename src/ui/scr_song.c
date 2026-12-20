// ColdChromeBox360 - Song Player / Ripper blade (ui_blades), ui_concepts/03_SONG_PLAYER_RIPPER_BLADE.png.
//
// The reactive 3D visualizer, the disc rip & playlist, and the Time Stretch & Chop Lab. The disc
// ripper (Phase 5) and the stretch engine bind through cc_ui_data(); the visualizer is live from the
// audio meter now.
#include <stdio.h>
#include <string.h>

#include "ui_internal.h"

void song_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	const cc_ui_data_t *d = cc_ui_data();
	const uint32_t n = d->cd_track_count ? d->cd_track_count : 1;
	if (pad->repeat & CC_BTN_DPAD_DOWN)
		ui->song_track = (ui->song_track + 1) % n;
	if (pad->repeat & CC_BTN_DPAD_UP)
		ui->song_track = (ui->song_track + n - 1) % n;
	char msg[64];
	if (cc_pad_pressed(pad, CC_BTN_A))
		ui_play_toggle(ui);
	if (cc_pad_pressed(pad, CC_BTN_X)) {
		snprintf(msg, sizeof msg, "Rip queued: Track %02u", (unsigned)(ui->song_track + 1));
		ui_set_status(ui, msg);
	}
	if (cc_pad_pressed(pad, CC_BTN_Y))
		ui_set_status(ui, "Chop & Slice: transient grid (16th)");
}

static void info_pair(float x, float y, const char *label, const char *value)
{
	const float w = cc_txt_sh(CC_FONT_M14, x, y, rgb(0xC9D4DB), rgba(0x000000, 0.5f), label);
	cc_txt_sh(CC_FONT_B14, x + w + 4, y, rgb(0xFFFFFF), rgba(0x000000, 0.5f), value);
}

void scr_song_draw(const cc_ui_t *ui, bool content_only)
{
	(void)content_only;
	const cc_ui_data_t *d = cc_ui_data();
	const cc_theme_t *t = cc_theme();
	char buf[96];

	// Reactive visualizer.
	w_panel_dark_titled(307, 133, 905, 237, 10, 32, NULL, CC_FONT_B16, 225);
	cc_txt_sh(CC_FONT_B18, 322, 143, ui_tc(0x1A222A, 1.0f, 0xE6EDF5, 1.0f), cc_color_alpha(t->text_shadow, 0.8f),
		"REACTIVE VISUALIZER");
	w_visualizer3d(313, 165, 893, 200, ui);
	snprintf(buf, sizeof buf, "48 kHz // STEREO // %d BPM", ui->demo ? 124 : (int)(ui->song.bpm + 0.5f));
	cc_txt_al(CC_FONT_M14, 760, 347, rgb(0xDCEAF0), CC_ALIGN_CENTER, buf);

	// CD / DVD rip & playlist.
	w_panel_dark_titled(307, 390, 441, 260, 10, 28, NULL, CC_FONT_B18, 0);
	ui_label(CC_FONT_B18, 322, 400, "CD / DVD RIP & PLAYLIST");
	cc_r_rect(309, 419, 437, 26, rgba(0x1A2228, 0.55f));
	cc_txt_sh(CC_FONT_M14, 322, 429, rgb(0xF0F4F6), rgba(0x000000, 0.5f), "Content from inserted disc or HDD folder:");
	cc_r_rect(309, 446, 437, 122, rgba(0x2A3640, 0.65f));
	for (uint32_t i = 0; i < d->cd_track_count && i < 5; i++) {
		const float y = 455 + (float)i * 21.5f;
		const bool sel = i == ui->song_track;
		if (sel) {
			cc_r_rrect(316, y - 6, 424, 23, 4, rgba(0x4E7A90, 0.85f), rgba(0x3A6074, 0.85f));
			cc_r_rrect_stroke(316, y - 6, 424, 23, 4, 1.0f, rgba(0x8ED8F0, 0.5f));
			cc_r_tri(325, y, rgb(0xFFFFFF), 325, y + 10, rgb(0xFFFFFF), 333, y + 5, rgb(0xFFFFFF));
		} else {
			cc_txt(CC_FONT_M14, 324, y, rgb(0xF0F4F6), ">");
		}
		const cc_ui_cd_track_t *tr = &d->cd_tracks[i];
		const float w = cc_txt_sh(CC_FONT_M14, 340, y, rgb(0xF4F7F9), rgba(0x000000, 0.5f), tr->name);
		if (tr->state == 0)
			cc_txt(CC_FONT_M14, 344 + w, y, rgb(0x9AA8B2), "[RIP PENDING]");
	}
	snprintf(buf, sizeof buf, "RIP TO %s (%d%% Complete)", d->rip.dest, (int)(d->rip.progress * 100.0f + 0.5f));
	cc_txt_sh(CC_FONT_M14, 322, 576, rgb(0xF4F7F9), rgba(0x000000, 0.5f), buf);
	w_progress(322, 594, 378, 15, d->rip.progress, ui->time, true);
	snprintf(buf, sizeof buf, "%.1fx", (double)d->rip.speed_x);
	cc_txt(CC_FONT_M14, 707, 596, rgb(0xF4F7F9), buf);
	cc_r_rect(312, 617, 431, 1, rgba(0xFFFFFF, 0.25f));
	float x = w_legend(322, 632, GLYPH_X, "Rip Selected Track", CC_FONT_M14, rgb(0xF4F7F9), rgba(0x000000, 0.5f));
	cc_txt(CC_FONT_M14, x + 6, 627, rgb(0xC9D4DB), "/");
	w_legend(x + 20, 632, GLYPH_Y, "Rip Entire Disc", CC_FONT_M14, rgb(0xF4F7F9), rgba(0x000000, 0.5f));

	// Time stretch & chop lab.
	w_panel_dark_titled(765, 390, 447, 260, 10, 28, NULL, CC_FONT_B18, 0);
	ui_label(CC_FONT_B18, 780, 400, "TIME STRETCH & CHOP LAB");
	cc_r_rect(767, 419, 443, 24, rgba(0x1A2228, 0.55f));
	cc_txt_sh(CC_FONT_M14, 783, 429, rgb(0xF0F4F6), rgba(0x000000, 0.5f), "Track 04 - Synth_Riff_92BPM.cda");
	// Chop strip: five segments over one waveform, chop 1 selected.
	const float cx0 = 779, cy0 = 446, cw = 417, chh = 83;
	cc_r_rrect(cx0, cy0, cw, chh, 4, rgb(0x34505C), rgb(0x22343E));
	static const float seg[6] = { 779, 824, 905, 999, 1097, 1196 };
	for (int i = 0; i < 5; i++) {
		const float sx = seg[i], sw = seg[i + 1] - seg[i] - 2;
		const bool sel = i == 1;
		cc_r_rect(sx, cy0, sw, chh, sel ? rgba(0x6AAABE, 0.55f) : rgba(0x2E4652, 0.6f));
		if (i > 0) {
			cc_r_rect(sx, cy0, sw, 14, sel ? rgba(0xBEE6F2, 0.9f) : rgba(0x9AB2BE, 0.55f));
			// Folded corner marker.
			cc_r_tri(sx, cy0, rgb(0xFFFFFF), sx + 8, cy0, rgb(0xFFFFFF), sx, cy0 + 8, rgb(0xFFFFFF));
			snprintf(buf, sizeof buf, "CHOP %d", i);
			cc_txt(CC_FONT_M12, sx + 6, cy0 + 3, sel ? rgb(0x10202A) : rgb(0xF4F7F9), buf);
		}
		cc_r_push_clip(sx, cy0 + 14, sw, chh - 14);
		w_wave_bars(sx + 3, cy0 + 18, sw - 6, chh - 22, 31u + (uint32_t)i * 3u, sel ? rgb(0xE8FBFF) : rgb(0xA8D4E2), 1.7f);
		cc_r_pop_clip();
	}
	cc_r_rrect_stroke(cx0, cy0, cw, chh, 4, 1.0f, rgba(0x0A1418, 0.8f));
	info_pair(780, 541, "TIME STRETCH:", "92 BPM \xE2\x86\x92 124 BPM (POW_STRETCH ENGINE)");
	info_pair(780, 562, "ALGORITHM:", "GRAIN / PITCH-LOCK");
	info_pair(780, 584, "PITCH:", "+0.0 st");
	info_pair(780, 605, "CHOP MODE:", "TRANSIENT / GRID (16th)");
	info_pair(780, 627, "SLICE ASSIGN:", "TRACK 06");
	const float rw = cc_text_width(CC_FONT_B14, 0, "1.34x");
	info_pair(1196 - rw - 4 - cc_text_width(CC_FONT_M14, 0, "STRETCH RATIO:"), 605, "STRETCH RATIO:", "1.34x");
	const float sw2 = cc_text_width(CC_FONT_B14, 0, "48000 Hz");
	info_pair(1196 - sw2 - 4 - cc_text_width(CC_FONT_M14, 0, "SAMPLES:"), 627, "SAMPLES:", "48000 Hz");
}
