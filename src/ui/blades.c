// ColdChromeBox360 - Blades dashboard shell (ui_blades): navigation, input routing, transitions,
// meters, the frame's draw order, and the editing actions every screen and the Quick Menu share.
//
// Motion: the shapes come from video_refs/ (24 fps frame numbers) - RB 01_*.mp4 frames 62-84: the
// new blade's content enters from ~700 px right while the old one leaves left; LB frames 136-163: a
// glossy chrome band sweeps left to right, the new screen revealed behind it, the tab fan
// re-ordering in step; Back frames 197-211: the Quick Menu grows out of the active tab's corner from
// ~0.35 scale while fading in; Start 03_*.mp4 frames 40-68: the Media Vault swings in from the right
// edge like a door. The durations are the dashboard's, not the videos' (blades.h): every move is a
// cubic ease-out of 0.14-0.32 s advanced by measured frame time, so a late frame never slows it.
#include "blades.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../core/cc_log.h"
#include "../sequencer/history.h"
#include "../sequencer/theory.h"
#include "../storage/project.h"
#include "../storage/worker.h"
#include "perf_hud.h"
#include "ui_internal.h"

static const char *const k_blade_names[CC_BLADE_COUNT] = {
	"SONG PLAYER", "SEQUENCER", "DRUM SYNTHS", "CRATE DIGGER", "ARRANGER", "COMMUNITY",
};

static const char *const k_view_names[CC_VIEW_COUNT] = {
	"SONG PLAYER", "SEQUENCER", "DRUM SYNTHS", "SYNTH RACK", "CRATE DIGGER", "ARRANGER", "COMMUNITY", "COMMUNITY HUB",
};

// Stick macros publish at most this often (a held stick changes the song every frame).
#define PUBLISH_INTERVAL (1.0f / 15.0f)
#define MACRO_RATE 0.9f        // full deflection sweeps a macro end to end in ~1.1 s
#define CURSOR_FADE_AFTER 6.0f // seconds of no editing before the cell cursor fades out
#define TOAST_LINGER 6.0f

const char *cc_blade_name(cc_blade_id_t id)
{
	return (unsigned)id < CC_BLADE_COUNT ? k_blade_names[id] : "?";
}

const char *cc_view_name(cc_view_t view)
{
	return (unsigned)view < CC_VIEW_COUNT ? k_view_names[view] : "?";
}

cc_blade_id_t cc_view_blade(cc_view_t view)
{
	switch (view) {
	case CC_VIEW_SONG_PLAYER:
		return CC_BLADE_SONG_PLAYER;
	case CC_VIEW_SEQUENCER:
		return CC_BLADE_SEQUENCER;
	case CC_VIEW_DRUM_SYNTHS:
	case CC_VIEW_SYNTH_RACK:
		return CC_BLADE_DRUM_SYNTHS;
	case CC_VIEW_CRATE_DIGGER:
		return CC_BLADE_CRATE_DIGGER;
	case CC_VIEW_ARRANGER:
		return CC_BLADE_ARRANGER;
	default:
		return CC_BLADE_COMMUNITY;
	}
}

// --- Actions ------------------------------------------------------------------------------------------

void ui_set_status(cc_ui_t *ui, const char *text)
{
	if (!text || !text[0])
		return;
	snprintf(ui->status, sizeof ui->status, "%s", text);
	// Long enough to read: 2.4 s plus ~25 characters a second, at most 6 s.
	const float dur = 2.4f + 0.04f * (float)strlen(ui->status);
	ui->status_dur = dur > 6.0f ? 6.0f : dur;
	ui->status_t = ui->status_dur;
	ui->status_seq++;
	// Debug level: every log line is a synchronous NtWriteFile under a lock the workers share, which
	// on Core 0 would hold up the frame the button was pressed in.
	CC_LOGD("ui", "%s", text);
}

void cc_blades_status(cc_ui_t *ui, const char *text)
{
	ui_set_status(ui, text);
}

void ui_publish(cc_ui_t *ui)
{
	ui->song.version++;
	cc_song_publish(&ui->song);
	ui->song_dirty = false;
	ui->publish_timer = 0.0f;
}

void ui_mark_dirty(cc_ui_t *ui)
{
	ui->song_dirty = true;
}

// An A + stick edit (Sequencer velocity / pitch / row knobs, Drum Synths and Synth Rack knobs) is
// one history command from its first stick movement to A's release, which the screen's own input
// handler sees. When something else takes the pad first, the release never reaches it: before this,
// ui->a_edit stayed set - the left stick stopped driving the filter / resonance macros on every
// blade until A was pressed again on that screen - and the open command was dropped by the next
// undo / reroll, so the edit could not be undone.
void ui_end_edit(cc_ui_t *ui)
{
	ui->a_edit = false;
	ui->a_moved = false;
	if (ui->edit_open) {
		cc_history_commit(&ui->song);
		ui->edit_open = false;
		ui_publish(ui);
	}
}

void ui_flash_all(cc_ui_t *ui)
{
	const uint32_t len = cc_pattern_length(&ui->song.patterns[ui->song.current_pattern]);
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		for (uint32_t s = 0; s < len; s++)
			ui->step_flash[t][s] = 1.0f;
}

static cc_pattern_t *cur_pattern(cc_ui_t *ui)
{
	return &ui->song.patterns[ui->song.current_pattern % CC_PATTERN_SLOTS];
}

static void begin_cmd(cc_ui_t *ui, cc_cmd_kind_t kind, uint32_t track, uint32_t step, const char *verb)
{
	cc_cmd_info_t info;
	memset(&info, 0, sizeof info);
	info.kind = (uint8_t)kind;
	info.slot = ui->song.current_pattern;
	info.track = (uint8_t)track;
	info.step = (uint8_t)step;
	cc_history_default_label(&info, verb);
	cc_history_begin(&ui->song, &info);
}

void ui_toggle_step(cc_ui_t *ui, uint32_t track, uint32_t step)
{
	if (track >= CC_TRACKS || step >= CC_STEPS_MAX)
		return;
	begin_cmd(ui, CC_CMD_STEP, track, step, "Toggle");
	const bool on = cc_pattern_toggle(cur_pattern(ui), track, step);
	cc_history_commit(&ui->song);
	ui->step_flash[track][step] = 1.0f;
	ui_publish(ui);
	// Audition the hit when stopped, so editing is audible without running the transport.
	if (on && !ui->playing)
		cc_audio_audition((uint8_t)track, cc_track_info[track].root_note, 100);
}

