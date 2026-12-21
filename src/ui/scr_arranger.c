// ColdChromeBox360 - Arranger blade (ui_blades), ui_concepts/05_ARRANGER_BLADE.png.
//
// The song chain on a bar ruler (pattern blocks, per-block mutes, the energy ramp), the A1-B4
// pattern palette, and the master / stem export card. Right-stick click (or A on the timeline's
// play head) plays the arrangement from the selected block: cc_audio_play(CC_PLAY_SONG, block).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../sequencer/history.h"
#include "../storage/project.h"
#include "../storage/sample_mem.h"
#include "ui_internal.h"

#define TL_X0 423.0f      // bar 1
#define TL_BAR 11.93f     // px per bar (ruler labels every 4 bars, 47.7 px)
#define TL_RIGHT 1200.0f

enum {
	ARR_FOCUS_TIMELINE = 0,
	ARR_FOCUS_PALETTE,
	ARR_FOCUS_EXPORT,
	ARR_FOCUS_MUTES,  // TEMPO / MUTES row: left / right pick a track, A mutes it in the block
	ARR_FOCUS_ENERGY, // ENERGY RAMPER row: LT / RT ramp the block's energy
};

static const char *const k_section[8] = { "Intro", "Verse", "Build", "Break", "Drop", "Chorus", "Outro", "Fill" };

static const char *section_name(uint32_t slot)
{
	return k_section[slot % 8];
}

static void chain_cmd(cc_ui_t *ui, const char *verb)
{
	cc_cmd_info_t info;
	memset(&info, 0, sizeof info);
	info.kind = CC_CMD_CHAIN;
	snprintf(info.label, sizeof info.label, "%s Block %u", verb, (unsigned)(ui->arr_block + 1));
	cc_history_begin(&ui->song, &info);
}

// --- Device picker: Save / Load / Bounce to a present drive (hdd:, usb0:-usb2:, game:) ----------------

enum {
	PICK_SAVE = 0,
	PICK_LOAD,
	PICK_BOUNCE,
	PICK_ACTIONS,
	PICK_MAX_FILES = 6, // the rows the picker shows
};

static const char *const k_pick_title[PICK_ACTIONS] = { "SAVE PROJECT", "LOAD PROJECT", "BOUNCE MASTER & STEMS" };
static char g_files[PICK_MAX_FILES][64];
static uint32_t g_file_count;

// Every file operation of the picker - probing which drives are present, listing a drive's projects,
// saving and loading - runs on the storage worker (ui_io_start), never in the input handler: a stat of
// an absent USB port or a write to the HDD can take tens of milliseconds, a dropped frame or more.
static bool drive_present(cc_drive_t d)
{
	if (d == CC_DRIVE_GAME)
		return true; // where the app runs from
	char root[16];
	snprintf(root, sizeof root, "%s\\", cc_vfs_drive_prefix(d));
	uint64_t size = 0;
	bool dir = false;
	return cc_vfs_stat(root, &size, &dir) && dir;
}

// Present picker devices, as a bit per cc_project_device index: game: until the first probe lands.
static uint32_t g_drive_mask;
static bool g_drive_mask_known;
static uint32_t g_probe_mask;

static void drives_from_mask(cc_ui_t *ui, uint32_t mask)
{
	ui->pick_count = 0;
	for (uint32_t i = 0; i < cc_project_device_count() && ui->pick_count < 8; i++)
		if ((mask >> i) & 1u)
			ui->pick_dev[ui->pick_count++] = (uint8_t)i;
}

static void probe_run(void)
{
	uint32_t mask = 0;
	for (uint32_t i = 0; i < cc_project_device_count() && i < 32; i++)
		if (drive_present(cc_project_device(i)))
			mask |= 1u << i;
	g_probe_mask = mask;
}

static void probe_done(cc_ui_t *ui)
{
	g_drive_mask = g_probe_mask;
	g_drive_mask_known = true;
	if (ui->pick_open && !ui->pick_stage) {
		// Keep the highlighted drive under the cursor as entries appear or go.
		const uint8_t was = ui->pick_count ? ui->pick_dev[ui->pick_sel % ui->pick_count] : 0;
		drives_from_mask(ui, g_drive_mask);
		ui->pick_sel = 0;
		for (uint32_t i = 0; i < ui->pick_count; i++)
			if (ui->pick_dev[i] == was)
				ui->pick_sel = i;
	}
}

static void pick_open(cc_ui_t *ui, uint32_t action)
{
	ui->pick_open = true;
	ui->pick_action = action;
	ui->pick_sel = 0;
	ui->pick_stage = 0;
	if (!g_drive_mask_known) {
		for (uint32_t i = 0; i < cc_project_device_count() && i < 32; i++)
			if (cc_project_device(i) == CC_DRIVE_GAME)
				g_drive_mask |= 1u << i;
	}
	// Last known drives now; a fresh probe updates the list when it lands (USB sticks come and go).
	drives_from_mask(ui, g_drive_mask);
	ui_io_start(ui, probe_run, probe_done);
}

