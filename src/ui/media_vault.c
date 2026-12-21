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
#include "../storage/movie_player.h"
#include "../storage/storage.h"
#include "../storage/vault.h"
#include "ui_internal.h"

enum {
	VAULT_CATS = 4,
	VAULT_COLS = 2,
	VAULT_ROWS_VISIBLE = 2, // fully visible rows; a third peeks in under the pane's edge
};

static const char *const k_cat_name[VAULT_CATS] = { "CDs", "DVDs", "GAMES", "HOMEBREW" };

bool cc_media_vault_init(void)
{
	return true;
}

// Peer category shown in each blade while NETWORK PEERS is on.
static const cc_share_cat_t k_net_cat[VAULT_CATS] = { CC_SHARE_MUSIC, CC_SHARE_VIDEO, CC_SHARE_SAMPLES, CC_SHARE_PROJECTS };

static bool live(uint32_t cat)
{
	return cc_vault_count((cc_vault_cat_t)(cat % VAULT_CATS)) > 0;
}

// Local entries: the storage catalogue (every blade) once it has entries, else the GAMES placeholders.
static uint32_t local_count(uint32_t cat)
{
	if (live(cat))
		return cc_vault_count((cc_vault_cat_t)(cat % VAULT_CATS));
	return cat == 2 ? cc_ui_data()->vault_count : 0;
}

static void local_title(uint32_t cat, uint32_t i, cc_ui_title_t *t)
{
	if (live(cat)) {
		const cc_vault_entry_t *e = cc_vault_get((cc_vault_cat_t)(cat % VAULT_CATS), i);
		memset(t, 0, sizeof *t);
		if (!e)
			return;
		t->title = e->title;
		t->year = e->year;
		t->kind = e->kind;
		t->path = e->display_path;
		t->badge = e->badge[0] ? e->badge : NULL;
		t->og = e->og;
		t->art_seed = e->art_seed;
		t->art_color = e->art_color;
		return;
	}
	*t = cc_ui_data()->vault[i % CC_UI_MAX_VAULT];
}

static uint32_t cat_count(const cc_ui_t *ui)
{
	if (ui->vault_net) {
		const ui_peer_ref_t *refs;
		return ui_peer_items(k_net_cat[ui->vault_cat % VAULT_CATS], &refs);
	}
	return local_count(ui->vault_cat);
}

// "<folder>\VIDEO_TS\VTS_01_1.VOB" (or a .VOB beside it): the movie sampler's source for a DVD rip.
static bool dvd_vob(const char *folder, char *out, size_t n)
{
	static const char *const k_try[3] = { "VIDEO_TS\\VTS_01_1.VOB", "VTS_01_1.VOB", "VIDEO_TS\\VIDEO_TS.VOB" };
	for (uint32_t i = 0; i < 3; i++)
		if (cc_path_join(out, n, folder, k_try[i]) && cc_vfs_exists(out))
			return true;
	return cc_path_join(out, n, folder, k_try[0]);
}

static char g_vob_folder[CC_PATH_MAX], g_vob_title[64], g_vob_path[CC_PATH_MAX];

static void vob_run(void)
{
	dvd_vob(g_vob_folder, g_vob_path, sizeof g_vob_path);
}

void ui_open_movie(cc_ui_t *ui, const char *path, const char *title);

static void vob_done(cc_ui_t *ui)
{
	ui_open_movie(ui, g_vob_path, g_vob_title);
}

void ui_open_movie(cc_ui_t *ui, const char *path, const char *title)
{
	char msg[128];
	if (cc_movie_open(path, 0.0f)) {
		snprintf(msg, sizeof msg, "Movie Sampler: loading %s", title);
		ui->movie_mode = true;
		ui->vault_open = false;
		ui_switch_view(ui, CC_VIEW_SONG_PLAYER, CC_TRANS_SLIDE);
	} else {
		snprintf(msg, sizeof msg, "Movie Sampler unavailable for %s (sample RAM / worker not ready)", title);
	}
	ui_set_status(ui, msg);
}

