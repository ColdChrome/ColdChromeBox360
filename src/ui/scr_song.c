// ColdChromeBox360 - Song Player / Ripper blade (ui_blades), ui_concepts/03_SONG_PLAYER_RIPPER_BLADE.png.
//
// The reactive 3D visualizer, the disc rip & playlist, and the Time Stretch & Chop Lab. The disc
// ripper (Phase 5) and the stretch engine bind through cc_ui_data(); the visualizer is live from the
// audio meter now.
#include <stdio.h>
#include <string.h>

#include "../sequencer/history.h"
#include "../storage/chop.h"
#include "../storage/crate_digger.h"
#include "../storage/disc_ripper.h"
#include "../storage/movie_player.h"
#include "../storage/peer_media.h"
#include "../storage/sample_mem.h"
#include "ui_internal.h"

enum {
	TRACK_ROWS = 5,
};

static uint32_t list_first(uint32_t sel)
{
	return sel >= TRACK_ROWS ? sel - (TRACK_ROWS - 1) : 0;
}

static void movie_bounce(cc_ui_t *ui)
{
	cc_movie_t *m = cc_movie();
	char msg[96];
	const uint32_t slot = cc_slot_find_free(0);
	if (!m->frames || slot >= CC_CRATE_PREVIEW_SLOT) {
		ui_set_status(ui, m->frames ? "Movie bounce: no free sampler slot" : "Movie bounce: nothing loaded");
		return;
	}
	if (!cc_movie_bounce(m, slot)) {
		cc_fmt(msg, sizeof msg, "Movie bounce failed: %s", m->message[0] ? m->message : "set IN and OUT first");
		ui_set_status(ui, msg);
		return;
	}
	const uint32_t track = ui->cursor_track % CC_TRACKS;
	cc_cmd_info_t info;
	memset(&info, 0, sizeof info);
	info.kind = CC_CMD_SONG;
	snprintf(info.label, sizeof info.label, "Movie Slice %s", cc_track_info[track].label + 4);
	cc_history_begin(&ui->song, &info);
	const bool assigned = cc_lab_assign(&ui->song, track, slot, false);
	cc_history_commit(&ui->song);
	ui_publish(ui);
	if (assigned)
		snprintf(msg, sizeof msg, "IN-OUT bounced to slot %u on %s", (unsigned)slot, cc_track_info[track].label);
	else
		snprintf(msg, sizeof msg, "IN-OUT bounced to slot %u (assign it from a drum track 01-05)", (unsigned)slot);
	ui_set_status(ui, msg);
}

static void movie_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	cc_movie_t *m = cc_movie();
	// LT reverse, RT forward: analog, squared, up to 4x (movie_player.h).
	cc_movie_triggers(m, pad->lt, pad->rt);
	if (pad->repeat & CC_BTN_DPAD_LEFT)
		cc_movie_step(m, -1);
	if (pad->repeat & CC_BTN_DPAD_RIGHT)
		cc_movie_step(m, +1);
	if (cc_pad_pressed(pad, CC_BTN_X)) {
		cc_movie_mark_in(m);
		ui_set_status(ui, "Movie Sampler: IN marked");
	}
	if (cc_pad_pressed(pad, CC_BTN_Y)) {
		cc_movie_mark_out(m);
		ui_set_status(ui, "Movie Sampler: OUT marked");
	}
	if (cc_pad_pressed(pad, CC_BTN_A))
		movie_bounce(ui);
}

static void net_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	const ui_peer_ref_t *refs;
	const uint32_t n = ui_peer_items(CC_SHARE_MUSIC, &refs);
	if (cc_pad_pressed(pad, CC_BTN_Y)) {
		ui_ip_open(ui);
		return;
	}
	if (!n)
		return;
	if (pad->repeat & CC_BTN_DPAD_DOWN)
		ui->song_net_sel = (ui->song_net_sel + 1) % n;
	if (pad->repeat & CC_BTN_DPAD_UP)
		ui->song_net_sel = (ui->song_net_sel + n - 1) % n;
	const ui_peer_ref_t r = refs[ui->song_net_sel % n];
	const cc_ui_peer_source_t *src = cc_ui_peers();
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		const cc_peer_item_t *it = ui_peer_item(r);
		char where[48], msg[128];
		ui_peer_where(r.slot, where, sizeof where);
		if (src->remote_playing()) {
			src->stop_remote();
			ui_set_status(ui, "Stream stopped");
		} else if (it && (it->track_count ? src->open_remote(r.slot, it->id) : src->play_remote(r.slot, it->id))) {
			cc_fmt(msg, sizeof msg, "%s %s from %s", it->track_count ? "Opening album" : "Streaming", it->title, where);
			ui_set_status(ui, msg);
		} else {
			cc_fmt(msg, sizeof msg, "Can't stream %s from %s right now", it ? it->title : "item", where);
			ui_set_status(ui, msg);
		}
	}
	if (cc_pad_pressed(pad, CC_BTN_X))
		ui_peer_save(ui, r);
}


// --- Song Player actions ----------------------------------------------------------------------------

