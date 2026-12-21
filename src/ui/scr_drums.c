// ColdChromeBox360 - Drum Synths blade (ui_concepts/04) and its Synth Rack sub-view
// (ui_concepts/08_QUICK_MENU_UNDO_REDO_v1.png, whose picture is the Synth Rack) (ui_blades).
//
// Drum Synths: the 8-track mixer / voice select (meters, faders, solo / mute), the selected voice's
// ten synthesis knobs (names and value text from the engine, audio/param_info.c), its envelope, and
// the stick macro / FX routing card. The Synth Rack: poly keys, bass and lead/arp sections with
// their knobs, ADSR faders, scopes and the piano strip.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../sequencer/history.h"
#include "ui_internal.h"

enum {
	DRUM_KNOBS = 10,
};

// Knob grid of the voice engine panel (centres measured off 04).
static const float k_knob_xy[DRUM_KNOBS][2] = {
	{ 590, 268 }, { 682, 268 }, { 774, 268 }, { 886, 268 },
	{ 610, 355 }, { 738, 355 }, { 870, 355 },
	{ 615, 442 }, { 740, 442 }, { 870, 442 },
};

static void begin_param_edit(cc_ui_t *ui, uint32_t track, const char *verb)
{
	if (ui->edit_open)
		return;
	cc_cmd_info_t info;
	memset(&info, 0, sizeof info);
	info.kind = CC_CMD_TRACK_PARAMS;
	info.slot = ui->song.current_pattern;
	info.track = (uint8_t)track;
	cc_history_default_label(&info, verb);
	cc_history_begin(&ui->song, &info);
	ui->edit_open = true;
}

static void end_param_edit(cc_ui_t *ui)
{
	if (!ui->edit_open)
		return;
	cc_history_commit(&ui->song);
	ui->edit_open = false;
	ui_publish(ui);
}

void drums_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	// D-pad up/down picks the voice, left/right the parameter; A held + left stick turns it.
	if (pad->repeat & CC_BTN_DPAD_DOWN)
		ui->drum_voice = (ui->drum_voice + 1) % CC_TRACKS;
	if (pad->repeat & CC_BTN_DPAD_UP)
		ui->drum_voice = (ui->drum_voice + CC_TRACKS - 1) % CC_TRACKS;
	if (pad->repeat & CC_BTN_DPAD_RIGHT)
		ui->drum_param = (ui->drum_param + 1) % DRUM_KNOBS;
	if (pad->repeat & CC_BTN_DPAD_LEFT)
		ui->drum_param = (ui->drum_param + DRUM_KNOBS - 1) % DRUM_KNOBS;
	ui->cursor_track = ui->drum_voice;
	cc_track_t *tr = &ui->song.tracks[ui->drum_voice];
	if (cc_pad_held(pad, CC_BTN_A) && fabsf(pad->ls.y) > 0.15f) {
		ui->a_edit = true; // the stick edits instead of driving the filter macro
		begin_param_edit(ui, ui->drum_voice, cc_engine_param_name(ui->drum_voice, ui->drum_param));
		tr->params[ui->drum_param] = cc_clamp01(tr->params[ui->drum_param] + pad->ls.y * 0.015f * ui_rate_scale(ui));
		ui_mark_dirty(ui);
	}
	if (pad->released & CC_BTN_A) {
		ui->a_edit = false;
		end_param_edit(ui);
	}
	if (cc_pad_pressed(pad, CC_BTN_X))
		cc_audio_audition((uint8_t)ui->drum_voice, cc_track_info[ui->drum_voice].root_note, 112);
	char msg[96];
	if (cc_pad_pressed(pad, CC_BTN_Y)) {
		if (ui->drum_voice < 5) {
			// Y cycles the five kits: 808 > 909 > HYBRID > SYNTH > USER WAV.
			begin_param_edit(ui, ui->drum_voice, "Swap Kit");
			tr->kit = (uint8_t)((tr->kit + 1) % CC_KIT_COUNT);
			end_param_edit(ui);
			if (tr->kit == CC_KIT_USER_WAV)
				snprintf(msg, sizeof msg, "%s: USER WAV kit (assign a slice from the Crate Digger, X)", cc_track_info[ui->drum_voice].label);
			else
				snprintf(msg, sizeof msg, "%s: %s kit", cc_track_info[ui->drum_voice].label, cc_kit_name((cc_kit_t)tr->kit));
		} else {
			snprintf(msg, sizeof msg, "%s is a synth: kits are for drum tracks 01-05 (LS: Synth Rack)", cc_track_info[ui->drum_voice].label);
		}
		ui_set_status(ui, msg);
	}
	// Triggers, in the legend's order "Solo / Mute Track": LT solos, RT mutes the selected voice.
	if (cc_pad_pressed(pad, CC_BTN_LT) || cc_pad_pressed(pad, CC_BTN_RT)) {
		const bool solo = cc_pad_pressed(pad, CC_BTN_LT);
		begin_param_edit(ui, ui->drum_voice, solo ? "Solo" : "Mute");
		if (solo)
			tr->solo = !tr->solo;
		else
			tr->mute = !tr->mute;
		end_param_edit(ui);
		snprintf(msg, sizeof msg, "%s %s %s", cc_track_info[ui->drum_voice].label, solo ? "Solo" : "Mute",
			(solo ? tr->solo : tr->mute) ? "ON" : "OFF");
		ui_set_status(ui, msg);
	}
}

