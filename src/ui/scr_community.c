// ColdChromeBox360 - Community blade (ui_blades): the cloud feed (picture of
// ui_concepts/09_QUICK_MENU_UNDO_REDO_v2.png) and, on the left-stick click, the PermaLAN producer
// hub (picture of ui_concepts/06_SYNTH_RACK_BLADE_v1.png). Feed data comes from cc_ui_data() until
// io_net's curl client binds there in Phase 6.
#include <stdio.h>
#include <string.h>

#include "ui_internal.h"

static cc_color_t star_col(void)
{
	return ui_tc(0xE89A28, 1.0f, 0xFFA826, 1.0f);
}

// Text then a star row, returns x after.
static float stars_inline(float x, float y, float rating)
{
	w_stars(x, y - 2.5f, 13, rating, star_col());
	return x + 13 * 0.92f * 5 + 2;
}

void community_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	const cc_ui_data_t *d = cc_ui_data();
	const uint32_t n = d->beat_count ? d->beat_count : 1;
	if (pad->repeat & CC_BTN_DPAD_DOWN)
		ui->comm_sel = (ui->comm_sel + 1) % n;
	if (pad->repeat & CC_BTN_DPAD_UP)
		ui->comm_sel = (ui->comm_sel + n - 1) % n;
	char msg[64];
	const cc_ui_beat_t *b = &d->beats[ui->comm_sel % CC_UI_MAX_FEED];
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		snprintf(msg, sizeof msg, "Auditioning seed %s", b->seed);
		ui_set_status(ui, msg);
	}
	if (cc_pad_pressed(pad, CC_BTN_X)) {
		snprintf(msg, sizeof msg, "One-click remix: %s (feed offline until Phase 6)", b->title);
		ui_set_status(ui, msg);
	}
	if (cc_pad_pressed(pad, CC_BTN_Y))
		ui_set_status(ui, "Upload: community server lands with io_net (Phase 6)");
}

void hub_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	const cc_ui_data_t *d = cc_ui_data();
	const uint32_t n = d->hub_count ? d->hub_count : 1;
	if (pad->repeat & CC_BTN_DPAD_DOWN)
		ui->comm_focus = (ui->comm_focus + 1) % n;
	if (pad->repeat & CC_BTN_DPAD_UP)
		ui->comm_focus = (ui->comm_focus + n - 1) % n;
	if (cc_pad_pressed(pad, CC_BTN_A))
		ui_set_status(ui, "Auditioning beat preview");
	if (cc_pad_pressed(pad, CC_BTN_X))
		ui_set_status(ui, "Remix seed: PermaLAN exchange lands in Phase 6");
}

// --- Feed (09) -------------------------------------------------------------------------------------------

static void feed_card(const cc_ui_beat_t *b, float y, bool sel)
{
	const cc_theme_t *t = cc_theme();
	const float x = 305, w = 422, h = 90;
	if (sel)
		cc_r_glow(x, y, w, h, 8, 9.0f, cc_color_alpha(t->accent_lime, 0.55f));
	cc_r_glow(x + 1, y + 3, w - 2, h - 1, 8, 5.0f, rgba(0x000000, 0.18f));
	cc_r_rrect(x, y, w, h, 8, ui_tc(0xF8FAFB, 0.97f, 0x2E3641, 0.95f), ui_tc(0xE2E8EC, 0.97f, 0x1E242E, 0.95f));
	cc_r_rrect(x + 2, y + 2, w - 4, 30, 7, rgba(0xFFFFFF, 0.6f * (1.0f - 0.8f * ui_dark())), rgba(0xFFFFFF, 0.0f));
	cc_r_rrect_stroke(x, y, w, h, 8, sel ? 2.2f : 1.0f, sel ? cc_color_lerp(t->accent_lime, rgb(0xFFFFFF), 0.15f) : ui_tc(0xB8C4CC, 1.0f, 0x3A424F, 1.0f));
	ui_label(CC_FONT_B18, 317, y + 12, b->title);
	char buf[96];
	char stars[8];
	if (b->stars >= 4.95f)
		snprintf(stars, sizeof stars, "5");
	else
		snprintf(stars, sizeof stars, "%.1f", (double)b->stars);
	snprintf(buf, sizeof buf, "by %s \xE2\x80\xA2 %u BPM \xE2\x80\xA2 %s \xE2\x80\xA2 %s Stars (", b->author, (unsigned)b->bpm, b->genre, stars);
	float x2 = 317 + ui_label(CC_FONT_R13, 317, y + 33, buf);
	x2 = stars_inline(x2, y + 33, b->stars);
	ui_label(CC_FONT_R13, x2, y + 33, ")");
	snprintf(buf, sizeof buf, "[SEED: %s] [Size: %u KB] ", b->seed, (unsigned)b->size_kb);
	x2 = 317 + ui_label(CC_FONT_R13, 317, y + 51, buf);
	if (sel && b->online) {
		x2 += ui_label(CC_FONT_R13, x2, y + 51, "[Online Badge: ");
		cc_r_glow_disc(x2 + 6, y + 56, 8, cc_color_alpha(t->accent_lime, 0.5f));
		cc_r_circle(x2 + 6, y + 56, 5, t->lime_hi, cc_color_shade(t->accent_lime, -0.2f));
		ui_label(CC_FONT_R13, x2 + 15, y + 51, "\xE2\x80\xA2 ONLINE]");
	} else {
		ui_label(CC_FONT_R13, x2, y + 51, b->online ? "[ONLINE]" : "[OFFLINE]");
	}
	snprintf(buf, sizeof buf, "Tags: %s", b->tags);
	ui_label(CC_FONT_R13, 317, y + 69, buf);
}