// "Song Name" -> "Song_Name" (FATX-safe base name).
static void song_file_name(const cc_song_t *s, char *out, size_t n)
{
	cc_fatx_name(s->name[0] ? s->name : "Untitled", out, n, 32);
}

static uint32_t g_drive_sel; // the drive LOAD's file list (stage 1) came from

// The job's inputs and results (the worker owns them between ui_io_start and done()).
static struct {
	char dir[CC_PATH_MAX], name[40], path[CC_PATH_MAX];
	bool bundle;
	const cc_sample_t *const *slots;
	cc_song_t song; // SAVE: a snapshot of the song; LOAD: the decoded song
	cc_project_result_t result;
	char files[PICK_MAX_FILES][64];
	uint32_t file_count;
} g_job;

static void list_run(void)
{
	g_job.file_count = 0;
	cc_dir_t d;
	if (!cc_dir_open(&d, g_job.dir))
		return;
	cc_dirent_t e;
	while (g_job.file_count < PICK_MAX_FILES && cc_dir_next(&d, &e))
		if (!e.is_dir && (cc_path_has_ext(e.name, ".x360g") || cc_path_has_ext(e.name, ".x360gb")))
			cc_str_copy(g_job.files[g_job.file_count++], sizeof g_job.files[0], e.name);
	cc_dir_close(&d);
}

static void list_done(cc_ui_t *ui)
{
	memcpy(g_files, g_job.files, sizeof g_files);
	g_file_count = g_job.file_count;
	if (ui->pick_open && ui->pick_action == PICK_LOAD) {
		ui->pick_stage = 1;
		ui->pick_sel = 0;
	}
}

static void save_run(void)
{
	g_job.result = cc_project_save(&g_job.song, g_job.dir, g_job.name, g_job.bundle, g_job.slots, g_job.path,
		sizeof g_job.path);
}

static void save_done(cc_ui_t *ui)
{
	char msg[160];
	if (g_job.result == CC_PROJECT_OK)
		cc_fmt(msg, sizeof msg, "Saved %s", g_job.path);
	else
		cc_fmt(msg, sizeof msg, "Save failed (%s): %s\\%s", cc_project_result_name(g_job.result), g_job.dir, g_job.name);
	ui_set_status(ui, msg);
}

static void load_run(void)
{
	// On the worker a bundle's samples are queued for Core 0's cc_slot_flush (cc_storage_tick).
	g_job.result = cc_project_load_ex(g_job.path, &g_job.song, true, ui_io_on_worker());
}

static void load_done(cc_ui_t *ui)
{
	char msg[160];
	if (g_job.result == CC_PROJECT_OK) {
		ui_end_edit(ui);
		ui->song = g_job.song;
		cc_history_init(); // the old song's history doesn't apply to the loaded one
		ui->arr_block = 0;
		ui_publish(ui);
		cc_fmt(msg, sizeof msg, "Loaded %s", g_job.path);
	} else {
		cc_fmt(msg, sizeof msg, "Load failed (%s): %s", cc_project_result_name(g_job.result), g_job.path);
	}
	ui_set_status(ui, msg);
}

static void pick_confirm(cc_ui_t *ui)
{
	char dir[CC_PATH_MAX], msg[160], name[40];
	if (!ui->pick_count)
		return;
	if (ui_io_busy()) {
		ui_set_status(ui, "Busy - the last save or load is still running");
		return;
	}
	const uint32_t drive = ui->pick_stage ? g_drive_sel : ui->pick_sel;
	cc_project_device_dir(ui->pick_dev[drive % ui->pick_count], dir, sizeof dir);
	song_file_name(&ui->song, name, sizeof name);
	switch (ui->pick_action) {
	case PICK_SAVE:
		cc_str_copy(g_job.dir, sizeof g_job.dir, dir);
		cc_str_copy(g_job.name, sizeof g_job.name, name);
		g_job.bundle = ui->pick_bundle;
		g_job.slots = ui->pick_bundle ? cc_slot_table() : NULL;
		g_job.song = ui->song;
		ui->pick_open = false;
		ui_set_status(ui, "Saving...");
		ui_io_start(ui, save_run, save_done);
		return;
	case PICK_LOAD:
		if (ui->pick_stage == 0) {
			// Stage 1: the drive's projects (the list opens when the listing lands).
			cc_str_copy(g_job.dir, sizeof g_job.dir, dir);
			g_drive_sel = ui->pick_sel;
			ui_io_start(ui, list_run, list_done);
			return;
		}
		if (!g_file_count)
			return;
		cc_path_join(g_job.path, sizeof g_job.path, dir, g_files[ui->pick_sel % g_file_count]);
		ui->pick_open = false;
		ui_set_status(ui, "Loading...");
		ui_io_start(ui, load_run, load_done);
		return;
	default: {
		cc_bounce_opts_t o;
		cc_bounce_default_opts(&o, &ui->song);
		cc_path_join(o.dir, sizeof o.dir, dir, "Exports");
		o.stems = true;
		if (cc_bounce_start(&ui->song, &o))
			cc_fmt(msg, sizeof msg, "Bouncing master + 8 stems to %s", o.dir);
		else
			snprintf(msg, sizeof msg, "Bounce couldn't start (one already running, or storage not ready)");
		ui->pick_open = false;
		break;
	}
	}
	ui_set_status(ui, msg);
}

