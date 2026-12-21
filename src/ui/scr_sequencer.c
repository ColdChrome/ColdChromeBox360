// ColdChromeBox360 - Sequencer blade (ui_blades), ui_concepts/01_SEQUENCER_BLADE.png.
//
// 8 tracks x 16 steps per page (4 pages for 64-step patterns), lit cells glowing lime (normal) or
// cyan (accent, velocity 127), a cyan playhead fed by the audio meter, per-row VOL / PITCH / DEC /
// CUT knobs, and the macro strip: the live waveform scope, the spectrum, and the four stick macros.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../sequencer/history.h"
#include "../sequencer/theory.h"
#include "ui_internal.h"

// Layout, 1280x720, measured off the render.
#define PANEL_X 300.0f
#define PANEL_Y 155.0f
#define PANEL_W 893.0f
#define PANEL_H 485.0f
#define ROW_X 329.0f
#define ROW_W 857.0f
#define ROW_Y 226.0f
#define ROW_H 33.0f
#define ROW_PITCH 38.5f
#define CELL_X 484.0f
#define CELL_PITCH 35.0f
#define CELL 28.0f
#define KNOB_X 1075.0f
#define KNOB_PITCH 30.4f

enum {
	KNOB_COLUMNS = 4, // VOL, PITCH, DEC, CUT: cursor columns 16..19
};

// Which engine parameter each row knob edits, per track role (see audio/param_info.c).
static int knob_param(uint32_t track, uint32_t knob)
{
	static const int8_t drum[3] = { 1, 2, 9 }, bass[3] = { 12, 8, 5 }, poly[3] = { 3, 12, 6 }, lead[3] = { 1, 6, 2 };
	if (knob == 0)
		return -1; // volume
	const int8_t *m = track < 5 ? drum : track == CC_TRACK_BASS ? bass : track == CC_TRACK_CHORD ? poly : lead;
	return m[knob - 1];
}

static float knob_value(const cc_song_t *s, uint32_t track, uint32_t knob)
{
	const cc_track_t *t = &s->tracks[track];
	const int p = knob_param(track, knob);
	return p < 0 ? cc_clamp01(t->volume / 1.2f) : cc_clamp01(t->params[p]);
}

// --- Input -----------------------------------------------------------------------------------------------

static void edit_knob(cc_ui_t *ui, uint32_t track, uint32_t knob, float delta)
{
	cc_track_t *t = &ui->song.tracks[track];
	const int p = knob_param(track, knob);
	if (!ui->edit_open) {
		cc_cmd_info_t info;
		memset(&info, 0, sizeof info);
		info.kind = CC_CMD_TRACK_PARAMS;
		info.slot = ui->song.current_pattern;
		info.track = (uint8_t)track;
		cc_history_default_label(&info, p < 0 ? "Volume" : cc_engine_param_name(track, (uint32_t)p));
		cc_history_begin(&ui->song, &info);
		ui->edit_open = true;
	}
	if (p < 0)
		t->volume = cc_clamp01(t->volume / 1.2f + delta) * 1.2f;
	else
		t->params[p] = cc_clamp01(t->params[p] + delta);
	ui_mark_dirty(ui);
}

static void edit_step(cc_ui_t *ui, uint32_t track, uint32_t step, float dy, float dx)
{
	// A held + left stick: up/down = velocity, left/right = pitch (in whole steps, accumulated).
	cc_step_t *s = &ui->song.patterns[ui->song.current_pattern % CC_PATTERN_SLOTS].steps[track][step];
	if (!ui->edit_open) {
		cc_cmd_info_t info;
		memset(&info, 0, sizeof info);
		info.kind = CC_CMD_STEP;
		info.slot = ui->song.current_pattern;
		info.track = (uint8_t)track;
		info.step = (uint8_t)step;
		cc_history_default_label(&info, "Edit");
		cc_history_begin(&ui->song, &info);
		ui->edit_open = true;
	}
	int v = (int)s->velocity + (int)lrintf(dy);
	if (v < 1)
		v = 1;
	if (v > 127)
		v = 127;
	s->velocity = (uint8_t)v;
	// Pitch moves one unit at a time once the stick has travelled far enough (about 4 per second at
	// full tilt): a scale degree on melodic tracks, a semitone of tuning on drums, +-24 either way.
	ui->edit_accum += dx;
	while (ui->edit_accum >= 1.0f || ui->edit_accum <= -1.0f) {
		const int d = ui->edit_accum > 0.0f ? 1 : -1;
		ui->edit_accum -= (float)d;
		const int pch = (int)s->pitch + d;
		if (pch >= -24 && pch <= 24)
			s->pitch = (int8_t)pch;
	}
	ui->step_flash[track][step] = 0.6f;
	ui_mark_dirty(ui);
}