void ui_set_step(cc_ui_t *ui, uint32_t track, uint32_t step, uint8_t velocity, int8_t pitch, const char *label)
{
	if (track >= CC_TRACKS || step >= CC_STEPS_MAX)
		return;
	begin_cmd(ui, CC_CMD_STEP, track, step, label);
	cc_step_t *s = &cur_pattern(ui)->steps[track][step];
	s->velocity = velocity;
	s->pitch = pitch;
	cc_history_commit(&ui->song);
	ui->step_flash[track][step] = 1.0f;
	ui_publish(ui);
}

static void apply_flash(cc_ui_t *ui, const cc_history_flash_t *f)
{
	if (f->whole_pattern || f->kind != CC_CMD_STEP) {
		ui_flash_all(ui);
	} else if (f->track < CC_TRACKS && f->step < CC_STEPS_MAX) {
		ui->step_flash[f->track][f->step] = 1.0f;
		ui->cursor_track = f->track;
		ui->cursor_step = f->step;
		ui->seq_page = f->step / CC_STEPS_PER_PAGE;
	}
}

bool ui_undo(cc_ui_t *ui)
{
	ui_end_edit(ui); // an edit in progress is committed first, so this undoes it
	const cc_cmd_info_t *top = cc_history_peek(0);
	char label[64];
	snprintf(label, sizeof label, "Undo: %s", top ? top->label : "");
	cc_history_flash_t f;
	memset(&f, 0, sizeof f);
	if (!cc_history_undo(&ui->song, &f)) {
		ui_set_status(ui, "Nothing to undo");
		return false;
	}
	apply_flash(ui, &f);
	ui_publish(ui);
	ui_set_status(ui, label);
	return true;
}

bool ui_redo(cc_ui_t *ui)
{
	ui_end_edit(ui);
	const cc_cmd_info_t *next = cc_history_peek_redo();
	char label[64];
	snprintf(label, sizeof label, "Redo: %s", next ? next->label : "");
	cc_history_flash_t f;
	memset(&f, 0, sizeof f);
	if (!cc_history_redo(&ui->song, &f)) {
		ui_set_status(ui, "Nothing to redo");
		return false;
	}
	apply_flash(ui, &f);
	ui_publish(ui);
	ui_set_status(ui, label);
	return true;
}

void ui_copy_paste(cc_ui_t *ui)
{
	char slot[4];
	cc_song_slot_name(ui->song.current_pattern, slot);
	char msg[48];
	if (!ui->paste_next || !ui->clipboard_valid) {
		ui->clipboard = *cur_pattern(ui);
		ui->clipboard_valid = true;
		ui->paste_next = true;
		snprintf(msg, sizeof msg, "Copied Pattern %s", slot);
	} else {
		begin_cmd(ui, CC_CMD_PATTERN, 0, 0, "Paste");
		cc_pattern_t *p = cur_pattern(ui);
		char name[sizeof p->name];
		memcpy(name, p->name, sizeof name);
		*p = ui->clipboard;
		memcpy(p->name, name, sizeof name); // a pasted pattern keeps its slot's name
		cc_history_commit(&ui->song);
		ui->paste_next = false;
		ui_flash_all(ui);
		ui_publish(ui);
		snprintf(msg, sizeof msg, "Pasted into Pattern %s", slot);
	}
	ui_set_status(ui, msg);
}

void ui_reset_track(cc_ui_t *ui)
{
	const uint32_t t = ui->cursor_track % CC_TRACKS;
	begin_cmd(ui, CC_CMD_PATTERN, t, 0, "Reset Track");
	cc_pattern_clear_track(cur_pattern(ui), t);
	cc_history_commit(&ui->song);
	for (uint32_t s = 0; s < CC_STEPS_MAX; s++)
		ui->step_flash[t][s] = 1.0f;
	ui_publish(ui);
	char msg[48];
	snprintf(msg, sizeof msg, "Reset %s", cc_track_info[t].label);
	ui_set_status(ui, msg);
}

void ui_reroll(cc_ui_t *ui)
{
	ui_end_edit(ui);
	begin_cmd(ui, CC_CMD_SONG, 0, 0, "Reroll Seed");
	// Entropy: frame time mixed with the current seed, so two rerolls never repeat.
	const uint64_t entropy = cc_hash64(ui->song.seed, (uint64_t)(ui->time * 1000.0f) + ui->song.version);
	cc_theory_reroll(&ui->song, entropy);
	cc_history_commit(&ui->song);
	ui_flash_all(ui);
	ui_publish(ui);
	char msg[48];
	snprintf(msg, sizeof msg, "New seed #%08X", (unsigned)(ui->song.seed & 0xFFFFFFFFu));
	ui_set_status(ui, msg);
}

void ui_panic(cc_ui_t *ui)
{
	cc_audio_panic();
	memset(&ui->live, 0, sizeof ui->live);
	memset(&ui->live_sent, 0, sizeof ui->live_sent);
	ui->playing = false;
	ui_set_status(ui, "Panic: all notes off");
}

void ui_play(cc_ui_t *ui, cc_play_mode_t mode, uint32_t start)
{
	cc_audio_play(mode, start);
	// Optimistic: the meter confirms within a block; the playhead shouldn't wait for it.
	ui->playing = true;
	ui->play_mode = (uint8_t)mode;
	ui->play_block = (uint16_t)(mode == CC_PLAY_SONG ? start : 0);
	ui->play_step = 0;
	ui->step_clock = 0.0f;
}

void ui_stop(cc_ui_t *ui)
{
	cc_audio_stop();
	ui->playing = false;
}

void ui_play_toggle(cc_ui_t *ui)
{
	if (ui->playing) {
		ui_stop(ui);
		return;
	}
	if (ui->view == CC_VIEW_ARRANGER)
		ui_play(ui, CC_PLAY_SONG, ui->arr_block);
	else
		ui_play(ui, CC_PLAY_PATTERN, ui->song.current_pattern);
}

bool cc_ui_quick_save(const cc_song_t *song, char *path_out, uint32_t path_size)
{
	// game:\Projects\<song name>.x360g, written synchronously by storage (one small file).
	const bool ok = cc_project_quick_save(song, path_out, path_size);
	if (!ok && path_size && !path_out[0])
		snprintf(path_out, path_size, "%s\\%s.x360g", CC_PROJECT_DIR, song->name[0] ? song->name : "Untitled");
	return ok;
}

