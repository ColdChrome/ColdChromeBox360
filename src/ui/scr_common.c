// ColdChromeBox360 - per-view headers, footers and input routing (ui_blades).
//
// Every blade in ui_concepts/ has its own header composition (logo size, plate shape, info strip)
// and its own footer legend row; positions below are measured off the renders at 1280x720.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../sequencer/history.h"
#include "../storage/vfs.h"
#include "ui_internal.h"

cc_color_t ui_ink(void)
{
	return cc_theme()->text_primary;
}

cc_color_t ui_ink_shadow(void)
{
	return cc_theme()->text_shadow;
}

float ui_label(cc_font_id_t font, float x, float y, const char *text)
{
	return cc_txt_sh(font, x, y, ui_ink(), ui_ink_shadow(), text);
}

float ui_label_tr(cc_font_id_t font, float x, float y, float tracking, const char *text)
{
	cc_text_style_t st = cc_text_style(font, ui_ink());
	st.tracking = tracking;
	st.shadow = ui_ink_shadow();
	st.shadow_dx = 0;
	st.shadow_dy = 1;
	return cc_text(&st, x, y, text);
}

float ui_label_al(cc_font_id_t font, float x, float y, cc_align_t align, const char *text)
{
	cc_text_style_t st = cc_text_style(font, ui_ink());
	st.align = align;
	st.shadow = ui_ink_shadow();
	st.shadow_dx = 0;
	st.shadow_dy = 1;
	return cc_text(&st, x, y, text);
}

float hdr_logo(float x, float y, cc_font_id_t font, float width, const ui_logo_seg_t *segs, uint32_t n, int orb_index)
{
	// Natural width of the whole name, then spread the difference over the letter gaps so the logo
	// spans exactly what the reference measures.
	float natural = 0.0f;
	uint32_t letters = 0;
	for (uint32_t i = 0; i < n; i++) {
		natural += cc_text_width(font, 0, segs[i].text);
		letters += (uint32_t)strlen(segs[i].text);
	}
	const float tracking = letters > 1 ? (width - natural) / (float)(letters - 1) : 0.0f;
	return w_logo(x, y, font, tracking, segs, n, orb_index);
}

void ui_legends(const ui_legend_t *l, uint32_t n, cc_font_id_t font, cc_color_t color, cc_color_t shadow)
{
	for (uint32_t i = 0; i < n; i++)
		w_legend(l[i].x, l[i].cy, l[i].glyph, l[i].text, font, color, shadow);
}

ui_bg_t scr_backdrop(cc_view_t view)
{
	return view == CC_VIEW_SEQUENCER ? UI_BG_TEAL : UI_BG_SILVER;
}

// --- Header building blocks ----------------------------------------------------------------------------

// The info strip under a big logo: a recessed line with a bright lip (04, 05, 08, 09, 06).
static void info_divider(float x, float y, float w)
{
	const cc_theme_t *t = cc_theme();
	cc_r_rect(x, y, w, 1, cc_color_alpha(t->glass_inner_shadow, 0.9f));
	cc_r_rect(x, y + 1, w, 1, cc_color_alpha(t->glass_rim_hi, 0.9f));
}

