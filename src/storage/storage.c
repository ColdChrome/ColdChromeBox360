#include "storage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../core/cc_log.h"
#include "crate_digger.h"
#include "disc_ripper.h"
#include "movie_player.h"
#include "peer_media.h"
#include "project.h"
#include "sample_mem.h"
#include "vault.h"
#include "worker.h"

static bool g_started;
static bool g_ui_dirty, g_rescan_pending;
static uint32_t g_rip_state_seen;

bool cc_storage_init_with(cc_arena_t *sample_arena)
{
	if (g_started)
		return true;
	// Logging goes through a RAM ring from here on: no Core 0 frame waits on the log file (cc_log.h).
	(void)cc_log_start();
	bool ok = cc_sample_mem_init(sample_arena);
	if (!ok)
		CC_LOGE("storage", "sample RAM unavailable: Chop Lab, slots and movie sampler disabled");
	ok = cc_worker_start(cc_storage_worker(), "storage") && ok;
	ok = cc_worker_start(cc_ripper_worker(), "ripper") && ok;
	// Streamed playback feeds the engine's stream ring: its own hw thread, at normal priority, away
	// from scans and rips (cc_thread.h).
	ok = cc_worker_start_on(cc_stream_worker(), "stream", CC_HW_THREAD_STREAM, CC_PRIORITY_STREAM) && ok;
	cc_crate_init();
	cc_movie();
	cc_browser_init();      // queues the index cache load (a scan follows if there is none)
	cc_ripper_probe_disc(); // what's in the tray, on the ripper worker
	cc_peer_media_init();   // publishes the (empty) shareable catalogue; rebuilt as the index loads
	g_rescan_pending = false;
	g_rip_state_seen = CC_RIP_IDLE;
	g_ui_dirty = true;
	g_started = true;
	CC_LOGI("storage", "started (%s)", ok ? "ok" : "degraded");
	return ok;
}

bool cc_storage_init(void)
{
	return cc_storage_init_with(cc_pool_arena(CC_ARENA_SAMPLE));
}

void cc_storage_shutdown(void)
{
	if (!g_started)
		return;
	cc_browser_cancel();
	cc_ripper_cancel();
	cc_bounce_cancel();
	cc_peer_media_shutdown(); // stops streamed playback
	cc_worker_stop(cc_stream_worker());
	cc_worker_stop(cc_storage_worker());
	cc_worker_stop(cc_ripper_worker());
	g_started = false;
	cc_log_stop(); // flushes every queued line; later lines are written synchronously
}

// --- Title list (Crate Digger left column) -------------------------------------------------------

static uint16_t g_games[CC_CRATE_MAX_ITEMS];
static uint32_t g_game_count, g_game_first, g_game_gen = ~0u;
static uint32_t g_file_first;

static int cmp_games(const void *a, const void *b)
{
	const cc_crate_index_t *ix = cc_browser_index();
	const char *x = ix->items[*(const uint16_t *)a].name, *y = ix->items[*(const uint16_t *)b].name;
	for (;; x++, y++) {
		char c = *x, d = *y;
		if (c >= 'a' && c <= 'z')
			c = (char)(c - 32);
		if (d >= 'a' && d <= 'z')
			d = (char)(d - 32);
		if (c != d || !c)
			return (int)(unsigned char)c - (int)(unsigned char)d;
	}
}

static void rebuild_games(void)
{
	const cc_crate_index_t *ix = cc_browser_index();
	if (ix->generation == g_game_gen)
		return;
	g_game_gen = ix->generation;
	g_game_count = 0;
	for (uint32_t i = 0; i < ix->count; i++)
		if (cc_item_is_title((cc_item_kind_t)ix->items[i].kind))
			g_games[g_game_count++] = (uint16_t)i;
	qsort(g_games, g_game_count, sizeof g_games[0], cmp_games);
	if (g_game_first >= g_game_count)
		g_game_first = 0;
	cc_vault_build(ix);
}

uint32_t cc_storage_game_total(void)
{
	rebuild_games();
	return g_game_count;
}

const cc_crate_item_t *cc_storage_game(uint32_t index)
{
	rebuild_games();
	return index < g_game_count ? &cc_browser_index()->items[g_games[index]] : NULL;
}

