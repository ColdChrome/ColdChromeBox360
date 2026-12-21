// ColdChromeBox360 - Quick Menu overlay and Background Extraction toast (ui_blades).
//
// Two compositions, one per theme, each measured off its reference at 1280x720:
//   light  ui_concepts/10: frosted pane x300 y75 337x570, green "QUICK ACTIONS" header pill with
//          the chrome orb, 45.5 px rows split by hairlines, UNDO HISTORY PREVIEW card at the bottom.
//   dark   ui_concepts/11: smoked pane x253 y100 353x533, "QUICK ACTIONS // BACK / SELECT" title,
//          33 px glass pills every 42 px, BACKGROUND EXTRACTION card (while a rip runs) and the
//          extraction toast at the top right.
// During the theme crossfade both are drawn, weighted by the theme position, so the switch is a
// dissolve like every other screen. The menu pops out of the top-left tab corner (video 02, 8.0 s:
// scale 0.35 -> 1, cubic-out); the shell zooms and dims the page behind it.
//
// Rows: Undo, Redo, Copy / Paste Pattern, Quick Save (.x360g), Reset Track, Panic, Toggle Theme. The
// renders show six rows, so the seventh (Toggle Theme) scrolls into view when the cursor reaches it.
#include "quick_menu.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../core/cc_log.h"
#include "../sequencer/history.h"
#include "../sequencer/theory.h"
#include "../storage/disc_ripper.h"
#include "ui_internal.h"

enum {
	QM_ROWS = CC_QM_ROW_COUNT, // selectable rows (the extraction card is driven by X / Y)
	QM_VISIBLE = 6,
};

bool cc_quick_menu_init(void)
{
	return true;
}

// --- Labels ------------------------------------------------------------------------------------------

// "01: KICK" -> "Kick" (the light render's "[Step 14 / Track 01 / Kick]").
static void track_word(uint32_t track, char *out, size_t n)
{
	const char *s = cc_track_info[track % CC_TRACKS].label;
	const char *c = strchr(s, ':');
	s = c ? c + 2 : s;
	size_t i = 0;
	for (; s[i] && i + 1 < n; i++)
		out[i] = (char)(i == 0 ? s[i] : (s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]));
	out[i] = 0;
}

// History line for the preview card: "Step 14 Toggle" reads "Toggle Step 14 (Kick)" there.
static void preview_line(const cc_cmd_info_t *c, char *out, size_t n)
{
	unsigned step = 0;
	char verb[32];
	if (c->kind == CC_CMD_STEP && sscanf(c->label, "Step %u %31s", &step, verb) == 2) {
		char tw[16];
		track_word(c->track, tw, sizeof tw);
		snprintf(out, n, "%s Step %02u (%s)", verb, step, tw);
	} else {
		snprintf(out, n, "%s", c->label);
	}
}

static uint32_t first_row(const cc_ui_t *ui)
{
	// The window input keeps around the cursor (qm_scroll), clamped so the cursor is always in it.
	uint32_t f = ui->qm_scroll;
	if (ui->qm_sel < f)
		f = ui->qm_sel;
	if (ui->qm_sel >= f + QM_VISIBLE)
		f = ui->qm_sel - (QM_VISIBLE - 1);
	return f > QM_ROWS - QM_VISIBLE ? QM_ROWS - QM_VISIBLE : f;
}


// Quick Save on the storage worker (ui_io_start): the song is snapshotted now, the file written there.
static cc_song_t g_qs_song;
static char g_qs_path[96];
static bool g_qs_ok;

static void quick_save_run(void)
{
	g_qs_path[0] = 0;
	g_qs_ok = cc_ui_quick_save(&g_qs_song, g_qs_path, sizeof g_qs_path);
}

static void quick_save_done(cc_ui_t *ui)
{
	char msg[128];
	if (g_qs_ok)
		snprintf(msg, sizeof msg, "Saved %s", g_qs_path);
	else
		snprintf(msg, sizeof msg, "Quick Save failed: %s", g_qs_path);
	ui_set_status(ui, msg);
}

void ui_quick_save(cc_ui_t *ui)
{
	if (ui_io_busy()) {
		ui_set_status(ui, "Busy - a save or load is still running");
		return;
	}
	g_qs_song = ui->song;
	ui_set_status(ui, "Saving...");
	ui_io_start(ui, quick_save_run, quick_save_done);
}

// --- SONG SETTINGS rows -------------------------------------------------------------------------------

static const char *const k_vibe_name[CC_VIBE_COUNT] = { "OFF", "LO-FI TAPE", "COLD STERILE", "WARM FRENCH" };

static bool is_setting(uint32_t row)
{
	return row >= CC_QM_TEMPO && row <= CC_QM_INSERT_VIBE;
}

static const char *setting_name(uint32_t row)
{
	switch (row) {
	case CC_QM_TEMPO:
		return "Tempo";
	case CC_QM_SWING:
		return "Swing";
	case CC_QM_GENRE:
		return "Genre";
	case CC_QM_ENERGY:
		return "Energy";
	case CC_QM_SEED_LOCK:
		return "Seed Lock";
	case CC_QM_PATTERN:
		return "Edit Pattern";
	case CC_QM_LENGTH:
		return "Pattern Length";
	case CC_QM_VIBE:
		return "Master Vibe FX";
	default:
		return "Track Vibe FX";
	}
}

static void setting_value(const cc_ui_t *ui, uint32_t row, char *out, size_t n)
{
	const cc_song_t *s = &ui->song;
	switch (row) {
	case CC_QM_TEMPO:
		snprintf(out, n, "%.1f BPM", (double)s->bpm);
		break;
	case CC_QM_SWING:
		snprintf(out, n, "%s", cc_swing_name((cc_swing_profile_t)s->swing_profile));
		break;
	case CC_QM_GENRE:
		snprintf(out, n, "%s", cc_genre_name((cc_genre_t)s->genre));
		break;
	case CC_QM_ENERGY:
		snprintf(out, n, "%d%%", (int)(s->energy * 100.0f + 0.5f));
		break;
	case CC_QM_SEED_LOCK:
		snprintf(out, n, "%s", s->seed_locked ? "ON" : "OFF");
		break;
	case CC_QM_PATTERN: {
		char slot[4];
		cc_song_slot_name(s->current_pattern, slot);
		snprintf(out, n, "%s", slot);
		break;
	}
	case CC_QM_LENGTH:
		snprintf(out, n, "%u STEPS",
			(unsigned)cc_pattern_length(&s->patterns[s->current_pattern % CC_PATTERN_SLOTS]));
		break;
	case CC_QM_VIBE:
		snprintf(out, n, "%s", k_vibe_name[s->master_vibe % CC_VIBE_COUNT]);
		break;
	default:
		snprintf(out, n, "%.2s %s", cc_track_info[ui->cursor_track % CC_TRACKS].label,
			k_vibe_name[s->tracks[ui->cursor_track % CC_TRACKS].insert_vibe % CC_VIBE_COUNT]);
		break;
	}
}