static void local_actions(cc_ui_t *ui, const cc_pad_state_t *pad, uint32_t sel)
{
	const uint32_t cat = ui->vault_cat % VAULT_CATS;
	cc_ui_title_t t;
	local_title(cat, sel, &t);
	const cc_vault_entry_t *e = live(cat) ? cc_vault_get((cc_vault_cat_t)cat, sel) : NULL;
	char msg[160];
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		if (cat == CC_VAULT_DVDS && e) {
			// Finding the VOB stats the disc / drive (a spinning DVD can take a while): on the worker.
			if (ui_io_busy()) {
				ui_set_status(ui, "Busy - a save or load is still running");
			} else {
				cc_str_copy(g_vob_folder, sizeof g_vob_folder, e->path);
				cc_str_copy(g_vob_title, sizeof g_vob_title, e->title);
				ui_set_status(ui, "Opening movie...");
				ui_io_start(ui, vob_run, vob_done);
			}
		} else if (cat == CC_VAULT_CDS && e) {
			// An album opens in the Crate Digger (its tracks as AUDIO BANKS rows).
			cc_storage_select_path(e->path);
			snprintf(msg, sizeof msg, "%s opened in the Crate Digger", e->title);
			ui_set_status(ui, msg);
			ui->vault_open = false;
			ui_switch_view(ui, CC_VIEW_CRATE_DIGGER, CC_TRANS_SLIDE);
		} else if (e) {
			char why[96] = "";
			// On the console a successful launch doesn't return.
			if (!cc_vault_launch((cc_vault_cat_t)cat, sel, why, sizeof why)) {
				snprintf(msg, sizeof msg, "Can't launch %s: %s", e->title, why[0] ? why : "unknown reason");
				ui_set_status(ui, msg);
			}
		} else {
			snprintf(msg, sizeof msg, "Can't launch %s: no scanned library yet (placeholder entry)", t.title);
			ui_set_status(ui, msg);
		}
	}
	if (cc_pad_pressed(pad, CC_BTN_X)) {
		if (e && cc_storage_select_path(e->path)) {
			snprintf(msg, sizeof msg, "%s audio sent to Crate Digger", e->title);
			ui_set_status(ui, msg);
			ui->vault_open = false;
			ui_switch_view(ui, CC_VIEW_CRATE_DIGGER, CC_TRANS_SLIDE);
		} else if (e) {
			snprintf(msg, sizeof msg, "Can't open %s in the Crate Digger right now (busy)", e->title);
			ui_set_status(ui, msg);
		} else {
			snprintf(msg, sizeof msg, "Nothing to send: %s is a placeholder (scan storage first)", t.title);
			ui_set_status(ui, msg);
		}
	}
	if (cc_pad_pressed(pad, CC_BTN_Y)) {
		if (e) {
			ui->meta_open = true;
			ui->meta_cat = cat;
			ui->meta_index = sel;
			ui->meta_year = e->year ? e->year : 2005;
			ui->meta_field = 0;
			snprintf(ui->meta_title, sizeof ui->meta_title, "%s", e->title);
		} else {
			snprintf(msg, sizeof msg, "Metadata for %s: needs the scanned library (placeholder entry)", t.title);
			ui_set_status(ui, msg);
		}
	}
}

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
	// LS: LOCAL <-> NETWORK PEERS (each blade lists the peers' items of its category).
	if (cc_pad_pressed(pad, CC_BTN_LS)) {
		ui->vault_net = !ui->vault_net;
		ui->vault_sel = ui->vault_scroll = 0;
		if (ui->vault_net)
			ui_peers_refresh_all();
		ui_set_status(ui, ui->vault_net ? "Media Vault: NETWORK PEERS" : "Media Vault: LOCAL LIBRARY");
	}
	if (ui->vault_net) {
		if (cc_pad_pressed(pad, CC_BTN_Y)) {
			ui_ip_open(ui);
			return;
		}
		if (cc_pad_pressed(pad, CC_BTN_RS)) {
			ui_peers_refresh_all();
			ui_set_status(ui, "Refreshing network peers");
		}
	}
	const uint32_t n = cat_count(ui);
	if (n == 0)
		return;
	uint32_t sel = ui->vault_sel < n ? ui->vault_sel : n - 1;
	if ((pad->repeat & CC_BTN_DPAD_RIGHT) && sel % VAULT_COLS == 0 && sel + 1 < n)
		sel++;
	if ((pad->repeat & CC_BTN_DPAD_LEFT) && sel % VAULT_COLS == 1)
		sel--;
	if ((pad->repeat & CC_BTN_DPAD_DOWN) && sel + VAULT_COLS < n)
		sel += VAULT_COLS;
	if ((pad->repeat & CC_BTN_DPAD_UP) && sel >= VAULT_COLS)
		sel -= VAULT_COLS;
	ui->vault_sel = sel;
	// Keep the selected row among the fully visible ones.
	const uint32_t row = sel / VAULT_COLS;
	if (row < ui->vault_scroll)
		ui->vault_scroll = row;
	if (row >= ui->vault_scroll + VAULT_ROWS_VISIBLE)
		ui->vault_scroll = row - (VAULT_ROWS_VISIBLE - 1);

	if (!ui->vault_net) {
		local_actions(ui, pad, sel);
		return;
	}
	const ui_peer_ref_t *refs;
	ui_peer_items(k_net_cat[ui->vault_cat % VAULT_CATS], &refs);
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		ui_peer_open(ui, refs[sel]);
		// Streams and remote sources land in their blade (storage routes them): follow there.
		const uint32_t cat = ui->vault_cat % VAULT_CATS;
		if (cat == 0 || cat == 1) {
			ui->vault_open = false;
			if (cat == 1)
				ui->movie_mode = true;
			ui_switch_view(ui, CC_VIEW_SONG_PLAYER, CC_TRANS_SLIDE);
		}
	}
	if (cc_pad_pressed(pad, CC_BTN_X))
		ui_peer_save(ui, refs[sel]);
}