static void big_button(float x, float y, float w, float h, const char *label, ui_glyph_t g, bool hot)
{
	const cc_theme_t *t = cc_theme();
	cc_r_glow(x + 1, y + 3, w - 2, h - 1, 8, 6.0f, rgba(0x000000, 0.25f));
	if (hot)
		cc_r_glow(x, y, w, h, 8, 8.0f, cc_color_alpha(t->accent_cyan, 0.5f));
	cc_r_rrect(x, y, w, h, 8, hot ? ui_tc(0xE6F8FC, 1.0f, 0x24505C, 1.0f) : t->button_top, hot ? ui_tc(0xB4DCE8, 1.0f, 0x163640, 1.0f) : t->button_bottom);
	cc_r_rrect(x + 2, y + 2, w - 4, h * 0.45f, 7, rgba(0xFFFFFF, 0.6f * (1.0f - 0.7f * ui_dark())), rgba(0xFFFFFF, 0.05f));
	cc_r_rrect_stroke(x, y, w, h, 8, hot ? 1.6f : 1.0f, hot ? t->accent_cyan : t->button_rim);
	const float tw = cc_text_width(CC_FONT_B18, 0, label) + (g != GLYPH_NONE ? 28 : 0);
	const float tx = x + (w - tw) * 0.5f;
	ui_label(CC_FONT_B18, tx, y + (h - cc_text_cap(CC_FONT_B18)) * 0.5f, label);
	if (g != GLYPH_NONE)
		w_btn(tx + tw - 11, y + h * 0.5f, 10.5f, g);
}