// Commits the open SONG SETTINGS command (one per held change).
void qm_end_edit(cc_ui_t *ui)
{
	if (!ui->qm_edit)
		return;
	cc_history_commit(&ui->song);
	ui->qm_edit = false;
	ui_publish(ui);
}

static int wrap_step(int v, int d, int n)
{
	return ((v + d) % n + n) % n;
}

// One change of a SONG SETTINGS row by dir (+-1; big: LT / RT's larger step). The first change of a
// hold opens one history command, released D-pad / trigger commits it (qm_end_edit).
static void setting_adjust(cc_ui_t *ui, uint32_t row, int dir, bool big)
{
	cc_song_t *s = &ui->song;
	if (row == CC_QM_PATTERN) {
		// Not a song edit: which pattern the Sequencer shows and pattern mode loops.
		qm_end_edit(ui);
		s->current_pattern = (uint8_t)wrap_step(s->current_pattern, dir * (big ? 4 : 1), CC_PATTERN_SLOTS);
		ui->seq_page = 0;
		ui->cursor_step %= CC_STEPS_PER_PAGE;
		ui_publish(ui);
		return;
	}
	if (!ui->qm_edit) {
		cc_cmd_info_t info;
		memset(&info, 0, sizeof info);
		info.kind = row == CC_QM_GENRE ? CC_CMD_SONG
			: row == CC_QM_LENGTH      ? CC_CMD_PATTERN
			: row == CC_QM_INSERT_VIBE ? CC_CMD_TRACK_PARAMS
						   : CC_CMD_SONG_SETTINGS;
		info.slot = s->current_pattern;
		info.track = (uint8_t)(ui->cursor_track % CC_TRACKS);
		snprintf(info.label, sizeof info.label, "%s Change", setting_name(row));
		cc_history_begin(s, &info);
		ui->qm_edit = true;
	}
	switch (row) {
	case CC_QM_TEMPO: {
		float bpm = (float)(int)(s->bpm + 0.5f) + (float)dir * (big ? 10.0f : 1.0f);
		s->bpm = bpm < 40.0f ? 40.0f : bpm > 300.0f ? 300.0f : bpm;
		break;
	}
	case CC_QM_SWING:
		s->swing_profile = (uint8_t)wrap_step(s->swing_profile, dir, CC_SWING_COUNT);
		break;
	case CC_QM_GENRE:
		cc_theory_apply_genre(s, (cc_genre_t)wrap_step(s->genre, dir, CC_GENRE_COUNT));
		break;
	case CC_QM_ENERGY:
		s->energy = cc_clamp01((float)(int)(s->energy * 20.0f + 0.5f) / 20.0f + (float)dir * (big ? 0.25f : 0.05f));
		break;
	case CC_QM_SEED_LOCK:
		s->seed_locked = !s->seed_locked;
		break;
	case CC_QM_LENGTH: {
		cc_pattern_t *p = &s->patterns[s->current_pattern % CC_PATTERN_SLOTS];
		const int len = (int)cc_pattern_length(p) + dir * CC_STEPS_PER_PAGE;
		cc_pattern_set_length(p, (uint32_t)(len < CC_STEPS_PER_PAGE ? CC_STEPS_MAX : len > CC_STEPS_MAX ? CC_STEPS_PER_PAGE : len));
		ui->seq_page = 0;
		ui->cursor_step %= CC_STEPS_PER_PAGE;
		break;
	}
	case CC_QM_VIBE:
		s->master_vibe = (uint8_t)wrap_step(s->master_vibe, dir, CC_VIBE_COUNT);
		break;
	default: {
		cc_track_t *t = &s->tracks[ui->cursor_track % CC_TRACKS];
		t->insert_vibe = (uint8_t)wrap_step(t->insert_vibe, dir, CC_VIBE_COUNT);
		break;
	}
	}
	ui_publish(ui);
	char val[48], msg[96];
	setting_value(ui, row, val, sizeof val);
	snprintf(msg, sizeof msg, "%s: %s", setting_name(row), val);
	ui_set_status(ui, msg);
	// Toggles and genre changes are single steps: commit now.
	if (row == CC_QM_SEED_LOCK || row == CC_QM_GENRE)
		qm_end_edit(ui);
}

static const char *row_label(const cc_ui_t *ui, uint32_t row, char *buf, size_t n, bool light)
{
	if (is_setting(row)) {
		char val[48];
		setting_value(ui, row, val, sizeof val);
		// The selected setting shows that the D-pad changes it.
		if (row == ui->qm_sel % QM_ROWS)
			snprintf(buf, n, "%s: < %.30s >", setting_name(row), val);
		else
			snprintf(buf, n, "%s: %.30s", setting_name(row), val);
		return buf;
	}
	switch (row) {
	case CC_QM_UNDO: {
		const cc_cmd_info_t *top = cc_history_peek(0);
		if (!top)
			return "Undo";
		snprintf(buf, n, "Undo (%s)", top->label);
		return buf;
	}
	case CC_QM_REDO: {
		const cc_cmd_info_t *next = cc_history_peek_redo();
		if (!next || light) // the light render shows a bare, greyed "Redo"
			return "Redo";
		snprintf(buf, n, "Redo (%s)", next->label);
		return buf;
	}
	case CC_QM_COPY_PASTE:
		return ui->paste_next && ui->clipboard_valid ? "Paste Pattern" : "Copy / Paste Pattern";
	case CC_QM_QUICK_SAVE:
		return "Quick Save (.x360g)";
	case CC_QM_RESET_TRACK:
		return "Reset Track";
	case CC_QM_PANIC:
		return "Panic (Stop All Audio)";
	case CC_QM_SHARE:
		snprintf(buf, n, "Share My Library on LAN [%s]", cc_ui_peers()->share_enabled() ? "ON" : "OFF");
		return buf;
	case CC_QM_SHARE_MUSIC:
	case CC_QM_SHARE_VIDEOS:
	case CC_QM_SHARE_SAMPLES:
	case CC_QM_SHARE_PROJECTS: {
		static const char *const k[CC_SHARE_COUNT] = { "Music", "Videos", "Samples", "Projects" };
		const cc_share_cat_t c = (cc_share_cat_t)(row - CC_QM_SHARE_MUSIC);
		snprintf(buf, n, "    Share %s [%s]", k[c], cc_ui_peers()->share_category(c) ? "ON" : "OFF");
		return buf;
	}
	case CC_QM_ADD_PEER:
		return "Add Console by IP...";
	case CC_QM_REFRESH_PEERS:
		return "Refresh Network Peers";
	default:
		return cc_theme_target() == CC_THEME_DARK ? "Toggle Theme (Light)" : "Toggle Theme (Dark)";
	}
}