void pick_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	if (cc_pad_pressed(pad, CC_BTN_B)) {
		if (ui->pick_stage) {
			ui->pick_stage = 0;
			ui->pick_sel = g_drive_sel;
		} else {
			ui->pick_open = false;
		}
		return;
	}
	const uint32_t n = ui->pick_stage ? g_file_count : ui->pick_count;
	if (!ui->pick_stage && (pad->repeat & (CC_BTN_DPAD_LEFT | CC_BTN_DPAD_RIGHT))) {
		const uint32_t d = (pad->repeat & CC_BTN_DPAD_RIGHT) ? 1u : PICK_ACTIONS - 1u;
		ui->pick_action = (ui->pick_action + d) % PICK_ACTIONS;
	}
	if (n && (pad->repeat & CC_BTN_DPAD_DOWN))
		ui->pick_sel = (ui->pick_sel + 1) % n;
	if (n && (pad->repeat & CC_BTN_DPAD_UP))
		ui->pick_sel = (ui->pick_sel + n - 1) % n;
	if (cc_pad_pressed(pad, CC_BTN_Y) && ui->pick_action == PICK_SAVE)
		ui->pick_bundle = !ui->pick_bundle;
	if (cc_pad_pressed(pad, CC_BTN_A))
		pick_confirm(ui);
}

void pick_draw(const cc_ui_t *ui)
{
	const float x = 420, y = 200, w = 440, h = 300;
	ui_modal_frame(x, y, w, h, ui->pick_stage ? "LOAD PROJECT // CHOOSE FILE" : k_pick_title[ui->pick_action % PICK_ACTIONS]);
	// SAVE | LOAD | BOUNCE tabs (D-pad left / right).
	for (uint32_t i = 0; i < PICK_ACTIONS; i++) {
		static const char *const k_tab[PICK_ACTIONS] = { "SAVE", "LOAD", "BOUNCE" };
		const float tx = x + 20 + (float)i * 136.0f;
		const bool on = i == ui->pick_action;
		w_button(tx, y + 46, 128, 26, 6, k_tab[i], CC_FONT_B14, on);
	}
	char buf[CC_PATH_MAX + 32];
	const uint32_t n = ui->pick_stage ? g_file_count : ui->pick_count;
	if (!n)
		ui_label_al(CC_FONT_M16, x + w * 0.5f, y + 150, CC_ALIGN_CENTER,
			ui->pick_stage ? "No .x360g projects on this drive" : "No writable drive found");
	for (uint32_t i = 0; i < n && i < 6; i++) {
		const float ry = y + 86 + (float)i * 30.0f;
		const bool sel = i == ui->pick_sel % (n ? n : 1);
		if (sel)
			w_select(x + 16, ry, w - 32, 26, 6, 1.0f);
		if (ui->pick_stage) {
			w_icon(CC_ICON_FILE, x + 26, ry + 4, 18, ui_ink());
			ui_label(CC_FONT_M16, x + 50, ry + 6, g_files[i]);
		} else {
			char dir[CC_PATH_MAX], shown[CC_PATH_MAX];
			cc_project_device_dir(ui->pick_dev[i], dir, sizeof dir);
			cc_vfs_display(dir, shown, sizeof shown);
			w_icon(CC_ICON_FOLDER, x + 26, ry + 4, 18, ui_ink());
			snprintf(buf, sizeof buf, "%s\\%s", shown, ui->pick_action == PICK_BOUNCE ? "Exports\\" : "");
			ui_label(CC_FONT_M16, x + 50, ry + 6, buf);
		}
	}
	w_divider(x + 16, y + h - 52, w - 32);
	if (ui->pick_action == PICK_SAVE) {
		w_checkbox(x + 22, y + h - 40, 12, ui->pick_bundle);
		ui_label(CC_FONT_R14, x + 40, y + h - 40, "BUNDLE SAMPLES (.X360GB)   [Y]");
	} else if (ui->pick_action == PICK_BOUNCE) {
		ui_label(CC_FONT_R14, x + 22, y + h - 40, "48 kHz WAV: MASTER + 8 STEMS");
	}
	static const ui_legend_t k_leg[] = { { GLYPH_A, "Select", 0, 0 }, { GLYPH_B, "Back", 0, 0 } };
	w_legend_size(9.0f);
	ui_legend_run(k_leg, 2, x + w - 170, y + h - 18, 14, CC_FONT_R14, ui_ink(), ui_ink_shadow());
	w_legend_size(0);
}

// Up / down walk the rows top to bottom: blocks, mutes, energy, the palette, export.
static const uint8_t k_focus_order[5] = { ARR_FOCUS_TIMELINE, ARR_FOCUS_MUTES, ARR_FOCUS_ENERGY, ARR_FOCUS_PALETTE,
	ARR_FOCUS_EXPORT };