static void voice_row(const cc_ui_t *ui, uint32_t i, float y)
{
	const cc_theme_t *t = cc_theme();
	const cc_track_t *tr = &ui->song.tracks[i];
	const bool sel = i == ui->drum_voice;
	const float x = 279, w = 230, h = 40;
	if (sel)
		cc_r_glow(x, y, w, h, 6, 8.0f, cc_color_alpha(t->accent_lime, 0.5f));
	cc_r_rrect(x, y, w, h, 6, rgb(0x5A666F), rgb(0x3A454E));
	cc_r_rrect(x + 1, y + 1, w - 2, h * 0.45f, 5, rgba(0xFFFFFF, 0.14f), rgba(0xFFFFFF, 0.02f));
	cc_r_rrect_stroke(x, y, w, h, 6, sel ? 2.0f : 1.0f, sel ? cc_color_lerp(t->accent_lime, rgb(0xFFFFFF), 0.2f) : rgba(0xA8B4BC, 0.6f));
	cc_r_line(x + 7, y + 9, x + 10.5f, y + 12.5f, 1.6f, rgb(0xE8EEF2));
	cc_r_line(x + 10.5f, y + 12.5f, x + 7, y + 16, 1.6f, rgb(0xE8EEF2));
	cc_txt_sh(CC_FONT_B14, x + 19, y + 7, rgb(0xFFFFFF), rgba(0x000000, 0.5f), cc_track_info[i].label);
	char sub[24];
	snprintf(sub, sizeof sub, "[%s %s]", i < 5 ? cc_kit_name((cc_kit_t)tr->kit) : cc_track_info[i].engine,
		i < 5 ? "DSP" : "SYNTH");
	cc_txt(CC_FONT_R12, x + 19, y + 25, rgb(0xC4CED5), sub);
	// Level meter: green -> amber -> red segments.
	const float mx = 389, mw = 73;
	cc_r_rect(mx, y + 5, mw, 7, rgb(0x1E262C));
	const float lv = cc_clamp01(ui->track_level[i]);
	const float lit = mw * lv;
	cc_r_rect_hgrad(mx + 1, y + 6, fmaxf(0.0f, lit - 2), 5, rgb(0x5CC83C), lv > 0.75f ? rgb(0xF0A030) : rgb(0x9CD84A));
	if (sel)
		cc_r_rect(mx + mw * 0.92f, y + 5, 2, 7, rgb(0xE84030));
	// Fader.
	const float fx = sel ? 402 : 389, fw = sel ? 30 : 73;
	cc_r_rect(fx, y + 27, fw, 3, rgb(0x1E262C));
	cc_r_rect(fx, y + 27, fw * cc_clamp01(tr->volume / 1.2f), 3, rgba(0xC8D2D8, 0.6f));
	const float kx = fx + fw * cc_clamp01(tr->volume / 1.2f);
	cc_r_rrect(kx - 3, y + 22, 6, 12, 2, rgb(0xF4F7F9), rgb(0xA8B4BC));
	if (sel) {
		cc_r_glow_disc(393, y + 28, 6, cc_color_alpha(t->accent_lime, 0.7f));
		cc_r_circle(393, y + 28, 3.5f, t->lime_hi, t->accent_lime);
		w_chip(437, y + 23, 11, 11, "S", CC_FONT_B9, t->accent_amber, tr->solo);
		w_chip(451, y + 23, 11, 11, "M", CC_FONT_B9, rgb(0xE04030), tr->mute || ui->demo);
	}
	// Small pan / drive knob.
	w_knob_chrome(486, y + 20, 9, 0.5f + tr->pan * 0.5f, rgba(0xFFFFFF, 0.0f));
}