static bool row_enabled(uint32_t row)
{
	if (row >= CC_QM_SHARE_MUSIC && row <= CC_QM_SHARE_PROJECTS)
		return cc_ui_peers()->share_enabled(); // still toggleable; greyed while sharing is off
	if (row == CC_QM_UNDO)
		return cc_history_count() > 0;
	if (row == CC_QM_REDO)
		return cc_history_redo_count() > 0;
	return true;
}

static cc_icon_t row_icon(uint32_t row)
{
	static const cc_icon_t k[QM_ROWS] = { CC_ICON_UNDO, CC_ICON_REDO, CC_ICON_COPY, CC_ICON_SAVE, CC_ICON_RESET,
		CC_ICON_DOT, CC_ICON_CALENDAR, CC_ICON_GRID, CC_ICON_LIST, CC_ICON_SIGNAL, CC_ICON_GEAR, CC_ICON_GRID,
		CC_ICON_GRID, CC_ICON_WAVE, CC_ICON_WAVE, CC_ICON_GEAR, CC_ICON_GLOBE, CC_ICON_NOTE, CC_ICON_DISC,
		CC_ICON_WAVE, CC_ICON_FILE, CC_ICON_PEOPLE, CC_ICON_SIGNAL };
	_Static_assert(sizeof k / sizeof k[0] == QM_ROWS, "one icon per Quick Menu row");
	return k[row % QM_ROWS];
}

// Detail line of the network rows (light layout's tall selected row).
static void qm_peer_sub(uint32_t row, char *sub, size_t n)
{
	const cc_peer_view_t *v = ui_peer_view();
	const cc_ui_peer_source_t *src = cc_ui_peers();
	if (row == CC_QM_SHARE) {
		if (!v->online)
			snprintf(sub, n, "[NETWORK OFFLINE]");
		else
			snprintf(sub, n, "[%s @ %s]", v->my_handle[0] ? v->my_handle : "ME", v->my_ip_text);
	} else if (row >= CC_QM_SHARE_MUSIC && row <= CC_QM_SHARE_PROJECTS) {
		const cc_share_cat_t c = (cc_share_cat_t)(row - CC_QM_SHARE_MUSIC);
		if (src->share_enabled())
			snprintf(sub, n, "[Peers %s stream your %s]", src->share_category(c) ? "can" : "can't", cc_share_cat_name(c));
		else
			snprintf(sub, n, "[Sharing OFF: %s hidden]", cc_share_cat_name(c));
	} else if (row == CC_QM_ADD_PEER) {
		snprintf(sub, n, "[D-Pad Octet Editor / Y Keyboard]");
	} else {
		if (v->online)
			snprintf(sub, n, "[%u Console%s Found]", (unsigned)v->peer_count, v->peer_count == 1 ? "" : "s");
		else
			snprintf(sub, n, "[NETWORK OFFLINE]");
	}
}

// --- Input -------------------------------------------------------------------------------------------

static void execute(cc_ui_t *ui, uint32_t row)
{
	if (is_setting(row)) {
		setting_adjust(ui, row, +1, false);
		qm_end_edit(ui);
		return;
	}
	switch (row) {
	case CC_QM_UNDO:
		ui_undo(ui);
		break;
	case CC_QM_REDO:
		ui_redo(ui);
		break;
	case CC_QM_COPY_PASTE:
		ui_copy_paste(ui);
		break;
	case CC_QM_QUICK_SAVE:
		ui_quick_save(ui);
		break;
	case CC_QM_SHARE:
		ui_share_toggle(ui, -1);
		break;
	case CC_QM_SHARE_MUSIC:
	case CC_QM_SHARE_VIDEOS:
	case CC_QM_SHARE_SAMPLES:
	case CC_QM_SHARE_PROJECTS:
		ui_share_toggle(ui, (int)(row - CC_QM_SHARE_MUSIC));
		break;
	case CC_QM_ADD_PEER:
		ui_ip_open(ui);
		break;
	case CC_QM_REFRESH_PEERS: {
		ui_peers_refresh_all();
		char msg[64];
		const cc_peer_view_t *v = ui_peer_view();
		if (!v->online)
			snprintf(msg, sizeof msg, "Network offline - nothing to refresh");
		else
			snprintf(msg, sizeof msg, "Refreshing %u console%s", (unsigned)v->peer_count, v->peer_count == 1 ? "" : "s");
		ui_set_status(ui, msg);
		break;
	}
	case CC_QM_RESET_TRACK:
		ui_reset_track(ui);
		break;
	case CC_QM_PANIC:
		ui_panic(ui);
		break;
	default:
		cc_theme_toggle();
		ui_set_status(ui, cc_theme_target() == CC_THEME_DARK ? "Theme: Dark" : "Theme: Light");
		break;
	}
}

