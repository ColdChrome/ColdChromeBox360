// ColdChromeBox360 - Media Vault launcher (ui_blades), the Start-menu blade of ui_concepts/12.
//
// A full-screen blade of its own: four category tabs (CDs, DVDs, GAMES, HOMEBREW) in place of the
// groovebox fan, the big COLDCHROMEBOX 360 header with the MEDIA VAULT pill and the catalogue
// strip, and the "GAMES Blade / Launcher Dashboard" pane of two-column title cards (cover, year,
// format, path, status badge). It swings in like a door hinged on the right edge (video 03, 2.2 s,
// 1.15 s ease-out) and swings back out on Start / Back / B.
//
// The catalogue comes from cc_ui_data() (placeholders until the Phase 5 scanner and scraper bind
// their provider); covers are procedural until scraped art is cached.
#include "media_vault.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../core/cc_log.h"
#include "ui_internal.h"

enum {
	VAULT_CATS = 4,
	VAULT_COLS = 2,
	VAULT_ROWS_VISIBLE = 2, // fully visible rows; a third peeks in under the pane's edge
};

static const char *const k_cat_name[VAULT_CATS] = { "CDs", "DVDs", "GAMES", "HOMEBREW" };
static const char *const k_cat_dir[VAULT_CATS] = { "Music", "Video", "Games", "Homebrew" };

bool cc_media_vault_init(void)
{
	return true;
}

static uint32_t cat_count(const cc_ui_t *ui)
{
	// Only the GAMES catalogue has a provider so far; the other blades show their empty state.
	return ui->vault_cat == 2 ? cc_ui_data()->vault_count : 0;
}

// --- Input -------------------------------------------------------------------------------------------

void vault_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	if (cc_pad_pressed(pad, CC_BTN_RB)) {
		ui->vault_cat = (ui->vault_cat + 1) % VAULT_CATS;
		ui->vault_sel = ui->vault_scroll = 0;
	}
	if (cc_pad_pressed(pad, CC_BTN_LB)) {
		ui->vault_cat = (ui->vault_cat + VAULT_CATS - 1) % VAULT_CATS;
		ui->vault_sel = ui->vault_scroll = 0;
	}
	const uint32_t n = cat_count(ui);
	if (n == 0)
		return;
	uint32_t sel = ui->vault_sel < n ? ui->vault_sel : n - 1;
	if (cc_pad_pressed(pad, CC_BTN_DPAD_RIGHT) && sel % VAULT_COLS == 0 && sel + 1 < n)
		sel++;
	if (cc_pad_pressed(pad, CC_BTN_DPAD_LEFT) && sel % VAULT_COLS == 1)
		sel--;
	if (cc_pad_pressed(pad, CC_BTN_DPAD_DOWN) && sel + VAULT_COLS < n)
		sel += VAULT_COLS;
	if (cc_pad_pressed(pad, CC_BTN_DPAD_UP) && sel >= VAULT_COLS)
		sel -= VAULT_COLS;
	ui->vault_sel = sel;
	// Keep the selected row among the fully visible ones.
	const uint32_t row = sel / VAULT_COLS;
	if (row < ui->vault_scroll)
		ui->vault_scroll = row;
	if (row >= ui->vault_scroll + VAULT_ROWS_VISIBLE)
		ui->vault_scroll = row - (VAULT_ROWS_VISIBLE - 1);

	const cc_ui_title_t *t = &cc_ui_data()->vault[sel];
	char msg[96];
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		// Launching a title (XLaunchNewImage) lands with the Phase 5 launcher; report what it would run.
		snprintf(msg, sizeof msg, "Launch %s (%s\\default.xex) - launcher pending", t->title, t->path);
		ui_set_status(ui, msg);
	}
	if (cc_pad_pressed(pad, CC_BTN_X)) {
		snprintf(msg, sizeof msg, "%s audio sent to Crate Digger", t->title);
		ui_set_status(ui, msg);
		ui->vault_open = false;
		ui_switch_view(ui, CC_VIEW_CRATE_DIGGER, CC_TRANS_SLIDE);
	}
	if (cc_pad_pressed(pad, CC_BTN_Y)) {
		snprintf(msg, sizeof msg, "Metadata editor for %s - scraper pending", t->title);
		ui_set_status(ui, msg);
	}
}

// --- Drawing -----------------------------------------------------------------------------------------------