void cc_storage_games_scroll(uint32_t first)
{
	g_game_first = first < g_game_count ? first : 0;
}

uint32_t cc_storage_games_first(void)
{
	return g_game_first;
}

bool cc_storage_select_game(uint32_t index)
{
	const cc_crate_item_t *it = cc_storage_game(index);
	g_file_first = 0;
	return it && cc_crate_browse_item(it);
}

bool cc_storage_select_path(const char *path)
{
	g_file_first = 0;
	return cc_crate_browse(path);
}

uint32_t cc_storage_file_total(void)
{
	const cc_crate_bank_view_t *b = cc_crate_bank();
	return b->open ? b->count : cc_crate_listing()->count;
}

void cc_storage_files_scroll(uint32_t first)
{
	g_file_first = first < cc_storage_file_total() ? first : 0;
}

uint32_t cc_storage_files_first(void)
{
	return g_file_first;
}

bool cc_storage_activate_file(uint32_t index)
{
	const cc_crate_bank_view_t *b = cc_crate_bank();
	if (b->open)
		return cc_crate_load(b->file_index, index);
	const cc_crate_listing_t *l = cc_crate_listing();
	if (index >= l->count)
		return false;
	if (l->files[index].kind == CC_CFILE_XWB) {
		g_file_first = 0;
		return cc_crate_open_bank(index);
	}
	return cc_crate_load(index, 0);
}

// --- Rescan after a rip ---------------------------------------------------------------------------
// A finished rip writes a new album / VIDEO_TS folder under hdd:\Samples\Ripped: rescan so it shows
// up in the Crate Digger and the Media Vault without the user asking (a scan already running is
// left alone; the rescan is queued as soon as it ends).


static void rescan_after_rip(void)
{
	cc_rip_status_t st;
	cc_ripper_snapshot(&st);
	if (st.state != g_rip_state_seen) {
		if (st.state == CC_RIP_DONE || (st.state == CC_RIP_CANCELLED && st.files_done > 0))
			g_rescan_pending = true;
		g_rip_state_seen = st.state;
	}
	if (g_rescan_pending && !cc_browser_busy()) {
		g_rescan_pending = false;
		if (cc_browser_scan())
			CC_LOGI("storage", "rip finished: rescanning so the new rip appears");
		g_ui_dirty = true;
	}
}

// --- Tick ------------------------------------------------------------------------------------------

static void refresh_ui_if_changed(void);

void cc_storage_tick(void)
{
	if (!g_started)
		return;
	if (cc_browser_poll())
		g_ui_dirty = true;
	rebuild_games();
	if (cc_crate_poll()) {
		g_file_first = g_file_first < cc_storage_file_total() ? g_file_first : 0;
		g_ui_dirty = true;
	}
	cc_movie_poll();
	cc_peer_media_tick(); // peer catalogue, remote open chains, movie scrub audio
	cc_ripper_disc();
	rescan_after_rip();
	refresh_ui_if_changed();
}

// --- UI provider ----------------------------------------------------------------------------------

static cc_ui_data_t g_base, g_live;
static bool g_bound;

static char s_storage[96];
static char s_game_title[CC_UI_MAX_GAMES][64], s_game_path[CC_UI_MAX_GAMES][96];
static char s_file[CC_UI_MAX_FILES][96];
static char s_drive[112], s_current[80];
static char s_track[CC_UI_MAX_CD_TRACKS][80];
static char s_rip_title[72], s_rip_source[96], s_rip_dest[96], s_disc_title[72];
static char s_vault_source[64];
static char s_vault_title[CC_UI_MAX_VAULT][64], s_vault_kind[CC_UI_MAX_VAULT][24], s_vault_path[CC_UI_MAX_VAULT][96],
	s_vault_badge[CC_UI_MAX_VAULT][24];