// A on the playlist: a DVD's VIDEO_TS / .VOB opens the movie sampler, a .wav plays (and loads into
// the Chop Lab), a ripped folder opens in the Crate Digger; anything else plays / pauses the groove.
static void song_play_entry(cc_ui_t *ui, const cc_disc_info_t *disc, const cc_disc_entry_t *e)
{
	const cc_ui_peer_source_t *src = cc_ui_peers();
	char path[CC_PATH_MAX], msg[160];
	if (src->remote_playing()) {
		src->stop_remote();
		ui_set_status(ui, "Playback stopped");
		return;
	}
	if (!e) {
		ui_play_toggle(ui);
		return;
	}
	const char *root = disc->mounted ? "dvd:\\" : CC_RIP_DEFAULT_DEST;
	cc_path_join(path, sizeof path, root, e->name);
	if (disc->mounted && (cc_str_ieq(e->name, "VIDEO_TS") || cc_path_has_ext(e->name, ".vob"))) {
		if (e->is_dir)
			cc_path_join(path, sizeof path, "dvd:\\VIDEO_TS", "VTS_01_1.VOB");
		ui_open_movie(ui, path, disc->label[0] ? disc->label : "DVD");
	} else if (!e->is_dir && cc_path_has_ext(e->name, ".wav")) {
		if (cc_storage_play_media(path, e->name)) {
			(void)cc_crate_load_path_named(path, 0, e->name); // the Chop Lab follows the playing track
			snprintf(msg, sizeof msg, "Playing %s  (B: Stop)", e->name);
		} else {
			snprintf(msg, sizeof msg, "Can't play %s", e->name);
		}
		ui_set_status(ui, msg);
	} else if (e->is_dir) {
		if (cc_crate_browse(path)) {
			snprintf(msg, sizeof msg, "Opened %s in the Crate Digger", e->name);
			ui_switch_view(ui, CC_VIEW_CRATE_DIGGER, CC_TRANS_SWEEP);
			ui->crate_focus = 1;
			ui->crate_file = 0;
		} else {
			snprintf(msg, sizeof msg, "Can't open %s right now (busy)", e->name);
		}
		ui_set_status(ui, msg);
	} else {
		snprintf(msg, sizeof msg, "Can't play %s here (WAV only in this build)", e->name);
		ui_set_status(ui, msg);
	}
}

static bool lab_usable(cc_ui_t *ui, const char *what)
{
	char msg[128];
	if (!cc_crate_lab_ready()) {
		snprintf(msg, sizeof msg, "%s: no sample in the Chop Lab - A on a .wav here or in the Crate Digger", what);
		ui_set_status(ui, msg);
		return false;
	}
	if (cc_crate_busy()) {
		snprintf(msg, sizeof msg, "%s: busy - the Chop Lab is still working", what);
		ui_set_status(ui, msg);
		return false;
	}
	return true;
}

// The region chopping works over (the sample's trim when the first chop happened).
static const int16_t *g_chop_src;
static uint32_t g_chop_lo, g_chop_hi;

// Y: Chop & Slice, alternating transient detection and the 16th-note grid.
static void lab_chop(cc_ui_t *ui)
{
	if (!lab_usable(ui, "Chop & Slice"))
		return;
	cc_chop_lab_t *lab = cc_crate_lab();
	if (g_chop_src != lab->src || lab->slice_count == 0) {
		g_chop_src = lab->src;
		g_chop_lo = lab->start;
		g_chop_hi = lab->end;
	}
	cc_lab_set_region(lab, g_chop_lo, g_chop_hi);
	char msg[128];
	uint32_t n;
	if (ui->chop_mode % 2 == 0) {
		n = cc_lab_chop_transients(lab, 0.5f);
		snprintf(msg, sizeof msg, n ? "Chop & Slice: %u transient slices (D-pad: pick, RS: preview)" : "Chop & Slice: no transients found",
			(unsigned)n);
	} else {
		n = cc_lab_chop_grid(lab, 0.0f, 16, true);
		snprintf(msg, sizeof msg, n ? "Chop & Slice: %u slices on the 16th grid (D-pad: pick, RS: preview)" : "Chop & Slice: region too short",
			(unsigned)n);
	}
	ui->chop_mode++;
	if (n)
		cc_lab_select_slice(lab, 0);
	ui_set_status(ui, msg);
}

static void lab_pick(cc_ui_t *ui, int dir)
{
	if (!cc_crate_lab_ready() || cc_crate_busy())
		return;
	cc_chop_lab_t *lab = cc_crate_lab();
	if (!lab->slice_count) {
		ui_set_status(ui, "No slices yet: Y Chop & Slice");
		return;
	}
	const uint32_t n = lab->slice_count;
	cc_lab_select_slice(lab, (lab->selected + n + (uint32_t)(dir > 0 ? 1 : n - 1)) % n);
	char msg[64];
	snprintf(msg, sizeof msg, "Chop %u of %u selected", (unsigned)(lab->selected + 1), (unsigned)n);
	ui_set_status(ui, msg);
}

// LT / RT: the stretch target in 1 BPM steps (the first press starts from the song's tempo).
static void lab_stretch_step(cc_ui_t *ui, int dir)
{
	if (!lab_usable(ui, "Time Stretch"))
		return;
	if (ui->stretch_bpm < 40.0f)
		ui->stretch_bpm = (float)(int)(ui->song.bpm + 0.5f);
	else
		ui->stretch_bpm += (float)dir;
	ui->stretch_bpm = ui->stretch_bpm < 40.0f ? 40.0f : ui->stretch_bpm > 300.0f ? 300.0f : ui->stretch_bpm;
	ui->stretch_due = 0.6f;
	const cc_chop_lab_t *lab = cc_crate_lab();
	char msg[96];
	if (lab->source_bpm > 1.0f)
		snprintf(msg, sizeof msg, "Time Stretch: %.0f BPM -> %.0f BPM", (double)lab->source_bpm, (double)ui->stretch_bpm);
	else
		snprintf(msg, sizeof msg, "Time Stretch target: %.0f BPM", (double)ui->stretch_bpm);
	ui_set_status(ui, msg);
}