// --- File I/O off Core 0 ---------------------------------------------------------------------------------

static ui_io_run_t g_io_run;
static ui_io_done_t g_io_done;
static bool g_io_active;
static bool g_io_async;
static uint32_t g_io_finished; // worker -> Core 0 (release / acquire)

static void io_job(void *ctx)
{
	(void)ctx;
	g_io_run();
	__atomic_store_n(&g_io_finished, 1u, __ATOMIC_RELEASE);
}

bool ui_io_busy(void)
{
	return g_io_active;
}

bool ui_io_on_worker(void)
{
	return g_io_async;
}

void ui_io_poll(cc_ui_t *ui)
{
	if (!g_io_active || !__atomic_load_n(&g_io_finished, __ATOMIC_ACQUIRE))
		return;
	g_io_active = false;
	g_io_async = false;
	g_io_done(ui);
}

bool ui_io_start(cc_ui_t *ui, ui_io_run_t run, ui_io_done_t done)
{
	if (g_io_active)
		return false;
	g_io_run = run;
	g_io_done = done;
	g_io_finished = 0;
	g_io_active = true;
	g_io_async = true;
	if (!cc_worker_submit(cc_storage_worker(), io_job, NULL)) {
		// No worker (start-up, host tests) or its queue is full: as before, right here.
		g_io_async = false;
		run();
		g_io_finished = 1;
	}
	ui_io_poll(ui);
	return true;
}

bool cc_blades_io_wait(cc_ui_t *ui, uint32_t timeout_ms)
{
	for (uint32_t waited = 0;; waited++) {
		ui_io_poll(ui);
		if (!g_io_active)
			return true;
		if (waited >= timeout_ms)
			return false;
		cc_thread_sleep_ms(1);
	}
}

void ui_switch_view(cc_ui_t *ui, cc_view_t view, cc_transition_t how)
{
	if (view == ui->view || (unsigned)view >= CC_VIEW_COUNT)
		return;
	ui_end_edit(ui); // the new screen won't see A's release
	// Pressed again mid-move: retarget. While the outgoing page still fills most of the screen it
	// stays the one leaving (the page passed through barely showed), so nothing snaps away.
	const bool early = ui->transition != CC_TRANS_NONE && ui->trans_t < 1.0f && cc_blade_ease(ui->trans_t) < 0.5f &&
		ui->prev_view != view;
	if (!early)
		ui->prev_view = ui->view;
	ui->view = view;
	ui->transition = how;
	ui->trans_t = how == CC_TRANS_NONE ? 1.0f : 0.0f;
}

void cc_blades_show(cc_ui_t *ui, cc_view_t view)
{
	ui->view = ui->prev_view = view;
	ui->transition = CC_TRANS_NONE;
	ui->trans_t = 1.0f;
}

// --- Init ------------------------------------------------------------------------------------------------

void cc_blades_init(cc_ui_t *ui)
{
	memset(ui, 0, sizeof *ui);
	ui->frame_dt = 1.0f / 60.0f;
	ui->view = ui->prev_view = CC_VIEW_SEQUENCER;
	ui->trans_t = 1.0f;
	ui->qm_sel = CC_QM_UNDO;
	ui->vault_cat = 2; // GAMES
	ui->crate_ctl = 3; // TRIM
	cc_song_init_default(&ui->song);
	cc_song_exchange_init(&ui->song);
	cc_history_init();
	ui->crate_focus = 0;
	ui->peak_hold_l = ui->peak_hold_r = 0.0f;
	ui->cursor_idle = 0.0f; // the cell cursor shows from the first frame (it dims when idle)
	ui->stretch_bpm = 0.0f;
	ui->song_x_held = -1.0f;
}

// The step grid of ui_concepts/01 (L = lime / normal, C = cyan / accent), so the preview screenshots
// line up cell for cell with the reference.
static const char *const k_ref_grid[CC_TRACKS] = {
	"L...LC..LC..L...", "..L.C.....L..C..", "L..C....L..C....", "L..CL..C...CL..C",
	"L...LC..L....C..", "L..CL..C...CL...", "L.C.L.C...C.L.C.", "L...LC..L...LC..",
};

// Finds the knob position whose value text the engine formats as `want` (the renders' readouts),
// else uses `fallback`. Screenshot state only.
static void demo_param(cc_song_t *s, uint32_t track, uint32_t idx, const char *want, float fallback)
{
	char buf[32];
	cc_track_t *tr = &s->tracks[track];
	for (int i = 0; i <= 2000; i++) {
		const float v = (float)i / 2000.0f;
		cc_engine_param_format(tr, track, idx, v, buf, sizeof buf);
		if (strcmp(buf, want) == 0) {
			tr->params[idx] = v;
			return;
		}
	}
	tr->params[idx] = fallback;
}