// Draws text stretched (via tracking) to span `width`, as the renders' narrow face does.
static float txt_fit(cc_font_id_t f, float x, float y, cc_color_t c, float width, const char *s)
{
	cc_text_style_t st = cc_text_style(f, c);
	const size_t n = strlen(s);
	if (width > 0.0f && n > 1)
		st.tracking = (width - cc_text_width(f, 0, s)) / (float)(n - 1);
	return cc_text(&st, x, y, s);
}

static void header(const cc_ui_t *ui, const cc_ui_rip_t *rip)
{
	const float d = ui_dark();
	// Outer glass plate and the raised logo plate inside it.
	w_glass(65, 34, 1150, 111, 13, 0.85f, 0.6f);
	cc_r_rrect(70, 38, 1140, 75, 11, ui_tc(0xFFFFFF, 0.55f, 0x6A7A86, 0.35f), ui_tc(0xF0F4F6, 0.35f, 0x3C4A54, 0.3f));
	cc_r_rrect_stroke(70, 38, 1140, 75, 11, 1.0f, ui_tc(0xFFFFFF, 0.9f, 0xA8B6C0, 0.5f));
	cc_r_rect(80, 113, 1120, 1, ui_tc(0x8C989F, 0.6f, 0x000000, 0.5f));

	w_orb(112, 73, 28);
	static const ui_logo_seg_t k_logo[2] = { { "COLDCHROMEBOX ", LOGO_SILVER }, { "360", LOGO_LIME } };
	hdr_logo(152, 58, CC_FONT_LOGO42, 415, k_logo, 2, -1);

	// MEDIA VAULT pill.
	cc_r_glow(697, 57, 498, 36, 8, 6.0f, rgba(0x000000, 0.18f));
	cc_r_rrect(697, 55, 498, 37, 8, ui_tc(0xFFFFFF, 0.97f, 0x51606B, 0.9f), ui_tc(0xE8ECEF, 0.97f, 0x33404A, 0.9f));
	cc_r_rrect_stroke(697, 55, 498, 37, 8, 1.2f, ui_tc(0x9AA6AE, 1.0f, 0xA9B8C2, 0.6f));
	const cc_color_t ink = ui_tc(0x12171A, 1.0f, 0xF2F6F8, 1.0f);
	const float w1 = txt_fit(CC_FONT_B18, 709, 67, ink, 120, "MEDIA VAULT");
	txt_fit(CC_FONT_R18, 709 + w1 + 6, 67, ink, 348, "// ARCHIVE & LAUNCHER (START MENU)");

	char strip[160];
	const uint32_t pct = (uint32_t)(rip->progress * 100.0f + 0.5f);
	const cc_ui_data_t *data = cc_ui_data();
	if (rip->active)
		snprintf(strip, sizeof strip,
			"SOURCE: %s  \xE2\x80\xA2  TOTAL TITLES: %u  \xE2\x80\xA2  GAME TDB / DISCOGS SYNCED [ONLINE]  \xE2\x80\xA2  "
			"BACKGROUND EXTRACTION ACTIVE: %u%%",
			data->vault_source, (unsigned)data->vault_total, (unsigned)pct);
	else
		snprintf(strip, sizeof strip,
			"SOURCE: %s  \xE2\x80\xA2  TOTAL TITLES: %u  \xE2\x80\xA2  GAME TDB / DISCOGS SYNCED [ONLINE]  \xE2\x80\xA2  "
			"BACKGROUND EXTRACTION IDLE",
			data->vault_source, (unsigned)data->vault_total);
	cc_text_style_t st = cc_text_style(CC_FONT_R15, ui_tc(0x161C20, 1.0f, 0xE6ECF0, 1.0f));
	st.tracking = -0.35f;
	st.shadow = ui_tc(0xFFFFFF, 0.6f, 0x000000, 0.4f);
	st.shadow_dy = 1.0f;
	st.align = CC_ALIGN_CENTER;
	cc_text(&st, 645, 121, strip);
	(void)ui;
	(void)d;
}

static void badge(float right, float y, const char *text, bool green)
{
	const float w = cc_text_width(CC_FONT_B12, 0, text) + 14;
	const float x = right - w;
	if (green)
		cc_r_rrect(x, y, w, 17, 4, rgba(0x6E8A52, 0.9f), rgba(0x506A38, 0.9f));
	else
		cc_r_rrect(x, y, w, 17, 4, rgba(0x8E979D, 0.95f), rgba(0x6E777D, 0.95f));
	cc_r_rrect_stroke(x, y, w, 17, 4, 1.0f, rgba(0xFFFFFF, 0.5f));
	cc_txt(CC_FONT_B12, x + 7, y + 4, rgb(0xFFFFFF), text);
}