void song_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	// LS: the rip panel switches between the disc / playlist and the NETWORK PEERS' shared music.
	if (cc_pad_pressed(pad, CC_BTN_LS)) {
		ui->song_net = !ui->song_net;
		if (ui->song_net)
			ui_peers_refresh_all();
		ui_set_status(ui, ui->song_net ? "Song Player: NETWORK PEERS music" : "Song Player: CD / DVD rip & playlist");
	}
	if (ui->movie_mode) {
		movie_input(ui, pad);
		return;
	}
	if (ui->song_net) {
		net_input(ui, pad);
		return;
	}
	const cc_ui_data_t *d = cc_ui_data();
	const uint32_t n = d->cd_track_count ? d->cd_track_count : 1;
	if (pad->repeat & CC_BTN_DPAD_DOWN)
		ui->song_track = (ui->song_track + 1) % n;
	if (pad->repeat & CC_BTN_DPAD_UP)
		ui->song_track = (ui->song_track + n - 1) % n;
	const cc_disc_info_t *disc = cc_ripper_disc();
	const uint32_t sel = ui->song_track % n;
	const cc_disc_entry_t *e = sel < disc->entry_count && sel < CC_RIP_LISTED && d->cd_track_count ? &disc->entries[sel] : NULL;
	char msg[160];
	if (cc_pad_pressed(pad, CC_BTN_A))
		song_play_entry(ui, disc, e);
	// Chop Lab: D-pad left / right pick a slice, Y chops, LT / RT set the time-stretch target.
	if (pad->repeat & CC_BTN_DPAD_RIGHT)
		lab_pick(ui, +1);
	if (pad->repeat & CC_BTN_DPAD_LEFT)
		lab_pick(ui, -1);
	if (cc_pad_pressed(pad, CC_BTN_Y))
		lab_chop(ui);
	if (cc_pad_pressed(pad, CC_BTN_RT))
		lab_stretch_step(ui, +1);
	if (cc_pad_pressed(pad, CC_BTN_LT))
		lab_stretch_step(ui, -1);
	// X: a tap rips the selected entry, a hold (0.6 s) the entire disc.
	const float dt = ui->frame_dt > 0.0f && ui->frame_dt < 0.1f ? ui->frame_dt : 0.0f;
	bool rip_whole = false, rip_one = false;
	if (pad->buttons & CC_BTN_X) {
		if (cc_pad_pressed(pad, CC_BTN_X)) {
			ui->song_x_held = 0.0f;
			ui->song_x_fired = false;
		} else {
			ui->song_x_held += dt;
		}
		if (!ui->song_x_fired && ui->song_x_held >= 0.6f) {
			ui->song_x_fired = true;
			rip_whole = true;
		}
	} else if (ui->song_x_held >= 0.0f) {
		if (!ui->song_x_fired)
			rip_one = true;
		ui->song_x_held = -1.0f;
	}
	if (rip_one || rip_whole) {
		if (cc_ripper_active()) {
			ui_set_status(ui, "A rip is running - Back: Pause / Cancel on the extraction card");
		} else if (!disc->mounted) {
			snprintf(msg, sizeof msg, "Nothing to rip: no disc in the tray (Audio CDs need raw drive access, not in this build)");
			ui_set_status(ui, msg);
		} else if (rip_one && e && e->is_dir) {
			char src[CC_PATH_MAX];
			cc_path_join(src, sizeof src, "dvd:\\", e->name);
			const bool ok = cc_ripper_start_folder(src, CC_RIP_DEFAULT_DEST, e->name, disc->kind_name);
			snprintf(msg, sizeof msg, ok ? "Ripping %s to HDD1:\\Samples\\Ripped\\" : "Couldn't start ripping %s", e->name);
			ui_set_status(ui, msg);
		} else {
			// Single files rip with their disc (file-level copy of the whole disc).
			const bool ok = cc_ripper_start_disc(CC_RIP_DEFAULT_DEST);
			snprintf(msg, sizeof msg, ok ? "Ripping entire disc %s to HDD1:\\Samples\\Ripped\\" : "Couldn't start ripping %s",
				disc->label[0] ? disc->label : "disc");
			ui_set_status(ui, msg);
		}
	}
}

bool song_rs_preview(cc_ui_t *ui)
{
	if (ui->view != CC_VIEW_SONG_PLAYER || ui->movie_mode || ui->song_net || !cc_crate_lab_ready())
		return false;
	char msg[128];
	if (cc_crate_busy()) {
		ui_set_status(ui, "Busy - the Chop Lab is still working");
	} else if (cc_crate_preview()) {
		const cc_chop_lab_t *lab = cc_crate_lab();
		if (lab->slice_count)
			snprintf(msg, sizeof msg, "Preview Chop %u of %u: %s", (unsigned)(lab->selected + 1), (unsigned)lab->slice_count, lab->name);
		else
			snprintf(msg, sizeof msg, "Preview: %s", lab->name);
		ui_set_status(ui, msg);
	} else {
		ui_set_status(ui, "Couldn't preview the chop");
	}
	return true;
}