static uint32_t focus_index(uint32_t focus)
{
	for (uint32_t i = 0; i < 5; i++)
		if (k_focus_order[i] == focus)
			return i;
	return 0;
}

void arranger_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	cc_song_t *s = &ui->song;
	const uint32_t n = s->chain_length ? s->chain_length : 1;
	if (pad->repeat & (CC_BTN_DPAD_DOWN | CC_BTN_DPAD_UP)) {
		const uint32_t i = focus_index(ui->arr_focus);
		ui->arr_focus = k_focus_order[(i + ((pad->repeat & CC_BTN_DPAD_DOWN) ? 1u : 4u)) % 5u];
	}
	if (pad->repeat & (CC_BTN_DPAD_LEFT | CC_BTN_DPAD_RIGHT)) {
		const int d = (pad->repeat & CC_BTN_DPAD_RIGHT) ? 1 : -1;
		if (ui->arr_focus == ARR_FOCUS_PALETTE)
			ui->arr_slot = (ui->arr_slot + 8 + (uint32_t)d) % 8;
		else if (ui->arr_focus == ARR_FOCUS_MUTES)
			ui->arr_track = (ui->arr_track + CC_TRACKS + (uint32_t)d) % CC_TRACKS;
		else
			ui->arr_block = (ui->arr_block + n + (uint32_t)d) % n;
	}
	char msg[128];
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		if (ui->arr_focus == ARR_FOCUS_MUTES || ui->arr_focus == ARR_FOCUS_ENERGY) {
			if (ui->arr_focus == ARR_FOCUS_MUTES && s->chain_length) {
				const uint32_t blk = ui->arr_block % s->chain_length, tr = ui->arr_track % CC_TRACKS;
				chain_cmd(ui, "Mute");
				cc_song_block_toggle_mute(s, blk, tr);
				cc_history_commit(s);
				ui_publish(ui);
				snprintf(msg, sizeof msg, "Block %u: %s %s", (unsigned)(blk + 1), cc_track_info[tr].label,
					cc_song_block_muted(s, blk, tr) ? "muted" : "unmuted");
				ui_set_status(ui, msg);
			} else {
				ui_set_status(ui, ui->arr_focus == ARR_FOCUS_ENERGY ? "Energy: LT / RT ramp the block's energy" : "Place a block first (A on the palette)");
			}
		} else {
			// Place the palette's pattern on the selected block, or append a block past the end.
			const uint32_t slot = ui->arr_slot < 4 ? ui->arr_slot : 16 + (ui->arr_slot - 4);
			chain_cmd(ui, "Place");
			char name[4];
			cc_song_slot_name(slot, name);
			if (ui->arr_focus == ARR_FOCUS_PALETTE && s->chain_length < CC_CHAIN_MAX) {
				cc_chain_block_t *b = &s->chain[s->chain_length++];
				memset(b, 0, sizeof *b);
				b->pattern = (uint8_t)slot;
				b->bars = 8;
				b->energy_start = b->energy_end = s->energy;
				b->filter_start = b->filter_end = 1.0f;
				ui->arr_block = s->chain_length - 1u;
				snprintf(msg, sizeof msg, "Added block %u: pattern %s (8 bars)", (unsigned)s->chain_length, name);
			} else if (ui->arr_focus == ARR_FOCUS_PALETTE) {
				snprintf(msg, sizeof msg, "The chain is full (%u blocks)", (unsigned)CC_CHAIN_MAX);
			} else {
				s->chain[ui->arr_block % CC_CHAIN_MAX].pattern = (uint8_t)slot;
				snprintf(msg, sizeof msg, "Block %u: pattern %s", (unsigned)(ui->arr_block + 1), name);
			}
			// The Sequencer edits the pattern just placed (pattern bank switching).
			s->current_pattern = (uint8_t)slot;
			cc_history_commit(s);
			ui_publish(ui);
			ui_set_status(ui, msg);
		}
	}
	// X: Bounce Export, Y: Save Project - both through the device picker (LEFT / RIGHT there
	// switches SAVE / LOAD / BOUNCE).
	if (cc_pad_pressed(pad, CC_BTN_X))
		pick_open(ui, PICK_BOUNCE);
	if (cc_pad_pressed(pad, CC_BTN_Y))
		pick_open(ui, PICK_SAVE);
	if ((cc_pad_pressed(pad, CC_BTN_LT) || cc_pad_pressed(pad, CC_BTN_RT)) && s->chain_length) {
		const uint32_t blk = ui->arr_block % s->chain_length;
		cc_chain_block_t *b = &s->chain[blk];
		const int d = cc_pad_pressed(pad, CC_BTN_RT) ? 1 : -1;
		if (ui->arr_focus == ARR_FOCUS_ENERGY) {
			// Energy automation: the block ramps from where the previous one ended to this target.
			chain_cmd(ui, "Energy");
			const float start = blk ? s->chain[blk - 1].energy_end : b->energy_start;
			b->energy_start = start;
			b->energy_end = cc_clamp01((float)(int)(b->energy_end * 10.0f + 0.5f) / 10.0f + 0.1f * (float)d);
			cc_history_commit(s);
			ui_publish(ui);
			snprintf(msg, sizeof msg, "Block %u energy: %d%% -> %d%%", (unsigned)(blk + 1), (int)(b->energy_start * 100.0f + 0.5f),
				(int)(b->energy_end * 100.0f + 0.5f));
			ui_set_status(ui, msg);
		} else {
			const int bars = (int)b->bars + d;
			if (bars >= 1 && bars <= 16) {
				chain_cmd(ui, d > 0 ? "Add Bar" : "Delete Bar");
				b->bars = (uint8_t)bars;
				cc_history_commit(s);
				ui_publish(ui);
				snprintf(msg, sizeof msg, "Block %u: %d bar%s", (unsigned)(blk + 1), bars, bars == 1 ? "" : "s");
				ui_set_status(ui, msg);
			} else if (bars < 1 && s->chain_length > 1) {
				// Below one bar the block itself goes (undoable).
				chain_cmd(ui, "Delete");
				memmove(&s->chain[blk], &s->chain[blk + 1], (size_t)(s->chain_length - blk - 1) * sizeof s->chain[0]);
				s->chain_length--;
				ui->arr_block = blk ? blk - 1 : 0;
				cc_history_commit(s);
				ui_publish(ui);
				snprintf(msg, sizeof msg, "Block %u deleted (Undo in the Quick Menu)", (unsigned)(blk + 1));
				ui_set_status(ui, msg);
			} else {
				ui_set_status(ui, bars > 16 ? "A block is at most 16 bars" : "The last block can't be deleted");
			}
		}
	}
}