void qm_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	// Up / down repeat while held (time based, blades.c), as on the dashboard.
	const uint32_t before = ui->qm_sel;
	if (pad->repeat & CC_BTN_DPAD_UP)
		ui->qm_sel = ui->qm_sel == 0 ? QM_ROWS - 1 : ui->qm_sel - 1;
	if (pad->repeat & CC_BTN_DPAD_DOWN)
		ui->qm_sel = (ui->qm_sel + 1) % QM_ROWS;
	if (ui->qm_sel != before)
		qm_end_edit(ui);
	ui->qm_scroll = first_row(ui);
	const uint32_t row = ui->qm_sel % QM_ROWS;
	if (is_setting(row)) {
		// SONG SETTINGS: left / right change the value (repeating), LT / RT in big steps.
		if (pad->repeat & CC_BTN_DPAD_RIGHT)
			setting_adjust(ui, row, +1, false);
		if (pad->repeat & CC_BTN_DPAD_LEFT)
			setting_adjust(ui, row, -1, false);
		if (cc_pad_pressed(pad, CC_BTN_RT))
			setting_adjust(ui, row, +1, true);
		if (cc_pad_pressed(pad, CC_BTN_LT))
			setting_adjust(ui, row, -1, true);
		if (ui->qm_edit && !(pad->buttons & (CC_BTN_DPAD_LEFT | CC_BTN_DPAD_RIGHT | CC_BTN_LT | CC_BTN_RT)))
			qm_end_edit(ui);
	}
	if (cc_pad_pressed(pad, CC_BTN_A))
		execute(ui, row);

	const cc_ui_rip_t *x = &cc_ui_data()->extraction;
	if (x->active) {
		// 11's legend: X pauses / resumes the extraction, Y cancels the rip.
		// The live rip is the storage ripper's; without one running it's the placeholder simulation.
		if (cc_pad_pressed(pad, CC_BTN_X)) {
			if (cc_ripper_active())
				cc_ripper_toggle_pause();
			else
				cc_ui_data_extraction_pause(!x->paused);
			ui_set_status(ui, x->paused ? "Extraction resumed" : "Extraction paused"); // x is the state before the toggle
		}
		if (cc_pad_pressed(pad, CC_BTN_Y)) {
			if (cc_ripper_active())
				cc_ripper_cancel();
			else
				cc_ui_data_extraction_cancel();
			ui_set_status(ui, "Extraction cancelled");
		}
	} else {
		// 10's legend: X undoes everything, Y redoes everything.
		if (cc_pad_pressed(pad, CC_BTN_X)) {
			uint32_t n = 0;
			while (cc_history_count() > 0 && ui_undo(ui))
				n++;
			char msg[48];
			snprintf(msg, sizeof msg, "Undid %u actions", (unsigned)n);
			ui_set_status(ui, msg);
		}
		if (cc_pad_pressed(pad, CC_BTN_Y)) {
			uint32_t n = 0;
			while (cc_history_redo_count() > 0 && ui_redo(ui))
				n++;
			char msg[48];
			snprintf(msg, sizeof msg, "Redid %u actions", (unsigned)n);
			ui_set_status(ui, msg);
		}
	}
}

// --- Drawing helpers ---------------------------------------------------------------------------------------

static void icon_disc(float cx, float cy, float r)
{
	// The chrome CD icon (11's card title and toast).
	cc_grad_t g = cc_grad3(rgb(0xFFFFFF), 0.5f, rgb(0xA9B4BC), rgb(0xE8EEF2));
	cc_r_disc_lin(cx, cy, r, &g, 45.0f);
	cc_r_ring(cx, cy, r - 0.8f, r, 0.0f, 6.2831853f, rgba(0x5E6A72, 0.8f));
	cc_r_circle(cx, cy, r * 0.32f, rgb(0x4A555D), rgb(0x8C979F));
	cc_r_circle(cx, cy, r * 0.14f, rgb(0x1A2024), rgb(0x1A2024));
}

static void green_pill(float x, float y, float w, float h, float r, float glow)
{
	// The selected row: lime glass with a bright upper half (10 and 11 share it).
	if (glow > 0.0f)
		cc_r_glow(x, y, w, h, r, 10.0f, rgba(0x9EE05A, 0.55f * glow));
	cc_r_rrect(x, y, w, h, r, rgb(0x8FD14A), rgb(0x5FA62A));
	cc_r_rrect(x + 1.5f, y + h * 0.55f, w - 3, h * 0.42f, r - 1, rgba(0xC8F07A, 0.0f), rgba(0xD8F58E, 0.55f));
	cc_r_rrect(x + 2, y + 2, w - 4, h * 0.42f, r - 1, rgba(0xFFFFFF, 0.45f), rgba(0xFFFFFF, 0.08f));
	cc_r_rrect_stroke(x, y, w, h, r, 1.2f, rgba(0xE6FFB0, 0.9f));
	cc_r_rrect_stroke(x - 1, y - 1, w + 2, h + 2, r + 1, 1.0f, rgba(0x2E5A14, 0.45f));
}

static void legend_row(const ui_legend_t *l, uint32_t n, float a, cc_color_t ink, cc_color_t sh)
{
	const float prev = cc_r_alpha();
	cc_r_set_alpha(prev * a);
	ui_legends(l, n, CC_FONT_R14, ink, sh);
	cc_r_set_alpha(prev);
}

#define L(g, s, x, y) { GLYPH_##g, s, x, y }
static const ui_legend_t k_foot_dark[] = {
	L(A, "Execute Action", 286, 693), L(B, "Close Menu", 412, 693), L(X, "Pause Extraction", 519, 693),
	L(Y, "Cancel Extraction", 655, 693), L(LB_RB, "Switch Blades", 797, 693), L(BACK, "Close Guide", 937, 693),
	L(ORB, "COLDCHROMEBOX 360 v1.0", 1047, 693),
};
static const ui_legend_t k_foot_dark_idle[] = {
	L(A, "Execute Action", 286, 693), L(B, "Close Menu", 412, 693), L(X, "Undo All", 519, 693),
	L(Y, "Redo All", 620, 693), L(LB_RB, "Switch Blades", 720, 693), L(BACK, "Close Guide", 880, 693),
	L(ORB, "COLDCHROMEBOX 360 v1.0", 1000, 693),
};
static const ui_legend_t k_foot_light[] = {
	L(A, "Execute Action", 301, 690), L(B, "Close Menu", 439, 690), L(X, "Undo All", 556, 690),
	L(Y, "Redo All", 654, 690), L(LB_RB, "Switch Blades", 752, 690), L(BACK, "Close Guide", 911, 690),
	L(ORB, "COLDCHROMEBOX 360 v1.0", 1031, 690),
};
static const ui_legend_t k_foot_light_rip[] = {
	L(A, "Execute Action", 301, 690), L(B, "Close Menu", 427, 690), L(X, "Pause Extraction", 534, 690),
	L(Y, "Cancel Extraction", 670, 690), L(LB_RB, "Switch Blades", 812, 690), L(BACK, "Close Guide", 952, 690),
	L(ORB, "COLDCHROMEBOX 360 v1.0", 1050, 690),
};
#undef L

// --- Dark composition (ui_concepts/11) -------------------------------------------------------------------