void cc_blades_demo_state(cc_ui_t *ui)
{
	{
		cc_song_t *s = &ui->song;
		static const char *const kick[10] = { "42%", "36 Hz", "820ms", "28%", "65%", "85ms", "18%", "74%", "90%", "180 Hz" };
		static const float kick_fb[10] = { 0.42f, 0.3f, 0.7f, 0.28f, 0.65f, 0.25f, 0.18f, 0.74f, 0.9f, 0.2f };
		for (uint32_t i = 0; i < 10; i++)
			demo_param(s, 0, i, kick[i], kick_fb[i]);
	}
	ui->demo = 1;
	cc_pattern_t *p = cur_pattern(ui);
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		for (uint32_t s = 0; s < CC_STEPS_PER_PAGE; s++) {
			const char c = k_ref_grid[t][s];
			p->steps[t][s].velocity = c == 'C' ? 127 : c == 'L' ? 100 : 0;
		}
	ui->song.seed = 0x8C42F19Eull;
	ui->song.energy = 0.74f;
	ui->song.master_filter = 0.62f;
	ui->song.master_resonance = 0.38f;
	ui->song.delay_mix = 0.45f;
	ui->song.sidechain_pump = 0.70f;
	ui->playing = true;
	ui->play_mode = CC_PLAY_PATTERN;
	ui->play_step = 5;
	ui->play_frac = 0.0f;
	ui->vu_l = 0.72f;
	ui->vu_r = 0.66f;
	ui->peak_hold_l = 0.80f;
	ui->peak_hold_r = 0.76f;
	static const float spec[CC_SPECTRUM_BARS] = {
		0.30f, 0.42f, 0.55f, 0.68f, 0.62f, 0.74f, 0.58f, 0.66f, 0.52f, 0.60f, 0.47f, 0.40f, 0.52f, 0.36f, 0.44f, 0.30f,
		0.38f, 0.26f, 0.33f, 0.22f, 0.28f, 0.18f, 0.24f, 0.15f, 0.20f, 0.12f, 0.16f, 0.10f, 0.12f, 0.08f, 0.10f, 0.06f,
	};
	memcpy(ui->spectrum, spec, sizeof spec);
	for (uint32_t i = 0; i < CC_TRACKS; i++)
		ui->track_level[i] = 0.35f + 0.08f * (float)((i * 5) % 7);
	for (uint32_t i = 0; i < CC_SCOPE_POINTS; i++) {
		const float u = (float)i / (float)CC_SCOPE_POINTS;
		ui->scope[i] = 0.55f * sinf(u * 6.2831853f * 3.0f) * (0.6f + 0.4f * cosf(u * 6.2831853f * 0.5f));
	}
	ui->dsp_load = 0.23f;
	ui->active_voices = 9;
	ui->cursor_idle = CURSOR_FADE_AFTER * 2.0f;
	ui->time = 2.0f;
	// The 05 chain: INTRO A1 (8), VERSE A2 (16), BUILD A3 (8), DROP B1 (16), CHORUS B2 (16).
	{
		static const uint8_t pat[5] = { 0, 1, 2, 16, 17 }, bars[5] = { 8, 16, 8, 16, 16 };
		static const float e[6] = { 0.20f, 0.36f, 0.52f, 0.62f, 0.88f, 0.88f };
		cc_song_t *s = &ui->song;
		s->chain_length = 5;
		for (uint32_t i = 0; i < 5; i++) {
			cc_chain_block_t *b = &s->chain[i];
			memset(b, 0, sizeof *b);
			b->pattern = pat[i];
			b->bars = bars[i];
			b->energy_start = e[i];
			b->energy_end = e[i + 1];
			b->filter_start = b->filter_end = 1.0f;
		}
	}
	// Selections as in the renders.
	ui->crate_game = 3;
	ui->crate_file = 3;
	ui->song_track = 3;
	ui->vault_cat = 2;
	ui->vault_sel = 2; // BioShock
	// Quick Menu history as in 10 / 11: 14 actions, the last a step toggle (light: Step 14 on the
	// kick, dark: Step 08). Each entry toggles step 64 of its track (beyond the 16-step demo pattern,
	// so the visible grid is untouched) because history only records commands that change the song.
	cc_history_init();
	static const struct {
		uint8_t track;
		const char *label;
	} k_hist[] = {
		{ 0, "Step 01 Toggle" }, { 1, "Step 05 Toggle" },
		{ 3, "Step 03 Toggle" }, { 0, "Kick Decay: 820ms" },
		{ 5, "Step 07 Toggle" }, { 6, "Step 10 Toggle" },
		{ 0, "Tempo: 124 BPM" }, { 2, "Step 13 Toggle" },
		{ 7, "Step 15 Toggle" }, { 5, "Bass Cutoff: 36%" },
		{ 4, "Step 09 Toggle" }, { 0, "Master Swing: 58%" },
		{ 0, "Pitch Env Tweak: +12" }, { 0, "Step 14 Toggle" },
	};
	const bool dark = cc_theme_target() == CC_THEME_DARK;
	for (uint32_t i = 0; i < sizeof k_hist / sizeof k_hist[0]; i++) {
		cc_cmd_info_t info;
		memset(&info, 0, sizeof info);
		info.kind = CC_CMD_STEP;
		info.slot = ui->song.current_pattern;
		info.track = k_hist[i].track;
		info.step = CC_STEPS_MAX - 1;
		snprintf(info.label, sizeof info.label, "%s", k_hist[i].label);
		if (dark && i + 1 == sizeof k_hist / sizeof k_hist[0])
			snprintf(info.label, sizeof info.label, "Step 08 Toggle");
		cc_history_begin(&ui->song, &info);
		cc_pattern_toggle(cur_pattern(ui), info.track, CC_STEPS_MAX - 1);
		cc_history_commit(&ui->song);
	}
}

// --- Input -----------------------------------------------------------------------------------------------

static float macro_step(float v, float delta)
{
	return cc_clamp01(v + delta);
}

static void shell_live(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	// LT mutes the cursor's track, RT forces a fill, both together stutter (RT depth sets the
	// repeat length 1/32 .. 1/8).
	// Only the Sequencer maps the triggers to live performance (its legend: "Mute / Fill"); the other
	// blades give them their own jobs (zoom, octave, add / delete bar, ...), as their legends show.
	const bool seq = ui->view == CC_VIEW_SEQUENCER && !ui->qm_open && !ui->vault_open;
	const bool lt = seq && cc_pad_held(pad, CC_BTN_LT), rt = seq && cc_pad_held(pad, CC_BTN_RT);
	cc_live_t l;
	memset(&l, 0, sizeof l);
	if (lt && rt) {
		l.stutter = (uint8_t)(1 + (uint32_t)(cc_clamp01((pad->rt - CC_TRIGGER_THRESHOLD) * 2.0f) * 3.0f + 0.5f));
	} else {
		if (lt)
			l.mute_mask = (uint8_t)(1u << (ui->cursor_track % CC_TRACKS));
		if (rt)
			l.fill = 1;
	}
	ui->live = l;
	if (memcmp(&l, &ui->live_sent, sizeof l) != 0) {
		if (cc_audio_set_live(&l))
			ui->live_sent = l;
	}
}

static void shell_sticks(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	const float dt = ui_rate_scale(ui) / 60.0f;
	cc_song_t *s = &ui->song;
	bool changed = false;
	// Left stick: filter cutoff (x) and resonance (y), unless A is held for a step edit.
	if (!ui->a_edit) {
		if (pad->ls.x != 0.0f) {
			s->master_filter = macro_step(s->master_filter, pad->ls.x * MACRO_RATE * dt);
			changed = true;
		}
		if (pad->ls.y != 0.0f) {
			s->master_resonance = macro_step(s->master_resonance, pad->ls.y * MACRO_RATE * dt);
			changed = true;
		}
	}
	// Right stick: delay mix (x) and sidechain pump (y).
	if (pad->rs.x != 0.0f) {
		s->delay_mix = macro_step(s->delay_mix, pad->rs.x * MACRO_RATE * dt);
		changed = true;
	}
	if (pad->rs.y != 0.0f) {
		s->sidechain_pump = macro_step(s->sidechain_pump, pad->rs.y * MACRO_RATE * dt);
		changed = true;
	}
	if (changed)
		ui_mark_dirty(ui);
}