// The chrome lozenge the 02 / 03 logos sit in: a raised glossy plate whose lower right corner sweeps
// up in a lime and silver ribbon.
static void logo_lozenge(float x, float y, float w, float h, bool ribbon_top)
{
	const cc_theme_t *t = cc_theme();
	const float r = 10.0f;
	cc_r_glow(x + 2, y + 4, w - 4, h - 2, r, 8.0f, cc_color_alpha(t->glass_inner_shadow, 0.8f));
	// Translucent: the tab fan shows through it in the renders.
	const float k = 0.55f + 0.4f * ui_dark();
	const cc_grad_t body = cc_grad3(cc_color_alpha(cc_color_shade(t->chrome_top, 0.3f), k), 0.5f, cc_color_alpha(t->chrome_top, k * 0.9f),
		cc_color_alpha(cc_color_shade(t->chrome_bottom, 0.05f), k));
	const float radii[4] = { r, 26, 26, r };
	cc_r_rrect4(x, y, w, h, radii, &body, 90.0f);
	cc_r_rrect(x + 4, y + 3, w - 40, h * 0.42f, r - 2, rgba(0xFFFFFF, 0.65f * (1.0f - ui_dark() * 0.7f)), rgba(0xFFFFFF, 0.05f));
	// Ribbon: two concentric strokes along the bottom edge curving up the right side.
	enum { N = 20 };
	for (int band = 0; band < 3; band++) {
		const float inset = 4.0f + (float)band * 5.0f;
		float pts[2 * (N + 8)];
		int k = 0;
		// Straight run along the bottom, then a quarter-ellipse up to the top-right.
		pts[k++] = x + 18;
		pts[k++] = y + h - inset;
		for (int i = 0; i <= N; i++) {
			const float a = (float)i / N * 1.5707963f;
			pts[k++] = x + w - 52 - inset * 0.3f + sinf(a) * (40.0f - inset * 0.5f);
			pts[k++] = y + h - inset - (1.0f - cosf(a)) * (h - inset - 6.0f);
		}
		const cc_color_t c = band == 1 ? t->accent_lime : band == 0 ? cc_color_alpha(t->glass_rim_hi, 0.95f) : rgba(0x9AA6AE, 0.8f);
		cc_r_polyline(pts, (uint32_t)(k / 2), band == 1 ? 3.0f : 2.0f, c);
	}
	if (ribbon_top) {
		// 03: a lime corner swoosh at the top-left too.
		float pts[2 * 12];
		for (int i = 0; i < 12; i++) {
			const float u = (float)i / 11.0f;
			pts[2 * i] = x + 8 + u * 70.0f;
			pts[2 * i + 1] = y + 26 - sinf(u * 1.5707963f) * 20.0f;
		}
		cc_r_polyline(pts, 12, 3.0f, t->accent_lime);
	}
	cc_r_rrect_stroke(x, y, w, h, 10, 1.0f, cc_color_alpha(t->glass_inner_shadow, 1.2f));
}

static const ui_logo_seg_t k_logo_std[2] = { { "COLDCHROME", LOGO_SILVER }, { "BOX 360", LOGO_LIME } };
static const ui_logo_seg_t k_logo_box[3] = { { "COLDCHROME", LOGO_SILVER }, { "BOX", LOGO_LIME }, { " 360", LOGO_SILVER } };
static const ui_logo_seg_t k_logo_360[2] = { { "COLDCHROMEBOX ", LOGO_SILVER }, { "360", LOGO_LIME } };
static const ui_logo_seg_t k_logo_feed[3] = { { "COLD", LOGO_BLUE }, { "CHROME", LOGO_LIME }, { "BOX 360", LOGO_SILVER } };
static const ui_logo_seg_t k_logo_hub[4] = {
	{ "COLD", LOGO_BLUE }, { "CHROME", LOGO_SILVER }, { "BOX", LOGO_LIME }, { " 360", LOGO_SILVER },
};

static void info_text(cc_font_id_t f, float x, float y, cc_align_t al, const char *s)
{
	ui_label_al(f, x, y, al, s);
}

// Left-aligned info text cut to max_w px with a trailing "..." (live strings: paths, stream titles).
static void info_text_max(cc_font_id_t f, float x, float y, float max_w, const char *s)
{
	if (cc_text_width(f, 0, s) <= max_w) {
		ui_label_al(f, x, y, CC_ALIGN_LEFT, s);
		return;
	}
	char buf[160];
	size_t n = strlen(s);
	if (n > sizeof buf - 4)
		n = sizeof buf - 4;
	memcpy(buf, s, n);
	for (;;) {
		while (n > 0 && (buf[n - 1] & 0xC0) == 0x80)
			n--; // never cut inside a UTF-8 sequence
		memcpy(buf + n, "...", 4);
		if (n == 0 || cc_text_width(f, 0, buf) <= max_w)
			break;
		n--;
	}
	ui_label_al(f, x, y, CC_ALIGN_LEFT, buf);
}

// Info text spanning exactly `width` px from x (tracking solved), in the colour `c`, with the
// engraved shadow. The renders' strip type is narrower than Roboto, so widths are matched this way.
static float info_fit(cc_font_id_t f, float x, float y, float width, cc_color_t c, const char *s)
{
	cc_text_style_t st = cc_text_style(f, c);
	const size_t n = strlen(s);
	if (n > 1)
		st.tracking = (width - cc_text_width(f, 0, s)) / (float)(n - 1);
	st.shadow = ui_ink_shadow();
	st.shadow_dy = 1.0f;
	cc_text(&st, x, y, s);
	return width;
}

// --- Headers per view ------------------------------------------------------------------------------------