static void extraction_card(float x, float y, float w, float h, const cc_ui_rip_t *rip, float time, bool light)
{
	// 11's card is 166 px tall; the light pane has 136 px under its rows, so there the same lines
	// sit closer together (k scales the vertical offsets).
	const float k = (h - 8.0f) / 158.0f;
	const cc_color_t ink = light ? rgb(0x1E272D) : rgb(0xF2F6F8);
	const cc_color_t dim = light ? rgb(0x46525A) : rgba(0xC9D3D9, 0.85f);
	const cc_color_t rule = light ? rgba(0x8A969E, 0.7f) : rgba(0xC8D4DB, 0.35f);
	if (light) {
		cc_r_rrect(x, y, w, h, 8, rgba(0xFFFFFF, 0.72f), rgba(0xE9EEF1, 0.7f));
		cc_r_rrect_stroke(x, y, w, h, 8, 1.2f, rgba(0x9AA6AE, 0.9f));
	} else {
		cc_r_rrect(x, y, w, h, 8, rgba(0x6A7A85, 0.42f), rgba(0x3E4C55, 0.42f));
		cc_r_rrect(x + 1, y + 1, w - 2, 24, 7, rgba(0xFFFFFF, 0.12f), rgba(0xFFFFFF, 0.0f));
		cc_r_rrect_stroke(x, y, w, h, 8, 1.2f, rgba(0xB8C6CF, 0.55f));
	}
	icon_disc(x + 20, y + 18 * k, 8.5f);
	cc_txt(CC_FONT_M15, x + 36, y + 13 * k, ink, "BACKGROUND EXTRACTION");
	cc_r_rect(x + 11, y + 35 * k, w - 22, 1, rule);
	cc_txt(CC_FONT_M17, x + 11, y + 48 * k, ink, rip->title);
	cc_txt(CC_FONT_R14, x + 11, y + 67 * k, dim, rip->source);
	w_progress(x + 11, y + 87 * k, w - 23, 13 * k, rip->progress, time, !rip->paused);
	char stats[64];
	const unsigned eta = rip->eta_s;
	if (rip->paused)
		snprintf(stats, sizeof stats, "%u%% \xE2\x80\xA2 PAUSED", (unsigned)(rip->progress * 100.0f + 0.5f));
	else
		snprintf(stats, sizeof stats, "%u%% \xE2\x80\xA2 %.1f MB/s \xE2\x80\xA2 ETA: %02u:%02u",
			(unsigned)(rip->progress * 100.0f + 0.5f), (double)rip->mb_per_s, eta / 60u, eta % 60u);
	cc_txt(CC_FONT_R13, x + 11, y + 108 * k, dim, stats);
	cc_r_rect(x + 11, y + 131 * k, w - 22, 1, rule);
	w_legend_size(8.5f);
	const float ly = y + 149 * k;
	const float lx = w_legend(x + 11, ly, GLYPH_X, rip->paused ? "Resume" : "Pause", CC_FONT_R14, ink,
		rgba(0x000000, 0.0f));
	cc_txt(CC_FONT_R14, lx + 10, ly - 5, dim, "\xE2\x80\xA2");
	w_legend(lx + 25, ly, GLYPH_Y, "Cancel Rip", CC_FONT_R14, ink, rgba(0x000000, 0.0f));
	w_legend_size(0);
}

static void draw_dark(const cc_ui_t *ui, const cc_ui_rip_t *rip)
{
	const float px = 253, py = 100, pw = 353, ph = 533;
	// Smoked glass pane (the page shows through, blurred and dimmed).
	cc_r_glow(px + 4, py + 8, pw - 8, ph - 4, 12, 18.0f, rgba(0x000000, 0.55f));
	cc_r_rrect(px, py, pw, ph, 11, rgba(0x2A3640, 0.80f), rgba(0x1A242C, 0.86f));
	cc_grad_t sheen = cc_grad3(rgba(0xFFFFFF, 0.16f), 0.3f, rgba(0xFFFFFF, 0.05f), rgba(0xFFFFFF, 0.0f));
	const float radii[4] = { 11, 11, 11, 11 };
	cc_r_rrect4(px + 1, py + 1, pw - 2, ph - 2, radii, &sheen, 70.0f);
	cc_r_rrect_stroke(px, py, pw, ph, 11, 1.4f, rgba(0xA9B8C2, 0.55f));
	cc_r_rrect_stroke(px + 1.5f, py + 1.5f, pw - 3, ph - 3, 10, 1.0f, rgba(0x000000, 0.35f));

	// Title: white with the "//" in grey.
	float x = cc_txt(CC_FONT_B18, 285, 121, rgb(0xF4F7F9), "QUICK ACTIONS ");
	x += cc_txt(CC_FONT_B18, 285 + x, 121, rgba(0xAEB8BF, 0.9f), "// ");
	cc_txt(CC_FONT_B18, 285 + x, 121, rgb(0xF4F7F9), "BACK / SELECT");
	char hist[48];
	snprintf(hist, sizeof hist, "HISTORY: %u / %u ACTIONS", (unsigned)cc_history_count(), (unsigned)CC_HISTORY_DEPTH);
	cc_txt(CC_FONT_M14, 285, 142, rgba(0xB9C3CA, 0.9f), hist);
	cc_r_rect(285, 168, 302, 1, rgba(0xC8D4DB, 0.35f));
	cc_r_rect(285, 169, 302, 1, rgba(0x000000, 0.3f));

	const uint32_t first = first_row(ui);
	for (uint32_t i = 0; i < QM_VISIBLE; i++) {
		const uint32_t row = first + i;
		const float y = 186 + 41.75f * (float)i;
		const bool sel = row == ui->qm_sel;
		if (sel) {
			green_pill(285, y, 303, 33, 5, 1.0f);
		} else {
			cc_r_rrect(285, y, 303, 33, 5, rgba(0x8A9AA5, 0.30f), rgba(0x56646E, 0.30f));
			cc_r_rrect(286, y + 1, 301, 14, 4, rgba(0xFFFFFF, 0.10f), rgba(0xFFFFFF, 0.02f));
			cc_r_rrect_stroke(285, y, 303, 33, 5, 1.2f, rgba(0xC0CDD5, 0.55f));
		}
		char buf[64];
		const char *label = row_label(ui, row, buf, sizeof buf, false);
		const cc_color_t c = row_enabled(row) ? rgb(0xFFFFFF) : rgba(0xFFFFFF, 0.5f);
		cc_txt_sh(CC_FONT_M16, 296, y + 11, c, rgba(0x000000, sel ? 0.25f : 0.45f), label);
	}

	if (rip->active) {
		extraction_card(285, 449, 303, 166, rip, ui->time, false);
	} else {
		// No rip: the light layout's history preview, in the dark pane's materials.
		cc_r_rrect(285, 449, 303, 166, 8, rgba(0x6A7A85, 0.42f), rgba(0x3E4C55, 0.42f));
		cc_r_rrect_stroke(285, 449, 303, 166, 8, 1.2f, rgba(0xB8C6CF, 0.55f));
		cc_txt(CC_FONT_M15, 297, 462, rgb(0xF2F6F8), "UNDO HISTORY PREVIEW");
		const uint32_t n = cc_history_count();
		for (uint32_t i = 0; i < 5 && i < n; i++) {
			char line[112], text[96];
			preview_line(cc_history_peek(i), text, sizeof text);
			snprintf(line, sizeof line, "[%02u] %s", (unsigned)(n - i), text);
			cc_txt(i == 0 ? CC_FONT_M14 : CC_FONT_R14, 297, 490 + 23.0f * (float)i,
				i == 0 ? rgb(0xFFFFFF) : rgba(0xC9D3D9, 0.85f), line);
		}
		if (n == 0)
			cc_txt(CC_FONT_R14, 297, 490, rgba(0xC9D3D9, 0.85f), "No actions yet");
	}
}