void scr_community_draw(const cc_ui_t *ui, bool content_only)
{
	(void)content_only;
	const cc_ui_data_t *d = cc_ui_data();
	const cc_theme_t *t = cc_theme();
	char buf[96];

	w_panel_titled(292, 183, 458, 452, 10, 37, NULL, CC_FONT_B16);
	ui_label(CC_FONT_B16, 308, 197, "COMMUNITY FEED - LATEST BEATS & SEEDS");
	cc_r_push_clip(292, 222, 458, 410);
	for (uint32_t i = 0; i < d->beat_count && i < 4; i++)
		feed_card(&d->beats[i], 231 + (float)i * 99.0f, i == ui->comm_sel % (d->beat_count ? d->beat_count : 1));
	cc_r_pop_clip();
	cc_r_rrect(737, 233, 5, 395, 2.5f, rgba(0x000000, 0.08f), rgba(0x000000, 0.08f));
	cc_r_rrect(737, 235, 5, 120, 2.5f, ui_tc(0x8A969E, 1.0f, 0x5A646E, 1.0f), ui_tc(0x6A767E, 1.0f, 0x3A424F, 1.0f));

	const cc_ui_beat_t *b = &d->beats[ui->comm_sel % CC_UI_MAX_FEED];
	w_panel_titled(770, 183, 443, 452, 10, 37, NULL, CC_FONT_B16);
	ui_label(CC_FONT_B16, 787, 197, "BEAT PREVIEW & REMIX LAB");
	ui_label(CC_FONT_B20, 788, 238, b->title);
	const cc_color_t green = ui_tc(0x3E9A1E, 1.0f, 0x8EFF1A, 1.0f);
	static const float ly[3] = { 267, 292, 317 };
	for (int i = 0; i < 3; i++)
		cc_txt(CC_FONT_B14, 788, ly[i], green, ">");
	float x = 802 + ui_label(CC_FONT_B14, 802, ly[0], "PRODUCER: ");
	snprintf(buf, sizeof buf, "%s [Member Since: 2024]", b->author);
	ui_label(CC_FONT_R14, x, ly[0], buf);
	x = 802 + ui_label(CC_FONT_B14, 802, ly[1], "RATING: ");
	w_stars(x, ly[1] - 3, 15, b->stars, star_col());
	x += 15 * 0.92f * 5 + 4;
	snprintf(buf, sizeof buf, "(%u Upvotes) | ", (unsigned)b->upvotes);
	x += ui_label(CC_FONT_R14, x, ly[1], buf);
	x += ui_label(CC_FONT_B14, x, ly[1], "DOWNLOADS: ");
	snprintf(buf, sizeof buf, "%u,%03u", (unsigned)(b->downloads / 1000), (unsigned)(b->downloads % 1000));
	ui_label(CC_FONT_R14, x, ly[1], b->downloads >= 1000 ? buf : "");
	x = 802 + ui_label(CC_FONT_B14, 802, ly[2], "SEED PREVIEW: ");
	snprintf(buf, sizeof buf, "%s \xE2\x80\xA2 %u BPM \xE2\x80\xA2 4/4 MPC Swing (58%%)", b->seed, (unsigned)b->bpm);
	ui_label(CC_FONT_R14, x, ly[2], buf);
	// Audition waveform.
	cc_r_rrect(785, 345, 412, 85, 8, rgb(0x4A5660), rgb(0x1E262C));
	cc_r_rrect(788, 348, 406, 79, 6, rgb(0x14243A), rgb(0x0A1422));
	cc_r_push_clip(788, 348, 406, 79);
	// Faint scope grid behind the trace.
	for (int g = 1; g < 12; g++)
		cc_r_rect(796 + 32.7f * (float)g, 352, 1, 50, rgba(0x8ED8F0, 0.10f));
	cc_r_rect(796, 364, 392, 1, rgba(0x8ED8F0, 0.10f));
	cc_r_rect(796, 391, 392, 1, rgba(0x8ED8F0, 0.10f));
	const float played = ui->demo ? 0.26f : cc_clamp01(ui->time * 0.02f - (float)(int)(ui->time * 0.02f));
	cc_r_push_clip(788, 348, 8 + 398 * played, 79);
	w_wave_bars(796, 356, 392, 44, 41, rgb(0x6EA8F0), 0.95f);
	cc_r_pop_clip();
	cc_r_push_clip(796 + 398 * played, 348, 406, 79);
	w_wave_bars(796, 356, 392, 44, 41, rgb(0x5ADCEC), 0.95f);
	cc_r_pop_clip();
	cc_r_pop_clip();
	cc_r_rect(797, 402, 388, 2, rgba(0x8ED8F0, 0.5f));
	cc_r_rect(797, 402, 388 * played, 2, rgb(0x5CE0F4));
	cc_r_rect(796 + 392 * played - 0.5f, 352, 1.5f, 50, rgba(0xFFFFFF, 0.9f));
	cc_r_circle(797 + 388 * played, 403, 4.5f, rgb(0xFFFFFF), rgb(0xA8C4D0));
	cc_txt_al(CC_FONT_M13, 1185, 410, rgb(0xC8D8E2), CC_ALIGN_RIGHT, "AUDITIONING SEED... [00:42 / 03:20]");
	big_button(787, 444, 189, 38, "AUDITION LIVE", GLYPH_A, false);
	big_button(999, 444, 197, 38, "ONE-CLICK REMIX", GLYPH_X, true);
	big_button(787, 493, 189, 38, "DOWNLOAD .X360G", GLYPH_NONE, false);
	big_button(999, 493, 197, 38, "VIEW SEED THEORY", GLYPH_NONE, false);
	// Quick remix card.
	cc_r_rrect(787, 547, 409, 71, 8, ui_tc(0xF8FAFB, 0.9f, 0x2A323C, 0.9f), ui_tc(0xE4EAEE, 0.9f, 0x1E242E, 0.9f));
	cc_r_rrect_stroke(787, 547, 409, 71, 8, 1.0f, ui_tc(0xB8C4CC, 1.0f, 0x3A424F, 1.0f));
	ui_label(CC_FONT_B16, 801, 558, "Quick Remix:");
	ui_label(CC_FONT_R14, 801, 578, "Loads project parameters directly into Sequencer A1-A4 with");
	ui_label(CC_FONT_R14, 801, 596, "theory seed intact!");
	(void)t;
}

// --- Producer hub (06) -----------------------------------------------------------------------------------

