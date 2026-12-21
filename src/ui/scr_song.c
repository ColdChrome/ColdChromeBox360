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
	const cc_disc_entry_t *e = disc->mounted && sel < disc->entry_count && sel < CC_RIP_LISTED ? &disc->entries[sel] : NULL;
	char msg[160];
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		// A DVD's VIDEO_TS folder or a .VOB opens the Trigger-Reverse Movie Sampler; else play / pause.
		if (e && (cc_str_ieq(e->name, "VIDEO_TS") || cc_path_has_ext(e->name, ".vob"))) {
			char path[CC_PATH_MAX];
			if (e->is_dir)
				cc_path_join(path, sizeof path, "dvd:\\VIDEO_TS", "VTS_01_1.VOB");
			else
				cc_path_join(path, sizeof path, "dvd:\\", e->name);
			ui_open_movie(ui, path, disc->label[0] ? disc->label : "DVD");
		} else {
			ui_play_toggle(ui);
		}
	}
	if (cc_pad_pressed(pad, CC_BTN_X) || cc_pad_pressed(pad, CC_BTN_Y)) {
		const bool whole = cc_pad_pressed(pad, CC_BTN_Y);
		if (cc_ripper_active()) {
			ui_set_status(ui, "A rip is running - Back: Pause / Cancel on the extraction card");
		} else if (!disc->mounted) {
			snprintf(msg, sizeof msg, "Nothing to rip: %s", disc->reason[0] ? disc->reason : "no mountable disc in the drive");
			ui_set_status(ui, msg);
		} else if (!whole && e && e->is_dir) {
			char src[CC_PATH_MAX];
			cc_path_join(src, sizeof src, "dvd:\\", e->name);
			const bool ok = cc_ripper_start_folder(src, CC_RIP_DEFAULT_DEST, e->name, disc->kind_name);
			snprintf(msg, sizeof msg, ok ? "Ripping %s to HDD1:\\Samples\\Ripped\\" : "Couldn't start ripping %s", e->name);
			ui_set_status(ui, msg);
		} else {
			// Single files rip with their disc (file-level copy of the whole disc).
			const bool ok = cc_ripper_start_disc(CC_RIP_DEFAULT_DEST);
			snprintf(msg, sizeof msg, ok ? "Ripping %s to HDD1:\\Samples\\Ripped\\" : "Couldn't start ripping %s",
				disc->label[0] ? disc->label : "disc");
			ui_set_status(ui, msg);
		}
	}
}

void song_update(cc_ui_t *ui, float dt)
{
	if (!ui->movie_mode || cc_movie_busy())
		return;
	// The scrub engine moves its playhead as it renders; there is no engine input for it yet, so
	// render (and discard) the frame's worth to keep the position and the display live.
	cc_movie_t *m = cc_movie();
	if (!m->frames)
		return;
	static int16_t scratch[2 * 1024];
	uint32_t want = (uint32_t)(dt * 48000.0f);
	while (want) {
		const uint32_t k = want > 1024 ? 1024 : want;
		cc_movie_render(m, scratch, k, 48000);
		want -= k;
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
	cc_txt_sh(CC_FONT_M14, 322, 429, rgb(0xF0F4F6), rgba(0x000000, 0.5f), "Content from inserted disc or HDD folder:");
	cc_r_rect(309, 446, 437, 122, rgba(0x2A3640, 0.65f));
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
	snprintf(buf, sizeof buf, "RIP TO %s (%d%% Complete)", d->rip.dest, (int)(d->rip.progress * 100.0f + 0.5f));
	cc_txt_sh(CC_FONT_M14, 322, 576, rgb(0xF4F7F9), rgba(0x000000, 0.5f), buf);
	w_progress(322, 594, 378, 15, d->rip.progress, ui->time, true);
	snprintf(buf, sizeof buf, "%.1fx", (double)d->rip.speed_x);
	cc_txt(CC_FONT_M14, 707, 596, rgb(0xF4F7F9), buf);
	cc_r_rect(312, 617, 431, 1, rgba(0xFFFFFF, 0.25f));
	float x = w_legend(322, 632, GLYPH_X, "Rip Selected Track", CC_FONT_M14, rgb(0xF4F7F9), rgba(0x000000, 0.5f));
	cc_txt(CC_FONT_M14, x + 6, 627, rgb(0xC9D4DB), "/");
	w_legend(x + 20, 632, GLYPH_Y, "Rip Entire Disc", CC_FONT_M14, rgb(0xF4F7F9), rgba(0x000000, 0.5f));
	}

	// Time stretch & chop lab (or the movie sampler).
	w_panel_dark_titled(765, 390, 447, 260, 10, 28, NULL, CC_FONT_B18, 0);
	if (ui->movie_mode) {
		movie_panel(ui);
		return;
	}
	ui_label(CC_FONT_B18, 780, 400, "TIME STRETCH & CHOP LAB");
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