// --- Light composition (ui_concepts/10) -------------------------------------------------------------------

static void draw_light(const cc_ui_t *ui, const cc_ui_rip_t *rip)
{
	const float px = 300, py = 75, pw = 337, ph = 570;
	// Frosted white pane with a bright rim and a soft drop shadow.
	cc_r_glow(px + 4, py + 10, pw - 8, ph - 6, 14, 20.0f, rgba(0x1E262C, 0.45f));
	cc_r_rrect(px, py, pw, ph, 14, rgba(0xF3F5F6, 0.88f), rgba(0xE1E5E8, 0.9f));
	cc_grad_t sheen = cc_grad3(rgba(0xFFFFFF, 0.7f), 0.25f, rgba(0xFFFFFF, 0.2f), rgba(0xFFFFFF, 0.0f));
	const float radii[4] = { 14, 14, 14, 14 };
	cc_r_rrect4(px + 1, py + 1, pw - 2, ph - 2, radii, &sheen, 75.0f);
	cc_r_rrect_stroke(px, py, pw, ph, 14, 1.5f, rgba(0x8F9AA2, 0.95f));
	cc_r_rrect_stroke(px + 1.5f, py + 1.5f, pw - 3, ph - 3, 13, 1.2f, rgba(0xFFFFFF, 0.95f));

	// Green header pill with the chrome orb.
	const float hx = 319, hy = 95, hw = 301, hh = 62;
	cc_r_glow(hx, hy + 3, hw, hh, 8, 8.0f, rgba(0x2A4A14, 0.35f));
	cc_r_rrect(hx, hy, hw, hh, 8, rgb(0x7CC23E), rgb(0x3F8A1E));
	cc_r_rrect(hx + 2, hy + 2, hw - 4, hh * 0.45f, 7, rgba(0xFFFFFF, 0.42f), rgba(0xFFFFFF, 0.1f));
	cc_r_rrect_stroke(hx, hy, hw, hh, 8, 1.3f, rgba(0xD6F5A8, 0.9f));
	cc_r_rrect_stroke(hx - 1, hy - 1, hw + 2, hh + 2, 9, 1.0f, rgba(0x2C5212, 0.55f));
	w_orb(357, 125, 23);
	cc_txt_sh(CC_FONT_B22, 388, 109, rgb(0xFFFFFF), rgba(0x1E4A0A, 0.55f), "QUICK ACTIONS");
	w_legend_size(7.0f);
	w_legend(388, 139, GLYPH_BACK, "BACK / SELECT", CC_FONT_M15, rgba(0xF4FFE8, 0.95f), rgba(0x1E4A0A, 0.5f));
	w_legend_size(0);

	const cc_color_t ink = rgb(0x1E2328);
	char hist[48];
	snprintf(hist, sizeof hist, "HISTORY: %u / %u ACTIONS", (unsigned)cc_history_count(), (unsigned)CC_HISTORY_DEPTH);
	cc_txt_sh(CC_FONT_M14, 340, 178, rgb(0x2E363C), rgba(0xFFFFFF, 0.7f), hist);

	const uint32_t first = first_row(ui);
	float y = 204;
	for (uint32_t i = 0; i < QM_VISIBLE; i++) {
		const uint32_t row = first + i;
		const bool sel = row == ui->qm_sel;
		const bool en = row_enabled(row);
		char buf[64];
		const char *label = row_label(ui, row, buf, sizeof buf, true);
		const cc_color_t c = en ? ink : rgba(0x7E878D, 0.9f);
		if (sel) {
			// The selected row is taller: label plus the command's detail line.
			const float h = 55;
			green_pill(330, y, 284, h, 6, 0.8f);
			w_icon(row_icon(row), 340, y + 7, 24, row == CC_QM_PANIC ? rgb(0xD8302C) : rgb(0x1A2410));
			cc_txt_sh(CC_FONT_M18, 375, y + 11, rgb(0x14200A), rgba(0xE8FFC8, 0.6f), label);
			char sub[64] = "";
			const cc_cmd_info_t *top = cc_history_peek(0);
			unsigned label_step = 0;
			if (row == CC_QM_UNDO && top && top->kind == CC_CMD_STEP && sscanf(top->label, "Step %u", &label_step) == 1) {
				char tw[16];
				track_word(top->track, tw, sizeof tw);
				snprintf(sub, sizeof sub, "[Step %02u / Track %02u / %s]", label_step % 100u,
					(unsigned)top->track + 1, tw);
			} else if (row == CC_QM_UNDO && top) {
				snprintf(sub, sizeof sub, "[%s]", top->label);
			} else if (row == CC_QM_QUICK_SAVE) {
				snprintf(sub, sizeof sub, "[game:\\Projects\\]");
			} else if (row == CC_QM_RESET_TRACK) {
				snprintf(sub, sizeof sub, "[%s]", cc_track_info[ui->cursor_track % CC_TRACKS].label);
			} else if (row >= CC_QM_SHARE && row <= CC_QM_REFRESH_PEERS) {
				qm_peer_sub(row, sub, sizeof sub);
			}
			if (sub[0])
				cc_txt(CC_FONT_R14, 375, y + 33, rgb(0x2F4A14), sub);
			y += h + 12;
		} else {
			if (row == CC_QM_PANIC)
				cc_r_circle(352, y + 8, 8.0f, rgb(0xE8483F), rgb(0xB8201C));
			else
				w_icon(row_icon(row), 340, y - 4, 24, c);
			cc_txt_sh(CC_FONT_M18, 375, y, c, rgba(0xFFFFFF, 0.65f), label);
			y += 30;
			cc_r_rect(330, y, 284, 1, rgba(0x6E7880, 0.55f));
			cc_r_rect(330, y + 1, 284, 1, rgba(0xFFFFFF, 0.7f));
			y += 15.5f;
		}
	}

	if (rip->active) {
		extraction_card(330, 497, 284, 136, rip, ui->time, true);
		return;
	}
	// UNDO HISTORY PREVIEW card.
	const float cx = 330, cy = 520, cw = 284, ch = 96;
	cc_r_rrect(cx, cy, cw, ch, 8, rgba(0xF6F8F9, 0.8f), rgba(0xE6EAED, 0.8f));
	cc_r_rrect_stroke(cx, cy, cw, ch, 8, 1.2f, rgba(0xFFFFFF, 0.95f));
	cc_r_rrect_stroke(cx - 1, cy - 1, cw + 2, ch + 2, 9, 1.0f, rgba(0x96A1A8, 0.55f));
	cc_r_ring(586, 578, 13, 18, 0.0f, 6.2831853f, rgba(0x9AA4AB, 0.22f));
	cc_txt(CC_FONT_M14, 342, 532, ink, "UNDO HISTORY PREVIEW");
	const uint32_t n = cc_history_count();
	for (uint32_t i = 0; i < 3 && i < n; i++) {
		char line[112], text[96];
		preview_line(cc_history_peek(i), text, sizeof text);
		snprintf(line, sizeof line, "[%02u] %s", (unsigned)(n - i), text);
		cc_txt(i == 0 ? CC_FONT_M14 : CC_FONT_R14, 342, 554 + 21.0f * (float)i, i == 0 ? ink : rgb(0x2E363C), line);
	}
	if (n == 0)
		cc_txt(CC_FONT_R14, 342, 554, rgb(0x5A646B), "No actions yet");
}