static void cover(float x, float y, const cc_ui_title_t *t)
{
	const float w = 98, h = 90;
	w_cover(x, y, w, h, t->art_seed, t->art_color);
	// The platform banner across the top of the case art (white strip, "XBOX 360" / "XBOX").
	cc_r_push_clip(x, y, w, h);
	cc_r_rect(x, y, w, 13, rgba(0xF2F4F5, 0.96f));
	if (t->og)
		cc_r_rect(x + w - 22, y, 22, 13, rgba(0x6FB33A, 0.95f));
	cc_r_circle(x + 7, y + 6.5f, 4.0f, rgb(0x9AA2A8), rgb(0x5E666C));
	cc_txt(CC_FONT_R11, x + 13, y + 3, rgb(0x6A7278), t->og ? "XBOX" : "XBOX 360");
	cc_r_pop_clip();
}

static void card(float x, float y, const cc_ui_title_t *t, bool sel)
{
	const float w = 397, h = 106;
	const float d = ui_dark();
	if (sel) {
		cc_r_glow(x, y, w, h, 9, 12.0f, rgba(0xA6E05A, 0.65f));
		cc_r_rrect(x, y, w, h, 9, ui_tc(0xD8F2A6, 1.0f, 0x7FB646, 0.9f), ui_tc(0xA8DC62, 1.0f, 0x4E8226, 0.9f));
		cc_r_rrect(x + 2, y + 2, w - 4, h * 0.4f, 8, rgba(0xFFFFFF, 0.55f), rgba(0xFFFFFF, 0.05f));
		cc_r_rrect_stroke(x, y, w, h, 9, 1.6f, rgba(0x8CCB3E, 1.0f));
	} else {
		cc_r_glow(x + 1, y + 3, w - 2, h - 1, 9, 6.0f, rgba(0x000000, 0.18f));
		cc_r_rrect(x, y, w, h, 9, ui_tc(0xF1F3F5, 0.95f, 0x44525C, 0.85f), ui_tc(0xE2E6E9, 0.95f, 0x2C3842, 0.85f));
		cc_r_rrect(x + 2, y + 2, w - 4, 30, 8, rgba(0xFFFFFF, 0.6f - 0.45f * d), rgba(0xFFFFFF, 0.0f));
		cc_r_rrect_stroke(x, y, w, h, 9, 1.3f, ui_tc(0xA1ACB3, 1.0f, 0x9AA9B3, 0.6f));
	}
	cover(x + 9, y + 8, t);
	const cc_color_t ink = sel ? rgb(0x10180A) : ui_tc(0x14191C, 1.0f, 0xF2F6F8, 1.0f);
	const cc_color_t ic = sel ? rgb(0x3A4A30) : ui_tc(0x5E686F, 1.0f, 0xB9C4CB, 1.0f);
	txt_fit(CC_FONT_M18, x + 120, y + 16, ink, 0, t->title);
	w_icon(CC_ICON_CALENDAR, x + 120, y + 36, 15, ic);
	char year[8];
	snprintf(year, sizeof year, "%u", (unsigned)t->year);
	cc_txt(CC_FONT_R15, x + 140, y + 37, ink, year);
	w_icon(t->og ? CC_ICON_FILE : CC_ICON_DISC, x + 120, y + 56, 15, ic);
	cc_txt(CC_FONT_R15, x + 140, y + 57, ink, t->kind);
	txt_fit(CC_FONT_R15, x + 120, y + 77, ink, 0, t->path);
	if (t->badge) {
		const bool bottom = t->og; // "XBOX 1" sits on the path line in the render
		badge(x + w - 12, bottom ? y + 75 : y + 55, t->badge, sel);
	}
}