static void header_sequencer(const cc_ui_t *ui)
{
	const cc_theme_t *t = cc_theme();
	w_plate_swoosh(90, 40, 1105, 93, 12, 600, 40);
	hdr_logo(147, 72, CC_FONT_LOGO41, 401, k_logo_std, 2, 1);
	const cc_song_t *s = &ui->song;
	char buf[48];
	const cc_color_t val = t->text_on_dark;
	const cc_color_t sh = rgba(0x1A2A34, 0.55f + 0.3f * ui_dark());
	static const float rows[3] = { 62, 82, 101 };
	ui_label_al(CC_FONT_M16, 691, rows[0], CC_ALIGN_RIGHT, "BPM:");
	ui_label_al(CC_FONT_M16, 691, rows[1], CC_ALIGN_RIGHT, "SWING:");
	ui_label_al(CC_FONT_M16, 691, rows[2], CC_ALIGN_RIGHT, "GENRE:");
	snprintf(buf, sizeof buf, "%.1f", (double)s->bpm);
	cc_txt_sh(CC_FONT_M16, 698, rows[0], val, sh, buf);
	cc_txt_sh(CC_FONT_M16, 698, rows[1], val, sh, cc_swing_name((cc_swing_profile_t)s->swing_profile));
	cc_txt_sh(CC_FONT_M16, 698, rows[2], val, sh, cc_genre_name((cc_genre_t)s->genre));
	ui_label_al(CC_FONT_M16, 916, rows[0], CC_ALIGN_RIGHT, "SEED:");
	ui_label_al(CC_FONT_M16, 916, rows[1], CC_ALIGN_RIGHT, "ENERGY:");
	ui_label_al(CC_FONT_M16, 916, rows[2], CC_ALIGN_RIGHT, "PATTERN:");
	snprintf(buf, sizeof buf, "#%08X", (unsigned)(s->seed & 0xFFFFFFFFu));
	cc_txt_sh(CC_FONT_M16, 923, rows[0], val, sh, buf);
	snprintf(buf, sizeof buf, "%d%%", (int)(s->energy * 100.0f + 0.5f));
	cc_txt_sh(CC_FONT_M16, 923, rows[1], val, sh, buf);
	char slot[4];
	cc_song_slot_name(s->current_pattern, slot);
	const cc_pattern_t *p = &s->patterns[s->current_pattern % CC_PATTERN_SLOTS];
	const uint32_t len = cc_pattern_length(p);
	snprintf(buf, sizeof buf, "%s [%u/%u]", slot, (unsigned)((ui->seq_page + 1) * CC_STEPS_PER_PAGE > len ? len : (ui->seq_page + 1) * CC_STEPS_PER_PAGE), (unsigned)len);
	cc_txt_sh(CC_FONT_M16, 923, rows[2], val, sh, buf);
	w_vu(1023, 56, 155, 61, ui->vu_l, ui->vu_r, ui->peak_hold_l, ui->peak_hold_r);
}

static void header_crate(const cc_ui_t *ui)
{
	const cc_ui_data_t *d = cc_ui_data();
	w_plate(65, 45, 1150, 60, 10);
	logo_lozenge(65, 38, 480, 74, false);
	hdr_logo(95, 60, CC_FONT_LOGO41, 380, k_logo_box, 3, -1);
	info_text(CC_FONT_B20, 556, 59, CC_ALIGN_LEFT, "CRATE DIGGER // GAME AUDIO SAMPLER");
	char buf[64];
	snprintf(buf, sizeof buf, "STORAGE: %s", d->storage);
	info_text_max(CC_FONT_R16, 556, 81, 200.0f, buf);
	snprintf(buf, sizeof buf, "SAMPLES LOADED: %u", (unsigned)d->samples_loaded);
	info_text(CC_FONT_R16, 764, 81, CC_ALIGN_LEFT, buf);
	snprintf(buf, sizeof buf, "CURRENT TRACK: %s (%s)", cc_track_info[ui->cursor_track % CC_TRACKS].label,
		cc_track_info[ui->cursor_track % CC_TRACKS].engine);
	info_text(CC_FONT_R16, 948, 81, CC_ALIGN_LEFT, buf);
}

static void header_song(const cc_ui_t *ui)
{
	(void)ui;
	const cc_ui_data_t *d = cc_ui_data();
	const cc_theme_t *t = cc_theme();
	w_plate(250, 33, 962, 75, 10);
	logo_lozenge(252, 33, 440, 75, true);
	hdr_logo(320, 62, CC_FONT_LOGO30, 310, k_logo_box, 3, -1);
	info_text(CC_FONT_B18, 712, 47, CC_ALIGN_LEFT, "SONG PLAYER // AUDIO CD & DVD RIPPER");
	char buf[160];
	// Up to the lime swoosh at the plate's right end.
	snprintf(buf, sizeof buf, "DRIVE: %s", d->drive);
	info_text_max(CC_FONT_R15, 712, 68, 452.0f, buf);
	snprintf(buf, sizeof buf, "CURRENT: %s", d->current);
	info_text_max(CC_FONT_R15, 712, 88, 452.0f, buf);
	// Lime corner swoosh at the plate's right end.
	float pts[2 * 12];
	for (int i = 0; i < 12; i++) {
		const float u = (float)i / 11.0f;
		pts[2 * i] = 1172 + u * 36.0f;
		pts[2 * i + 1] = 98 - sinf(u * 1.5707963f) * 46.0f;
	}
	cc_r_polyline(pts, 12, 4.0f, cc_color_alpha(t->accent_lime, 0.9f));
}