static cc_view_t carousel_next(cc_view_t v, int dir)
{
	// LB / RB walk the six blades (the Synth Rack and Community Hub are sub-views reached with the
	// left stick click; from either, LB / RB continue from their parent blade).
	static const cc_view_t order[CC_BLADE_COUNT] = {
		CC_VIEW_SONG_PLAYER, CC_VIEW_SEQUENCER, CC_VIEW_DRUM_SYNTHS, CC_VIEW_CRATE_DIGGER, CC_VIEW_ARRANGER,
		CC_VIEW_COMMUNITY,
	};
	const int cur = (int)cc_view_blade(v);
	const int next = (cur + dir + CC_BLADE_COUNT) % CC_BLADE_COUNT;
	return order[next];
}

// D-pad auto-repeat by time: a press fires at once, a hold repeats after NAV_DELAY every NAV_RATE
// seconds, whatever the frame rate (the controller layer counts polls, so at 30 fps it halved).
#define NAV_DELAY 0.32f
#define NAV_RATE 0.065f

static uint32_t nav_repeat(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	static const uint32_t dirs[4] = { CC_BTN_DPAD_UP, CC_BTN_DPAD_DOWN, CC_BTN_DPAD_LEFT, CC_BTN_DPAD_RIGHT };
	const float dt = ui->frame_dt > 0.0f ? (ui->frame_dt < 0.1f ? ui->frame_dt : 0.1f) : 0.0f;
	uint32_t out = 0;
	for (uint32_t i = 0; i < 4; i++) {
		if (pad->pressed & dirs[i]) {
			ui->nav_held[i] = 0.0f;
			ui->nav_next[i] = NAV_DELAY;
			out |= dirs[i];
		} else if (pad->buttons & dirs[i]) {
			ui->nav_held[i] += dt;
			if (ui->nav_held[i] >= ui->nav_next[i]) {
				out |= dirs[i];
				ui->nav_next[i] += NAV_RATE;
				if (ui->nav_next[i] < ui->nav_held[i])
					ui->nav_next[i] = ui->nav_held[i] + NAV_RATE; // after a hitch: one pulse, not a burst
			}
		} else {
			ui->nav_held[i] = 0.0f;
		}
	}
	return out;
}

static void quit_input(cc_ui_t *ui, const cc_pad_state_t *pad, bool *quit);

static void qm_close(cc_ui_t *ui)
{
	qm_end_edit(ui);
	ui->qm_open = false;
	if (cc_ui_data()->extraction.active)
		ui->toast_hold = TOAST_LINGER;
}