static void close_edit(cc_ui_t *ui)
{
	if (ui->edit_open) {
		cc_history_commit(&ui->song);
		ui->edit_open = false;
		ui_publish(ui);
	}
}

void seq_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	const cc_pattern_t *p = &ui->song.patterns[ui->song.current_pattern % CC_PATTERN_SLOTS];
	const uint32_t pages = cc_pattern_length(p) / CC_STEPS_PER_PAGE;
	uint32_t col = ui->cursor_step % CC_STEPS_PER_PAGE;
	const bool on_knob = ui->cursor_step >= CC_STEPS_MAX;
	if (on_knob)
		col = CC_STEPS_PER_PAGE + (ui->cursor_step - CC_STEPS_MAX);

	if (pad->repeat & CC_BTN_DPAD_UP)
		ui->cursor_track = (ui->cursor_track + CC_TRACKS - 1) % CC_TRACKS;
	if (pad->repeat & CC_BTN_DPAD_DOWN)
		ui->cursor_track = (ui->cursor_track + 1) % CC_TRACKS;
	if (pad->repeat & (CC_BTN_DPAD_LEFT | CC_BTN_DPAD_RIGHT)) {
		const int dir = (pad->repeat & CC_BTN_DPAD_RIGHT) ? 1 : -1;
		int c = (int)col + dir;
		if (c < 0) {
			// Past the first column: previous page (wrapping), landing on its last step.
			ui->seq_page = (ui->seq_page + pages - 1) % pages;
			c = CC_STEPS_PER_PAGE - 1;
		} else if (c == CC_STEPS_PER_PAGE && dir > 0 && ui->seq_page + 1 < pages && !on_knob) {
			ui->seq_page++;
			c = 0;
		} else if (c >= CC_STEPS_PER_PAGE + KNOB_COLUMNS) {
			ui->seq_page = 0;
			c = 0;
		}
		col = (uint32_t)c;
		ui->cursor_step = col < CC_STEPS_PER_PAGE ? ui->seq_page * CC_STEPS_PER_PAGE + col
												  : CC_STEPS_MAX + (col - CC_STEPS_PER_PAGE);
	}

	// A: tap toggles the step; held with the left stick edits velocity (or the knob under the cursor).
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		ui->a_edit = true;
		ui->a_moved = false;
		ui->a_toggled = false;
		ui->edit_accum = 0.0f;
		// An empty cell lights on the press itself (no wait for the release); a lit one waits, as
		// holding it with the stick edits its velocity instead of clearing it.
		if (ui->cursor_step < CC_STEPS_MAX && !p->steps[ui->cursor_track][ui->cursor_step].velocity) {
			ui_toggle_step(ui, ui->cursor_track, ui->cursor_step);
			ui->a_toggled = true;
		}
	}
	if (ui->a_edit && cc_pad_held(pad, CC_BTN_A)) {
		const float y = pad->ls.y, x = pad->ls.x;
		if (fabsf(y) > 0.2f || fabsf(x) > 0.2f) {
			ui->a_moved = true;
			if (ui->cursor_step >= CC_STEPS_MAX)
				edit_knob(ui, ui->cursor_track, ui->cursor_step - CC_STEPS_MAX, y * 0.02f * ui_rate_scale(ui));
			else if (p->steps[ui->cursor_track][ui->cursor_step].velocity)
				edit_step(ui, ui->cursor_track, ui->cursor_step, fabsf(y) > 0.2f ? y * 2.5f * ui_rate_scale(ui) : 0.0f,
					fabsf(x) > 0.2f ? x * 0.07f * ui_rate_scale(ui) : 0.0f);
		}
	}
	if (ui->a_edit && (pad->released & CC_BTN_A)) {
		ui->a_edit = false;
		if (ui->a_moved)
			close_edit(ui);
		else if (ui->cursor_step < CC_STEPS_MAX && !ui->a_toggled)
			ui_toggle_step(ui, ui->cursor_track, ui->cursor_step);
		ui->a_toggled = false;
	}
	if (cc_pad_pressed(pad, CC_BTN_X))
		ui_reroll(ui);
	if (cc_pad_pressed(pad, CC_BTN_Y))
		ui_switch_view(ui, CC_VIEW_CRATE_DIGGER, CC_TRANS_SLIDE);
}

// --- Draw ------------------------------------------------------------------------------------------------

static void row_knob(float cx, float cy, float v, const char *label)
{
	const cc_theme_t *t = cc_theme();
	w_knob(cx, cy, 7.0f, v, cc_color_lerp(t->accent_cyan, rgb(0xFFFFFF), 0.25f), false);
	cc_txt_al(CC_FONT_B9, cx, cy + 11.5f, rgba(0xE8EEF2, 0.95f), CC_ALIGN_CENTER, label);
}