static void header_drums(const cc_ui_t *ui)
{
	char buf[48];
	w_plate(268, 47, 944, 115, 12);
	w_orb(306, 89, 24);
	hdr_logo(345, 70, CC_FONT_LOGO56, 595, k_logo_std, 2, -1);
	info_divider(274, 130, 932);
	info_text(CC_FONT_M14, 274, 141, CC_ALIGN_LEFT, "DRUM SYNTHS  //  TR-808 & TR-909 DSP CLONES");
	const cc_track_t *tr = &ui->song.tracks[ui->drum_voice % CC_TRACKS];
	snprintf(buf, sizeof buf, "KIT: %s", tr->kit == CC_KIT_HYBRID ? "HYBRID 808/909" : cc_kit_name((cc_kit_t)tr->kit));
	info_text(CC_FONT_M14, 757, 141, CC_ALIGN_LEFT, buf);
	snprintf(buf, sizeof buf, "POLYPHONY: %u VOICES", 16u);
	info_text(CC_FONT_M14, 917, 141, CC_ALIGN_LEFT, buf);
	snprintf(buf, sizeof buf, "DSP LOAD: %d%%", (int)(ui->dsp_load * 100.0f + 0.5f));
	info_text(CC_FONT_M14, 1195, 141, CC_ALIGN_RIGHT, buf);
}

static void header_synth(const cc_ui_t *ui)
{
	const cc_theme_t *t = cc_theme();
	char buf[48];
	w_plate(370, 35, 842, 105, 12);
	// Green status LEDs at both ends of the logo.
	for (int i = 0; i < 2; i++) {
		const float cx = i ? 1180.0f : 405.0f;
		cc_r_glow_disc(cx, 72, 16, cc_color_alpha(t->accent_lime, 0.45f));
		cc_r_circle(cx, 72, 8.5f, rgb(0x9AA4AA), rgb(0x4A545A));
		const cc_grad_t led = cc_grad3(cc_color_shade(t->accent_lime, 0.6f), 0.5f, t->accent_lime, cc_color_shade(t->accent_lime, -0.45f));
		cc_r_disc(cx - 1, 71, 6.5f, &led);
	}
	const float w = hdr_logo(432, 53, CC_FONT_LOGO56, 616, k_logo_std, 2, -1);
	const ui_logo_seg_t v[1] = { { "v1.0", LOGO_SILVER } };
	(void)w;
	hdr_logo(1065, 63, CC_FONT_LOGO41, 85, v, 1, -1);
	info_divider(378, 104, 826);
	info_text(CC_FONT_M14, 384, 115, CC_ALIGN_LEFT, "SYNTH RACK  //  MULTI-SYNTH WORKSTATION");
	snprintf(buf, sizeof buf, "DSP LOAD: %d%%", (int)(ui->dsp_load * 100.0f + 0.5f));
	float x = 1198 - ui_label_al(CC_FONT_M14, 1198, 115, CC_ALIGN_RIGHT, buf) - 10;
	cc_r_rect(x, 112, 1, 17, cc_color_alpha(t->text_secondary, 0.6f));
	x -= 10;
	x -= ui_label_al(CC_FONT_M14, x, 115, CC_ALIGN_RIGHT, "PATCH: CHROME WAVES") + 10;
	cc_r_rect(x, 112, 1, 17, cc_color_alpha(t->text_secondary, 0.6f));
	x -= 10;
	snprintf(buf, sizeof buf, "POLYPHONY: %u VOICES", 12u);
	ui_label_al(CC_FONT_M14, x, 115, CC_ALIGN_RIGHT, buf);
}