bool cc_blades_input(cc_ui_t *ui, const cc_pad_state_t *in)
{
	if (!in)
		return false;
	// Every screen reads D-pad repeats from pad->repeat: replace the poll-counted ones with the timed.
	const uint32_t dpad = CC_BTN_DPAD_UP | CC_BTN_DPAD_DOWN | CC_BTN_DPAD_LEFT | CC_BTN_DPAD_RIGHT;
	cc_pad_state_t padv = *in;
	padv.repeat = (in->repeat & ~dpad) | nav_repeat(ui, in);
	const cc_pad_state_t *pad = &padv;

	// Save & Exit: leave once the Quick Save started from the exit dialog has finished.
	if (ui->quit_after_save) {
		ui_io_poll(ui);
		if (!ui_io_busy())
			return true;
		return false;
	}
	const bool back = cc_pad_held(pad, CC_BTN_BACK), start = cc_pad_held(pad, CC_BTN_START);
	// Back + Start together asks to exit (the song isn't saved automatically). While either is part of
	// the chord, its release opens nothing.
	if (back && start) {
		ui->chord_back = ui->chord_start = true;
		if ((pad->pressed & (CC_BTN_BACK | CC_BTN_START)) && !ui->quit_open) {
			ui_end_edit(ui);
			ui->quit_open = true;
			return false;
		}
	}
	// Back held + right-stick click toggles the perf HUD (perf_hud.h). Like Back + Start, Back's
	// release then opens nothing, and the click doesn't toggle play.
	ui->perf_hud_toggled = false;
	if (back && cc_pad_pressed(pad, CC_BTN_RS)) {
		ui->chord_back = true;
		ui->perf_hud_toggled = true;
		cc_perf_hud_toggle();
		return false;
	}
	if (pad->buttons & (CC_BTN_DPAD_UP | CC_BTN_DPAD_DOWN | CC_BTN_DPAD_LEFT | CC_BTN_DPAD_RIGHT | CC_BTN_A))
		ui->cursor_idle = 0.0f;
	// A is up and wasn't released this poll, yet an edit is still marked open: its release went
	// somewhere else (an overlay, another pad, a disconnect). Close it.
	if ((ui->a_edit || ui->edit_open) && !(pad->buttons & CC_BTN_A) && !(pad->released & CC_BTN_A))
		ui_end_edit(ui);

	const bool back_tap = (pad->released & CC_BTN_BACK) && !ui->chord_back;
	const bool start_tap = (pad->released & CC_BTN_START) && !ui->chord_start;
	if (!back)
		ui->chord_back = false;
	if (!start)
		ui->chord_start = false;

	// The exit dialog takes the pad before everything.
	if (ui->quit_open) {
		bool quit = false;
		quit_input(ui, pad, &quit);
		return quit;
	}
	// Modal dialogs take the pad before everything else (they handle B / A themselves).
	if (ui->ip_open) {
		ip_input(ui, pad);
		return false;
	}
	if (ui->meta_open) {
		meta_input(ui, pad);
		return false;
	}
	if (ui->pick_open) {
		pick_input(ui, pad);
		return false;
	}
	// Overlays take the pad first.
	if (ui->vault_open) {
		if (start_tap || back_tap || cc_pad_pressed(pad, CC_BTN_B))
			ui->vault_open = false; // "Return to Groovebox"
		else
			vault_input(ui, pad);
		return false;
	}
	if (ui->qm_open) {
		if (back_tap || cc_pad_pressed(pad, CC_BTN_B)) {
			qm_close(ui);
		} else if (cc_pad_pressed(pad, CC_BTN_RB) || cc_pad_pressed(pad, CC_BTN_LB)) {
			// The guide's legend: LB / RB switch blades (the menu closes over the new blade).
			const bool rb = cc_pad_pressed(pad, CC_BTN_RB);
			qm_close(ui);
			ui_switch_view(ui, carousel_next(ui->view, rb ? +1 : -1), rb ? CC_TRANS_SLIDE : CC_TRANS_SWEEP);
		} else {
			qm_input(ui, pad);
		}
		return false;
	}
	if (back_tap) {
		ui_end_edit(ui);
		ui->qm_open = true;
		ui->qm_sel = CC_QM_UNDO;
		ui->qm_scroll = 0;
		return false;
	}
	if (start_tap) {
		ui_end_edit(ui);
		ui->vault_open = true;
		return false;
	}

	// Blade navigation.
	if (cc_pad_pressed(pad, CC_BTN_RB))
		ui_switch_view(ui, carousel_next(ui->view, +1), CC_TRANS_SLIDE);
	else if (cc_pad_pressed(pad, CC_BTN_LB))
		ui_switch_view(ui, carousel_next(ui->view, -1), CC_TRANS_SWEEP);
	else if (cc_pad_pressed(pad, CC_BTN_LS)) {
		// Sub-views: Drum Synths <-> Synth Rack, Community feed <-> Producers hub.
		if (ui->view == CC_VIEW_DRUM_SYNTHS)
			ui_switch_view(ui, CC_VIEW_SYNTH_RACK, CC_TRANS_SLIDE);
		else if (ui->view == CC_VIEW_SYNTH_RACK)
			ui_switch_view(ui, CC_VIEW_DRUM_SYNTHS, CC_TRANS_SWEEP);
		else if (ui->view == CC_VIEW_COMMUNITY)
			ui_switch_view(ui, CC_VIEW_COMMUNITY_HUB, CC_TRANS_SLIDE);
		else if (ui->view == CC_VIEW_COMMUNITY_HUB)
			ui_switch_view(ui, CC_VIEW_COMMUNITY, CC_TRANS_SWEEP);
	}

	// Transport. On the Song Player the right stick previews the Chop Lab's slice once one is loaded
	// (its legend: "Preview Chop"); everywhere else it plays / pauses.
	if (cc_pad_pressed(pad, CC_BTN_RS) && !song_rs_preview(ui) && !crate_rs_preview(ui))
		ui_play_toggle(ui);
	if (cc_pad_pressed(pad, CC_BTN_B)) {
		const bool song = ui->view == CC_VIEW_SONG_PLAYER;
		if (song && ui->movie_mode) {
			ui->movie_mode = false; // leave the movie sampler for the Chop Lab
			ui_set_status(ui, "Movie Sampler closed");
		} else if (song && cc_ui_peers()->remote_playing()) {
			cc_ui_peers()->stop_remote(); // a peer stream or a local file playing in the Song Player
			ui_set_status(ui, "Playback stopped");
		} else if (ui->playing) {
			ui_stop(ui);
		} else if (ui->view == CC_VIEW_SYNTH_RACK) {
			ui_switch_view(ui, CC_VIEW_DRUM_SYNTHS, CC_TRANS_SWEEP);
		} else if (ui->view == CC_VIEW_COMMUNITY_HUB) {
			ui_switch_view(ui, CC_VIEW_COMMUNITY, CC_TRANS_SWEEP);
		} else if (ui->view != CC_VIEW_SEQUENCER) {
			ui_switch_view(ui, CC_VIEW_SEQUENCER, CC_TRANS_SWEEP);
		}
	}

	shell_live(ui, pad);
	scr_input(ui, pad);
	shell_sticks(ui, pad);
	return false;
}

// --- Exit dialog -----------------------------------------------------------------------------------------

static cc_song_t g_quit_song;
static char g_quit_path[96];
static bool g_quit_ok;

static void quit_save_job(void)
{
	g_quit_path[0] = 0;
	g_quit_ok = cc_ui_quick_save(&g_quit_song, g_quit_path, sizeof g_quit_path);
}

static void quit_save_done(cc_ui_t *ui)
{
	char msg[160];
	snprintf(msg, sizeof msg, g_quit_ok ? "Saved %s" : "Save failed (%s) - exiting anyway", g_quit_path);
	ui_set_status(ui, msg);
}

static void quit_input(cc_ui_t *ui, const cc_pad_state_t *pad, bool *quit)
{
	if (cc_pad_pressed(pad, CC_BTN_B) || cc_pad_pressed(pad, CC_BTN_START) || cc_pad_pressed(pad, CC_BTN_BACK)) {
		if (!cc_pad_held(pad, CC_BTN_BACK) || !cc_pad_held(pad, CC_BTN_START)) {
			ui->quit_open = false;
			ui_set_status(ui, "Exit cancelled");
			return;
		}
	}
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		*quit = true;
		return;
	}
	if (cc_pad_pressed(pad, CC_BTN_X)) {
		if (ui_io_busy()) {
			ui_set_status(ui, "Busy - a save or load is still running");
			return;
		}
		g_quit_song = ui->song;
		ui_set_status(ui, "Saving before exit...");
		ui->quit_after_save = true;
		ui_io_start(ui, quit_save_job, quit_save_done);
	}
}

static void quit_draw(const cc_ui_t *ui)
{
	const float x = 420, y = 245, w = 440, h = 200;
	ui_modal_frame(x, y, w, h, "EXIT COLDCHROMEBOX 360?");
	char line[96];
	snprintf(line, sizeof line, "Unsaved changes to %s", ui->song.name[0] ? ui->song.name : "this song");
	cc_r_push_clip(x + 16, y + 46, w - 32, 90);
	ui_label(CC_FONT_M16, x + 24, y + 56, line);
	ui_label(CC_FONT_M16, x + 24, y + 78, "will be lost.");
	ui_label(CC_FONT_R14, x + 24, y + 106, "Save & Exit writes them to game:\\Projects\\ first.");
	cc_r_pop_clip();
	w_divider(x + 16, y + h - 52, w - 32);
	static const ui_legend_t k_leg[] = {
		{ GLYPH_A, "Exit", 0, 0 }, { GLYPH_X, "Save & Exit", 0, 0 }, { GLYPH_B, "Cancel", 0, 0 },
	};
	w_legend_size(9.0f);
	ui_legend_run(k_leg, 3, x + 24, y + h - 24, 18, CC_FONT_R14, ui_ink(), ui_ink_shadow());
	w_legend_size(0);
}

