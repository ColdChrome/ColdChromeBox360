#include "blades.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../core/cc_log.h"
#include "../core/cc_platform.h"
#include "easing.h"
#include "renderer.h"
#include "theme.h"

// --- Layout (1280x720, matching ui_concepts/01_SEQUENCER_BLADE.png) ----------------------------
enum {
	TAB_X0 = 28,
	TAB_W = 40,
	TAB_STEP = 38,
	TAB_ACTIVE_EXTRA = 14,
	CONTENT_X = 304,
	CONTENT_W = 1250 - CONTENT_X,
	HEADER_Y = 22,
	HEADER_H = 84,
	PANEL_Y = 120,
	PANEL_H = 520,
	FOOTER_Y = 664,
	GRID_LABEL_W = 170,
	GRID_CELL = 34,
	GRID_GAP = 7,
	GRID_ROW_H = 44,
	GRID_TOP = PANEL_Y + 84,
	CURVE_SEGMENTS = 28,
};

static const char *const k_blade_names[CC_BLADE_COUNT] = {
	"SONG PLAYER", "SEQUENCER", "DRUM SYNTHS", "CRATE DIGGER", "ARRANGER", "COMMUNITY",
};

static const char *const k_blade_phase[CC_BLADE_COUNT] = {
	"3D Visualizer, WAV/MP3 player, CD/DVD Ripper and Time Stretch & Chop Lab arrive in Phases 4-5.",
	"",
	"TR-808 / TR-909 clones, Poly Keys, Acid/Sub Bass and Lead/Arp arrive in Phase 2.",
	"Recursive .xex/GOD/.xbe crawler, XWB/ADPCM parser and slicer arrive in Phase 4.",
	"Song Chain Arranger, .x360g/.x360gb saver and Master/Stem bounce arrive in Phase 6.",
	"curl-xenon Community feed and One-Click Remix arrive in Phase 6.",
};

const char *cc_blade_name(cc_blade_id_t id)
{
	return (unsigned)id < CC_BLADE_COUNT ? k_blade_names[id] : "?";
}

void cc_blades_init(cc_ui_t *ui)
{
	memset(ui, 0, sizeof *ui);
	ui->current = CC_BLADE_SEQUENCER;
	ui->previous = CC_BLADE_SEQUENCER;
	ui->slide_t = 1.0f;
	ui->slide_dir = 1;
	cc_pattern_load_demo(&ui->pattern);
}

static void switch_blade(cc_ui_t *ui, int dir)
{
	const int next = ((int)ui->current + dir + CC_BLADE_COUNT) % CC_BLADE_COUNT;
	ui->previous = ui->current;
	ui->current = (cc_blade_id_t)next;
	ui->slide_dir = dir;
	ui->slide_t = 0.0f;
	CC_LOGD("ui", "blade -> %s", k_blade_names[next]);
}

bool cc_blades_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	if (!pad->connected)
		return false;
	if (cc_pad_held(pad, CC_BTN_BACK) && cc_pad_held(pad, CC_BTN_START))
		return true;
	if (cc_pad_pressed(pad, CC_BTN_RB))
		switch_blade(ui, +1);
	if (cc_pad_pressed(pad, CC_BTN_LB))
		switch_blade(ui, -1);
	// Phase 1 theme toggle on the right stick click; the Quick Menu (Phase 3) gets the menu item.
	if (cc_pad_pressed(pad, CC_BTN_RS)) {
		cc_theme_toggle();
		CC_LOGI("ui", "theme -> %s", cc_theme_name(cc_theme_target()));
	}
	// Bring-up: hold LT for the 440 Hz test tone through the whole audio path.
	const bool tone = cc_pad_held(pad, CC_BTN_LT);
	if (tone != ui->test_tone) {
		const cc_audio_cmd_t cmd = { .type = CC_AUDIO_CMD_TEST_TONE, .value = tone ? 1.0f : 0.0f };
		cc_audio_send(&cmd);
		ui->test_tone = tone;
	}
	if (cc_pad_pressed(pad, CC_BTN_B))
		cc_audio_panic();

	if (ui->current == CC_BLADE_SEQUENCER) {
		if (pad->repeat & CC_BTN_DPAD_UP)
			ui->cursor_track = (ui->cursor_track + CC_TRACKS - 1) % CC_TRACKS;
		if (pad->repeat & CC_BTN_DPAD_DOWN)
			ui->cursor_track = (ui->cursor_track + 1) % CC_TRACKS;
		if (pad->repeat & CC_BTN_DPAD_LEFT)
			ui->cursor_step = (ui->cursor_step + CC_STEPS_PER_PAGE - 1) % CC_STEPS_PER_PAGE;
		if (pad->repeat & CC_BTN_DPAD_RIGHT)
			ui->cursor_step = (ui->cursor_step + 1) % CC_STEPS_PER_PAGE;
		if (cc_pad_pressed(pad, CC_BTN_A)) {
			const bool on = cc_pattern_toggle(&ui->pattern, ui->cursor_track, ui->cursor_step);
			ui->step_flash[ui->cursor_track][ui->cursor_step] = 1.0f;
			if (on)
				cc_audio_note_on((uint8_t)ui->cursor_track, cc_track_info[ui->cursor_track].root_note, 110);
		}
		if (cc_pad_pressed(pad, CC_BTN_X)) {
			// Audition the whole column under the cursor.
			for (uint32_t t = 0; t < CC_TRACKS; t++)
				if (cc_pattern_on(&ui->pattern, t, ui->cursor_step))
					cc_audio_note_on((uint8_t)t, cc_track_info[t].root_note,
						ui->pattern.steps[t][ui->cursor_step].velocity);
		}
	}
	return false;
}