static void envelope(float x, float y, float w, float h, float decay)
{
	cc_r_rrect(x, y, w, h, 6, rgb(0x16262E), rgb(0x0C171C));
	cc_r_rrect_stroke(x, y, w, h, 6, 1.0f, rgba(0x6A8A98, 0.5f));
	cc_r_rect(x + w * 0.42f, y + 4, 1, h - 8, rgba(0x9AB8C4, 0.3f));
	cc_r_rect(x + 4, y + h * 0.5f, w - 8, 1, rgba(0x9AB8C4, 0.2f));
	enum { N = 60 };
	float amp[2 * N], pitch[2 * N];
	const float sus = 0.48f;
	for (int i = 0; i < N; i++) {
		const float u = (float)i / (N - 1);
		const float px = x + 8 + u * (w - 16);
		// Amp: instant attack, decay to a sustain shelf, release after the gate (42%).
		float a = u < 0.42f ? sus + (1.0f - sus) * expf(-u * 28.0f) : sus * expf(-(u - 0.42f) * (10.0f / (0.3f + decay)));
		// Pitch envelope: a quick rise and fall.
		float p = u < 0.03f ? u / 0.03f * 0.82f : 0.82f * expf(-(u - 0.03f) * 18.0f) * 0.6f + sus * 0.95f * (u < 0.42f ? 1.0f : expf(-(u - 0.42f) * 14.0f));
		if (u > 0.42f)
			p = sus * 0.95f * expf(-(u - 0.42f) * 9.0f);
		amp[2 * i] = pitch[2 * i] = px;
		amp[2 * i + 1] = y + h - 8 - a * (h - 18);
		pitch[2 * i + 1] = y + h - 8 - fminf(p, 1.0f) * (h - 18);
	}
	cc_r_polyline(pitch, N, 4.0f, rgba(0xF0A040, 0.18f));
	cc_r_polyline(pitch, N, 1.6f, rgb(0xF4A84A));
	cc_r_polyline(amp, N, 5.0f, rgba(0x5CE0F0, 0.2f));
	cc_r_polyline(amp, N, 1.8f, rgb(0x8CF0FA));
	cc_r_circle(amp[0], amp[1], 4, rgb(0xC8FCFF), rgb(0x40C8E0));
	cc_r_circle(x + 8 + 0.42f * (w - 16), y + h - 8 - sus * (h - 18), 4, rgb(0xE8F0F2), rgb(0x8A9AA2));
	cc_r_circle(pitch[0], y + h - 8, 4, rgb(0xFFD8A0), rgb(0xE08A2A));
}

static void stick_card(float cx, float cy, const char *title, const char *what)
{
	cc_r_glow_disc(cx, cy + 4, 46, rgba(0x000000, 0.45f));
	cc_r_circle(cx, cy, 33, rgb(0x8A969E), rgb(0x2A3238));
	cc_r_circle(cx, cy, 30, rgb(0x2A3036), rgb(0x0E1216));
	cc_r_circle(cx, cy, 21, rgb(0x3A4248), rgb(0x161A1E));
	cc_r_ring(cx, cy, 15, 16, 0, 6.2831853f, rgba(0x000000, 0.6f));
	cc_r_ellipse(cx - 5, cy - 9, 12, 6, &(cc_grad_t){ .n = 2, .pos = { 0, 1 }, .col = { rgba(0xFFFFFF, 0.25f), rgba(0xFFFFFF, 0.0f) } }, 90.0f);
	cc_txt_sh(CC_FONT_B16, cx + 54, cy - 20, rgb(0xFFFFFF), rgba(0x000000, 0.5f), title);
	cc_txt(CC_FONT_M14, cx + 54, cy - 2, rgb(0xC9D4DB), what);
	cc_txt(CC_FONT_R12, cx + 54, cy + 15, rgb(0xA8B6BF), "(Morph XY)");
}