static void header_arranger(const cc_ui_t *ui)
{
	char buf[64];
	w_plate(265, 35, 947, 122, 12);
	w_orb(323, 82, 31);
	hdr_logo(365, 63, CC_FONT_LOGO45, 425, k_logo_360, 2, -1);
	info_divider(273, 125, 931);
	info_text(CC_FONT_M14, 293, 134, CC_ALIGN_LEFT, "ARRANGER // SONG CHAIN & BOUNCE ENGINE");
	if (ui->demo) {
		info_text(CC_FONT_M14, 623, 134, CC_ALIGN_LEFT, "PROJECT: FRENCH_GROOVE_V1.X360G");
	} else {
		// The file Save Project / Quick Save writes for this song (the same FATX-safe name).
		char file[40];
		cc_fatx_name(ui->song.name[0] ? ui->song.name : "Untitled", file, sizeof file, 32);
		for (char *c = file; *c; c++)
			if (*c >= 'a' && *c <= 'z')
				*c = (char)(*c - 32);
		snprintf(buf, sizeof buf, "PROJECT: %s.X360G", file);
		info_text_max(CC_FONT_M14, 623, 134, 262.0f, buf);
	}
	const uint32_t bars = cc_song_chain_bars(&ui->song);
	const float secs = (float)bars * 4.0f * 60.0f / (ui->song.bpm > 1.0f ? ui->song.bpm : 120.0f);
	snprintf(buf, sizeof buf, "LENGTH: %02d:%02d // %u BARS", (int)secs / 60, (int)secs % 60, (unsigned)bars);
	info_text(CC_FONT_M14, 893, 134, CC_ALIGN_LEFT, ui->demo ? "LENGTH: 03:42 // 112 BARS" : buf);
	snprintf(buf, sizeof buf, "TEMPO: %d BPM", ui->demo ? 124 : (int)(ui->song.bpm + 0.5f));
	info_text(CC_FONT_M14, 1197, 134, CC_ALIGN_RIGHT, buf);
}

static void header_community(const cc_ui_t *ui)
{
	(void)ui;
	const cc_ui_data_t *d = cc_ui_data();
	const cc_theme_t *t = cc_theme();
	char buf[64];
	w_plate(245, 40, 970, 118, 14);
	// The big chrome swoosh behind the logo's left end (09).
	float pts[2 * 16];
	for (int i = 0; i < 16; i++) {
		const float u = (float)i / 15.0f;
		pts[2 * i] = 252 + u * 120.0f;
		pts[2 * i + 1] = 150 - sinf(u * 1.5707963f) * 100.0f;
	}
	cc_r_polyline(pts, 16, 7.0f, cc_color_alpha(t->glass_rim_hi, 0.65f));
	hdr_logo(308, 63, CC_FONT_LOGO51, 492, k_logo_feed, 3, -1);
	// Recessed info strip.
	w_well(290, 127, 918, 30, 8);
	info_fit(CC_FONT_B14, 308, 136, 347, ui_ink(), "COMMUNITY // CLOUD BEAT SHARING & SEED EXCHANGE");
	if (!ui->demo) {
		// No community server in this build: say so (the LAN hub is LS away).
		info_fit(CC_FONT_R13, 709, 136, 217, ui_ink(), "SERVER: NOT CONFIGURED [OFFLINE]");
		info_fit(CC_FONT_R13, 943, 136, 113, ui_ink(), "USERS ONLINE: --");
		info_fit(CC_FONT_R13, 1072, 136, 130, ui_ink(), "SHARED SONGS: --");
		return;
	}
	snprintf(buf, sizeof buf, "SERVER: %s [ONLINE]", d->server);
	info_fit(CC_FONT_R13, 709, 136, 217, ui_ink(), buf);
	snprintf(buf, sizeof buf, "USERS ONLINE: %u", (unsigned)d->users_online);
	info_fit(CC_FONT_R13, 943, 136, 113, ui_ink(), buf);
	snprintf(buf, sizeof buf, "SHARED SONGS: %u,%03u", (unsigned)(d->shared_songs / 1000), (unsigned)(d->shared_songs % 1000));
	info_fit(CC_FONT_R13, 1072, 136, 130, ui_ink(), buf);
}