void cc_blades_update(cc_ui_t *ui, float dt, const cc_audio_meter_t *meter)
{
	ui->time += dt;
	if (ui->slide_t < 1.0f) {
		ui->slide_t += dt / CC_BLADE_SLIDE_SECONDS;
		if (ui->slide_t > 1.0f)
			ui->slide_t = 1.0f;
	}
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		for (uint32_t s = 0; s < CC_STEPS_PER_PAGE; s++)
			ui->step_flash[t][s] = cc_approach(ui->step_flash[t][s], 0.0f, dt, 0.18f);
	if (meter) {
		ui->vu_l = cc_approach(ui->vu_l, meter->rms_l * 1.41f, dt, 0.06f);
		ui->vu_r = cc_approach(ui->vu_r, meter->rms_r * 1.41f, dt, 0.06f);
		ui->peak_hold_l = meter->peak_l > ui->peak_hold_l ? meter->peak_l : cc_approach(ui->peak_hold_l, 0.0f, dt, 0.8f);
		ui->peak_hold_r = meter->peak_r > ui->peak_hold_r ? meter->peak_r : cc_approach(ui->peak_hold_r, 0.0f, dt, 0.8f);
		ui->dsp_load = cc_approach(ui->dsp_load, meter->dsp_load, dt, 0.25f);
		ui->underruns = meter->driver_silent;
		ui->active_voices = meter->active_voices;
	}
}

// --- Drawing ----------------------------------------------------------------------------------

static void draw_backdrop(const cc_theme_t *t, float time)
{
	cc_r_rect_vgrad(0, 0, CC_SCREEN_W, CC_SCREEN_H, t->bg_top, t->bg_bottom);
	// Slow breathing glow behind the content, as in the reference renders.
	const float breathe = 0.85f + 0.15f * sinf(time * 0.6f);
	cc_r_circle(820.0f, 360.0f, 560.0f, cc_color_alpha(t->bg_glow, breathe), cc_color_alpha(t->bg_glow, 0.0f));
}

// Horizontal bow of the blade bands: 0 at mid-screen, growing toward the top and bottom.
static float bow(float y)
{
	const float u = (y - 360.0f) / 360.0f;
	return u * u * 46.0f;
}