static void fx_card(float y, const char *title, const char *value)
{
	cc_r_rrect(972, y, 230, 49, 6, rgb(0x4E5A63), rgb(0x343E46));
	cc_r_rrect(973, y + 1, 228, 20, 5, rgba(0xFFFFFF, 0.12f), rgba(0xFFFFFF, 0.02f));
	cc_r_rrect_stroke(972, y, 230, 49, 6, 1.0f, rgba(0xB8C4CC, 0.55f));
	cc_r_line(982, y + 10, 985.5f, y + 13.5f, 1.6f, rgb(0xE8EEF2));
	cc_r_line(985.5f, y + 13.5f, 982, y + 17, 1.6f, rgb(0xE8EEF2));
	cc_txt_sh(CC_FONT_B14, 993, y + 9, rgb(0xFFFFFF), rgba(0x000000, 0.5f), title);
	cc_txt(CC_FONT_R13, 993, y + 28, rgb(0xC9D4DB), value);
}

void scr_drums_draw(const cc_ui_t *ui, bool content_only)
{
	(void)content_only;
	const cc_theme_t *t = cc_theme();
	const uint32_t v = ui->drum_voice % CC_TRACKS;
	const cc_track_t *tr = &ui->song.tracks[v];
	char buf[64];

	// Mixer / voice select.
	w_panel_steel(268, 185, 251, 425, 8, 27, "DRUM KIT MIXER & VOICE SELECT", CC_FONT_B14);
	for (uint32_t i = 0; i < CC_TRACKS; i++)
		voice_row(ui, i, 226 + (float)i * 47.4f);

	// Voice synthesis engine.
	snprintf(buf, sizeof buf, "VOICE SYNTHESIS ENGINE - %s (%s)", cc_track_info[v].label, cc_track_info[v].engine);
	w_panel_steel(537, 185, 406, 425, 8, 27, buf, CC_FONT_B14);
	for (uint32_t k = 0; k < DRUM_KNOBS; k++) {
		const float cx = k_knob_xy[k][0], cy = k_knob_xy[k][1];
		const float val = tr->params[k];
		const bool focus = k == ui->drum_param && !ui->demo;
		if (focus)
			cc_r_glow_disc(cx, cy, 34, cc_color_alpha(t->accent_cyan, 0.35f));
		w_knob_chrome(cx, cy, 14, val, cc_color_lerp(t->accent_cyan, rgb(0xFFFFFF), 0.2f));
		cc_text_style_t st = cc_text_style(CC_FONT_B12, rgb(0xFFFFFF));
		st.align = CC_ALIGN_CENTER;
		st.shadow = rgba(0x000000, 0.5f);
		st.shadow_dy = 1;
		cc_text(&st, cx, cy - 38, cc_engine_param_name_for(tr, v, k));
		cc_engine_param_format(tr, v, k, val, buf, sizeof buf);
		st.font = CC_FONT_M13;
		st.color = rgb(0xE8EEF2);
		cc_text(&st, cx, cy + 23, buf);
	}
	envelope(548, 490, 384, 110, tr->params[2]);

	// Stick macros & FX routing.
	w_panel_steel(962, 185, 250, 425, 8, 27, "STICK MACRO & FX ROUTING", CC_FONT_B14);
	stick_card(1022, 268, "LEFT STICK [L]:", "PITCH & TONE");
	stick_card(1022, 355, "RIGHT STICK [R]:", "DRIVE & DECAY");
	cc_r_rect(972, 412, 230, 1, rgba(0x000000, 0.4f));
	cc_r_rect(972, 413, 230, 1, rgba(0xFFFFFF, 0.15f));
	snprintf(buf, sizeof buf, "TUBE WARMTH [%d%%]", (int)(tr->params[6] * 100.0f + 0.5f) > 0 ? (int)(tr->params[6] * 100.0f + 0.5f) : 25);
	fx_card(431, "DISTORTION:", ui->demo ? "TUBE WARMTH [25%]" : buf);
	fx_card(490, "COMPRESSOR:", "THRESH -18dB  |  RATIO 4:1");
	snprintf(buf, sizeof buf, "DELAY [%d%%]  |  REVERB [5%%]", (int)(ui->song.delay_mix * 100.0f + 0.5f));
	fx_card(550, "MASTER SEND:", ui->demo ? "DELAY [12%]  |  REVERB [5%]" : buf);
}

