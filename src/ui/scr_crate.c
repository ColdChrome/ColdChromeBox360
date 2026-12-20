// ColdChromeBox360 - Crate Digger blade (ui_blades), ui_concepts/02_CRATE_DIGGER_BLADE.png.
//
// Browse the game library (left), the selected title's XWB banks / waves (right), and the slicer
// with start/end markers over the sample's waveform. Data comes from cc_ui_data() (the storage
// crawler and XWB parser bind there in Phase 4).
#include <stdio.h>
#include <string.h>

#include "ui_internal.h"

enum {
	FOCUS_GAMES = 0,
	FOCUS_FILES,
	FOCUS_SLICER,
	FOCUS_COUNT,
};

void crate_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	const cc_ui_data_t *d = cc_ui_data();
	if (pad->repeat & CC_BTN_DPAD_LEFT)
		ui->crate_focus = ui->crate_focus ? ui->crate_focus - 1 : 0;
	if (pad->repeat & CC_BTN_DPAD_RIGHT)
		ui->crate_focus = ui->crate_focus + 1 < FOCUS_COUNT ? ui->crate_focus + 1 : ui->crate_focus;
	const int dy = (pad->repeat & CC_BTN_DPAD_DOWN) ? 1 : (pad->repeat & CC_BTN_DPAD_UP) ? -1 : 0;
	if (dy && ui->crate_focus == FOCUS_GAMES && d->game_count)
		ui->crate_game = (ui->crate_game + d->game_count + (uint32_t)dy) % d->game_count;
	if (dy && ui->crate_focus == FOCUS_FILES && d->file_count)
		ui->crate_file = (ui->crate_file + d->file_count + (uint32_t)dy) % d->file_count;
	char msg[64];
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		// Preview: audition on the cursor's track until the sampler has the decoded wave.
		cc_audio_audition((uint8_t)ui->cursor_track, cc_track_info[ui->cursor_track % CC_TRACKS].root_note, 110);
		snprintf(msg, sizeof msg, "Preview: %s", d->files[ui->crate_file % CC_UI_MAX_FILES].name);
		ui_set_status(ui, msg);
	}
	if (cc_pad_pressed(pad, CC_BTN_X)) {
		snprintf(msg, sizeof msg, "Slice assigned to %s", cc_track_info[ui->cursor_track % CC_TRACKS].label);
		ui_set_status(ui, msg);
	}
	if (cc_pad_pressed(pad, CC_BTN_Y))
		ui_set_status(ui, "Scanning storage for .xex / GOD / .xbe titles...");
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

void scr_crate_draw(const cc_ui_t *ui, bool content_only)
{
	(void)content_only;
	const cc_ui_data_t *d = cc_ui_data();
	const cc_theme_t *t = cc_theme();
	w_glass(262, 143, 953, 497, 14, 0.85f, 0.6f);
	ui_label(CC_FONT_B24, 298, 160, "CRATE DIGGER"); // fitted: bold 25 px

	// Browse games.
	w_panel_titled(297, 200, 348, 417, 10, 29, NULL, CC_FONT_M18);
	ui_label(CC_FONT_M18, 311, 210, "BROWSE GAMES");
	cc_r_push_clip(297, 229, 348, 386);
	for (uint32_t i = 0; i < d->game_count && i < 6; i++) {
		const float y = 233 + (float)i * 63;
		const bool sel = i == ui->crate_game;
		game_row(&d->games[i], y, sel);
		if (!sel && i + 1 != ui->crate_game && i + 1 < d->game_count)
			w_divider(306, y + 60, 330);
	}
	cc_r_pop_clip();

	// Audio banks.
	w_panel_titled(661, 200, 532, 228, 10, 29, NULL, CC_FONT_M18);
	ui_label(CC_FONT_M18, 675, 210, "AUDIO BANKS / XWB CONTENTS");
	for (uint32_t i = 0; i < d->file_count && i < 6; i++)
		file_row(&d->files[i], 243 + (float)i * 31.5f, i == ui->crate_file);

	// Slicer.
	w_panel_titled(661, 445, 532, 172, 10, 29, NULL, CC_FONT_M18);
	ui_label(CC_FONT_M18, 675, 455, "SAMPLE SLICER & TRIM");
	const float wx = 670, wy = 482, ww = 515, wh = 95;
	cc_r_rrect(wx, wy, ww, wh, 6, rgb(0x34505C), rgb(0x1C2C34));
	cc_r_rrect_stroke(wx, wy, ww, wh, 6, 1.0f, rgba(0x0A1418, 0.8f));
	cc_r_rect(wx + 2, wy + wh * 0.5f, ww - 4, 1, rgba(0x8FD8F0, 0.25f));
	const float span = d->slice_len_s > 0.0f ? d->slice_len_s : 1.0f;
	// Time axis: the sample's length over the display (0.12 s lands at x 733, 0.84 s at 1072 as in
	// the render); the orange part is what has been auditioned so far.
	const float pps = (ww - 12.0f) / (span * 1.08f);
	const float xs = wx + 6 + d->slice_start_s * pps, xend = wx + 6 + d->slice_end_s * pps;
	const float played = ui->demo ? 0.44f : d->slice_start_s + (d->slice_end_s - d->slice_start_s) * 0.45f;
	const float xe = wx + 6 + played * pps;
	// Orange slice (selected region) then the cyan remainder.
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
	snprintf(buf, sizeof buf, "START: %.2fs", (double)d->slice_start_s);
	cc_txt(CC_FONT_M13, xs + 4, 488, rgb(0xF4F4F0), buf);
	snprintf(buf, sizeof buf, "END: %.2fs", (double)d->slice_end_s);
	cc_txt(CC_FONT_M13, xend + 6, 488, rgb(0xF4F4F0), buf);
	snprintf(buf, sizeof buf, "PITCH: %+dst", (int)d->slice_pitch);
	cc_txt(CC_FONT_M13, 677, 563, rgb(0xF4F4F0), buf);
	snprintf(buf, sizeof buf, "SAMPLE RATE: %.1fkHz (SWAPPED BIG-ENDIAN)", (double)d->sample_rate_khz);
	cc_txt_al(CC_FONT_M13, 1177, 563, rgb(0xF4F4F0), CC_ALIGN_RIGHT, buf);
	w_button(670, 583, 120, 24, 5, "TRIM", CC_FONT_M14, ui->crate_focus == FOCUS_SLICER);
	w_button(800, 583, 120, 24, 5, "LOOP OFF", CC_FONT_M14, false);
	snprintf(buf, sizeof buf, "ASSIGN TO TRACK %02u (%s)", (unsigned)(ui->cursor_track % CC_TRACKS + 1),
		cc_track_info[ui->cursor_track % CC_TRACKS].label + 4);
	w_button(930, 583, 255, 24, 5, buf, CC_FONT_M14, false);
	(void)t;
}