// --- Update ----------------------------------------------------------------------------------------------

static float approach_lin(float v, float target, float rate)
{
	if (v < target)
		return v + rate > target ? target : v + rate;
	return v - rate < target ? target : v - rate;
}

void cc_blades_update(cc_ui_t *ui, float dt, const cc_audio_meter_t *meter)
{
	ui->time += dt;
	ui->cursor_idle += dt;
	ui_io_poll(ui); // a finished save / load / listing lands before this frame's screens
	const uint64_t data_t0 = cc_perf_now();
	cc_ui_data_tick(dt);
	ui_peers_tick();
	cc_perf_add(CC_PERF_DATA, cc_perf_now() - data_t0);
	ui_modals_update(ui, dt);
	ui_events_update(ui);
	scr_update(ui, dt);

	// Transitions and overlays.
	if (ui->transition != CC_TRANS_NONE) {
		const float dur = ui->transition == CC_TRANS_SLIDE ? CC_BLADE_SLIDE_SECONDS : CC_BLADE_SWEEP_SECONDS;
		ui->trans_t += dt / dur;
		if (ui->trans_t >= 1.0f) {
			ui->trans_t = 1.0f;
			ui->transition = CC_TRANS_NONE;
			ui->prev_view = ui->view;
		}
	}
	ui->qm_t = approach_lin(ui->qm_t, ui->qm_open ? 1.0f : 0.0f, dt / (ui->qm_open ? CC_QM_POP_SECONDS : CC_QM_CLOSE_SECONDS));
	ui->vault_t = approach_lin(ui->vault_t, ui->vault_open ? 1.0f : 0.0f,
		dt / (ui->vault_open ? CC_VAULT_SECONDS : CC_VAULT_CLOSE_SECONDS));
	const bool extracting = cc_ui_data()->extraction.active;
	if (ui->toast_hold > 0.0f)
		ui->toast_hold -= dt;
	// The extraction toast stays docked for as long as a rip runs (inside the Quick Menu its card
	// takes its place).
	const bool toast = extracting && !ui->qm_open;
	ui->toast_t = approach_lin(ui->toast_t, toast ? 1.0f : 0.0f, dt / CC_TOAST_SECONDS);
	if (ui->status_t > 0.0f)
		ui->status_t -= dt;
	ui->beat_pulse = ui->beat_pulse > 0.0f ? fmaxf(0.0f, ui->beat_pulse - dt * 3.0f) : 0.0f;

	for (uint32_t t = 0; t < CC_TRACKS; t++)
		for (uint32_t s = 0; s < CC_STEPS_MAX; s++)
			if (ui->step_flash[t][s] > 0.0f)
				ui->step_flash[t][s] = fmaxf(0.0f, ui->step_flash[t][s] - dt / CC_FLASH_SECONDS);

	// Meters: fast attack, slow release, peak hold that falls after a moment.
	if (meter) {
		const cc_transport_t *tr = &meter->transport;
		ui->playing = tr->playing != 0;
		ui->play_mode = tr->mode;
		if (tr->step != ui->play_step) {
			ui->play_step = tr->step;
			ui->step_clock = 0.0f;
			if ((tr->step & 3u) == 0)
				ui->beat_pulse = 1.0f;
		}
		ui->play_bar = tr->bar;
		ui->play_block = tr->chain_block;
		const float l = meter->peak_l, r = meter->peak_r;
		ui->vu_l = l > ui->vu_l ? l : cc_approach(ui->vu_l, l, dt, 0.18f);
		ui->vu_r = r > ui->vu_r ? r : cc_approach(ui->vu_r, r, dt, 0.18f);
		for (uint32_t i = 0; i < CC_TRACKS; i++) {
			const float v = meter->track_peak[i];
			ui->track_level[i] = v > ui->track_level[i] ? v : cc_approach(ui->track_level[i], v, dt, 0.2f);
		}
		for (uint32_t i = 0; i < CC_SPECTRUM_BARS && i < CC_AUDIO_SPECTRUM_BANDS; i++) {
			const float v = meter->spectrum[i];
			ui->spectrum[i] = v > ui->spectrum[i] ? v : cc_approach(ui->spectrum[i], v, dt, 0.12f);
		}
		for (uint32_t i = 0; i < CC_SCOPE_POINTS && i < CC_AUDIO_SCOPE_POINTS; i++)
			ui->scope[i] = 0.5f * (meter->scope_l[i] + meter->scope_r[i]);
		ui->dsp_load = meter->dsp_load;
		ui->underruns = meter->driver_silent;
		ui->active_voices = meter->active_voices;
	} else if (!ui->demo) {
		ui->vu_l = cc_approach(ui->vu_l, 0.0f, dt, 0.25f);
		ui->vu_r = cc_approach(ui->vu_r, 0.0f, dt, 0.25f);
	}
	ui->peak_hold_l = ui->vu_l >= ui->peak_hold_l ? ui->vu_l : fmaxf(ui->vu_l, ui->peak_hold_l - dt * 0.35f);
	ui->peak_hold_r = ui->vu_r >= ui->peak_hold_r ? ui->vu_r : fmaxf(ui->vu_r, ui->peak_hold_r - dt * 0.35f);

	// Smooth playhead: fraction of the current 16th elapsed.
	ui->step_clock += dt;
	const float step_s = 15.0f / (ui->song.bpm > 1.0f ? ui->song.bpm : 120.0f);
	ui->play_frac = ui->playing ? cc_clamp01(ui->step_clock / step_s) : 0.0f;

	// Rate-limited publish for the stick macros.
	ui->publish_timer += dt;
	if (ui->song_dirty && ui->publish_timer >= PUBLISH_INTERVAL)
		ui_publish(ui);
}

// --- Draw ------------------------------------------------------------------------------------------------

static void draw_content(const cc_ui_t *ui, cc_view_t v)
{
	switch (v) {
	case CC_VIEW_SONG_PLAYER:
		scr_song_draw(ui, true);
		break;
	case CC_VIEW_SEQUENCER:
		scr_sequencer_draw(ui, true);
		break;
	case CC_VIEW_DRUM_SYNTHS:
		scr_drums_draw(ui, true);
		break;
	case CC_VIEW_SYNTH_RACK:
		scr_synth_draw(ui, true);
		break;
	case CC_VIEW_CRATE_DIGGER:
		scr_crate_draw(ui, true);
		break;
	case CC_VIEW_ARRANGER:
		scr_arranger_draw(ui, true);
		break;
	case CC_VIEW_COMMUNITY:
		scr_community_draw(ui, true);
		break;
	default:
		scr_hub_draw(ui, true);
		break;
	}
}