static void fmt_time(char *out, size_t n, uint32_t frames, uint32_t rate)
{
	const uint32_t s = rate ? frames / rate : 0;
	CC_FMT(out, n, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

static void fill_crate(cc_ui_data_t *d)
{
	const cc_scan_progress_t *p = cc_browser_progress();
	const cc_crate_listing_t *l = cc_crate_listing();
	char disp[CC_PATH_MAX];
	if (cc_browser_busy()) {
		CC_FMT(s_storage, sizeof s_storage, "Scanning %s (%u found)", p->current, (unsigned)p->items);
	} else if (l->folder[0] && cc_vfs_drive_of(l->folder) == CC_DRIVE_PEER) {
		// A remote item opened in the Crate Digger: "PEER CHROMEKID\Halo 3 OST.xwb".
		char label[48], title[64];
		cc_peer_media_label(l->folder, label, sizeof label);
		cc_peer_media_title(l->folder, title, sizeof title);
		CC_FMT(s_storage, sizeof s_storage, "%s\\%s", label, title);
	} else if (l->folder[0]) {
		cc_vfs_display(l->folder, disp, sizeof disp);
		CC_FMT(s_storage, sizeof s_storage, "%s\\", disp);
	} else {
		const cc_scan_config_t *c = cc_browser_config();
		CC_FMT(s_storage, sizeof s_storage, "%s", c->mode == CC_SCAN_PINNED_ONLY ? "PINNED FOLDERS" : "ALL DRIVES");
	}
	d->storage = s_storage;
	d->samples_loaded = cc_slot_used_count();

	d->game_count = 0;
	for (uint32_t i = 0; i < CC_UI_MAX_GAMES && g_game_first + i < g_game_count; i++) {
		const cc_crate_item_t *it = cc_storage_game(g_game_first + i);
		cc_ui_game_t *g = &d->games[i];
		cc_str_copy(s_game_title[i], sizeof s_game_title[i], it->name);
		char where[CC_PATH_MAX];
		if (it->kind == CC_ITEM_X360_GOD) {
			char content[CC_PATH_MAX];
			cc_path_parent(it->path, content, sizeof content); // ...\<TitleID>\00007000
			cc_vfs_display(content, where, sizeof where);
			CC_FMT(s_game_path[i], sizeof s_game_path[i], "[%s\\] (GOD)", where);
		} else {
			cc_vfs_display(it->path, where, sizeof where);
			CC_FMT(s_game_path[i], sizeof s_game_path[i], "[%s]%s", where, it->kind == CC_ITEM_XBOX_TITLE ? " (OG)" : "");
		}
		g->title = s_game_title[i];
		g->path = s_game_path[i];
		// Same procedural cover as the vault (hash of the path).
		uint32_t h = 2166136261u;
		for (const char *s = it->path; *s; s++)
			h = (h ^ (uint8_t)*s) * 16777619u;
		g->art_seed = h;
		const uint32_t c = h * 2654435761u;
		g->art_color = ((0x30 + (c & 0x5F)) << 16) | ((0x30 + ((c >> 8) & 0x5F)) << 8) | (0x30 + ((c >> 16) & 0x5F));
		d->game_count++;
	}

	d->file_count = 0;
	const cc_crate_bank_view_t *b = cc_crate_bank();
	const uint32_t total = cc_storage_file_total();
	for (uint32_t i = 0; i < CC_UI_MAX_FILES && g_file_first + i < total; i++) {
		const uint32_t k = g_file_first + i;
		cc_ui_file_t *f = &d->files[i];
		char t[16];
		if (b->open) {
			const cc_xwb_entry_t *e = &b->entries[k];
			fmt_time(t, sizeof t, e->frames, e->rate);
			if (e->decodable)
				CC_FMT(s_file[i], sizeof s_file[i], "%s [%s %s]", e->name, cc_xwb_codec_name((cc_xwb_codec_t)e->codec), t);
			else
				CC_FMT(s_file[i], sizeof s_file[i], "%s [%s - unsupported]", e->name,
					cc_xwb_codec_name((cc_xwb_codec_t)e->codec));
			f->is_bank = false;
		} else {
			const cc_crate_file_t *cf = &l->files[k];
			switch (cf->kind) {
			case CC_CFILE_XWB:
				if (cf->entries && !cf->decodable_entries)
					CC_FMT(s_file[i], sizeof s_file[i], "%s [%u tracks - XMA unsupported]", cf->name, (unsigned)cf->entries);
				else
					CC_FMT(s_file[i], sizeof s_file[i], "%s [%u tracks]", cf->name, (unsigned)cf->entries);
				break;
			case CC_CFILE_WAV:
				if (cf->decodable) {
					fmt_time(t, sizeof t, cf->frames, cf->rate);
					CC_FMT(s_file[i], sizeof s_file[i], "%s [%s]", cf->name, t);
				} else {
					CC_FMT(s_file[i], sizeof s_file[i], "%s [unsupported format]", cf->name);
				}
				break;
			default:
				CC_FMT(s_file[i], sizeof s_file[i], "%s [unsupported]", cf->name);
				break;
			}
			f->is_bank = cf->kind == CC_CFILE_XWB;
		}
		f->name = s_file[i];
		d->file_count++;
	}

	const cc_chop_lab_t *lab = cc_crate_lab();
	if (cc_crate_lab_ready()) {
		d->slice_start_s = cc_lab_seconds(lab, lab->start);
		d->slice_end_s = cc_lab_seconds(lab, lab->end);
		d->slice_len_s = cc_lab_seconds(lab, lab->src_frames);
		d->slice_pitch = lab->pitch;
		d->sample_rate_khz = (float)lab->rate / 1000.0f;
		CC_FMT(s_current, sizeof s_current, "%s", lab->name);
		for (char *c = s_current; *c; c++)
			if (*c >= 'a' && *c <= 'z')
				*c = (char)(*c - 32);
		d->current = s_current;
	} else {
		d->slice_start_s = d->slice_end_s = d->slice_len_s = 0.0f;
		d->slice_pitch = 0;
		d->sample_rate_khz = 0.0f;
		d->current = cc_crate_busy() ? "DECODING..." : "NO SAMPLE LOADED";
	}
}

static void fill_rip(cc_ui_data_t *d)
{
	cc_rip_status_t st;
	cc_ripper_snapshot(&st);
	const bool active = st.state == CC_RIP_RUNNING || st.state == CC_RIP_PAUSED;
	char disp[CC_PATH_MAX];
	cc_str_copy(s_rip_title, sizeof s_rip_title, st.title);
	cc_vfs_display(st.source[0] ? st.source : "dvd:\\", disp, sizeof disp);
	CC_FMT(s_rip_source, sizeof s_rip_source, "%s%s", disp, disp[0] && disp[strlen(disp) - 1] != '\\' ? "\\" : "");
	cc_vfs_display(st.dest[0] ? st.dest : CC_RIP_DEFAULT_DEST, disp, sizeof disp);
	CC_FMT(s_rip_dest, sizeof s_rip_dest, "%s\\", disp);
	cc_ui_rip_t *x = &d->extraction;
	x->active = active;
	x->paused = st.state == CC_RIP_PAUSED || (active && cc_ripper_paused());
	x->title = s_rip_title;
	x->source = s_rip_source;
	x->dest = s_rip_dest;
	x->progress = st.bytes_total ? (float)((double)st.bytes_done / (double)st.bytes_total) : 0.0f;
	x->mb_per_s = st.mb_per_s;
	x->eta_s = st.eta_s;
	x->speed_x = st.speed_x;

	// Song Player rip box: the same rip, titled by the disc kind ("AUDIO CD", "DVD VIDEO" ...).
	const cc_disc_info_t *disc = cc_ripper_disc();
	d->rip = *x;
	CC_FMT(s_disc_title, sizeof s_disc_title, "%s", disc->kind_name[0] ? disc->kind_name : "NO DISC");
	for (char *c = s_disc_title; *c; c++)
		if (*c >= 'a' && *c <= 'z')
			*c = (char)(*c - 32);
	d->rip.title = s_disc_title;
	if (disc->mounted)
		CC_FMT(s_drive, sizeof s_drive, "Dvd:\\ [%s: %u ITEMS]", s_disc_title, (unsigned)disc->entry_count);
	else
		// No data disc (an Audio CD can't be read without raw CD-DA access, disc_ripper.h): say so
		// instead of a bare "NO MOUNTABLE DISC" (QA P1-14).
		CC_FMT(s_drive, sizeof s_drive, "Dvd:\\ [NO DATA DISC - AUDIO CD RIPPING NOT IN THIS BUILD] - HDD1:\\Samples\\Ripped");
	d->drive = s_drive;
	d->cd_track_count = 0;
	for (uint32_t i = 0; i < CC_UI_MAX_CD_TRACKS && i < CC_RIP_LISTED && i < disc->entry_count; i++) {
		const cc_disc_entry_t *e = &disc->entries[i];
		if (e->is_dir)
			CC_FMT(s_track[i], sizeof s_track[i], "%s [folder]", e->name);
		else
			CC_FMT(s_track[i], sizeof s_track[i], "%s [%.1f MB]", e->name, (double)e->bytes / (1024.0 * 1024.0));
		d->cd_tracks[i].name = s_track[i];
		// 2 = being copied now, 1 = done (a finished rip, or a no-disc listing of past rips), 0 = pending.
		uint8_t state = disc->mounted ? 0 : 1;
		if (active && st.current[0] && cc_str_ieq(st.current, e->name))
			state = 2;
		else if (disc->mounted && st.state == CC_RIP_DONE)
			state = 1;
		d->cd_tracks[i].state = state;
		d->cd_track_count++;
	}
}

static void fill_vault(cc_ui_data_t *d)
{
	const cc_scan_config_t *c = cc_browser_config();
	CC_FMT(s_vault_source, sizeof s_vault_source, "%s", c->mode == CC_SCAN_PINNED_ONLY ? "PINNED FOLDERS" : "ALL DRIVES");
	d->vault_source = s_vault_source;
	d->vault_total = cc_vault_count(CC_VAULT_GAMES);
	d->vault_count = 0;
	for (uint32_t i = 0; i < CC_UI_MAX_VAULT && i < d->vault_total; i++) {
		const cc_vault_entry_t *e = cc_vault_get(CC_VAULT_GAMES, i);
		cc_ui_title_t *t = &d->vault[i];
		cc_str_copy(s_vault_title[i], sizeof s_vault_title[i], e->title);
		cc_str_copy(s_vault_kind[i], sizeof s_vault_kind[i], e->kind);
		cc_str_copy(s_vault_path[i], sizeof s_vault_path[i], e->display_path);
		cc_str_copy(s_vault_badge[i], sizeof s_vault_badge[i], e->badge);
		t->title = s_vault_title[i];
		t->year = e->year;
		t->kind = s_vault_kind[i];
		t->path = s_vault_path[i];
		t->badge = e->badge[0] ? s_vault_badge[i] : NULL;
		t->og = e->og;
		t->art_seed = e->art_seed;
		t->art_color = e->art_color;
		d->vault_count++;
	}
}

void cc_storage_ui_fill(cc_ui_data_t *d)
{
	rebuild_games();
	fill_crate(d);
	fill_rip(d);
	fill_vault(d);
}

static void refresh_ui(void)
{
	if (!g_bound)
		return;
	memcpy(&g_live, &g_base, sizeof g_live);
	cc_storage_ui_fill(&g_live);
}

// What the screens show depends on these. The tick compares them with the last refresh and rebuilds
// the strings only when something changed: no per-frame memcpy + ~40 snprintf (QA P2-6/P2-8).
// "steady" fields refresh at once; "progress" fields (scan counter, rip bytes/speed) at most 10 Hz.
typedef struct {
	uint32_t index_gen, vault_gen, listing_gen, bank_gen, game_first, file_first, slots_used;
	uint32_t lab_src_frames, lab_rate, lab_start, lab_end, lab_slices, lab_selected;
	int32_t lab_pitch;
	uintptr_t lab_src;
	uint32_t disc_entries, disc_kind, disc_label_hash, rip_state, rip_current_hash, rip_title_hash;
	uint8_t browser_busy, crate_busy, lab_ready, bank_open, disc_mounted, scan_mode, rip_paused, lab_loop;
} ui_sig_steady_t;

typedef struct {
	uint32_t scan_items, scan_current_hash;
	uint64_t rip_done;
	uint32_t rip_eta;
	float rip_mbs, rip_speed;
} ui_sig_progress_t;

enum { UI_PROGRESS_MIN_US = 100000 };

static ui_sig_steady_t g_sig_steady;
static ui_sig_progress_t g_sig_progress;
static uint64_t g_last_refresh_us;
static uint32_t g_refreshes;

static uint32_t str_hash(const char *s)
{
	uint32_t h = 2166136261u;
	for (; *s; s++)
		h = (h ^ (uint8_t)*s) * 16777619u;
	return h;
}

static void ui_signature(ui_sig_steady_t *a, ui_sig_progress_t *b)
{
	memset(a, 0, sizeof *a);
	memset(b, 0, sizeof *b);
	a->index_gen = cc_browser_index()->generation;
	a->vault_gen = cc_vault_generation();
	a->listing_gen = cc_crate_listing()->generation;
	const cc_crate_bank_view_t *bank = cc_crate_bank();
	a->bank_gen = bank->generation;
	a->bank_open = bank->open;
	a->game_first = g_game_first;
	a->file_first = g_file_first;
	a->slots_used = cc_slot_used_count();
	a->browser_busy = cc_browser_busy();
	a->crate_busy = cc_crate_busy();
	a->scan_mode = cc_browser_config()->mode;
	a->lab_ready = cc_crate_lab_ready();
	const cc_chop_lab_t *lab = cc_crate_lab();
	a->lab_src = (uintptr_t)lab->src;
	a->lab_src_frames = lab->src_frames;
	a->lab_rate = lab->rate;
	a->lab_start = lab->start;
	a->lab_end = lab->end;
	a->lab_pitch = lab->pitch;
	a->lab_slices = lab->slice_count;
	a->lab_selected = lab->selected;
	a->lab_loop = lab->loop;
	const cc_disc_info_t *disc = cc_ripper_disc();
	a->disc_mounted = disc->mounted;
	a->disc_entries = disc->entry_count;
	a->disc_kind = disc->kind;
	a->disc_label_hash = str_hash(disc->kind_name) ^ str_hash(disc->label);
	cc_rip_status_t st;
	cc_ripper_snapshot(&st);
	a->rip_state = st.state;
	a->rip_paused = cc_ripper_paused();
	a->rip_current_hash = str_hash(st.current);
	a->rip_title_hash = str_hash(st.title) ^ str_hash(st.dest);
	const cc_scan_progress_t *p = cc_browser_progress();
	b->scan_items = p->items;
	b->scan_current_hash = str_hash(p->current);
	b->rip_done = st.bytes_done;
	b->rip_eta = st.eta_s;
	b->rip_mbs = st.mb_per_s;
	b->rip_speed = st.speed_x;
}

static void refresh_ui_if_changed(void)
{
	if (!g_bound)
		return;
	ui_sig_steady_t a;
	ui_sig_progress_t b;
	ui_signature(&a, &b);
	const uint64_t now = cc_time_us();
	bool refresh = g_ui_dirty || memcmp(&a, &g_sig_steady, sizeof a) != 0;
	if (!refresh && memcmp(&b, &g_sig_progress, sizeof b) != 0 && now - g_last_refresh_us >= UI_PROGRESS_MIN_US)
		refresh = true;
	if (!refresh)
		return;
	g_ui_dirty = false;
	g_sig_steady = a;
	g_sig_progress = b;
	g_last_refresh_us = now;
	g_refreshes++;
	refresh_ui();
}

void cc_storage_ui_invalidate(void)
{
	g_ui_dirty = true;
}

uint32_t cc_storage_ui_refresh_count(void)
{
	return g_refreshes;
}

const cc_ui_data_t *cc_storage_ui_provider(void)
{
	// The UI calls this many times a frame and gets what the last cc_storage_tick built. (No tick
	// from inside the draw: a slow frame would redo the whole tick mid-draw and make the next frame
	// slower too, QA P2-6.)
	return &g_live;
}

void cc_storage_ui_bind(void)
{
	cc_ui_data_bind(NULL);
	memcpy(&g_base, cc_ui_data(), sizeof g_base); // placeholders for fields other roles own
	memcpy(&g_live, &g_base, sizeof g_live);
	g_bound = true;
	g_ui_dirty = true;
	refresh_ui_if_changed();
	cc_ui_data_bind(cc_storage_ui_provider);
}