void song_update(cc_ui_t *ui, float dt)
{
	// The movie sampler's scrub audio is rendered by storage (cc_storage_movie_monitor) into the
	// engine's stream input while the sampler is on screen.
	static bool monitoring;
	const bool want = ui->movie_mode && ui->view == CC_VIEW_SONG_PLAYER && !ui->demo;
	if (want != monitoring) {
		monitoring = want;
		cc_storage_movie_monitor(want);
	}
	// Time stretch: rendered on the worker once the target stops changing.
	if (ui->stretch_due > 0.0f) {
		ui->stretch_due -= dt;
		if (ui->stretch_due <= 0.0f) {
			if (cc_crate_busy()) {
				ui->stretch_due = 0.1f; // try again next frames
			} else {
				char msg[128];
				const bool ok = cc_crate_stretch(ui->stretch_bpm);
				snprintf(msg, sizeof msg, ok ? "Time Stretch: rendering %.0f BPM (pitch-locked)" : "Time Stretch to %.0f BPM failed (region too long)",
					(double)ui->stretch_bpm);
				ui_set_status(ui, msg);
			}
		}
	}
}

static void info_pair(float x, float y, const char *label, const char *value)
{
	const float w = cc_txt_sh(CC_FONT_M14, x, y, rgb(0xC9D4DB), rgba(0x000000, 0.5f), label);
	cc_txt_sh(CC_FONT_B14, x + w + 4, y, rgb(0xFFFFFF), rgba(0x000000, 0.5f), value);
}

// NETWORK PEERS // MUSIC: the peers' shared albums and tracks in the playlist's style.
static void net_panel(const cc_ui_t *ui)
{
	const cc_color_t ink = rgb(0xF4F7F9), sh = rgba(0x000000, 0.5f), dim = rgb(0x9AA8B2);
	char buf[128];
	ui_label(CC_FONT_B18, 322, 400, "NETWORK PEERS // MUSIC");
	ui_peer_toggle_hint(738, 409, true, "Disc & Playlist", false);
	const cc_peer_view_t *v = ui_peer_view();
	cc_r_rect(309, 419, 437, 26, rgba(0x1A2228, 0.55f));
	if (v->online)
		snprintf(buf, sizeof buf, "%u console%s found  \xE2\x80\xA2  ME: %s @ %s", (unsigned)v->peer_count,
			v->peer_count == 1 ? "" : "s", v->my_handle[0] ? v->my_handle : "THIS CONSOLE", v->my_ip_text);
	else
		snprintf(buf, sizeof buf, "NETWORK OFFLINE");
	cc_txt_sh(CC_FONT_M14, 322, 429, rgb(0xF0F4F6), sh, buf);
	cc_r_rect(309, 446, 437, 122, rgba(0x2A3640, 0.65f));
	const ui_peer_ref_t *refs;
	const uint32_t n = ui_peer_items(CC_SHARE_MUSIC, &refs);
	if (n == 0) {
		ui_peer_empty(527, 500, CC_SHARE_MUSIC, true);
	} else {
		const uint32_t sel = ui->song_net_sel % n;
		const uint32_t first = list_first(sel);
		cc_r_push_clip(309, 446, 437, 122);
		for (uint32_t i = first; i < n && i < first + TRACK_ROWS; i++) {
			const float y = 455 + (float)(i - first) * 21.5f;
			const cc_peer_item_t *it = ui_peer_item(refs[i]);
			if (!it)
				continue;
			if (i == sel) {
				cc_r_rrect(316, y - 6, 424, 23, 4, rgba(0x4E7A90, 0.85f), rgba(0x3A6074, 0.85f));
				cc_r_rrect_stroke(316, y - 6, 424, 23, 4, 1.0f, rgba(0x8ED8F0, 0.5f));
			}
			w_cover(322, y - 3, 15, 15, it->art_seed, it->art_color);
			const cc_peer_info_t *p = ui_peer_info(refs[i].slot);
			const char *handle = p && p->handle[0] ? p->handle : "PEER";
			const float hw = cc_text_width(CC_FONT_M12, 0, handle);
			char t[32] = "";
			if (it->track_count)
				snprintf(t, sizeof t, " [%u tracks]", (unsigned)it->track_count);
			else if (it->duration_ms)
				snprintf(t, sizeof t, " [%u:%02u]", (unsigned)(it->duration_ms / 60000u), (unsigned)(it->duration_ms / 1000u % 60u));
			snprintf(buf, sizeof buf, "%s%s%s%s", it->title, it->artist[0] ? " - " : "", it->artist, t);
			cc_r_push_clip(340, y - 6, 390 - hw - 10, 23);
			cc_txt_sh(CC_FONT_M14, 344, y, ink, sh, buf);
			cc_r_pop_clip();
			cc_txt_al(CC_FONT_M12, 734, y + 1, i == sel ? rgb(0xD8F0FA) : dim, CC_ALIGN_RIGHT, handle);
		}
		cc_r_pop_clip();
	}
	// Activity: Save to Local HDD progress, or the stream.
	const float f = ui_peer_activity(buf, sizeof buf);
	if (!buf[0])
		snprintf(buf, sizeof buf, "SHARE MY LIBRARY ON LAN: %s", cc_ui_peers()->share_enabled() ? "ON" : "OFF");
	cc_r_push_clip(309, 568, 437, 26);
	cc_txt_sh(CC_FONT_M14, 322, 576, ink, sh, buf);
	cc_r_pop_clip();
	w_progress(322, 594, 378, 15, f > 0.0f ? f : 0.0f, ui->time, f > 0.0f && f < 1.0f);
	snprintf(buf, sizeof buf, "%u%%", (unsigned)((f > 0.0f ? f : 0.0f) * 100.0f + 0.5f));
	cc_txt(CC_FONT_M14, 707, 596, ink, buf);
	cc_r_rect(312, 617, 431, 1, rgba(0xFFFFFF, 0.25f));
	float x = w_legend(322, 632, GLYPH_X, "Save to Local HDD", CC_FONT_M14, ink, sh);
	cc_txt(CC_FONT_M14, x + 6, 627, rgb(0xC9D4DB), "/");
	w_legend(x + 20, 632, GLYPH_Y, "Add Console by IP", CC_FONT_M14, ink, sh);
}