// --- Metadata override (Y) ------------------------------------------------------------------------------

void meta_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	if (ui_kbd_busy())
		return;
	if (cc_pad_pressed(pad, CC_BTN_B)) {
		ui->meta_open = false;
		return;
	}
	if (pad->repeat & CC_BTN_DPAD_UP)
		ui->meta_year = ui->meta_year < 2099 ? ui->meta_year + 1 : 2099;
	if (pad->repeat & CC_BTN_DPAD_DOWN)
		ui->meta_year = ui->meta_year > 1970 ? ui->meta_year - 1 : 1970;
	if (cc_pad_pressed(pad, CC_BTN_RT))
		ui->meta_year = ui->meta_year + 10 <= 2099 ? ui->meta_year + 10 : 2099;
	if (cc_pad_pressed(pad, CC_BTN_LT))
		ui->meta_year = ui->meta_year >= 1980 ? ui->meta_year - 10 : 1970;
	if (cc_pad_pressed(pad, CC_BTN_Y) &&
		!ui_kbd_open("Edit Title", "Title shown in the Media Vault (saved to meta.json)", ui->meta_title))
		ui_set_status(ui, "On-screen keyboard: console only - the year is editable with the D-pad");
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		const cc_vault_entry_t *e = cc_vault_get((cc_vault_cat_t)ui->meta_cat, ui->meta_index);
		cc_meta_t m;
		memset(&m, 0, sizeof m);
		if (e && strcmp(e->title, ui->meta_title) != 0) {
			snprintf(m.title, sizeof m.title, "%s", ui->meta_title);
			m.has_title = true;
		}
		m.year = ui->meta_year;
		m.has_year = true;
		char msg[96];
		if (e && cc_vault_override((cc_vault_cat_t)ui->meta_cat, ui->meta_index, &m))
			snprintf(msg, sizeof msg, "Saved meta.json for %s", ui->meta_title);
		else
			snprintf(msg, sizeof msg, "Couldn't write meta.json for %s", ui->meta_title);
		ui_set_status(ui, msg);
		ui->meta_open = false;
	}
}