static void draw_blade_tabs(const cc_ui_t *ui, const cc_theme_t *t)
{
	const float e = cc_ease_out(ui->slide_t);
	// Each tab's extra width animates from the previous active blade to the new one.
	for (int i = CC_BLADE_COUNT - 1; i >= 0; i--) {
		const float was = (cc_blade_id_t)i == ui->previous ? 1.0f : 0.0f;
		const float is = (cc_blade_id_t)i == ui->current ? 1.0f : 0.0f;
		const float active = cc_lerpf(was, is, e);
		const float x0 = (float)(TAB_X0 + i * TAB_STEP);
		const float w = (float)TAB_W + active * TAB_ACTIVE_EXTRA + (float)(CC_BLADE_COUNT - 1 - i) * 6.0f;
		const cc_color_t base = cc_color_lerp(cc_color_lerp(t->blade[i], t->blade_inactive, 0.25f), t->blade[i], active);
		const cc_color_t lit = cc_color_lerp(base, cc_rgb_hex(0xFFFFFF, 1.0f), 0.35f);
		const cc_color_t dark = cc_color_lerp(base, cc_rgb_hex(0x000000, 1.0f), 0.25f);
		for (uint32_t s = 0; s < CURVE_SEGMENTS; s++) {
			const float y0 = (float)s / CURVE_SEGMENTS * CC_SCREEN_H;
			const float y1 = (float)(s + 1) / CURVE_SEGMENTS * CC_SCREEN_H;
			const float b0 = bow(y0), b1 = bow(y1);
			// Lit left edge to darker right edge: a cylindrical chrome band.
			const float xy[8] = { x0 + b0, y0, x0 + b0 + w, y0, x0 + b1 + w, y1, x0 + b1, y1 };
			const cc_color_t c[4] = { lit, dark, dark, lit };
			cc_r_quad(xy, c);
			// Specular stripe along the band.
			const float sx[8] = { x0 + b0 + 3, y0, x0 + b0 + 9, y0, x0 + b1 + 9, y1, x0 + b1 + 3, y1 };
			const cc_color_t sc = cc_rgb_hex(0xFFFFFF, 0.18f + 0.22f * active);
			const cc_color_t sc4[4] = { sc, sc, sc, sc };
			cc_r_quad(sx, sc4);
		}
		// Vertical label, one letter per line, reading top to bottom near the lower third.
		const char *name = k_blade_names[i];
		const size_t len = strlen(name);
		float ly = 640.0f - (float)len * 20.0f;
		const cc_color_t label = active > 0.5f ? t->text_on_accent : cc_color_alpha(t->text_primary, 0.85f);
		for (size_t k = 0; k < len; k++, ly += 20.0f) {
			if (name[k] == ' ')
				continue;
			const char glyph[2] = { name[k], 0 };
			cc_r_text(x0 + bow(ly) + (float)TAB_W * 0.5f - 5.0f, ly, 1, label, glyph);
		}
	}
}

static void draw_vu(float x, float y, float w, float h, float level_l, float level_r, float hold_l, float hold_r,
	const cc_theme_t *t)
{
	cc_r_round_rect(x, y, w, h, 6.0f, cc_rgb_hex(0x0A0E13, 0.95f), cc_rgb_hex(0x1A222C, 0.95f));
	const uint32_t segments = 24;
	const float seg_w = (w - 16.0f) / (float)segments;
	const float bars[2] = { level_l, level_r };
	const float holds[2] = { hold_l, hold_r };
	for (uint32_t ch = 0; ch < 2; ch++) {
		const float by = y + 8.0f + (float)ch * (h - 16.0f) * 0.5f;
		const float bh = (h - 16.0f) * 0.5f - 3.0f;
		for (uint32_t s = 0; s < segments; s++) {
			const float pos = (float)(s + 1) / (float)segments;
			cc_color_t c = pos > 0.9f ? t->accent_red : pos > 0.72f ? t->accent_amber : t->accent_lime;
			if (pos > 0.35f && pos <= 0.72f)
				c = cc_color_lerp(t->accent_lime, t->accent_cyan, 0.6f);
			const bool on = bars[ch] >= pos - 0.5f / segments;
			const bool hold = fabsf(holds[ch] - pos) < 0.5f / segments;
			cc_r_rect(x + 8.0f + (float)s * seg_w, by, seg_w - 2.0f, bh, cc_color_alpha(c, on || hold ? 1.0f : 0.14f));
		}
	}
	cc_r_round_rect(x + 2.0f, y + 2.0f, w - 4.0f, h * 0.4f, 5.0f, cc_rgb_hex(0xFFFFFF, 0.18f), cc_rgb_hex(0xFFFFFF, 0.0f));
}