static void fmt_secs(char *out, size_t n, double s)
{
	if (s < 0.0)
		s = 0.0;
	snprintf(out, n, "%u:%05.2f", (unsigned)(s / 60.0), s - 60.0 * (double)(unsigned)(s / 60.0));
}

// TRIGGER-REVERSE MOVIE SAMPLER: the scrub position over the decoded window, IN / OUT and speed.
static void movie_panel(const cc_ui_t *ui)
{
	const cc_movie_t *m = cc_movie();
	const cc_color_t sh = rgba(0x000000, 0.5f);
	char buf[96], a[24], b[24];
	ui_label(CC_FONT_B18, 780, 400, "TRIGGER-REVERSE MOVIE SAMPLER");
	cc_r_rect(767, 419, 443, 24, rgba(0x1A2228, 0.55f));
	cc_r_push_clip(767, 419, 443, 24);
	cc_txt_sh(CC_FONT_M14, 783, 429, rgb(0xF0F4F6), sh,
		cc_movie_busy() ? "LOADING / DECODING LPCM..." : m->name[0] ? m->name : "NO MOVIE LOADED");
	cc_r_pop_clip();
	const float cx0 = 779, cy0 = 446, cw = 417, chh = 83;
	cc_r_rrect(cx0, cy0, cw, chh, 4, rgb(0x34505C), rgb(0x22343E));
	w_wave_bars(cx0 + 4, cy0 + 6, cw - 8, chh - 12, 77u, rgb(0xA8D4E2), 1.4f);
	const double len = m->frames ? (double)m->frames : 1.0;
	const float px = cx0 + 4 + (cw - 8) * (float)(m->pos / len);
	if (m->in_set || m->out_set) {
		const float xi = cx0 + 4 + (cw - 8) * (float)((double)(m->in_set ? m->in : 0) / len);
		const float xo = cx0 + 4 + (cw - 8) * (float)((double)(m->out_set ? m->out : m->frames) / len);
		const float l = xi < xo ? xi : xo, r = xi < xo ? xo : xi;
		cc_r_rect(l, cy0 + 2, r - l, chh - 4, rgba(0xF4A050, 0.22f));
		if (m->in_set)
			cc_r_rect(xi - 1, cy0 + 2, 2, chh - 4, rgb(0xF4A050));
		if (m->out_set)
			cc_r_rect(xo - 1, cy0 + 2, 2, chh - 4, rgb(0xF4A050));
	}
	cc_r_glow(px - 2, cy0, 4, chh, 2, 6.0f, rgba(0xFFFFFF, 0.5f));
	cc_r_rect(px - 1, cy0 + 1, 2, chh - 2, rgb(0xFFFFFF));
	cc_r_rrect_stroke(cx0, cy0, cw, chh, 4, 1.0f, rgba(0x0A1418, 0.8f));
	const double rate = m->rate ? (double)m->rate : 48000.0;
	fmt_secs(a, sizeof a, m->pos / rate);
	fmt_secs(b, sizeof b, (double)m->frames / rate);
	snprintf(buf, sizeof buf, "%s / %s", a, b);
	info_pair(780, 541, "POSITION:", buf);
	snprintf(buf, sizeof buf, "%+.2fx %s", (double)m->speed, m->speed < -0.01f ? "(REVERSE)" : m->speed > 0.01f ? "(FORWARD)" : "");
	info_pair(780, 562, "SCRUB SPEED:", buf);
	if (m->in_set)
		fmt_secs(a, sizeof a, (double)m->in / rate);
	if (m->out_set)
		fmt_secs(b, sizeof b, (double)m->out / rate);
	snprintf(buf, sizeof buf, "%s  -  %s", m->in_set ? a : "--", m->out_set ? b : "--");
	info_pair(780, 584, "IN / OUT:", buf);
	snprintf(buf, sizeof buf, "%u Hz  %s", (unsigned)(m->rate ? m->rate : 48000), m->channels == 1 ? "MONO" : "STEREO");
	info_pair(780, 605, "AUDIO:", m->message[0] ? m->message : buf);
	snprintf(buf, sizeof buf, "TRACK %02u", (unsigned)(ui->cursor_track % CC_TRACKS + 1));
	info_pair(780, 627, "SLICE ASSIGN:", buf);
}