// --- Synth Rack (08) ---------------------------------------------------------------------------------------

enum {
	SYN_POLY = 0,
	SYN_BASS,
	SYN_ARP,
	SYN_SECTIONS,
};

void synth_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	if (pad->repeat & CC_BTN_DPAD_DOWN)
		ui->synth_section = (ui->synth_section + 1) % SYN_SECTIONS;
	if (pad->repeat & CC_BTN_DPAD_UP)
		ui->synth_section = (ui->synth_section + SYN_SECTIONS - 1) % SYN_SECTIONS;
	if (pad->repeat & CC_BTN_DPAD_RIGHT)
		ui->synth_param = (ui->synth_param + 1) % 7;
	if (pad->repeat & CC_BTN_DPAD_LEFT)
		ui->synth_param = (ui->synth_param + 6) % 7;
	const uint32_t track = ui->synth_section == SYN_POLY ? CC_TRACK_CHORD : ui->synth_section == SYN_BASS ? CC_TRACK_BASS : CC_TRACK_LEAD;
	ui->cursor_track = track;
	cc_track_t *tr = &ui->song.tracks[track];
	static const uint8_t poly_map[7] = { 1, 3, 5, 6, 7, 11, 14 }, bass_map[7] = { 1, 0, 5, 6, 7, 9, 4 },
						 lead_map[7] = { 0, 1, 2, 3, 11, 12, 13 };
	const uint8_t *map = track == CC_TRACK_CHORD ? poly_map : track == CC_TRACK_BASS ? bass_map : lead_map;
	if (cc_pad_held(pad, CC_BTN_A) && fabsf(pad->ls.y) > 0.15f) {
		ui->a_edit = true;
		const uint32_t p = map[ui->synth_param % 7];
		begin_param_edit(ui, track, cc_engine_param_name(track, p));
		tr->params[p] = cc_clamp01(tr->params[p] + pad->ls.y * 0.015f * ui_rate_scale(ui));
		ui_mark_dirty(ui);
	}
	if (pad->released & CC_BTN_A) {
		ui->a_edit = false;
		end_param_edit(ui);
	}
	if (cc_pad_pressed(pad, CC_BTN_X))
		cc_audio_audition((uint8_t)track, cc_track_info[track].root_note, 110);
	if (cc_pad_pressed(pad, CC_BTN_Y)) {
		ui->qm_open = true; // legend: "Quick-Menu (Undo/Redo)"
		ui->qm_sel = CC_QM_UNDO;
	}
	// Triggers shift the audition octave.
	if (cc_pad_pressed(pad, CC_BTN_LT) || cc_pad_pressed(pad, CC_BTN_RT)) {
		begin_param_edit(ui, track, "Octave");
		const int dir = cc_pad_pressed(pad, CC_BTN_RT) ? 1 : -1;
		const uint32_t idx = track == CC_TRACK_BASS ? 2 : 13;
		tr->params[idx] = cc_clamp01(tr->params[idx] + 0.25f * (float)dir);
		end_param_edit(ui);
	}
}

static void syn_panel(float y, float h, const char *title, const char *right)
{
	w_glass(370, y, 842, h, 10, 0.75f, 0.45f);
	ui_label(CC_FONT_B20, 384, y + 13, title);
	if (right)
		ui_label_al(CC_FONT_M16, 1198, y + 15, CC_ALIGN_RIGHT, right);
}