static void draw_header(const cc_ui_t *ui, const cc_theme_t *t)
{
	cc_r_chrome_bar(CONTENT_X, HEADER_Y, CONTENT_W, HEADER_H, 12.0f, t);
	// Logo: "COLDCHROMEBOX" in chrome slate, "360" in lime, with an engraved shadow.
	const cc_color_t shadow = cc_rgb_hex(0xFFFFFF, 0.6f);
	cc_r_text_shadow(CONTENT_X + 24.0f, HEADER_Y + 22.0f, 2, t->text_primary, shadow, "COLDCHROMEBOX");
	cc_r_text_shadow(CONTENT_X + 24.0f + cc_r_text_width("COLDCHROMEBOX ", 2), HEADER_Y + 22.0f, 2, t->accent_lime,
		cc_rgb_hex(0x000000, 0.35f), "360");

	// Project fields (live values arrive with the Phase 2 clock and Phase 3 theory engine).
	const float fx = CONTENT_X + 380.0f;
	char line[96];
	snprintf(line, sizeof line, "BPM: 126.0\nSWING: MPC 3000 (58%%)\nGENRE: FRENCH HOUSE");
	cc_r_text(fx, HEADER_Y + 12.0f, 1, t->text_primary, line);
	snprintf(line, sizeof line, "SEED: #8C42F19E\nENERGY: 74%%\nPATTERN: %s [%u/%u]", ui->pattern.name,
		(unsigned)ui->pattern.length, (unsigned)ui->pattern.length);
	cc_r_text(fx + 222.0f, HEADER_Y + 12.0f, 1, t->text_primary, line);
	draw_vu(CONTENT_X + CONTENT_W - 144.0f, HEADER_Y + 12.0f, 130.0f, HEADER_H - 24.0f, ui->vu_l, ui->vu_r,
		ui->peak_hold_l, ui->peak_hold_r, t);
}

static void draw_sequencer(const cc_ui_t *ui, const cc_theme_t *t)
{
	const float gx = CONTENT_X + 24.0f + GRID_LABEL_W;
	// Step numbers.
	for (uint32_t s = 0; s < CC_STEPS_PER_PAGE; s++) {
		char num[4];
		snprintf(num, sizeof num, "%02u", (unsigned)s + 1);
		const cc_color_t c = s == ui->cursor_step ? t->accent_cyan : t->text_secondary;
		cc_r_text(gx + (float)s * (GRID_CELL + GRID_GAP) + 7.0f, GRID_TOP - 26.0f, 1, c, num);
	}
	for (uint32_t tr = 0; tr < CC_TRACKS; tr++) {
		const float ry = GRID_TOP + (float)tr * GRID_ROW_H;
		// Row plate.
		const bool row_sel = tr == ui->cursor_track;
		cc_r_round_rect(CONTENT_X + 18.0f, ry - 4.0f, CONTENT_W - 36.0f, GRID_CELL + 8.0f, 8.0f,
			cc_color_alpha(t->chrome_top, row_sel ? 0.55f : 0.30f),
			cc_color_alpha(t->chrome_bottom, row_sel ? 0.55f : 0.30f));
		char label[32];
		snprintf(label, sizeof label, "%s (%s)", cc_track_info[tr].label, cc_track_info[tr].engine);
		cc_r_text(CONTENT_X + 30.0f, ry + 7.0f, 1, row_sel ? t->text_primary : t->text_secondary, label);
		for (uint32_t s = 0; s < CC_STEPS_PER_PAGE; s++) {
			const float cx = gx + (float)s * (GRID_CELL + GRID_GAP);
			const cc_step_t *step = &ui->pattern.steps[tr][s];
			cc_color_t lit = { 0, 0, 0, 0 };
			float glow = ui->step_flash[tr][s];
			if (step->velocity) {
				// Accents in lime, normal hits in cyan - as in the reference render.
				lit = step->velocity >= 120 ? t->accent_lime : t->accent_cyan;
				glow += 0.45f;
			}
			cc_r_led_cell(cx, ry, GRID_CELL, GRID_CELL, lit, glow > 1.0f ? 1.0f : glow, t);
		}
	}
	// Cursor: a pulsing cyan frame around the selected step.
	const float pulse = 0.6f + 0.4f * sinf(ui->time * 6.0f);
	const float cx = gx + (float)ui->cursor_step * (GRID_CELL + GRID_GAP);
	const float cy = GRID_TOP + (float)ui->cursor_track * GRID_ROW_H;
	cc_r_round_rect_outline(cx - 4.0f, cy - 4.0f, GRID_CELL + 8.0f, GRID_CELL + 8.0f, 7.0f, 2.0f,
		cc_color_alpha(t->accent_cyan, pulse));
	// Playhead column marker (static at the cursor step until the Phase 2 clock drives it).
	cc_r_rect(cx + GRID_CELL * 0.5f - 1.0f, GRID_TOP - 6.0f, 2.0f, CC_TRACKS * GRID_ROW_H, cc_color_alpha(t->playhead, 0.35f));
}