// TIME STRETCH & CHOP LAB, live: the Chop Lab's sample (cc_crate_lab), its slices over the real
// waveform, the stretch target and the lab's settings. Same layout as the reference.
static void lab_panel(const cc_ui_t *ui)
{
	const cc_color_t sh = rgba(0x000000, 0.5f);
	const bool ready = cc_crate_lab_ready();
	const cc_chop_lab_t *lab = cc_crate_lab();
	char buf[128];
	cc_r_rect(767, 419, 443, 24, rgba(0x1A2228, 0.55f));
	cc_r_push_clip(767, 419, 443, 24);
	if (cc_crate_busy() && !ready)
		cc_txt_sh(CC_FONT_M14, 783, 429, rgb(0xF0F4F6), sh, "LOADING SAMPLE...");
	else
		cc_txt_sh(CC_FONT_M14, 783, 429, rgb(0xF0F4F6), sh, ready && lab->name[0] ? lab->name : "NO SAMPLE LOADED");
	cc_r_pop_clip();
	const float cx0 = 779, cy0 = 446, cw = 417, chh = 83;
	cc_r_rrect(cx0, cy0, cw, chh, 4, rgb(0x34505C), rgb(0x22343E));
	const ui_wave_t *wv = ready ? ui_lab_wave(true, 208) : NULL;
	if (!wv) {
		// Empty state: what to do, inside the strip.
		w_icon(CC_ICON_WAVE, cx0 + cw * 0.5f - 13, cy0 + 10, 26, rgba(0xA8D4E2, 0.8f));
		cc_txt_al(CC_FONT_M14, cx0 + cw * 0.5f, cy0 + 42, rgb(0xE6F2F6), CC_ALIGN_CENTER,
			cc_crate_busy() ? "Decoding..." : "A on a .wav in the playlist or the Crate Digger");
		cc_txt_al(CC_FONT_R13, cx0 + cw * 0.5f, cy0 + 62, rgb(0x9AB2BE), CC_ALIGN_CENTER, "loads it here for Chop & Slice");
	} else {
		cc_r_push_clip(cx0, cy0, cw, chh);
		const uint32_t n = lab->slice_count;
		if (n) {
			// Slices as segments with CHOP n tabs; the selected one lit.
			for (uint32_t i = 0; i < n; i++) {
				const uint32_t a = lab->slices[i], b = i + 1 < n ? lab->slices[i + 1] : (g_chop_hi > a ? g_chop_hi : lab->src_frames);
				const float sx = ui_wave_x(wv, cx0, cw, a), ex = ui_wave_x(wv, cx0, cw, b);
				const bool sel = i == lab->selected;
				cc_r_rect(sx, cy0, ex - sx - 1, chh, sel ? rgba(0x6AAABE, 0.55f) : rgba(0x2E4652, 0.6f));
				if (ex - sx > 3.0f)
					cc_r_rect(sx, cy0, ex - sx - 1, 14, sel ? rgba(0xBEE6F2, 0.9f) : rgba(0x9AB2BE, 0.55f));
				cc_r_tri(sx, cy0, rgb(0xFFFFFF), sx + 6, cy0, rgb(0xFFFFFF), sx, cy0 + 6, rgb(0xFFFFFF));
				snprintf(buf, sizeof buf, "CHOP %u", (unsigned)(i + 1));
				if (ex - sx > cc_text_width(CC_FONT_M12, 0, buf) + 10)
					cc_txt(CC_FONT_M12, sx + 6, cy0 + 3, sel ? rgb(0x10202A) : rgb(0xF4F7F9), buf);
			}
			ui_wave_draw(wv, cx0 + 2, cy0 + 18, cw - 4, chh - 22, rgb(0xA8D4E2), 1.0f);
		} else {
			// Not chopped yet: the region (trim) lit over the whole sample.
			const float sx = ui_wave_x(wv, cx0, cw, lab->start), ex = ui_wave_x(wv, cx0, cw, lab->end);
			cc_r_rect(sx, cy0, ex - sx, chh, rgba(0x6AAABE, 0.30f));
			ui_wave_draw(wv, cx0 + 2, cy0 + 6, cw - 4, chh - 12, rgb(0xA8D4E2), 1.0f);
		}
		cc_r_pop_clip();
	}
	cc_r_rrect_stroke(cx0, cy0, cw, chh, 4, 1.0f, rgba(0x0A1418, 0.8f));

	const float src_bpm = ready ? lab->source_bpm : 0.0f;
	const float target = ui->stretch_bpm >= 40.0f ? ui->stretch_bpm : (ready ? lab->target_bpm : 0.0f);
	if (!ready)
		snprintf(buf, sizeof buf, "-- (LT / RT set a target BPM)");
	else if (target >= 40.0f && src_bpm > 1.0f)
		snprintf(buf, sizeof buf, "%.0f BPM \xE2\x86\x92 %.0f BPM (WSOLA ENGINE)%s", (double)src_bpm, (double)target,
			ui->stretch_due > 0.0f || cc_crate_busy() ? "..." : "");
	else if (target >= 40.0f)
		snprintf(buf, sizeof buf, "\xE2\x86\x92 %.0f BPM (WSOLA ENGINE)", (double)target);
	else if (src_bpm > 1.0f)
		snprintf(buf, sizeof buf, "%.0f BPM (LT / RT: target)", (double)src_bpm);
	else
		snprintf(buf, sizeof buf, "OFF (LT / RT: target BPM)");
	cc_r_push_clip(767, 530, 443, 22);
	info_pair(780, 541, "TIME STRETCH:", buf);
	cc_r_pop_clip();
	info_pair(780, 562, "ALGORITHM:", "GRAIN / PITCH-LOCK");
	snprintf(buf, sizeof buf, "%+d.0 st", ready ? (int)lab->pitch : 0);
	info_pair(780, 584, "PITCH:", buf);
	if (!ready || !lab->slice_count)
		snprintf(buf, sizeof buf, "%s", ui->chop_mode % 2 ? "GRID (16th) NEXT" : "TRANSIENT NEXT");
	else
		snprintf(buf, sizeof buf, "%s (%u)", ui->chop_mode % 2 ? "TRANSIENT" : "GRID (16th)", (unsigned)lab->slice_count);
	info_pair(780, 605, "CHOP MODE:", buf);
	snprintf(buf, sizeof buf, "TRACK %02u", (unsigned)(ui->cursor_track % CC_TRACKS + 1));
	info_pair(780, 627, "SLICE ASSIGN:", buf);
	const float ratio = ready && lab->work_valid && lab->end > lab->start ? (float)lab->work_frames / (float)(lab->end - lab->start)
		: (src_bpm > 1.0f && target >= 40.0f ? src_bpm / target : 1.0f);
	char r[24];
	snprintf(r, sizeof r, "%.2fx", (double)ratio);
	const float rw = cc_text_width(CC_FONT_B14, 0, r);
	info_pair(1196 - rw - 4 - cc_text_width(CC_FONT_M14, 0, "STRETCH RATIO:"), 605, "STRETCH RATIO:", r);
	snprintf(r, sizeof r, ready && lab->rate ? "%u Hz" : "-- Hz", (unsigned)(ready ? lab->rate : 0));
	const float sw2 = cc_text_width(CC_FONT_B14, 0, r);
	info_pair(1196 - sw2 - 4 - cc_text_width(CC_FONT_M14, 0, "SAMPLES:"), 627, "SAMPLES:", r);
}