static void header_hub(const cc_ui_t *ui)
{
	(void)ui;
	const cc_ui_data_t *d = cc_ui_data();
	const cc_theme_t *t = cc_theme();
	char buf[64];
	w_plate(277, 52, 936, 144, 14);
	// Chrome ring with a lime inner arc standing in for the first C.
	cc_r_arc(328, 108, 20, 29, 0.6f, 5.7f, rgb(0xC8D2D8));
	cc_r_arc(328, 108, 20, 23, 0.6f, 5.7f, rgb(0xFFFFFF));
	cc_r_arc(328, 108, 14, 19, 1.2f, 4.6f, t->accent_lime);
	hdr_logo(352, 92, CC_FONT_LOGO51, 473, k_logo_hub + 0, 4, -1);
	info_divider(285, 165, 920);
	info_fit(CC_FONT_B14, 290, 174, 344, ui_ink(), "COMMUNITY // SEED EXCHANGE & ONLINE PRODUCER HUB");
	if (!ui->demo) {
		// PermaLAN = the consoles on this LAN (peer_stream.h), the internet server isn't configured.
		const cc_peer_view_t *v = ui_peer_view();
		info_fit(CC_FONT_R12, 650, 174, 183, ui_ink(), "SERVER: PERMALAN (LAN PEERS)");
		info_fit(CC_FONT_R12, 837, 174, 66, v->online ? ui_tc(0x2E8B2E, 1.0f, 0x8EFF1A, 1.0f) : rgb(0xE8A030),
			v->online ? "[CONNECTED]" : "[OFFLINE]");
		snprintf(buf, sizeof buf, "LAN CONSOLES: %u", (unsigned)v->peer_count);
		info_fit(CC_FONT_R12, 918, 174, 95, ui_ink(), buf);
		snprintf(buf, sizeof buf, "GAMERTAG: %s", v->my_handle[0] ? v->my_handle : "THIS CONSOLE");
		info_fit(CC_FONT_R12, 1028, 174, 172, ui_ink(), buf);
		return;
	}
	info_fit(CC_FONT_R12, 650, 174, 183, ui_ink(), "SERVER: PERMALAN STEALTH ONLINE");
	info_fit(CC_FONT_R12, 837, 174, 66, ui_tc(0x2E8B2E, 1.0f, 0x8EFF1A, 1.0f), "[CONNECTED]");
	snprintf(buf, sizeof buf, "USERS ONLINE: %u", (unsigned)d->hub_users_online);
	info_fit(CC_FONT_R12, 918, 174, 95, ui_ink(), buf);
	snprintf(buf, sizeof buf, "GAMERTAG: %s", d->gamertag);
	info_fit(CC_FONT_R12, 1028, 174, 172, ui_ink(), buf);
}

void scr_header_draw(const cc_ui_t *ui, cc_view_t view)
{
	switch (view) {
	case CC_VIEW_SONG_PLAYER:
		header_song(ui);
		break;
	case CC_VIEW_SEQUENCER:
		header_sequencer(ui);
		break;
	case CC_VIEW_DRUM_SYNTHS:
		header_drums(ui);
		break;
	case CC_VIEW_SYNTH_RACK:
		header_synth(ui);
		break;
	case CC_VIEW_CRATE_DIGGER:
		header_crate(ui);
		break;
	case CC_VIEW_ARRANGER:
		header_arranger(ui);
		break;
	case CC_VIEW_COMMUNITY:
		header_community(ui);
		break;
	default:
		header_hub(ui);
		break;
	}
}

// --- Footers ---------------------------------------------------------------------------------------------

// The light silver legend bar most blades sit on: from the tab fan's edge to the right side.
static void footer_bar(float x0, float y0)
{
	const cc_theme_t *t = cc_theme();
	enum { N = 10 };
	float ys[N + 1], xl[N + 1], xr[N + 1];
	for (int i = 0; i <= N; i++) {
		const float v = (float)i / N;
		ys[i] = y0 + v * (CC_SCREEN_H - y0);
		xl[i] = x0 - 18.0f * v * v;
		xr[i] = CC_SCREEN_W + 2;
	}
	const cc_grad_t across = cc_grad2(t->footer_top, t->footer_top);
	const cc_grad_t along = cc_grad3(rgba(0xFFFFFF, 1.0f), 0.4f, rgba(0xFFFFFF, 0.92f), rgba(0xFFFFFF, 0.85f));
	cc_r_yspan(ys, xl, xr, N, &across, &along);
	cc_r_rect(x0 + 12, y0, CC_SCREEN_W - x0, 1, cc_color_alpha(t->glass_inner_shadow, 0.5f));
	cc_r_rect(x0 + 12, y0 + 1, CC_SCREEN_W - x0, 1.5f, t->footer_line);
}

#define L(g, s, x, y) { GLYPH_##g, s, x, y }