static float bar_x(float bar)
{
	return TL_X0 + bar * TL_BAR;
}

// Block width on the timeline. The render draws blocks with a fixed head plus a per-bar part (an
// 8-bar block is ~85 px, a 16-bar block ~128 px) rather than to the ruler's scale, so short blocks
// keep room for their names; the play head is placed within its block by fraction.
static float block_w(uint32_t bars)
{
	return 42.0f + 5.4f * (float)bars;
}

void scr_arranger_draw(const cc_ui_t *ui, bool content_only)
{
	(void)content_only;
	const cc_theme_t *t = cc_theme();
	const cc_song_t *s = &ui->song;
	char buf[64];

	// --- Song timeline & pattern chain ---
	w_panel_dark_titled(280, 173, 932, 227, 10, 30, NULL, CC_FONT_B18, 0);
	ui_label(CC_FONT_B18, 293, 183, "SONG TIMELINE & PATTERN CHAIN");
	const float top = 204, bottom = 370;
	cc_r_rect(282, top, 928, bottom - top, rgba(0x2A3640, 0.6f));
	// Bottom legend strip (light).
	cc_r_rect_vgrad(282, bottom, 928, 28, ui_tc(0xE4EAEE, 0.95f, 0x2A323C, 0.95f), ui_tc(0xC8D2D8, 0.95f, 0x1E242E, 0.95f));
	// Ruler.
	for (int i = 0; i <= 16; i++) {
		const float x = TL_X0 - 2 + (float)i * TL_BAR * 4.0f;
		snprintf(buf, sizeof buf, "%03d", i == 0 ? 1 : i * 4);
		cc_txt_al(CC_FONT_M12, x, 216, rgb(0xDCE4EA), CC_ALIGN_CENTER, buf);
	}
	cc_r_push_clip(TL_X0 - 2, top, TL_RIGHT - TL_X0, bottom - top);
	for (int b = 0; b <= 66; b++) {
		const float x = bar_x((float)b);
		cc_r_rect(x, 228, 1, (b % 4) ? 6 : 10, rgba(0xDCE4EA, 0.6f));
		cc_r_rect(x, 238, 1, 122, rgba(0xDCE4EA, (b % 4) ? 0.06f : 0.14f));
	}
	cc_r_pop_clip();
	// Row labels and separators.
	static const char *const rows[3] = { "PATTERN BLOCK", "TEMPO / MUTES", "ENERGY RAMPER" };
	static const float row_y[3] = { 256, 296, 333 };
	static const uint32_t row_focus[3] = { ARR_FOCUS_TIMELINE, ARR_FOCUS_MUTES, ARR_FOCUS_ENERGY };
	for (int i = 0; i < 3; i++) {
		// The row the D-pad edits gets the lime chevron.
		const cc_color_t c = !ui->demo && ui->arr_focus == row_focus[i] ? t->accent_lime : rgb(0xE8EEF2);
		cc_r_line(295, row_y[i] + 1, 298.5f, row_y[i] + 4.5f, 1.5f, c);
		cc_r_line(298.5f, row_y[i] + 4.5f, 295, row_y[i] + 8, 1.5f, c);
		cc_txt_sh(CC_FONT_M14, 305, row_y[i], rgb(0xF4F7F9), rgba(0x000000, 0.5f), rows[i]);
	}
	cc_r_rect(284, 284, 924, 1, rgba(0xFFFFFF, 0.12f));
	cc_r_rect(284, 318, 924, 1, rgba(0xFFFFFF, 0.12f));

	// Blocks.
	float bx = TL_X0;
	float head_x = -1.0f;
	float energy_pts[2 * (CC_CHAIN_MAX + 1)];
	uint32_t ep = 0;
	cc_r_push_clip(TL_X0 - 2, top, TL_RIGHT - TL_X0, bottom - top);
	for (uint32_t i = 0; i < s->chain_length && i < CC_CHAIN_MAX; i++) {
		const cc_chain_block_t *b = &s->chain[i];
		const float x0 = bx + 1, x1 = bx + block_w(b->bars) - 3;
		if (x0 > TL_RIGHT)
			break;
		{
			// Play head inside this block?
			const bool song_play = ui->playing && ui->play_mode == CC_PLAY_SONG;
			const uint32_t blk = ui->demo ? 2u : song_play ? ui->play_block : ui->arr_block;
			if (i == blk) {
				float f = ui->demo ? 0.85f : 0.0f;
				if (song_play && !ui->demo) {
					float acc = 0.0f;
					for (uint32_t j = 0; j < i; j++)
						acc += (float)s->chain[j].bars;
					f = cc_clamp01(((float)ui->play_bar - acc + (float)(ui->play_step % 16) / 16.0f) / (float)(b->bars ? b->bars : 1));
				}
				head_x = x0 + f * (x1 - x0);
			}
		}
		const bool sel = i == ui->arr_block && !ui->demo;
		if (sel)
			cc_r_glow(x0, 243, x1 - x0, 38, 5, 6.0f, cc_color_alpha(t->accent_cyan, 0.6f));
		cc_r_rrect(x0, 243, x1 - x0, 38, 5, rgb(0xF4F7F9), rgb(0xB8C4CC));
		cc_r_rrect(x0 + 1, 244, x1 - x0 - 2, 16, 4, rgba(0xFFFFFF, 0.7f), rgba(0xFFFFFF, 0.1f));
		cc_r_rrect_stroke(x0, 243, x1 - x0, 38, 5, 1.0f, sel ? t->accent_cyan : rgba(0x5A666E, 0.8f));
		char slot[4];
		cc_song_slot_name(b->pattern, slot);
		char name[24];
		snprintf(name, sizeof name, "%s %s", section_name(b->pattern < 16 ? b->pattern : b->pattern - 12), slot);
		for (char *c = name; *c; c++)
			if (*c >= 'a' && *c <= 'z')
				*c = (char)(*c - 32);
		cc_txt(CC_FONT_B14, x0 + 7, 249, rgb(0x1A222A), name);
		snprintf(buf, sizeof buf, b->bars < 10 ? "(%u bars)" : "%u bars", (unsigned)b->bars);
		cc_txt(CC_FONT_R12, x0 + 7, 265, rgb(0x2A343C), buf);
		// Mutes row: X marks the block's accent position, brackets its span.
		const float mx = x0 + 2, mw = x1 - x0 - 4;
		if (ui->demo) {
			const uint32_t dashes = (uint32_t)(mw / 9.0f);
			char m[40];
			uint32_t k = 0;
			const uint32_t xpos = dashes > 2 ? (i * 5u + 3u) % (dashes - 1u) : 0;
			if (i > 0 && k < sizeof m - 1)
				m[k++] = '[';
			for (uint32_t d = 0; d < dashes && k < sizeof m - 2; d++)
				m[k++] = d == xpos ? 'X' : '-';
			m[k++] = ']';
			m[k] = 0;
			cc_txt_sh(CC_FONT_M16, mx, 293, rgb(0xF4F7F9), rgba(0x000000, 0.4f), m);
		} else {
			// One mark per track: X muted in this block, - playing; the mute cursor on the focused block.
			const float cw = mw / (float)CC_TRACKS;
			const bool focus = ui->arr_focus == ARR_FOCUS_MUTES && i == ui->arr_block;
			for (uint32_t tr = 0; tr < CC_TRACKS; tr++) {
				const float cx = mx + cw * ((float)tr + 0.5f);
				const bool muted = (b->mute_mask >> tr) & 1u;
				if (focus && tr == ui->arr_track % CC_TRACKS)
					cc_r_rrect(cx - cw * 0.5f, 290, cw, 20, 3, cc_color_alpha(t->accent_cyan, 0.85f), cc_color_alpha(t->accent_cyan, 0.6f));
				cc_txt_al(CC_FONT_M14, cx, 294, muted ? rgb(0xF0A030) : rgb(0xF4F7F9), CC_ALIGN_CENTER, muted ? "X" : "-");
			}
		}
		if (b->mute_mask)
			cc_r_rect(x0, 310, x1 - x0, 2, rgba(0xF0A030, 0.8f));
		// Energy ramp points.
		if (ep == 0) {
			energy_pts[ep++] = x0 - 1;
			energy_pts[ep++] = 352 - b->energy_start * 34.0f;
		}
		energy_pts[ep++] = x1 + 2;
		energy_pts[ep++] = 352 - b->energy_end * 34.0f;
		bx += block_w(b->bars);
	}
	if (ep >= 4) {
		cc_r_area(energy_pts, ep / 2, 360, rgba(0xFFFFFF, 0.16f), rgba(0xFFFFFF, 0.02f));
		cc_r_polyline(energy_pts, ep / 2, 2.2f, rgb(0xE8EEF2));
		cc_r_circle(energy_pts[ep - 2], energy_pts[ep - 1], 4, rgb(0xFFFFFF), rgb(0xB8C4CC));
		const cc_chain_block_t *first = &s->chain[0];
		snprintf(buf, sizeof buf, "%d%%", (int)(first->energy_start * 100.0f + 0.5f));
		cc_txt(CC_FONT_M12, energy_pts[0] + 5, 336, rgb(0xF4F7F9), buf);
		snprintf(buf, sizeof buf, "%d%%", (int)(s->chain[(ep / 2) - 2].energy_end * 100.0f + 0.5f));
		cc_txt_al(CC_FONT_M12, energy_pts[ep - 2] - 6, 330, rgb(0xF4F7F9), CC_ALIGN_RIGHT, buf);
	}
	// Play head: position in the playing block, else the selected block's start.
	float head_bar = 0.0f;
	if (ui->playing && ui->play_mode == CC_PLAY_SONG)
		head_bar = (float)ui->play_bar + (float)(ui->play_step % 16) / 16.0f;
	else
		for (uint32_t i = 0; i < ui->arr_block && i < s->chain_length; i++)
			head_bar += (float)s->chain[i].bars;
	const float hx = head_x >= 0.0f ? head_x : bar_x(head_bar);
	cc_r_glow(hx - 2, 212, 4, 150, 2, 9.0f, cc_color_alpha(t->accent_lime, 0.7f));
	cc_r_rect(hx - 1.5f, 214, 3, 147, cc_color_lerp(t->accent_lime, rgb(0xFFFFFF), 0.3f));
	cc_r_tri(hx - 7, 207, t->lime_hi, hx + 7, 207, t->lime_hi, hx, 218, t->accent_lime);
	cc_r_pop_clip();
	// Scrollbar.
	cc_r_rrect(TL_X0, 363, 587, 5, 2.5f, rgba(0xE8EEF2, 0.6f), rgba(0xB8C4CC, 0.6f));
	// Legend strip.
	w_legend_size(8.5f);
	float lx = w_legend(285, 386, GLYPH_L_R, "Pan & Zoom Timeline", CC_FONT_M14, ui_ink(), ui_ink_shadow());
	(void)lx;
	w_legend(483, 386, GLYPH_A, "Add Block", CC_FONT_M14, ui_ink(), ui_ink_shadow());
	w_legend(580, 386, GLYPH_X, "Duplicate", CC_FONT_M14, ui_ink(), ui_ink_shadow());
	w_legend(673, 386, GLYPH_Y, "Automation", CC_FONT_M14, ui_ink(), ui_ink_shadow());
	w_legend_size(0);
	{
		const float bpm = s->bpm > 1.0f ? s->bpm : 120.0f;
		const float secs = head_bar * 240.0f / bpm;
		snprintf(buf, sizeof buf, "%02d:%04.1f // BAR %.1f", (int)secs / 60, (double)fmodf(secs, 60.0f), (double)(head_bar + 1.0f));
		ui_label_al(CC_FONT_M14, 1197, 381, CC_ALIGN_RIGHT, ui->demo ? "01:14.2 // BAR 25.1" : buf);
	}

	// --- Pattern palette ---
	w_panel_titled(280, 420, 395, 230, 10, 30, NULL, CC_FONT_B18);
	ui_label(CC_FONT_B18, 293, 431, "PATTERN PALETTE");
	cc_r_rrect(292, 455, 371, 186, 6, ui_tc(0x56626C, 0.9f, 0x161B22, 0.9f), ui_tc(0x3E4A54, 0.9f, 0x0E1216, 0.9f));
	for (int i = 0; i < 8; i++) {
		const float px = 297 + (float)(i % 4) * 94.0f, py = 467 + (float)(i / 4) * 90.0f;
		const bool sel = (uint32_t)i == ui->arr_slot && ui->arr_focus == ARR_FOCUS_PALETTE && !ui->demo;
		if (sel)
			cc_r_glow(px, py, 81, 78, 6, 8.0f, cc_color_alpha(t->accent_lime, 0.7f));
		cc_r_glow(px + 1, py + 3, 79, 76, 6, 5.0f, rgba(0x000000, 0.4f));
		cc_r_rrect(px, py, 81, 78, 6, ui_tc(0xE8EDF0, 1.0f, 0x46505A, 1.0f), ui_tc(0xA8B4BC, 1.0f, 0x2A323A, 1.0f));
		cc_r_rrect(px + 2, py + 2, 77, 32, 5, rgba(0xFFFFFF, 0.55f * (1.0f - 0.7f * ui_dark())), rgba(0xFFFFFF, 0.05f));
		cc_r_rrect_stroke(px, py, 81, 78, 6, sel ? 2.0f : 1.0f, sel ? t->accent_lime : rgba(0x5A666E, 0.9f));
		char slot[4];
		cc_song_slot_name(i < 4 ? (uint32_t)i : 16u + (uint32_t)(i - 4), slot);
		cc_txt_al(CC_FONT_B24, px + 40.5f, py + 17, ui_ink(), CC_ALIGN_CENTER, slot);
		snprintf(buf, sizeof buf, "[%s]", i < 4 ? k_section[i] : k_section[4 + (i - 4)]);
		cc_txt_al(CC_FONT_R14, px + 40.5f, py + 46, ui_ink(), CC_ALIGN_CENTER, buf);
	}

	// --- Master & stem export ---
	w_panel_titled(692, 420, 520, 230, 10, 30, NULL, CC_FONT_B18);
	ui_label(CC_FONT_B18, 705, 431, "MASTER & STEM EXPORT");
	const uint32_t bars = cc_song_chain_bars(s);
	static const char *const lines[3] = {
		"EXPORT DESTINATION: Hdd1:\\Projects\\Exports\\",
		"FORMAT: 48 kHz / 16-bit STEREO WAV (LITTLE-ENDIAN DAW COMPATIBLE)",
		NULL,
	};
	for (int i = 0; i < 5; i++) {
		const float ly = 467 + (float)i * 24.0f;
		cc_r_line(706, ly + 1, 709.5f, ly + 4.5f, 1.4f, ui_ink());
		cc_r_line(709.5f, ly + 4.5f, 706, ly + 8, 1.4f, ui_ink());
		if (i < 2) {
			ui_label(CC_FONT_M14, 719, ly, lines[i]);
		} else if (i == 2) {
			snprintf(buf, sizeof buf, "TARGET: FULL SONG (BARS 1-%u)", (unsigned)(ui->demo ? 112u : bars));
			ui_label(CC_FONT_M14, 719, ly, buf);
		} else if (i == 3) {
			float x = 719 + ui_label(CC_FONT_M14, 719, ly, "OPTIONS:") + 8;
			w_checkbox(x, ly - 1, 12, true);
			x += 18 + ui_label(CC_FONT_M14, x + 18, ly, "MASTER MIX (.WAV)") + 18;
			w_checkbox(x, ly - 1, 12, true);
			ui_label(CC_FONT_M14, x + 18, ly, "MULTI-TRACK STEMS (8 TRACKS)");
		} else {
			float x = 719 + ui_label(CC_FONT_M14, 719, ly, "Progress:") + 8;
			// The offline bounce's state (storage worker); the render's idle line otherwise.
			const cc_bounce_status_t *bs = cc_bounce_status();
			const uint32_t st = ui->demo ? (uint32_t)CC_BOUNCE_IDLE : bs->state;
			const float f = st == CC_BOUNCE_RUNNING ? cc_bounce_progress() : 1.0f;
			char bar[17] = "[==============]";
			for (uint32_t k = 0; k < 14; k++)
				bar[1 + k] = (float)k < f * 14.0f ? '=' : ' ';
			x += cc_txt(CC_FONT_M14, x, ly, ui_tc(0x2E9A2E, 1.0f, 0x8EFF1A, 1.0f), bar) + 8;
			if (st == CC_BOUNCE_RUNNING)
				snprintf(buf, sizeof buf, "RENDERING %u%%", (unsigned)(f * 100.0f + 0.5f));
			else if (st == CC_BOUNCE_DONE)
				snprintf(buf, sizeof buf, "BOUNCE DONE");
			else if (st == CC_BOUNCE_FAILED || st == CC_BOUNCE_CANCELLED)
				snprintf(buf, sizeof buf, "BOUNCE %s", st == CC_BOUNCE_FAILED ? "FAILED" : "CANCELLED");
			else
				snprintf(buf, sizeof buf, "BOUNCE EXPORT READY");
			ui_label(CC_FONT_M14, x, ly, buf);
		}
	}
	// Action buttons.
	for (int i = 0; i < 2; i++) {
		const float bx = i ? 966 : 705, bw = i ? 232 : 248;
		cc_r_glow(bx + 1, 595, bw - 2, 45, 7, 6.0f, rgba(0x000000, 0.25f));
		cc_r_rrect(bx, 592, bw, 46, 7, t->button_top, t->button_bottom);
		cc_r_rrect(bx + 2, 594, bw - 4, 20, 6, rgba(0xFFFFFF, 0.6f * (1.0f - 0.7f * ui_dark())), rgba(0xFFFFFF, 0.05f));
		cc_r_rrect_stroke(bx, 592, bw, 46, 7, 1.0f, t->button_rim);
		w_btn(bx + 22, 615, 11, i ? GLYPH_Y : GLYPH_X);
		ui_label(CC_FONT_B16, bx + 42, 600, i ? "SAVE PROJECT" : "EXPORT MASTER & STEMS");
		ui_label(CC_FONT_R13, bx + 42, 619, i ? "(.X360G / .X360GB)" : "(OFFLINE BOUNCE)");
	}
}