static void macro_knob(float cx, float cy, float v, const char *label, const char *stick)
{
	const cc_theme_t *t = cc_theme();
	w_knob(cx, cy, 16.5f, v, cc_color_lerp(t->accent_cyan, rgb(0xFFFFFF), 0.2f), true);
	const cc_color_t sh = rgba(0x10202A, 0.55f);
	cc_text_style_t st = cc_text_style(CC_FONT_B12, rgb(0xFFFFFF));
	st.align = CC_ALIGN_CENTER;
	st.shadow = sh;
	st.shadow_dy = 1;
	cc_text(&st, cx, cy + 27, label);
	st.font = CC_FONT_B9;
	st.color = rgb(0xEEF3F6);
	cc_text(&st, cx, cy + 40, stick);
}

void scr_sequencer_draw(const cc_ui_t *ui, bool content_only)
{
	(void)content_only;
	const cc_theme_t *t = cc_theme();
	const cc_song_t *s = &ui->song;
	const cc_pattern_t *p = &s->patterns[s->current_pattern % CC_PATTERN_SLOTS];
	const uint32_t page = ui->seq_page;

	w_glass(PANEL_X, PANEL_Y, PANEL_W, PANEL_H, 14, 0.0f, 1.0f);
	ui_label(CC_FONT_B22, 337, 174, "SEQUENCER");
	// Page dots when the pattern is longer than one page.
	const uint32_t pages = cc_pattern_length(p) / CC_STEPS_PER_PAGE;
	if (pages > 1) {
		for (uint32_t i = 0; i < pages; i++) {
			const bool on = i == page;
			cc_r_circle(480 + (float)i * 14, 182, on ? 4.5f : 3.5f, on ? t->accent_lime : cc_color_alpha(t->text_secondary, 0.5f),
				on ? cc_color_shade(t->accent_lime, -0.3f) : cc_color_alpha(t->text_secondary, 0.4f));
		}
	}

	// Step numbers.
	char num[4];
	for (uint32_t i = 0; i < CC_STEPS_PER_PAGE; i++) {
		snprintf(num, sizeof num, "%02u", (unsigned)(page * CC_STEPS_PER_PAGE + i + 1));
		cc_txt_al(CC_FONT_M13, CELL_X + (float)i * CELL_PITCH + CELL * 0.5f, 211, ui_ink(), CC_ALIGN_CENTER, num);
	}

	// The cell cursor dims after 6 s without editing but never disappears (A must never toggle an
	// invisible cell); the reference renders (demo state) show none.
	float cursor_a = ui->cursor_idle < 6.0f ? 1.0f : cc_clamp01(1.0f - (ui->cursor_idle - 6.0f) * 2.0f);
	if (!ui->demo && cursor_a < 0.45f)
		cursor_a = 0.45f;
	static const char *const knob_labels[KNOB_COLUMNS] = { "VOL", "PITCH", "DEC", "CUT" };
	// While a blade moves or the vault swings, the flash halos (the costliest part of an all-steps
	// flash) are left out: the pads still flash white.
	w_step_flash_glow(ui->trans_t >= 1.0f && !(ui->vault_t > 0.0f && ui->vault_t < 1.0f));
	for (uint32_t tr = 0; tr < CC_TRACKS; tr++) {
		const float ry = ROW_Y + (float)tr * ROW_PITCH;
		const bool muted = s->tracks[tr].mute || (ui->live.mute_mask & (1u << tr));
		w_row_plate(ROW_X, ry, ROW_W, ROW_H, 5, false);
		char label[32];
		snprintf(label, sizeof label, "%s (%s)", cc_track_info[tr].label, cc_track_info[tr].engine);
		cc_text_style_t ls = cc_text_style(CC_FONT_B16, muted ? t->text_on_dark_dim : t->text_on_dark);
		ls.tracking = -0.6f;
		ls.shadow = rgba(0x000000, 0.45f);
		ls.shadow_dy = 1;
		cc_text(&ls, 339, ry + 12, label);
		// Level LED under the label (meter).
		if (ui->track_level[tr] > 0.02f && !ui->demo)
			cc_r_rect(339, ry + ROW_H - 4, 120.0f * cc_clamp01(ui->track_level[tr]), 1.5f, cc_color_alpha(t->accent_lime, 0.8f));
		for (uint32_t i = 0; i < CC_STEPS_PER_PAGE; i++) {
			const uint32_t step = page * CC_STEPS_PER_PAGE + i;
			const cc_step_t *st = &p->steps[tr][step];
			ui_step_t kind = STEP_OFF;
			if (st->velocity)
				kind = st->velocity >= 120 ? STEP_CYAN : STEP_LIME;
			const float cx = CELL_X + (float)i * CELL_PITCH, cy = ry + 2.5f;
			const bool hit = ui->playing && ui->play_step == step && kind != STEP_OFF;
			w_step(cx, cy, CELL, CELL, kind, kind == STEP_OFF ? 0.0f : (muted ? 0.3f : 1.0f) + (hit ? 0.6f : 0.0f),
				ui->step_flash[tr][step]);
			if (muted && kind != STEP_OFF)
				cc_r_rrect(cx, cy, CELL, CELL, 4, rgba(0x20262C, 0.55f), rgba(0x20262C, 0.55f));
		}
		for (uint32_t k = 0; k < KNOB_COLUMNS; k++)
			row_knob(KNOB_X + (float)k * KNOB_PITCH, ry + 13.5f, knob_value(s, tr, k), knob_labels[k]);
	}

	w_step_flash_glow(true);

	// Cursor.
	if (cursor_a > 0.0f && !ui->demo) {
		cc_r_set_alpha(cc_r_alpha() * cursor_a);
		const float ry = ROW_Y + (float)ui->cursor_track * ROW_PITCH;
		if (ui->cursor_step >= CC_STEPS_MAX) {
			const float kx = KNOB_X + (float)(ui->cursor_step - CC_STEPS_MAX) * KNOB_PITCH;
			w_cursor(kx - 14, ry + 1, 28, ROW_H - 2, 6, ui->time);
		} else if (ui->cursor_step / CC_STEPS_PER_PAGE == page) {
			const float cx = CELL_X + (float)(ui->cursor_step % CC_STEPS_PER_PAGE) * CELL_PITCH;
			w_cursor(cx - 3, ry - 0.5f, CELL + 6, CELL + 6, 6, ui->time);
		}
		cc_r_set_alpha(cc_r_alpha() / cursor_a);
	}

	// Playhead: a cyan light bar through the current column, gliding with the step clock.
	if (ui->playing && ui->play_step / CC_STEPS_PER_PAGE == page) {
		const float col = (float)(ui->play_step % CC_STEPS_PER_PAGE);
		const float x = CELL_X + col * CELL_PITCH + CELL * 0.5f + (ui->demo ? 0.0f : ui->play_frac * 0.0f);
		const cc_color_t c = cc_color_lerp(t->accent_cyan, rgb(0xFFFFFF), 0.35f);
		cc_r_glow(x - 1.5f, ROW_Y - 1, 3, (float)CC_TRACKS * ROW_PITCH - 3, 1.5f, 8.0f, cc_color_alpha(t->accent_cyan, 0.55f));
		cc_r_rect(x - 1.0f, ROW_Y - 1, 2.0f, (float)CC_TRACKS * ROW_PITCH - 3, c);
	}

	// Macro strip.
	const float my = 541;
	w_glass(330, my, 856, 91, 10, 0.55f, 0.5f);
	// Waveform scope (warm orange on smoked brown glass).
	w_display(340, 551, 217, 72, 6);
	cc_r_rrect(340, 551, 217, 72, 6, rgba(0x3A2216, 0.85f), rgba(0x1E120C, 0.9f));
	cc_r_rect(344, 587, 209, 1, rgba(0xF2A050, 0.35f));
	if (ui->demo || !ui->playing)
		w_wave(346, 553, 205, 68, 7, rgb(0xF6B060), 1.4f, ui->demo ? 1.25f : 0.3f);
	else
		w_scope(346, 553, 205, 68, ui->scope, CC_SCOPE_POINTS, rgb(0xF6B060));
	// Spectrum (navy grid, warm to cool bars with peak caps).
	w_display(571, 551, 135, 72, 6);
	for (int i = 1; i < 6; i++)
		cc_r_rect(571 + (float)i * 22.5f, 553, 1, 68, rgba(0x5C8CB0, 0.22f));
	for (int i = 1; i < 6; i++)
		cc_r_rect(573, 551 + (float)i * 12, 131, 1, rgba(0x5C8CB0, 0.22f));
	float bands[20];
	for (int i = 0; i < 20; i++)
		bands[i] = ui->spectrum[(i * CC_SPECTRUM_BARS) / 20] * 0.85f;
	w_spectrum(575, 556, 127, 62, bands, 20, ui->time, true);
	const float filt = s->master_filter, res = s->master_resonance, dly = s->delay_mix, sc = s->sidechain_pump;
	macro_knob(781, 573, filt, "FILTER CUTOFF", "(L-STICK)");
	macro_knob(893, 573, res, "RESONANCE", "(L-STICK)");
	macro_knob(1005, 573, dly, "DELAY MIX", "(R-STICK)");
	macro_knob(1117, 573, sc, "SIDECHAIN PUMP", "(R-STICK)");
}