static void avatar(float x, float y, uint8_t kind)
{
	// Generic avatar tiles (helmet, gamepad, gear, skull) on glossy dark plates.
	static const cc_icon_t icons[5] = { CC_ICON_HELMET, CC_ICON_GAMEPAD, CC_ICON_GEAR, CC_ICON_HELMET, CC_ICON_SKULL };
	static const uint32_t bg[5] = { 0x3A5A7A, 0xE8862A, 0x4A5A68, 0x3A6A3A, 0x2A2030 };
	static const uint32_t fg[5] = { 0xC8D8E8, 0xFFFFFF, 0xD8E0E6, 0xB8E070, 0xE070E8 };
	const uint32_t k = kind % 5;
	cc_r_glow(x, y + 2, 42, 42, 6, 4.0f, rgba(0x000000, 0.35f));
	cc_r_rrect(x, y, 42, 42, 6, cc_color_shade(rgb(bg[k]), 0.25f), cc_color_shade(rgb(bg[k]), -0.35f));
	w_icon(icons[k], x + 5, y + 5, 32, rgb(fg[k]));
	cc_r_rrect(x + 1, y + 1, 40, 18, 5, rgba(0xFFFFFF, 0.25f), rgba(0xFFFFFF, 0.0f));
	cc_r_rrect_stroke(x, y, 42, 42, 6, 1.0f, rgba(0x000000, 0.5f));
}

static void signal_bars(float x, float y, cc_color_t c)
{
	for (int i = 0; i < 5; i++)
		cc_r_rect(x + (float)i * 3.5f, y + 10 - (float)i * 2.2f, 2.2f, 2.0f + (float)i * 2.2f, c);
}