static void syn_knob(float cx, float cy, float v, const char *name, const char *val, cc_color_t arc, bool focus)
{
	const cc_theme_t *t = cc_theme();
	if (focus)
		cc_r_glow_disc(cx, cy, 30, cc_color_alpha(arc, 0.35f));
	w_knob_chrome(cx, cy, 16, v, arc);
	ui_label_al(CC_FONT_M11, cx, cy + 26, CC_ALIGN_CENTER, name);
	cc_txt_al(CC_FONT_R11, cx, cy + 39, t->text_secondary, CC_ALIGN_CENTER, val);
}

static void mode_buttons(float x, float y, const char *const *names, uint32_t n, uint32_t on, cc_color_t lit)
{
	const cc_theme_t *t = cc_theme();
	for (uint32_t i = 0; i < n; i++) {
		const float by = y + (float)i * 21.5f;
		if (i == on) {
			cc_r_glow(x, by, 85, 17, 4, 5.0f, cc_color_alpha(lit, 0.5f));
			cc_r_rrect(x, by, 85, 17, 4, cc_color_lerp(lit, rgb(0xFFFFFF), 0.55f), lit);
			cc_r_rrect_stroke(x, by, 85, 17, 4, 1.0f, cc_color_shade(lit, -0.3f));
		} else {
			cc_r_rrect(x, by, 85, 17, 4, t->button_top, t->button_bottom);
			cc_r_rrect_stroke(x, by, 85, 17, 4, 1.0f, t->button_rim);
		}
		cc_txt_al(CC_FONT_M12, x + 42.5f, by + 4.5f, i == on ? rgb(0x10202A) : t->button_text, CC_ALIGN_CENTER, names[i]);
	}
}

static void scope_box(float x, float y, float w, float h, cc_color_t c, uint32_t seed, bool square)
{
	cc_r_rrect(x - 3, y - 3, w + 6, h + 6, 6, rgb(0xE8EEF2), rgb(0x8A969E));
	cc_r_rrect(x, y, w, h, 4, square ? rgb(0x3A2410) : rgb(0x0C3038), square ? rgb(0x1A0E06) : rgb(0x061418));
	for (int i = 1; i < 6; i++)
		cc_r_rect(x + (float)i * w / 6.0f, y + 2, 1, h - 4, cc_color_alpha(c, 0.12f));
	for (int i = 1; i < 4; i++)
		cc_r_rect(x + 2, y + (float)i * h / 4.0f, w - 4, 1, cc_color_alpha(c, 0.12f));
	float pts[2 * 64];
	for (int i = 0; i < 64; i++) {
		const float u = (float)i / 63.0f;
		float s;
		if (square)
			s = 0.55f * sinf(u * 18.0f + (float)seed) + 0.35f * (fmodf(u * 4.0f, 1.0f) < 0.15f ? 1.0f : -0.25f);
		else
			s = 0.5f * sinf(u * 25.0f) + 0.35f * sinf(u * 57.0f + 1.0f) * sinf(u * 6.0f);
		pts[2 * i] = x + 4 + u * (w - 8);
		pts[2 * i + 1] = y + h * 0.5f - s * h * 0.38f;
	}
	cc_r_polyline(pts, 64, 4.0f, cc_color_alpha(c, 0.2f));
	cc_r_polyline(pts, 64, 1.6f, c);
	cc_r_rrect(x + 1, y + 1, w - 2, h * 0.4f, 3, rgba(0xFFFFFF, 0.12f), rgba(0xFFFFFF, 0.0f));
}