static void draw_placeholder(cc_blade_id_t id, const cc_theme_t *t)
{
	cc_r_text(CONTENT_X + 32.0f, PANEL_Y + 90.0f, 1, t->text_secondary, k_blade_phase[id]);
	// Wireframe of the blade's sub-panels so the layout reads at a glance.
	cc_r_glass_panel(CONTENT_X + 32.0f, PANEL_Y + 130.0f, 420.0f, 340.0f, 10.0f, t);
	cc_r_glass_panel(CONTENT_X + 472.0f, PANEL_Y + 130.0f, 410.0f, 160.0f, 10.0f, t);
	cc_r_glass_panel(CONTENT_X + 472.0f, PANEL_Y + 310.0f, 410.0f, 160.0f, 10.0f, t);
}

static void draw_content(const cc_ui_t *ui, const cc_theme_t *t)
{
	const float e = cc_ease_out(ui->slide_t);
	// Curved vertical slide: the panel arrives from below along a gentle arc and fades in.
	const float travel = 1.0f - e;
	cc_r_set_layer((float)ui->slide_dir * travel * 70.0f, travel * travel * 120.0f + travel * 40.0f, e);
	cc_r_glass_panel(CONTENT_X, PANEL_Y, CONTENT_W, PANEL_H, 14.0f, t);
	cc_r_text_shadow(CONTENT_X + 28.0f, PANEL_Y + 18.0f, 2, t->text_primary, cc_color_alpha(t->glass_specular, 0.8f),
		k_blade_names[ui->current]);
	if (ui->current == CC_BLADE_SEQUENCER)
		draw_sequencer(ui, t);
	else
		draw_placeholder(ui->current, t);
	cc_r_reset_layer();
}

static void legend_item(float *x, float y, cc_color_t color, const char *glyph, const char *text, const cc_theme_t *t)
{
	cc_r_button_glyph(*x + 11.0f, y + 10.0f, 11.0f, color, glyph);
	cc_r_text(*x + 28.0f, y, 1, t->text_primary, text);
	*x += 28.0f + cc_r_text_width(text, 1) + 22.0f;
}

static void draw_footer(const cc_ui_t *ui, const cc_theme_t *t)
{
	cc_r_rect_vgrad(0, FOOTER_Y, CC_SCREEN_W, CC_SCREEN_H - FOOTER_Y, t->footer_top, t->footer_bottom);
	cc_r_rect(0, FOOTER_Y, CC_SCREEN_W, 1, t->glass_border);
	float x = CONTENT_X - 24.0f;
	const float y = FOOTER_Y + 18.0f;
	legend_item(&x, y, t->btn_a, "A", "Toggle Step", t);
	legend_item(&x, y, t->btn_x, "X", "Audition", t);
	legend_item(&x, y, t->btn_b, "B", "Panic", t);
	legend_item(&x, y, cc_rgb_hex(0x6B7480, 1.0f), "", "LB/RB Blades", t);
	legend_item(&x, y, cc_rgb_hex(0x6B7480, 1.0f), "", "RS Theme", t);
	char status[64];
	snprintf(status, sizeof status, "DSP %u%%  VOX %u  XRUN %u", (unsigned)(ui->dsp_load * 100.0f + 0.5f),
		(unsigned)ui->active_voices, (unsigned)ui->underruns);
	cc_r_text(CC_SCREEN_W - 20.0f - cc_r_text_width(status, 1), y, 1, t->text_secondary, status);
}

void cc_blades_draw(const cc_ui_t *ui)
{
	const cc_theme_t *t = cc_theme();
	draw_backdrop(t, ui->time);
	draw_blade_tabs(ui, t);
	draw_header(ui, t);
	draw_content(ui, t);
	draw_footer(ui, t);
}