// --- Entry points ------------------------------------------------------------------------------------------

void qm_draw(const cc_ui_t *ui)
{
	const float e = cc_ease_out_cubic(cc_clamp01(ui->qm_t));
	const cc_ui_rip_t *rip = &cc_ui_data()->extraction;
	const float d = ui_dark();
	const float base = cc_r_alpha();

	// Footer legends fade in where the page's footer faded out (the shell dims the page); the light
	// render keeps a grey footer band under them.
	if (d < 1.0f) {
		cc_r_set_alpha(base * e * (1.0f - d));
		cc_r_rect_vgrad(246, 664, CC_SCREEN_W - 246, 56, rgba(0x9DA3A8, 0.9f), rgba(0x80878C, 0.95f));
		cc_r_rect(246, 664, CC_SCREEN_W - 246, 1, rgba(0xD2D7DA, 0.8f));
		cc_r_set_alpha(base);
	}
	if (d < 1.0f)
		legend_row(rip->active ? k_foot_light_rip : k_foot_light, 7, e * (1.0f - d), rgb(0x15191C),
			rgba(0xFFFFFF, 0.25f));
	if (d > 0.0f)
		legend_row(rip->active ? k_foot_dark : k_foot_dark_idle, 7, e * d, rgb(0xF2F6F8), rgba(0x000000, 0.5f));

	// Pop out of the top-left tab corner: scale 0.35 -> 1 about (120, 30).
	const float s = 0.35f + 0.65f * e;
	if (d < 1.0f) {
		cc_r_set_layer_scaled(120.0f, 30.0f, s, 0.0f, 0.0f, base * cc_clamp01(e * 1.6f) * (1.0f - d));
		draw_light(ui, rip);
	}
	if (d > 0.0f) {
		cc_r_set_layer_scaled(120.0f, 30.0f, s, 0.0f, 0.0f, base * cc_clamp01(e * 1.6f) * d);
		draw_dark(ui, rip);
	}
	cc_r_reset_layer();
	cc_r_set_alpha(base);
}

void toast_draw(const cc_ui_t *ui)
{
	const cc_ui_rip_t *rip = &cc_ui_data()->extraction;
	if (!rip->active)
		return;
	const float e = cc_ease_out_cubic(cc_clamp01(ui->toast_t));
	const float base = cc_r_alpha();
	const float d = ui_dark();
	const float pulse = ui->toast_flash > 0.0f ? ui->toast_flash : 0.0f;
	const uint32_t pct = (uint32_t)(rip->progress * 100.0f + 0.5f);

	if (ui->vault_open || (ui->vault_t > 0.5f && !ui->qm_open)) {
		// 12's variant: a taller card docked over the vault's top-right corner.
		const float x = 855 + (1.0f - e) * 440.0f, y = 167, w = 360, h = 74;
		cc_r_set_alpha(base * e);
		cc_r_glow(x + 2, y + 4, w - 4, h, 10, 12.0f, rgba(0x000000, 0.35f));
		cc_r_rrect(x, y, w, h, 10, ui_tc(0xFBFCFD, 0.96f, 0x33414B, 0.92f), ui_tc(0xE4E9EC, 0.96f, 0x1C262E, 0.92f));
		cc_r_rrect(x + 2, y + 2, w - 4, 28, 9, rgba(0xFFFFFF, 0.55f - 0.4f * d), rgba(0xFFFFFF, 0.0f));
		cc_r_rrect_stroke(x, y, w, h, 10, 1.3f, ui_tc(0xA7B2B9, 1.0f, 0x93A3AE, 0.7f));
		w_orb(x + 38, y + 40, 23);
		const cc_color_t ink = ui_tc(0x161C20, 1.0f, 0xF2F6F8, 1.0f);
		cc_txt(CC_FONT_M16, x + 78, y + 13, ink, "Media Extraction in Progress \xE2\x80\xA2");
		char line[64];
		snprintf(line, sizeof line, "[BACK / SELECT] to View Progress (%u%%)", (unsigned)pct);
		cc_txt(CC_FONT_R13, x + 78, y + 34, ui_tc(0x2A3338, 1.0f, 0xC9D3D9, 0.9f), line);
		w_progress(x + 78, y + 54, 262, 9, rip->progress, ui->time, !rip->paused);
		cc_r_set_alpha(base);
		return;
	}

	// 11: a wide strip at the top right, sliding in from the right edge.
	const float x = 717 + (1.0f - e) * 600.0f, y = 41, w = 495, h = 56;
	cc_r_set_alpha(base * cc_clamp01(e * 1.4f));
	if (pulse > 0.0f)
		cc_r_glow(x, y, w, h, 9, 14.0f, rgba(0x9EE05A, 0.5f * pulse));
	cc_r_glow(x + 2, y + 4, w - 4, h, 9, 12.0f, rgba(0x000000, 0.4f));
	cc_r_rrect(x, y, w, h, 9, ui_tc(0xF4F7F9, 0.94f, 0x52626D, 0.72f), ui_tc(0xDDE3E7, 0.94f, 0x2C3A43, 0.78f));
	cc_r_rrect(x + 2, y + 2, w - 4, 22, 8, rgba(0xFFFFFF, 0.5f - 0.32f * d), rgba(0xFFFFFF, 0.0f));
	cc_r_rrect_stroke(x, y, w, h, 9, 1.3f, ui_tc(0xA3AFB7, 1.0f, 0xB8C6CF, 0.6f));
	icon_disc(x + 23, y + 19, 9.0f);
	cc_txt_sh(CC_FONT_M15, x + 40, y + 13, ui_tc(0x161C20, 1.0f, 0xFFFFFF, 1.0f), ui_tc(0xFFFFFF, 0.6f, 0x000000, 0.4f),
		rip->paused ? "Media Extraction Paused  \xE2\x80\xA2  [BACK / SELECT] to View Progress"
			    : "Media Extraction in Progress  \xE2\x80\xA2  [BACK / SELECT] to View Progress");
	w_progress(x + 14, y + 36, 468, 9, rip->progress, ui->time, !rip->paused);
	cc_r_set_alpha(base);
}