static void piano(float x, float y, float w, float h, const cc_ui_t *ui)
{
	const cc_theme_t *t = cc_theme();
	cc_r_rrect(x - 3, y - 3, w + 6, h + 6, 6, rgb(0x3A444C), rgb(0x1A2026));
	// Transport column.
	cc_r_rect(x, y, 22, h, rgb(0x2A3238));
	cc_r_rect(x + 2, y + 2, 18, 22, rgba(0x2CD4E8, 0.35f));
	cc_r_rect(x + 8, y + 8, 2, 10, rgb(0x9CF0FA));
	cc_r_rect(x + 12, y + 8, 2, 10, rgb(0x9CF0FA));
	cc_r_tri(x + 7, y + 34, rgb(0xF0A030), x + 7, y + 44, rgb(0xF0A030), x + 15, y + 39, rgb(0xF0A030));
	cc_r_tri(x + 7, y + 60, rgb(0xC8D0D6), x + 7, y + 70, rgb(0xC8D0D6), x + 15, y + 65, rgb(0xC8D0D6));
	const float kx = x + 24, kw = (w - 24) / 15.0f;
	// Lit keys: cyan (held chord), amber (arp step) as in the render.
	static const int8_t lit[15] = { 0, 0, 0, 1, 0, 2, 1, 0, 2, 0, 0, 0, 0, 0, 0 };
	for (int i = 0; i < 15; i++) {
		const float k0 = kx + (float)i * kw;
		const int l = ui->demo || ui->playing ? lit[i] : 0;
		const cc_color_t top = l == 1 ? rgb(0xC8F4FA) : l == 2 ? rgb(0xFCE2B0) : rgb(0xFFFFFF);
		const cc_color_t bot = l == 1 ? rgb(0x8EE4F0) : l == 2 ? rgb(0xF2C070) : rgb(0xDCE2E6);
		cc_r_rrect(k0 + 0.5f, y, kw - 1, h, 2, top, bot);
		cc_r_rect(k0 + kw - 0.5f, y, 1, h, rgba(0x000000, 0.25f));
	}
	static const int8_t black[15] = { 1, 1, 0, 1, 1, 1, 0, 1, 1, 0, 1, 1, 1, 0, 0 };
	for (int i = 0; i < 14; i++)
		if (black[i]) {
			const float bx = kx + (float)(i + 1) * kw - kw * 0.3f;
			cc_r_rrect(bx, y, kw * 0.6f, h * 0.6f, 2, rgb(0x2A2E32), rgb(0x0A0C0E));
			cc_r_rect(bx + 2, y + 2, kw * 0.6f - 4, h * 0.6f - 8, rgba(0xFFFFFF, 0.08f));
		}
	cc_txt(CC_FONT_M12, kx + 10, y + h - 18, rgb(0x2A3036), "C2");
	cc_txt(CC_FONT_M12, kx + 7 * kw + 6, y + h - 18, rgb(0x2A3036), "C3");
	cc_txt(CC_FONT_M12, kx + 14 * kw + 4, y + h - 18, rgb(0x2A3036), "C4");
	(void)t;
}