static const ui_legend_t k_foot_seq[] = {
	L(A, "Toggle Step", 97, 683), L(X, "Reroll Seed", 217, 683), L(Y, "Crate Digger", 331, 683),
	L(B, "Back/Stop", 453, 683), L(LB_RB, "Switch Blades", 560, 683), L(LT_RT, "Mute / Fill", 728, 683),
	L(RS, "Play/Pause", 865, 683), L(ORB, "COLDCHROMEBOX 360 v1.0", 981, 683),
};
static const ui_legend_t k_foot_crate[] = {
	L(A, "Preview Sound", 285, 661), L(X, "Slice / Assign to Track", 473, 661), L(Y, "Scan Storage", 690, 661),
	L(B, "Back to Sequencer", 285, 686), L(LB_RB, "Switch Blades", 470, 686), L(LT_RT, "Zoom Waveform", 665, 686),
	L(RS, "Play Track", 866, 686),
};
static const ui_legend_t k_foot_song[] = {
	L(A, "Play/Pause", 232, 694), L(X, "Rip Track", 332, 694), L(Y, "Chop & Slice", 422, 694),
	L(B, "Stop/Back", 525, 694), L(LB_RB, "Switch Blades", 620, 694), L(LT_RT, "Time Stretch / Pitch", 772, 694),
	L(RS, "Preview Chop", 936, 694), L(ORB, "COLDCHROMEBOX 360 v1.0", 1042, 694),
};
static const ui_legend_t k_foot_drums[] = {
	L(A, "Select Parameter", 272, 653), L(X, "Trigger Voice / Audition", 432, 653), L(Y, "Swap Kit", 630, 653),
	L(B, "Back to Sequencer", 773, 653), L(LB_RB, "Switch Blades", 272, 678), L(LT_RT, "Solo / Mute Track", 432, 678),
	L(RS, "Play Pattern", 618, 678), L(ORB, "COLDCHROMEBOX 360 v1.0", 745, 678),
};
static const ui_legend_t k_foot_synth[] = {
	L(A, "Select Synth/Key", 92, 693), L(X, "Trigger Chord / Audition", 214, 693), L(Y, "Quick-Menu (Undo/Redo)", 372, 693),
	L(B, "Back to Sequencer", 539, 693), L(LB_RB, "Switch Blades", 668, 693), L(LT_RT, "Octave Up/Down", 800, 693),
	L(RS, "Play Pattern", 944, 693), L(ORB, "COLDCHROMEBOX 360 v1.0", 1046, 693),
};
static const ui_legend_t k_foot_arr[] = {
	L(A, "Select/Place Pattern", 68, 694), L(X, "Bounce Export", 224, 694), L(Y, "Save Project", 345, 694),
	L(B, "Back to Sequencer", 455, 694), L(LB_RB, "Switch Blades", 602, 694), L(LT_RT, "Add/Delete Bar", 750, 694),
	L(RS, "Play Arranger", 902, 694), L(ORB, "COLDCHROMEBOX 360 v1.0", 1022, 694),
};
static const ui_legend_t k_foot_feed[] = {
	L(A, "Audition Seed", 96, 691), L(X, "One-Click Remix", 217, 691), L(Y, "Upload Project", 352, 691),
	L(B, "Back to Sequencer", 477, 691), L(LB_RB, "Switch Blades", 625, 691), L(LT_RT, "Rate Track", 780, 691),
	L(RS, "Play/Pause", 909, 691), L(ORB, "COLDCHROMEBOX 360 v1.0", 1022, 691),
};
static const ui_legend_t k_foot_hub[] = {
	L(A, "Audition Beat", 278, 654), L(X, "Remix Seed", 444, 654), L(Y, "Upload Current Project", 592, 654),
	L(B, "Back to Sequencer", 780, 654), L(LB_RB, "Switch Blades", 278, 677), L(LT_RT, "Filter Genre", 444, 677),
	L(RS, "Play/Stop Preview", 592, 677), L(ORB, "COLDCHROMEBOX 360 v1.0", 1022, 654),
};

#undef L

typedef struct {
	const cc_ui_t *ui;
	cc_view_t view;
} footer_ctx_t;

static void footer_draw(const cc_ui_t *ui, cc_view_t view);

static void footer_block(const void *ctx)
{
	const footer_ctx_t *c = ctx;
	footer_draw(c->ui, c->view);
}

// The footer is static per view and mode (legends, bars, the version plate): a cached block.
void scr_footer_draw(const cc_ui_t *ui, cc_view_t view)
{
	const float key[5] = { 3.0f, (float)view, ui->crate_net ? 1.0f : 0.0f, ui->movie_mode ? 1.0f : 0.0f,
		ui->song_net ? 1.0f : 0.0f };
	const footer_ctx_t c = { ui, view };
	ui_cached(key, 5, footer_block, &c);
}