void scr_hub_draw(const cc_ui_t *ui, bool content_only)
{
	(void)content_only;
	const cc_ui_data_t *d = cc_ui_data();
	const cc_theme_t *t = cc_theme();
	const cc_color_t green = ui_tc(0x2E8B2E, 1.0f, 0x8EFF1A, 1.0f);
	char buf[96];

	// Featured producers.
	w_panel_titled(277, 220, 279, 392, 10, 34, NULL, CC_FONT_B14);
	ui_label_tr(CC_FONT_B14, 290, 232, -0.55f, "FEATURED PRODUCERS & ONLINE FRIENDS");
	for (uint32_t i = 0; i < d->producer_count && i < 5; i++) {
		const cc_ui_producer_t *p = &d->producers[i];
		const float y = 265 + (float)i * 61.0f;
		cc_r_line(288, y + 17, 291.5f, y + 20.5f, 1.4f, t->text_secondary);
		cc_r_line(291.5f, y + 20.5f, 288, y + 24, 1.4f, t->text_secondary);
		avatar(300, y, p->avatar);
		ui_label_tr(CC_FONT_B16, 351, y + 9, -1.2f, p->name);
		if (p->you) {
			ui_label(CC_FONT_R13, 351, y + 28, p->status);
		} else {
			float x = 351 + cc_txt(CC_FONT_R13, 351, y + 28, p->online ? green : t->text_secondary, "\xE2\x80\xA2 ");
			x += cc_txt(CC_FONT_R13, x, y + 28, p->online ? green : t->text_secondary, p->status);
			snprintf(buf, sizeof buf, " \xE2\x80\xA2 %s", p->style);
			ui_label(CC_FONT_R13, x, y + 28, buf);
		}
		if (i + 1 < d->producer_count && i < 4)
			w_divider(290, y + 51, 252);
	}
	w_legend(292, 587, GLYPH_Y, "View Profile / Remix History", CC_FONT_R14, ui_ink(), ui_ink_shadow());

	// Community beats.
	w_panel_titled(575, 220, 342, 392, 10, 34, NULL, CC_FONT_B14);
	ui_label_tr(CC_FONT_B14, 590, 232, -0.55f, "COMMUNITY BEATS // SEED EXCHANGE");
	for (uint32_t i = 0; i < d->hub_count && i < 5; i++) {
		const cc_ui_beat_t *b = &d->hub[i];
		const float y = 262 + (float)i * 69.0f;
		const bool sel = i == ui->comm_focus % (d->hub_count ? d->hub_count : 1);
		if (sel) {
			cc_r_glow(585, y, 324, 64, 7, 7.0f, rgba(0x000000, 0.18f));
			cc_r_rrect(585, y, 324, 64, 7, ui_tc(0xFFFFFF, 0.97f, 0x34404A, 0.95f), ui_tc(0xEDF1F4, 0.97f, 0x232B33, 0.95f));
			cc_r_rrect_stroke(585, y, 324, 64, 7, 1.0f, ui_tc(0xC2CDD4, 1.0f, 0x00F0FF, 0.6f));
		}
		snprintf(buf, sizeof buf, "%u. %s", (unsigned)(i + 1), b->title);
		ui_label_tr(CC_FONT_B16, 595, y + 9, -0.9f, buf);
		ui_label_al(CC_FONT_B12, 900, y + 11, CC_ALIGN_RIGHT, b->author);
		snprintf(buf, sizeof buf, "Genre: %s  |  BPM: %u  |  Seed: %s", b->genre, (unsigned)b->bpm, b->seed);
		ui_label_tr(CC_FONT_R12, 595, y + 29, -0.5f, buf);
		float x = 595 + ui_label_tr(CC_FONT_R12, 595, y + 46, -0.3f, "Rating: ");
		w_stars(x, y + 43, 12, b->stars, star_col());
		x += 12 * 0.92f * 5 + 3;
		snprintf(buf, sizeof buf, "(%u dl)  |  Energy: %d%%", (unsigned)b->downloads, (int)(b->energy * 100.0f + 0.5f));
		ui_label_tr(CC_FONT_R12, x, y + 46, -0.3f, buf);
		if (sel) {
			signal_bars(885, y + 27, green);
			cc_txt_al(CC_FONT_R12, 900, y + 46, green, CC_ALIGN_RIGHT, "[AUDITIONING...]");
		} else if (i + 1 < d->hub_count) {
			w_divider(590, y + 64, 314);
		}
	}

	// Beat details.
	const cc_ui_beat_t *b = &d->hub[ui->comm_focus % CC_UI_MAX_FEED];
	w_panel_titled(937, 220, 276, 392, 10, 34, NULL, CC_FONT_B14);
	ui_label_tr(CC_FONT_B14, 952, 232, -0.55f, "BEAT DETAILS & PREVIEW");
	ui_label_tr(CC_FONT_B16, 952, 270, -0.85f, b->title);
	cc_r_rrect(951, 292, 175, 66, 6, rgb(0x8A969E), rgb(0x3A444C));
	cc_r_rrect(953, 294, 171, 62, 5, rgb(0x1A3444), rgb(0x0C1A24));
	w_wave_bars(957, 298, 163, 54, 53, rgb(0x7CD8F0), 1.3f);
	cc_r_rect(1040, 296, 1, 58, rgba(0xFFFFFF, 0.7f));
	// Turntable tile.
	cc_r_rrect(1133, 292, 68, 66, 6, ui_tc(0xF4F7F9, 1.0f, 0x46505A, 1.0f), ui_tc(0xB8C4CC, 1.0f, 0x2A323A, 1.0f));
	cc_r_rrect_stroke(1133, 292, 68, 66, 6, 1.0f, rgba(0x5A666E, 0.8f));
	w_icon(CC_ICON_TURNTABLE, 1137, 295, 60, ui_tc(0x2A3036, 1.0f, 0xD8E0E6, 1.0f));
	snprintf(buf, sizeof buf, "Size: %u KB (.x360g)", (unsigned)b->size_kb);
	ui_label_tr(CC_FONT_R13, 952, 369, -0.5f, buf);
	ui_label_tr(CC_FONT_R13, 952, 387, -0.5f, "Inst: TR-909 + Keyboard Synth + Sub Bass");
	ui_label_tr(CC_FONT_R13, 952, 405, -0.5f, "Swing: MPC 3000 58%");
	static const char *const actions[4] = {
		"DOWNLOAD & LOAD PROJECT", "ONE-CLICK REMIX (X)", "UPVOTE / SHARE SEED", "SAVE TO HDD1:\\Projects\\Community\\",
	};
	for (int i = 0; i < 4; i++) {
		const float y = 434 + (float)i * 43.0f;
		cc_r_glow(953, y + 2, 245, 31, 6, 4.0f, rgba(0x000000, 0.15f));
		cc_r_rrect(952, y, 247, 32, 6, t->button_top, t->button_bottom);
		cc_r_rrect(954, y + 2, 243, 13, 5, rgba(0xFFFFFF, 0.55f * (1.0f - 0.7f * ui_dark())), rgba(0xFFFFFF, 0.05f));
		cc_r_rrect_stroke(952, y, 247, 32, 6, 1.0f, t->button_rim);
		cc_r_line(962, y + 12, 965.5f, y + 15.5f, 1.5f, ui_ink());
		cc_r_line(965.5f, y + 15.5f, 962, y + 19, 1.5f, ui_ink());
		ui_label_tr(CC_FONT_B14, 977, y + 11, -0.9f, actions[i]);
	}
}