// --- Status toast ----------------------------------------------------------------------------------------
//
// Every action's result (ui_set_status): the dashboard's notification pill, bottom centre over the
// page, in the extraction toast's materials (frosted white in the light theme, smoked glass in the
// dark), with the chrome orb - or the amber warning sign when something could not be done. It rises
// in with the dashboard's ease-out, holds while there is something to read, then fades.

static bool status_is_warning(const char *s)
{
	static const char *const k[] = { "Can't", "Couldn't", "failed", "Failed", "Nothing", "unavailable", "Busy",
		"OFFLINE", "offline", "not configured", "No ", "needs", "error", "Error" };
	for (uint32_t i = 0; i < sizeof k / sizeof k[0]; i++)
		if (strstr(s, k[i]))
			return true;
	return false;
}

enum {
	STATUS_MAX_W = 860,
};

void status_draw(const cc_ui_t *ui)
{
	// Line break and width, worked out once per message.
	static uint32_t cached_seq = ~0u;
	static char line1[160], line2[160];
	static float text_w;
	static bool warn;
	if (cached_seq != ui->status_seq) {
		cached_seq = ui->status_seq;
		warn = status_is_warning(ui->status);
		snprintf(line1, sizeof line1, "%s", ui->status);
		line2[0] = 0;
		text_w = cc_text_width(CC_FONT_M16, 0, line1);
		if (text_w > STATUS_MAX_W) {
			// Two lines: break at the last space that keeps the first within the width.
			size_t cut = 0;
			for (size_t i = 1; ui->status[i]; i++) {
				if (ui->status[i] != ' ')
					continue;
				char head[160];
				snprintf(head, sizeof head, "%.*s", (int)i, ui->status);
				if (cc_text_width(CC_FONT_M16, 0, head) > STATUS_MAX_W)
					break;
				cut = i;
			}
			if (cut) {
				snprintf(line1, sizeof line1, "%.*s", (int)cut, ui->status);
				snprintf(line2, sizeof line2, "%s", ui->status + cut + 1);
			}
			const float w1 = cc_text_width(CC_FONT_M16, 0, line1), w2 = cc_text_width(CC_FONT_M16, 0, line2);
			text_w = w1 > w2 ? w1 : w2;
			if (text_w > STATUS_MAX_W)
				text_w = STATUS_MAX_W;
		}
	}
	const float age = ui->status_dur - ui->status_t;
	const float in = cc_ease_out_cubic(cc_clamp01(age / 0.22f));
	const float out = cc_clamp01(ui->status_t / 0.4f);
	const float a = in * out;
	if (a <= 0.0f)
		return;
	const float d = ui_dark();
	const bool two = line2[0] != 0;
	const float h = two ? 64.0f : 44.0f;
	const float w = text_w + 76.0f;
	const float x = (CC_SCREEN_W - w) * 0.5f + 40.0f; // centred on the page (the tab fan takes the left)
	const float y = 574.0f - (two ? 20.0f : 0.0f) + (1.0f - in) * 26.0f;
	const float base = cc_r_alpha();
	cc_r_reset_layer();
	cc_r_set_alpha(base * a);
	cc_r_glow(x + 2, y + 5, w - 4, h, 12, 14.0f, rgba(0x000000, 0.38f));
	cc_r_rrect(x, y, w, h, 12, ui_tc(0xF7F9FA, 0.97f, 0x4A5A65, 0.94f), ui_tc(0xDCE2E6, 0.97f, 0x26323A, 0.96f));
	cc_r_rrect(x + 2, y + 2, w - 4, h * 0.46f, 11, rgba(0xFFFFFF, 0.62f - 0.45f * d), rgba(0xFFFFFF, 0.0f));
	cc_r_rrect_stroke(x, y, w, h, 12, 1.3f, ui_tc(0xA3AFB7, 1.0f, 0xB8C6CF, 0.6f));
	// A thin lime (or amber) light along the bottom edge, the blades' accent.
	const cc_color_t accent = warn ? rgb(0xF0A030) : cc_theme()->accent_lime;
	cc_r_rrect(x + 14, y + h - 4, w - 28, 2.5f, 1.2f, cc_color_alpha(accent, 0.9f), cc_color_alpha(accent, 0.6f));
	const float cy = y + h * 0.5f;
	if (warn)
		w_icon(CC_ICON_WARNING, x + 14, cy - 13, 26, rgb(0xE8A030));
	else
		w_orb(x + 27, cy, 13);
	const cc_color_t ink = ui_tc(0x161C20, 1.0f, 0xF4F7F9, 1.0f), sh = ui_tc(0xFFFFFF, 0.6f, 0x000000, 0.45f);
	cc_r_push_clip(x + 50, y, w - 60, h);
	if (two) {
		cc_txt_sh(CC_FONT_M16, x + 52, y + 14, ink, sh, line1);
		cc_txt_sh(CC_FONT_M16, x + 52, y + 36, ink, sh, line2);
	} else {
		cc_txt_sh(CC_FONT_M16, x + 52, cy - cc_text_cap(CC_FONT_M16) * 0.5f - 1.0f, ink, sh, line1);
	}
	cc_r_pop_clip();
	cc_r_set_alpha(base);
}