static void pane(const cc_ui_t *ui)
{
	const float px = 328, py = 186, pw = 887, ph = 446;
	w_glass(px, py, pw, ph, 14, 0.9f, 0.45f);
	const cc_color_t ink = ui_tc(0x0E1214, 1.0f, 0xF2F6F8, 1.0f);
	char title[32];
	snprintf(title, sizeof title, "%s Blade", k_cat_name[ui->vault_cat % VAULT_CATS]);
	cc_txt(CC_FONT_B22, 353, 203, ink, title);
	txt_fit(CC_FONT_R18, 353, 227, ui_tc(0x1A2024, 1.0f, 0xD8E0E5, 1.0f), 168, "Launcher Dashboard");
	cc_r_rect(345, 256, 850, 1, ui_tc(0x9AA5AC, 0.5f, 0x000000, 0.4f));

	const uint32_t n = cat_count(ui);
	if (n == 0) {
		char msg[96];
		snprintf(msg, sizeof msg, "No %s indexed on HDD1:\\%s\\ yet", k_cat_name[ui->vault_cat % VAULT_CATS],
			k_cat_dir[ui->vault_cat % VAULT_CATS]);
		cc_txt_al(CC_FONT_M18, px + pw * 0.5f, 400, ui_tc(0x3A444A, 1.0f, 0xC9D3D9, 1.0f), CC_ALIGN_CENTER, msg);
		cc_txt_al(CC_FONT_R15, px + pw * 0.5f, 428, ui_tc(0x5A646B, 1.0f, 0xA9B4BB, 1.0f), CC_ALIGN_CENTER,
			"The background scanner adds titles here as it finds them.");
		return;
	}
	const cc_ui_data_t *data = cc_ui_data();
	// Cards are clipped by the pane's lower edge (the third row peeks in, as in the render).
	cc_r_push_clip(px, 262, pw, 614 - 262);
	const uint32_t first = ui->vault_scroll * VAULT_COLS;
	for (uint32_t i = first; i < n && i < first + 6; i++) {
		const uint32_t row = (i - first) / VAULT_COLS, col = i % VAULT_COLS;
		card(col ? 779.0f : 363.0f, 270.0f + 122.0f * (float)row, &data->vault[i], i == ui->vault_sel);
	}
	cc_r_pop_clip();
	// Scrollbar.
	const uint32_t rows = (n + VAULT_COLS - 1) / VAULT_COLS;
	cc_r_rrect(1195, 268, 5, 345, 2.5f, ui_tc(0xC6CDD2, 0.8f, 0x1A232A, 0.8f), ui_tc(0xD8DEE2, 0.8f, 0x26313A, 0.8f));
	const float span = 345.0f * fminf(1.0f, 2.6f / (float)(rows ? rows : 1));
	const float pos = rows > 2 ? (345.0f - span) * (float)ui->vault_scroll / (float)(rows - 2) : 0.0f;
	cc_r_rrect(1194.5f, 268 + pos, 6, span * 0.3f + 60.0f, 3, ui_tc(0xFFFFFF, 1.0f, 0x9AA8B2, 1.0f),
		ui_tc(0xD2D8DC, 1.0f, 0x6E7C86, 1.0f));
}

#define L(g, s, x) { GLYPH_##g, s, x, 693 }
static const ui_legend_t k_foot_vault[] = {
	L(A, "Launch Title", 70), L(X, "Send Audio to Crate Digger", 196), L(Y, "Edit Metadata / Cover Art", 425),
	L(LB_RB, "Switch Blades", 638), L(BACK, "Return to Groovebox", 815), L(ORB, "COLDCHROMEBOX 360 v1.0", 999),
};
#undef L

static void footer(void)
{
	const cc_theme_t *t = cc_theme();
	cc_r_rect_vgrad(0, 666, CC_SCREEN_W, 54, cc_color_alpha(t->footer_top, 0.92f), cc_color_alpha(t->footer_bottom, 0.95f));
	cc_r_rect(0, 666, CC_SCREEN_W, 1, cc_color_alpha(t->glass_inner_shadow, 0.6f));
	cc_r_rect(0, 667, CC_SCREEN_W, 1.5f, t->footer_line);
	ui_legends(k_foot_vault, 6, CC_FONT_R15, ui_ink(), ui_ink_shadow());
}

void vault_draw(const cc_ui_t *ui)
{
	const float e = cc_ease_out_cubic(cc_clamp01(ui->vault_t));
	const float base = cc_r_alpha();
	const cc_ui_rip_t *rip = &cc_ui_data()->extraction;
	// Door swing: hinged on the right edge, from 70 degrees open to flat.
	if (e < 1.0f)
		cc_r_set_layer_swing((float)CC_SCREEN_W, -1.22f * (1.0f - e), 900.0f, 0.0f, base * cc_clamp01(e * 2.0f));
	w_backdrop(UI_BG_SILVER, ui->time);
	ui_vault_tabs_draw(ui->vault_cat % VAULT_CATS, ui->time);
	header(ui, rip);
	pane(ui);
	footer();
	cc_r_reset_layer();
	cc_r_set_alpha(base);
}