static void footer_draw(const cc_ui_t *ui, cc_view_t view)
{
	const cc_theme_t *t = cc_theme();
	const cc_color_t ink = t->footer_text, sh = t->text_shadow;
	switch (view) {
	case CC_VIEW_SEQUENCER:
		// 01 has no bar: white legends straight on the teal backdrop.
		ui_legends(k_foot_seq, 8, CC_FONT_R15, rgb(0xFFFFFF), rgba(0x0A1A22, 0.55f));
		break;
	case CC_VIEW_CRATE_DIGGER: {
		if (ui->crate_net) {
			ui_legend_t l[7];
			memcpy(l, k_foot_crate, sizeof l);
			l[2].text = "Save to Local HDD";
			ui_legends(l, 7, CC_FONT_M16, ink, sh);
		} else {
			ui_legends(k_foot_crate, 7, CC_FONT_M16, ink, sh);
		}
		ui_label_al(CC_FONT_M16, 1165, 656, CC_ALIGN_RIGHT, "COLDCHROMEBOX 360");
		ui_label_al(CC_FONT_M15, 1165, 680, CC_ALIGN_RIGHT, "v1.0");
		w_orb(1192, 672, 18);
		break;
	}
	case CC_VIEW_SONG_PLAYER:
		footer_bar(232, 672);
		w_legend_size(9.0f);
		if (ui->movie_mode) {
			static const ui_legend_t k_movie[] = {
				{ GLYPH_LT_RT, "Reverse / Forward Scrub", 0, 0 }, { GLYPH_X, "Mark IN", 0, 0 }, { GLYPH_Y, "Mark OUT", 0, 0 },
				{ GLYPH_A, "Bounce IN-OUT to Sampler", 0, 0 }, { GLYPH_B, "Exit Movie Sampler", 0, 0 },
				{ GLYPH_LB_RB, "Switch Blades", 0, 0 },
			};
			ui_label(CC_FONT_R13, 242, 688, "D-PAD Frame Step");
			ui_legend_run(k_movie, 6, 362, 694, 14, CC_FONT_R13, ink, sh);
		} else if (ui->song_net) {
			static const ui_legend_t k_net[] = {
				{ GLYPH_A, "Play / Stop Stream", 0, 0 }, { GLYPH_X, "Save to Local HDD", 0, 0 },
				{ GLYPH_Y, "Add Console by IP", 0, 0 }, { GLYPH_LS, "Disc & Playlist", 0, 0 }, { GLYPH_B, "Stop/Back", 0, 0 },
				{ GLYPH_LB_RB, "Switch Blades", 0, 0 }, { GLYPH_ORB, "COLDCHROMEBOX 360 v1.0", 0, 0 },
			};
			ui_legend_run(k_net, 7, 232, 694, 14, CC_FONT_R13, ink, sh);
		} else {
			ui_legends(k_foot_song, 8, CC_FONT_R13, ink, sh);
		}
		w_legend_size(0);
		break;
	case CC_VIEW_DRUM_SYNTHS:
		footer_bar(240, 632);
		ui_legends(k_foot_drums, 8, CC_FONT_R15, ink, sh);
		break;
	case CC_VIEW_SYNTH_RACK:
		footer_bar(60, 668);
		w_legend_size(8.5f);
		ui_legends(k_foot_synth, 8, CC_FONT_R12, ink, sh);
		w_legend_size(0);
		break;
	case CC_VIEW_ARRANGER:
		footer_bar(20, 668);
		w_legend_size(9.0f);
		ui_legends(k_foot_arr, 8, CC_FONT_R13, ink, sh);
		w_legend_size(0);
		break;
	case CC_VIEW_COMMUNITY:
		footer_bar(60, 663);
		w_legend_size(9.0f);
		ui_legends(k_foot_feed, 8, CC_FONT_R13, ink, sh);
		w_legend_size(0);
		break;
	default:
		footer_bar(240, 632);
		w_legend_size(9.0f);
		ui_legends(k_foot_hub, 8, CC_FONT_R13, ink, sh);
		w_legend_size(0);
		break;
	}
}

// --- Input routing ---------------------------------------------------------------------------------------

void scr_update(cc_ui_t *ui, float dt)
{
	crate_update(ui);
	song_update(ui, dt);
}

void scr_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	// While the blade is still sliding in, only the shell's navigation reacts.
	switch (ui->view) {
	case CC_VIEW_SONG_PLAYER:
		song_input(ui, pad);
		break;
	case CC_VIEW_SEQUENCER:
		seq_input(ui, pad);
		break;
	case CC_VIEW_DRUM_SYNTHS:
		drums_input(ui, pad);
		break;
	case CC_VIEW_SYNTH_RACK:
		synth_input(ui, pad);
		break;
	case CC_VIEW_CRATE_DIGGER:
		crate_input(ui, pad);
		break;
	case CC_VIEW_ARRANGER:
		arranger_input(ui, pad);
		break;
	case CC_VIEW_COMMUNITY:
		community_input(ui, pad);
		break;
	default:
		hub_input(ui, pad);
		break;
	}
}