static void draw_page(const cc_ui_t *ui, cc_view_t v)
{
	draw_content(ui, v);
	scr_header_draw(ui, v);
}

// The LB sweep's glossy chrome blade (a tall slanted band with a bright core and soft edges).
static void draw_sweep_band(float x)
{
	const float slant = 90.0f, w = 70.0f;
	const float xy[8] = { x - w + slant, -10, x + w + slant, -10, x + w - slant, 730, x - w - slant, 730 };
	const cc_theme_t *t = cc_theme();
	cc_grad_t g = cc_grad3(cc_color_alpha(t->chrome_top, 0.0f), 0.45f, cc_color_alpha(rgb(0xFFFFFF), 0.92f),
		cc_color_alpha(t->chrome_bottom, 0.0f));
	cc_grad_add(&g, 0.3f, cc_color_alpha(t->chrome_bottom, 0.65f));
	cc_grad_add(&g, 0.6f, cc_color_alpha(t->chrome_top, 0.8f));
	cc_r_poly(xy, 4, &g, x - w, 0, x + w, 0, 6.0f);
}

// Draw phases for the perf breakdown (perf_hud.h): each mark closes the phase that ran since the
// previous one.
static uint64_t g_mark;

static void phase_mark(cc_perf_phase_t phase)
{
	const uint64_t now = cc_perf_now();
	cc_perf_add(phase, now - g_mark);
	g_mark = now;
}

static void draw_overlays(const cc_ui_t *ui)
{
	if (ui->vault_t > 0.0f)
		vault_draw(ui);
	if (ui->qm_t > 0.0f)
		qm_draw(ui);
	if (ui->toast_t > 0.0f)
		toast_draw(ui);
	cc_r_reset_layer();
	ui_modals_draw(ui);
	if (ui->quit_open)
		quit_draw(ui);
	if (ui->status_t > 0.0f && ui->status[0])
		status_draw(ui);
	cc_perf_hud_draw();
	phase_mark(CC_PERF_OVERLAY);
}

void cc_blades_draw(const cc_ui_t *ui)
{
	g_mark = cc_perf_now();
	// A fully open Media Vault covers the screen: skip the page under it.
	if (ui->vault_t >= 1.0f && ui->qm_t <= 0.0f) {
		draw_overlays(ui);
		return;
	}

	const bool moving = ui->transition != CC_TRANS_NONE && ui->trans_t < 1.0f && ui->prev_view != ui->view;
	const float e = moving ? cc_blade_ease(ui->trans_t) : 1.0f;

	// Backdrop (crossfaded when the two pages use different ones).
	const ui_bg_t bg = scr_backdrop(ui->view);
	w_backdrop(bg, ui->time);
	if (moving && scr_backdrop(ui->prev_view) != bg) {
		cc_r_set_alpha(1.0f - e);
		w_backdrop(scr_backdrop(ui->prev_view), ui->time);
		cc_r_set_alpha(1.0f);
	}
	phase_mark(CC_PERF_BACKDROP);

	// The tab fan sits under the pages: the header plates overlap its top (ui_concepts/01).
	ui_tabs_draw(ui);
	phase_mark(CC_PERF_TABS);

	// Quick Menu: the page zooms toward the viewer and dims behind the menu (ui_concepts/11: x1.36
	// about (560, 352), cells line up with the render; 10: a gentler x1.1).
	const float q = cc_ease_out_cubic(cc_clamp01(ui->qm_t));
	if (!moving && q > 0.0f) {
		const float d = ui_dark();
		const float s = 1.0f + q * cc_lerpf(0.10f, 0.36f, d);
		const float pvx = cc_lerpf(133.0f, 560.0f, d), pvy = cc_lerpf(427.0f, 352.0f, d);
		// Neither render shows the page header above the grid; 11 also cuts the macro strip.
		const float top = cc_lerpf(165.0f, 112.0f, d), bottom = cc_lerpf(720.0f, 640.0f, d);
		const float left = cc_lerpf(300.0f, 246.0f, d);
		cc_r_push_clip(left, top, CC_SCREEN_W - left, bottom - top);
		cc_r_set_layer_scaled(pvx, pvy, s, 0.0f, 0.0f, 1.0f);
		draw_page(ui, ui->view);
		cc_r_reset_layer();
		cc_r_pop_clip();
		cc_r_rect(left, 0, CC_SCREEN_W - left, CC_SCREEN_H, rgba(0x000000, q * cc_lerpf(0.34f, 0.38f, d)));
	} else if (!moving) {
		draw_page(ui, ui->view);
	} else if (ui->transition == CC_TRANS_SLIDE) {
		// Old page leaves left, new page arrives from ~700 px right (video 01, frames 62-84).
		cc_r_set_layer(-760.0f * e, 0.0f, 1.0f - e);
		draw_page(ui, ui->prev_view);
		cc_r_set_layer(700.0f * (1.0f - e), 0.0f, cc_clamp01(e * 1.6f));
		draw_page(ui, ui->view);
		cc_r_reset_layer();
	} else {
		// LB: the chrome band crosses left to right; the new page is revealed behind it.
		const float bx = -200.0f + e * 1700.0f;
		cc_r_push_clip(bx, 0, CC_SCREEN_W + 400, CC_SCREEN_H);
		draw_page(ui, ui->prev_view);
		cc_r_pop_clip();
		cc_r_push_clip(-400, 0, bx + 400, CC_SCREEN_H);
		draw_page(ui, ui->view);
		cc_r_pop_clip();
		draw_sweep_band(bx);
	}
	phase_mark(CC_PERF_PAGE);

	// Footer: legends crossfade between pages.
	if (moving) {
		cc_r_set_alpha(1.0f - e);
		scr_footer_draw(ui, ui->prev_view);
		cc_r_set_alpha(e);
		scr_footer_draw(ui, ui->view);
		cc_r_set_alpha(1.0f);
	} else if (q > 0.0f) {
		cc_r_set_alpha(1.0f - q);
		scr_footer_draw(ui, ui->view);
		cc_r_set_alpha(1.0f);
	} else {
		scr_footer_draw(ui, ui->view);
	}
	phase_mark(CC_PERF_FOOTER);
	draw_overlays(ui);
}