void scr_song_draw(const cc_ui_t *ui, bool content_only)
{
	(void)content_only;
	const cc_ui_data_t *d = cc_ui_data();
	const cc_theme_t *t = cc_theme();
	char buf[96];

	// Reactive visualizer.
	w_panel_dark_titled(307, 133, 905, 237, 10, 32, NULL, CC_FONT_B16, 225);
	cc_txt_sh(CC_FONT_B18, 322, 143, ui_tc(0x1A222A, 1.0f, 0xE6EDF5, 1.0f), cc_color_alpha(t->text_shadow, 0.8f),
		"REACTIVE VISUALIZER");
	w_visualizer3d(313, 165, 893, 200, ui);
	snprintf(buf, sizeof buf, "48 kHz // STEREO // %d BPM", ui->demo ? 124 : (int)(ui->song.bpm + 0.5f));
	cc_txt_al(CC_FONT_M14, 760, 347, rgb(0xDCEAF0), CC_ALIGN_CENTER, buf);

	// CD / DVD rip & playlist (or the NETWORK PEERS' music, LS).
	w_panel_dark_titled(307, 390, 441, 260, 10, 28, NULL, CC_FONT_B18, 0);
	if (ui->song_net) {
		net_panel(ui);
	} else {
	ui_label(CC_FONT_B18, 322, 400, "CD / DVD RIP & PLAYLIST");
	ui_peer_toggle_hint(738, 409, false, "Disc & Playlist", false);
	cc_r_rect(309, 419, 437, 26, rgba(0x1A2228, 0.55f));
	const cc_disc_info_t *disc = cc_ripper_disc();
	cc_txt_sh(CC_FONT_M14, 322, 429, rgb(0xF0F4F6), rgba(0x000000, 0.5f),
		ui->demo || disc->mounted ? "Content from inserted disc or HDD folder:" : "No disc in the tray - your rips on HDD1:");
	cc_r_rect(309, 446, 437, 122, rgba(0x2A3640, 0.65f));
	if (d->cd_track_count == 0) {
		w_icon(CC_ICON_DISC, 527 - 14, 462, 28, rgba(0xC9D4DB, 0.9f));
		cc_txt_al(CC_FONT_M16, 527, 498, rgb(0xF4F7F9), CC_ALIGN_CENTER,
			disc->mounted ? "This disc has no files to list" : "Insert a DVD or data disc to rip it");
		cc_txt_al(CC_FONT_R13, 527, 522, rgb(0x9AB2BE), CC_ALIGN_CENTER,
			"Rips land in HDD1:\\Samples\\Ripped\\  -  LS: NETWORK PEERS music");
	}
	const uint32_t first = list_first(ui->song_track);
	for (uint32_t i = first; i < d->cd_track_count && i < first + TRACK_ROWS; i++) {
		const float y = 455 + (float)(i - first) * 21.5f;
		const bool sel = i == ui->song_track;
		if (sel) {
			cc_r_rrect(316, y - 6, 424, 23, 4, rgba(0x4E7A90, 0.85f), rgba(0x3A6074, 0.85f));
			cc_r_rrect_stroke(316, y - 6, 424, 23, 4, 1.0f, rgba(0x8ED8F0, 0.5f));
			cc_r_tri(325, y, rgb(0xFFFFFF), 325, y + 10, rgb(0xFFFFFF), 333, y + 5, rgb(0xFFFFFF));
		} else {
			cc_txt(CC_FONT_M14, 324, y, rgb(0xF0F4F6), ">");
		}
		const cc_ui_cd_track_t *tr = &d->cd_tracks[i];
		const float w = cc_txt_sh(CC_FONT_M14, 340, y, rgb(0xF4F7F9), rgba(0x000000, 0.5f), tr->name);
		if (tr->state == 0)
			cc_txt(CC_FONT_M14, 344 + w, y, rgb(0x9AA8B2), "[RIP PENDING]");
	}
	if (ui->demo || d->rip.active || d->rip.progress > 0.0f)
		snprintf(buf, sizeof buf, "RIP TO %s (%d%% Complete)", d->rip.dest, (int)(d->rip.progress * 100.0f + 0.5f));
	else
		snprintf(buf, sizeof buf, "RIP TO %s (Ready)", d->rip.dest);
	cc_txt_sh(CC_FONT_M14, 322, 576, rgb(0xF4F7F9), rgba(0x000000, 0.5f), buf);
	w_progress(322, 594, 378, 15, d->rip.progress, ui->time, true);
	if (ui->demo || d->rip.active)
		snprintf(buf, sizeof buf, "%.1fx", (double)d->rip.speed_x);
	else
		snprintf(buf, sizeof buf, "--");
	cc_txt(CC_FONT_M14, 707, 596, rgb(0xF4F7F9), buf);
	cc_r_rect(312, 617, 431, 1, rgba(0xFFFFFF, 0.25f));
	float x = w_legend(322, 632, GLYPH_X, "Rip Selected Track", CC_FONT_M14, rgb(0xF4F7F9), rgba(0x000000, 0.5f));
	cc_txt(CC_FONT_M14, x + 6, 627, rgb(0xC9D4DB), "/");
	// Y is Chop & Slice (the footer's legend): the entire disc is a held X.
	w_legend(x + 20, 632, GLYPH_X, "(Hold) Rip Entire Disc", CC_FONT_M14, rgb(0xF4F7F9), rgba(0x000000, 0.5f));
	}

	// Time stretch & chop lab (or the movie sampler).
	w_panel_dark_titled(765, 390, 447, 260, 10, 28, NULL, CC_FONT_B18, 0);
	if (ui->movie_mode) {
		movie_panel(ui);
		return;
	}
	ui_label(CC_FONT_B18, 780, 400, "TIME STRETCH & CHOP LAB");
	if (!ui->demo) {
		lab_panel(ui);
		return;
	}
	cc_r_rect(767, 419, 443, 24, rgba(0x1A2228, 0.55f));
	cc_txt_sh(CC_FONT_M14, 783, 429, rgb(0xF0F4F6), rgba(0x000000, 0.5f), "Track 04 - Synth_Riff_92BPM.cda");
	// Chop strip: five segments over one waveform, chop 1 selected.
	const float cx0 = 779, cy0 = 446, cw = 417, chh = 83;
	cc_r_rrect(cx0, cy0, cw, chh, 4, rgb(0x34505C), rgb(0x22343E));
	static const float seg[6] = { 779, 824, 905, 999, 1097, 1196 };
	for (int i = 0; i < 5; i++) {
		const float sx = seg[i], sw = seg[i + 1] - seg[i] - 2;
		const bool sel = i == 1;
		cc_r_rect(sx, cy0, sw, chh, sel ? rgba(0x6AAABE, 0.55f) : rgba(0x2E4652, 0.6f));
		if (i > 0) {
			cc_r_rect(sx, cy0, sw, 14, sel ? rgba(0xBEE6F2, 0.9f) : rgba(0x9AB2BE, 0.55f));
			// Folded corner marker.
			cc_r_tri(sx, cy0, rgb(0xFFFFFF), sx + 8, cy0, rgb(0xFFFFFF), sx, cy0 + 8, rgb(0xFFFFFF));
			snprintf(buf, sizeof buf, "CHOP %d", i);
			cc_txt(CC_FONT_M12, sx + 6, cy0 + 3, sel ? rgb(0x10202A) : rgb(0xF4F7F9), buf);
		}
		cc_r_push_clip(sx, cy0 + 14, sw, chh - 14);
		w_wave_bars(sx + 3, cy0 + 18, sw - 6, chh - 22, 31u + (uint32_t)i * 3u, sel ? rgb(0xE8FBFF) : rgb(0xA8D4E2), 1.7f);
		cc_r_pop_clip();
	}
	cc_r_rrect_stroke(cx0, cy0, cw, chh, 4, 1.0f, rgba(0x0A1418, 0.8f));
	info_pair(780, 541, "TIME STRETCH:", "92 BPM \xE2\x86\x92 124 BPM (POW_STRETCH ENGINE)");
	info_pair(780, 562, "ALGORITHM:", "GRAIN / PITCH-LOCK");
	info_pair(780, 584, "PITCH:", "+0.0 st");
	info_pair(780, 605, "CHOP MODE:", "TRANSIENT / GRID (16th)");
	info_pair(780, 627, "SLICE ASSIGN:", "TRACK 06");
	const float rw = cc_text_width(CC_FONT_B14, 0, "1.34x");
	info_pair(1196 - rw - 4 - cc_text_width(CC_FONT_M14, 0, "STRETCH RATIO:"), 605, "STRETCH RATIO:", "1.34x");
	const float sw2 = cc_text_width(CC_FONT_B14, 0, "48000 Hz");
	info_pair(1196 - sw2 - 4 - cc_text_width(CC_FONT_M14, 0, "SAMPLES:"), 627, "SAMPLES:", "48000 Hz");
}