void scr_synth_draw(const cc_ui_t *ui, bool content_only)
{
	(void)content_only;
	const cc_theme_t *t = cc_theme();
	const cc_song_t *s = &ui->song;
	char buf[48];
	const cc_color_t cyan = cc_color_lerp(t->accent_cyan, rgb(0xFFFFFF), 0.15f), amber = t->accent_amber;

	// Polyphonic keyboard synth.
	syn_panel(155, 162, "POLYPHONIC KEYBOARD SYNTH", "Keys / Chords / Pads");
	ui_label(CC_FONT_M14, 384, 196, "DUAL OSCILLATOR + FM E-PIANO MODE  [VOICES: 6]");
	static const char *const poly_modes[4] = { "DUAL OSC", "FM E-PIANO", "SUPER-SAW", "PADS" };
	const cc_track_t *pk = &s->tracks[CC_TRACK_CHORD];
	mode_buttons(385, 219, poly_modes, 4, pk->params[0] > 0.55f ? 1 : 0, cyan);
	cc_r_rect(484, 219, 1, 84, rgba(0x000000, 0.15f));
	static const uint8_t poly_k[5] = { 1, 3, 5, 6, 7 };
	static const char *const poly_n[5] = { "OSC 1 SHAPE", "OSC 2 DETUNE", "UNISON", "CUTOFF", "RESONANCE" };
	static const char *const poly_v[5] = { "SAW", "+12c", "3x", "1.4kHz", "45%" };
	static const float poly_x[5] = { 529, 609, 686, 765, 843 };
	for (int i = 0; i < 5; i++) {
		const uint32_t p = poly_k[i];
		cc_engine_param_format(pk, CC_TRACK_CHORD, p, pk->params[p], buf, sizeof buf);
		syn_knob(poly_x[i], 248, pk->params[p], poly_n[i], ui->demo ? poly_v[i] : buf, cyan,
			!ui->demo && ui->synth_section == SYN_POLY && ui->synth_param == (uint32_t)i);
	}
	// ADSR faders.
	static const char *const adsr[4] = { "A", "D", "S", "R" };
	static const char *const adsr_v[4] = { "12ms", "240ms", "68%", "350ms" };
	for (int i = 0; i < 4; i++) {
		const float fx = 902 + (float)i * 38;
		ui_label_al(CC_FONT_M12, fx + 8, 219, CC_ALIGN_CENTER, adsr[i]);
		w_fader(fx, 233, 16, 50, pk->params[11 + i], true, cyan);
		cc_txt_al(CC_FONT_R12, fx + 8, 292, t->text_secondary, CC_ALIGN_CENTER, adsr_v[i]);
	}
	scope_box(1060, 206, 136, 92, rgb(0x6CE8F4), 1, false);

	// Expansive bass synth.
	syn_panel(330, 162, "EXPANSIVE BASS SYNTH", "Mono / Acid / Sub");
	ui_label(CC_FONT_M14, 384, 370, "MONO SUB-BASS + 24dB ACID LADDER FILTER  [GLIDE: ON]");
	static const char *const bass_modes[3] = { "303 ACID", "DEEP SUB", "FM GROWL" };
	const cc_track_t *bs = &s->tracks[CC_TRACK_BASS];
	mode_buttons(385, 391, bass_modes, 3, 0, amber);
	w_fader(385, 456, 85, 12, bs->params[10], false, amber);
	cc_txt_al(CC_FONT_R12, 428, 472, t->text_secondary, CC_ALIGN_CENTER, "GLIDE: 85ms");
	cc_r_rect(484, 391, 1, 84, rgba(0x000000, 0.15f));
	static const uint8_t bass_k[7] = { 1, 0, 5, 6, 7, 9, 4 };
	static const char *const bass_n[7] = { "SUB-OSC LEVEL", "WAVE", "CUTOFF", "RESONANCE", "ENV MOD", "ACCENT", "DRIVE" };
	static const char *const bass_v[7] = { "75%", "SQUARE/SAW", "420Hz", "82%", "60%", "70%", "35%" };
	for (int i = 0; i < 7; i++) {
		const uint32_t p = bass_k[i];
		cc_engine_param_format(bs, CC_TRACK_BASS, p, bs->params[p], buf, sizeof buf);
		syn_knob(529 + (float)i * 78.7f, 422, bs->params[p], bass_n[i], ui->demo ? bass_v[i] : buf, i < 2 ? cyan : amber,
			!ui->demo && ui->synth_section == SYN_BASS && ui->synth_param == (uint32_t)i);
	}
	scope_box(1060, 380, 136, 92, rgb(0xF4A848), 2, true);

	// Arpeggiator & piano strip.
	syn_panel(505, 147, "ARPEGGIATOR & PIANO STRIP", NULL);
	const float aw = ui_label_al(CC_FONT_M15, 1198, 516, CC_ALIGN_RIGHT, "ARP PATTERN: SYNCED");
	cc_r_glow_disc(1198 - aw - 12, 522, 9, cc_color_alpha(t->accent_cyan, 0.5f));
	cc_r_circle(1198 - aw - 12, 522, 5.5f, rgb(0xC8FCFF), cc_color_shade(t->accent_cyan, -0.2f));
	static const char *const arp_l[4] = { "ARP MODE:", "RATE:", "OCTAVES:", "SWING SYNC:" };
	static const char *const arp_v[4] = { "UP/DOWN", "1/16", "2", "MPC 58%" };
	for (int i = 0; i < 4; i++) {
		const float ay = 550 + (float)i * 24.0f;
		ui_label(CC_FONT_M13, 384, ay + 3, arp_l[i]);
		w_spinner_box(463, ay - 2, 80, 18, arp_v[i]);
	}
	piano(577, 552, 620, 80, ui);
}