void meta_draw(const cc_ui_t *ui)
{
	const cc_vault_entry_t *e = cc_vault_get((cc_vault_cat_t)ui->meta_cat, ui->meta_index);
	const float x = 400, y = 220, w = 480, h = 260;
	ui_modal_frame(x, y, w, h, "EDIT METADATA / COVER ART");
	w_cover(x + 22, y + 54, 110, 104, e ? e->art_seed : 1u, e ? e->art_color : 0x506070u);
	ui_label(CC_FONT_M14, x + 152, y + 52, "TITLE");
	w_well(x + 152, y + 70, 306, 30, 6);
	ui_label(CC_FONT_M16, x + 162, y + 78, ui->meta_title);
	ui_label(CC_FONT_M14, x + 152, y + 112, "YEAR");
	w_select(x + 150, y + 128, 110, 34, 7, 1.0f);
	w_well(x + 152, y + 130, 106, 30, 6);
	char buf[CC_PATH_MAX + 16];
	snprintf(buf, sizeof buf, "%u", (unsigned)ui->meta_year);
	cc_txt_al(CC_FONT_B18, x + 205, y + 136, ui_ink(), CC_ALIGN_CENTER, buf);
	char cover_path[CC_PATH_MAX] = "";
	if (e)
		cc_vault_cover_path(e, cover_path, sizeof cover_path);
	snprintf(buf, sizeof buf, "COVER: %s", cover_path[0] ? cc_path_basename(cover_path) : "procedural art (no cover.jpg)");
	ui_label(CC_FONT_R14, x + 22, y + 176, buf);
	if (e) {
		char disp[CC_PATH_MAX];
		cc_vault_meta_folder(e, disp, sizeof disp);
		char shown[CC_PATH_MAX];
		cc_vfs_display(disp, shown, sizeof shown);
		cc_fmt(buf, sizeof buf, "WRITES: %s\\meta.json", shown);
		ui_label(CC_FONT_R14, x + 22, y + 196, buf);
	}
	w_divider(x + 16, y + 220, w - 32);
	static const ui_legend_t k_leg[] = {
		{ GLYPH_Y, "Edit Title", 0, 0 }, { GLYPH_LT_RT, "Year -/+10", 0, 0 }, { GLYPH_A, "Save", 0, 0 },
		{ GLYPH_B, "Cancel", 0, 0 },
	};
	w_legend_size(9.0f);
	ui_label(CC_FONT_M14, x + 22, y + 234, "D-PAD Year");
	ui_legend_run(k_leg, 4, x + 116, y + 240, 14, CC_FONT_R14, ui_ink(), ui_ink_shadow());
	w_legend_size(0);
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
	const cc_peer_view_t *pv = ui_peer_view();
	char ext[48];
	if (rip->active)
		snprintf(ext, sizeof ext, "BACKGROUND EXTRACTION ACTIVE: %u%%", (unsigned)pct);
	else
		snprintf(ext, sizeof ext, "BACKGROUND EXTRACTION IDLE");
	// The online scraper (GameTDB / Discogs) is not in this build: art is local (cover.jpg beside a
	// title, meta.json overrides). The reference renders keep their SYNCED strip.
	const char *art = ui->demo ? "GAME TDB / DISCOGS SYNCED [ONLINE]" : "COVER ART: LOCAL ONLY (SCRAPER OFFLINE)";
	if (ui->vault_net && !pv->online)
		snprintf(strip, sizeof strip, "NETWORK PEERS: OFFLINE  \xE2\x80\xA2  SHARING: %s  \xE2\x80\xA2  %s",
			cc_ui_peers()->share_enabled() ? "ON" : "OFF", ext);
	else if (ui->vault_net)
		snprintf(strip, sizeof strip, "NETWORK PEERS: %u FOUND  \xE2\x80\xA2  ME: %s @ %s  \xE2\x80\xA2  SHARING: %s  \xE2\x80\xA2  %s",
			(unsigned)pv->peer_count, pv->my_handle[0] ? pv->my_handle : "THIS CONSOLE", pv->my_ip_text,
			cc_ui_peers()->share_enabled() ? "ON" : "OFF", ext);
	else if (rip->active)
		snprintf(strip, sizeof strip,
			"SOURCE: %s  \xE2\x80\xA2  TOTAL TITLES: %u  \xE2\x80\xA2  %s  \xE2\x80\xA2  "
			"BACKGROUND EXTRACTION ACTIVE: %u%%",
			data->vault_source, (unsigned)data->vault_total, art, (unsigned)pct);
	else
		snprintf(strip, sizeof strip,
			"SOURCE: %s  \xE2\x80\xA2  TOTAL TITLES: %u  \xE2\x80\xA2  %s  \xE2\x80\xA2  "
			"BACKGROUND EXTRACTION IDLE",
			data->vault_source, (unsigned)data->vault_total, art);
	cc_text_style_t st = cc_text_style(CC_FONT_R15, ui_tc(0x161C20, 1.0f, 0xE6ECF0, 1.0f));
	st.tracking = -0.35f;
	st.shadow = ui_tc(0xFFFFFF, 0.6f, 0x000000, 0.4f);
	st.shadow_dy = 1.0f;
	st.align = CC_ALIGN_CENTER;
	cc_text(&st, 645, 121, strip);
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

static void card_bg(float x, float y, float w, float h, bool sel)
{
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
}

static void card(float x, float y, const cc_ui_title_t *t, bool sel)
{
	const float w = 397, h = 106;
	card_bg(x, y, w, h, sel);
	cover(x + 9, y + 8, t);
	const cc_color_t ink = sel ? rgb(0x10180A) : ui_tc(0x14191C, 1.0f, 0xF2F6F8, 1.0f);
	const cc_color_t ic = sel ? rgb(0x3A4A30) : ui_tc(0x5E686F, 1.0f, 0xB9C4CB, 1.0f);
	txt_fit(CC_FONT_M18, x + 120, y + 16, ink, 0, t->title);
	w_icon(CC_ICON_CALENDAR, x + 120, y + 36, 15, ic);
	char year[12];
	if (t->year)
		snprintf(year, sizeof year, "%u", (unsigned)t->year);
	else
		snprintf(year, sizeof year, "----"); // unknown (Y: Edit Metadata sets it)
	cc_txt(CC_FONT_R15, x + 140, y + 37, ink, year);
	w_icon(t->og ? CC_ICON_FILE : CC_ICON_DISC, x + 120, y + 56, 15, ic);
	cc_txt(CC_FONT_R15, x + 140, y + 57, ink, t->kind);
	txt_fit(CC_FONT_R15, x + 120, y + 77, ink, 0, t->path);
	if (t->badge) {
		const bool bottom = t->og; // "XBOX 1" sits on the path line in the render
		badge(x + w - 12, bottom ? y + 75 : y + 55, t->badge, sel);
	}
}

// A peer's item in the same card: cover art with the sharing console's banner, title, artist /
// source, format line, and the console it streams from.
static void net_card(float x, float y, ui_peer_ref_t r, cc_share_cat_t cat, bool sel)
{
	const float w = 397, h = 106;
	const cc_peer_item_t *it = ui_peer_item(r);
	card_bg(x, y, w, h, sel);
	if (!it)
		return;
	const cc_peer_info_t *p = ui_peer_info(r.slot);
	const float cx = x + 9, cy = y + 8, cw = 98, ch = 90;
	w_cover(cx, cy, cw, ch, it->art_seed, it->art_color);
	cc_r_push_clip(cx, cy, cw, ch);
	cc_r_rect(cx, cy, cw, 13, rgba(0xF2F4F5, 0.96f));
	cc_r_rect(cx + cw - 22, cy, 22, 13, rgba(0x3C8FD0, 0.95f)); // network banner tab
	cc_r_circle(cx + 7, cy + 6.5f, 4.0f, rgb(0x8EE03A), rgb(0x4E9A1E));
	cc_r_push_clip(cx, cy, cw - 24, 13);
	cc_txt(CC_FONT_R11, cx + 13, cy + 3, rgb(0x6A7278), p && p->handle[0] ? p->handle : "PEER");
	cc_r_pop_clip();
	cc_r_pop_clip();
	const cc_color_t ink = sel ? rgb(0x10180A) : ui_tc(0x14191C, 1.0f, 0xF2F6F8, 1.0f);
	const cc_color_t ic = sel ? rgb(0x3A4A30) : ui_tc(0x5E686F, 1.0f, 0xB9C4CB, 1.0f);
	static const char *const k_badge[CC_SHARE_COUNT] = { "STREAM", "SCRUB", "PREVIEW", "LOAD" };
	const char *bt = k_badge[cat % CC_SHARE_COUNT];
	badge(x + w - 12, y + 14, bt, sel);
	cc_r_push_clip(x + 116, y, w - 140 - cc_text_width(CC_FONT_B12, 0, bt), 36);
	txt_fit(CC_FONT_M18, x + 120, y + 16, ink, 0, it->title);
	cc_r_pop_clip();
	cc_r_push_clip(x + 116, y, w - 124, h);
	w_icon(CC_ICON_PEOPLE, x + 120, y + 36, 15, ic);
	cc_txt(CC_FONT_R15, x + 140, y + 37, ink, it->artist[0] ? it->artist : cc_share_cat_name(cat));
	static const cc_icon_t k_icon[CC_SHARE_COUNT] = { CC_ICON_NOTE, CC_ICON_DISC, CC_ICON_WAVE, CC_ICON_FILE };
	w_icon(k_icon[cat % CC_SHARE_COUNT], x + 120, y + 56, 15, ic);
	char line[96];
	ui_peer_item_detail(it, line, sizeof line);
	cc_txt(CC_FONT_R15, x + 140, y + 57, ink, line);
	ui_peer_where(r.slot, line, sizeof line);
	w_icon(CC_ICON_GLOBE, x + 120, y + 76, 15, ic);
	cc_txt(CC_FONT_R15, x + 140, y + 77, ink, line);
	cc_r_pop_clip();
}

// LOCAL | NETWORK PEERS switch (LS) beside the pane title.
static void net_switch(bool net)
{
	const float x = 560, y = 209, w = 272, h = 28;
	cc_r_rrect(x, y, w, h, 7, ui_tc(0xFFFFFF, 0.9f, 0x51606B, 0.85f), ui_tc(0xE2E7EA, 0.9f, 0x33404A, 0.85f));
	cc_r_rrect_stroke(x, y, w, h, 7, 1.1f, ui_tc(0x9AA6AE, 1.0f, 0xA9B8C2, 0.6f));
	w_btn(x + 16, y + h * 0.5f, 9.0f, GLYPH_LS);
	const float sx[2] = { x + 32, x + 102 }, sw[2] = { 68, w - 104 };
	static const char *const k_seg[2] = { "LOCAL", "NETWORK PEERS" };
	for (int i = 0; i < 2; i++) {
		const bool on = (i == 1) == net;
		if (on) {
			cc_r_rrect(sx[i], y + 3, sw[i], h - 6, 5, ui_tc(0xC8EE8A, 1.0f, 0x7FB646, 0.95f), ui_tc(0x8CCB3E, 1.0f, 0x4E8226, 0.95f));
			cc_r_rrect(sx[i] + 1, y + 4, sw[i] - 2, (h - 6) * 0.45f, 4, rgba(0xFFFFFF, 0.5f), rgba(0xFFFFFF, 0.05f));
			cc_r_rrect_stroke(sx[i], y + 3, sw[i], h - 6, 5, 1.0f, rgba(0x6FAE30, 1.0f));
		}
		cc_txt_al(CC_FONT_B14, sx[i] + sw[i] * 0.5f, y + 8, on ? rgb(0x10180A) : ui_tc(0x3A444A, 1.0f, 0xD8E0E5, 1.0f),
			CC_ALIGN_CENTER, k_seg[i]);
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
	if (ui->vault_net) {
		char sub[48];
		snprintf(sub, sizeof sub, "Network Peers // %s", cc_share_cat_name(k_net_cat[ui->vault_cat % VAULT_CATS]));
		cc_txt(CC_FONT_R18, 353, 227, ui_tc(0x1A2024, 1.0f, 0xD8E0E5, 1.0f), sub);
	} else {
		txt_fit(CC_FONT_R18, 353, 227, ui_tc(0x1A2024, 1.0f, 0xD8E0E5, 1.0f), 168, "Launcher Dashboard");
	}
	net_switch(ui->vault_net);
	cc_r_rect(345, 256, 850, 1, ui_tc(0x9AA5AC, 0.5f, 0x000000, 0.4f));

	const uint32_t n = cat_count(ui);
	if (n == 0 && ui->vault_net) {
		ui_peer_empty(px + pw * 0.5f, 410, k_net_cat[ui->vault_cat % VAULT_CATS], false);
		return;
	}
	if (n == 0) {
		char msg[96];
		// The scanner crawls every drive (file_browser.h), so no folder is named here.
		snprintf(msg, sizeof msg, "No %s found on your drives yet", k_cat_name[ui->vault_cat % VAULT_CATS]);
		cc_txt_al(CC_FONT_M18, px + pw * 0.5f, 400, ui_tc(0x3A444A, 1.0f, 0xC9D3D9, 1.0f), CC_ALIGN_CENTER, msg);
		cc_txt_al(CC_FONT_R15, px + pw * 0.5f, 428, ui_tc(0x5A646B, 1.0f, 0xA9B4BB, 1.0f), CC_ALIGN_CENTER,
			"The background scanner adds them here as it finds them (Crate Digger: Y rescans).");
		return;
	}
	// Cards are clipped by the pane's lower edge (the third row peeks in, as in the render).
	cc_r_push_clip(px, 262, pw, 614 - 262);
	const uint32_t first = ui->vault_scroll * VAULT_COLS;
	for (uint32_t i = first; i < n && i < first + 6; i++) {
		const uint32_t row = (i - first) / VAULT_COLS, col = i % VAULT_COLS;
		const float cx = col ? 779.0f : 363.0f, cy = 270.0f + 122.0f * (float)row;
		if (ui->vault_net) {
			const ui_peer_ref_t *refs;
			const cc_share_cat_t c = k_net_cat[ui->vault_cat % VAULT_CATS];
			ui_peer_items(c, &refs);
			net_card(cx, cy, refs[i], c, i == ui->vault_sel);
		} else {
			cc_ui_title_t t;
			local_title(ui->vault_cat, i, &t);
			card(cx, cy, &t, i == ui->vault_sel);
		}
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

static const ui_legend_t k_foot_net[] = {
	{ GLYPH_A, "Open / Stream", 0, 0 }, { GLYPH_X, "Save to Local HDD", 0, 0 }, { GLYPH_Y, "Add Console by IP", 0, 0 },
	{ GLYPH_LS, "Local Library", 0, 0 }, { GLYPH_RS, "Refresh", 0, 0 }, { GLYPH_LB_RB, "Switch Blades", 0, 0 },
	{ GLYPH_BACK, "Return to Groovebox", 0, 0 },
};

static void footer(const cc_ui_t *ui)
{
	const cc_theme_t *t = cc_theme();
	cc_r_rect_vgrad(0, 666, CC_SCREEN_W, 54, cc_color_alpha(t->footer_top, 0.92f), cc_color_alpha(t->footer_bottom, 0.95f));
	cc_r_rect(0, 666, CC_SCREEN_W, 1, cc_color_alpha(t->glass_inner_shadow, 0.6f));
	cc_r_rect(0, 667, CC_SCREEN_W, 1.5f, t->footer_line);
	if (ui->vault_net)
		ui_legend_run(k_foot_net, 7, 70, 693, 18, CC_FONT_R15, ui_ink(), ui_ink_shadow());
	else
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
	footer(ui);
	cc_r_reset_layer();
	cc_r_set_alpha(base);
}
