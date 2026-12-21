// ColdChromeBox360 - remote (peer console) media in the storage layer (storage_crate).
//
// Threads:
//   Core 0      every cc_storage_* call here, cc_peer_media_tick (from cc_storage_tick), the movie
//               scrub monitor (cc_movie_render -> engine stream input) and catalogue publishing.
//   "storage"   catalogue builds, project loads, movie-slice assigns, Crate Digger jobs (reads peer
//               paths through the vfs peer drive: blocking Range GETs, allowed on Core 2 only).
//   "stream"    one long job per streamed song: decodes a local or peer WAV ~1.5 s ahead into the
//               engine's stream input (audio_thread.h). Underrun = silence in the engine, never a
//               stall; the audio thread never calls into this file or the network.
// No heap: every buffer below is static.
#include "peer_media.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "../audio/audio_thread.h"
#include "../core/cc_endian.h"
#include "../core/cc_log.h"
#include "../core/cc_thread.h"
#include "crate_digger.h"
#include "crc32.h"
#include "disc_ripper.h"
#include "movie_player.h"
#include "project.h"
#include "sample_mem.h"
#include "vfs.h"
#include "wav.h"
#include "worker.h"

enum {
	STREAM_TARGET = CC_AUDIO_RATE * 3 / 2, // decode ahead: 1.5 s
	STREAM_CHUNK_OUT = 8192,               // output frames per decode step
	STREAM_SRC_MAX = 16384,                // source frames per decode step
	STREAM_IO = 256 * 1024,
	MONITOR_AHEAD = CC_AUDIO_RATE / 20,    // movie scrub: 50 ms ahead of the engine
	MONITOR_MAX = CC_AUDIO_RATE / 10,
	CACHE_IO = 64 * 1024,
	CHAIN_MAX = 4,
};

// --- Paths -------------------------------------------------------------------------------------------

void cc_peer_media_path(uint32_t slot, uint32_t item_id, const char *ext, char *out, size_t cap)
{
	CC_FMT(out, cap, "peer%u:\\%08X%s", (unsigned)slot, (unsigned)item_id, ext ? ext : "");
}

bool cc_peer_media_parse(const char *path, uint32_t *slot, uint32_t *item_id)
{
	return cc_vfs_peer_parse(path, slot, item_id);
}

// --- Hooks (peer libraries and handles) -------------------------------------------------------------

static bool default_handle(uint32_t slot, char *out, size_t cap)
{
	static cc_peer_view_t view; // Core 0 only; ~1 KB kept off the stack
	cc_peer_view(&view);
	for (uint32_t i = 0; i < view.peer_count && i < CC_PEER_MAX; i++)
		if (view.peers[i].slot == slot && view.peers[i].handle[0]) {
			cc_str_copy(out, cap, view.peers[i].handle);
			return true;
		}
	return false;
}

static cc_peer_media_hooks_t g_hooks = { cc_peer_library, default_handle };

void cc_peer_media_set_hooks(const cc_peer_media_hooks_t *hooks)
{
	g_hooks.library = hooks && hooks->library ? hooks->library : cc_peer_library;
	g_hooks.handle = hooks && hooks->handle ? hooks->handle : default_handle;
}

static const cc_peer_item_t *remote_item(uint32_t slot, uint32_t id)
{
	const cc_peer_catalog_t *c = slot < CC_PEER_MAX ? g_hooks.library(slot) : NULL;
	for (uint32_t i = 0; c && i < c->count && i < CC_PEER_MAX_ITEMS; i++)
		if (c->items[i].id == id)
			return &c->items[i];
	return NULL;
}

static const cc_peer_item_t *remote_item_of(const char *path)
{
	uint32_t slot, id;
	return cc_vfs_peer_parse(path, &slot, &id) ? remote_item(slot, id) : NULL;
}

bool cc_storage_remote_path(uint32_t slot, uint32_t item_id, char *out, size_t cap)
{
	const cc_peer_item_t *it = remote_item(slot, item_id);
	if (cap)
		out[0] = 0;
	if (!it)
		return false;
	cc_peer_media_path(slot, item_id, it->ext, out, cap);
	return true;
}

static void handle_of(uint32_t slot, char *out, size_t cap)
{
	if (!g_hooks.handle(slot, out, cap) || !out[0])
		CC_FMT(out, cap, "PEER%u", (unsigned)slot);
}

void cc_peer_media_label(const char *path, char *out, size_t cap)
{
	uint32_t slot, id;
	if (cc_vfs_peer_parse(path, &slot, &id)) {
		char h[CC_PEER_HANDLE_MAX + 8];
		handle_of(slot, h, sizeof h);
		CC_FMT(out, cap, "PEER %s", h);
		return;
	}
	cc_str_copy(out, cap, cc_vfs_drive_display(cc_vfs_drive_of(path)));
}

void cc_peer_media_title(const char *path, char *out, size_t cap)
{
	const cc_peer_item_t *it = remote_item_of(path);
	if (it && it->title[0]) {
		if (it->ext[0] && !cc_path_has_ext(it->title, it->ext))
			CC_FMT(out, cap, "%s%s", it->title, it->ext); // keeps the extension the listing shows
		else
			cc_str_copy(out, cap, it->title);
		return;
	}
	cc_str_copy(out, cap, cc_path_basename(path));
}

static char g_msg[96];

const char *cc_storage_remote_message(void)
{
	return g_msg;
}

// --- Catalogue -------------------------------------------------------------------------------------

static void stem_of(const char *path, char *out, size_t cap)
{
	cc_str_copy(out, cap, cc_path_basename(path));
	char *dot = strrchr(out, '.');
	if (dot && dot != out)
		*dot = 0;
}

static void ext_of(const char *path, char *out, size_t cap)
{
	const char *b = cc_path_basename(path);
	const char *dot = strrchr(b, '.');
	cc_str_copy(out, cap, dot ? dot : "");
	for (char *c = out; *c; c++)
		if (*c >= 'A' && *c <= 'Z')
			*c = (char)(*c - 'A' + 'a');
}

static bool path_contains_folder(const char *path, const char *folder)
{
	const size_t n = strlen(folder);
	for (const char *s = path; *s; s++)
		if ((*s == '\\' || *s == '/') && cc_str_iprefix(s + 1, folder) && (s[1 + n] == '\\' || s[1 + n] == '/'))
			return true;
	return false;
}

static uint8_t g_cat_hdr[4096]; // catalogue builds run on the storage worker only

static cc_peer_item_t *cat_add(cc_peer_catalog_t *out, cc_share_cat_t cat, const char *path, const char *title,
	const char *artist, const char *cover)
{
	if (out->count >= CC_PEER_MAX_ITEMS)
		return NULL;
	char canon[CC_PATH_MAX];
	if (!cc_vfs_normalize(path, canon, sizeof canon))
		return NULL;
	const uint32_t id = cc_crc32(canon, strlen(canon));
	for (uint32_t i = 0; i < out->count; i++)
		if (out->items[i].id == id)
			return NULL; // listed already (or a crc32 collision: first one wins)
	uint64_t size = 0;
	bool is_dir = false;
	if (!cc_vfs_stat(canon, &size, &is_dir) || is_dir)
		return NULL;
	cc_peer_item_t *it = &out->items[out->count];
	memset(it, 0, sizeof *it);
	it->id = id;
	it->category = (uint8_t)cat;
	it->size = size;
	cc_str_copy(it->title, sizeof it->title, title);
	cc_str_copy(it->artist, sizeof it->artist, artist ? artist : "");
	ext_of(canon, it->ext, sizeof it->ext);
	cc_str_copy(it->path, sizeof it->path, canon);
	if (cover && cover[0]) {
		it->has_cover = 1;
		cc_str_copy(it->cover_path, sizeof it->cover_path, cover);
	}
	// Same procedural art as the vault (FNV-1a of the path).
	uint32_t h = 2166136261u;
	for (const char *s = canon; *s; s++)
		h = (h ^ (uint8_t)*s) * 16777619u;
	it->art_seed = h;
	const uint32_t c = h * 2654435761u;
	it->art_color = ((0x30 + (c & 0x5F)) << 16) | ((0x30 + ((c >> 8) & 0x5F)) << 8) | (0x30 + ((c >> 16) & 0x5F));
	if (cc_path_has_ext(canon, ".wav")) {
		cc_file_t f;
		if (cc_file_open_read(&f, canon)) {
			const size_t got = cc_file_read(&f, g_cat_hdr, sizeof g_cat_hdr);
			cc_wav_info_t wi;
			if (cc_wav_parse(g_cat_hdr, got, size, &wi) && wi.rate) {
				it->rate = wi.rate;
				it->duration_ms = (uint32_t)((uint64_t)wi.frames * 1000u / wi.rate);
			}
			cc_file_close(&f);
		}
	}
	out->count++;
	return it;
}

static void cover_of(const cc_crate_item_t *item, char *out, size_t cap)
{
	if (cap)
		out[0] = 0;
	if (item->flags & CC_ITEM_HAS_COVER)
		cc_path_join(out, cap, item->path, "cover.jpg");
}

// A DVD rip's main title: the largest VTS_xx_N.VOB (N >= 1: _0 is the menu), else any .VOB / .MPG.
static bool main_vob(const char *dvd_dir, char *out, size_t cap)
{
	char vts[CC_PATH_MAX];
	const char *dirs[2] = { vts, dvd_dir };
	if (!cc_path_join(vts, sizeof vts, dvd_dir, "VIDEO_TS"))
		return false;
	for (uint32_t pass = 0; pass < 2; pass++) {
		uint64_t best = 0;
		out[0] = 0;
		for (uint32_t d = 0; d < 2; d++) {
			cc_dir_t dir;
			if (!cc_dir_open(&dir, dirs[d]))
				continue;
			cc_dirent_t e;
			while (cc_dir_next(&dir, &e)) {
				if (e.is_dir)
					continue;
				const bool vob = cc_path_has_ext(e.name, ".vob"), mpg = cc_path_has_ext(e.name, ".mpg");
				if (pass == 0 && !(vob && cc_str_iprefix(e.name, "VTS_") && strlen(e.name) == 12 && e.name[7] != '0'))
					continue;
				if (pass == 1 && !vob && !mpg)
					continue;
				char p[CC_PATH_MAX];
				uint64_t size = 0;
				if (!cc_path_join(p, sizeof p, dirs[d], e.name) || !cc_vfs_stat(p, &size, NULL))
					continue;
				if (size > best || !out[0]) {
					best = size;
					cc_str_copy(out, cap, p);
				}
			}
			cc_dir_close(&dir);
		}
		if (out[0])
			return true;
	}
	return false;
}

static void add_projects(cc_peer_catalog_t *out, const char *dir)
{
	cc_dir_t d;
	if (!cc_dir_open(&d, dir))
		return;
	cc_dirent_t e;
	while (cc_dir_next(&d, &e) && out->count < CC_PEER_MAX_ITEMS) {
		if (e.is_dir || !(cc_path_has_ext(e.name, ".x360g") || cc_path_has_ext(e.name, ".x360gb")))
			continue;
		char p[CC_PATH_MAX], title[CC_PEER_TITLE_MAX];
		if (!cc_path_join(p, sizeof p, dir, e.name))
			continue;
		stem_of(p, title, sizeof title);
		cat_add(out, CC_SHARE_PROJECTS, p, title, "", NULL);
	}
	cc_dir_close(&d);
}

uint32_t cc_peer_catalog_build(const cc_crate_index_t *ix, cc_peer_catalog_t *out)
{
	const uint32_t gen = out->generation;
	out->count = 0;
	out->generation = gen;
	for (uint32_t i = 0; ix && i < ix->count && out->count < CC_PEER_MAX_ITEMS; i++) {
		const cc_crate_item_t *it = &ix->items[i];
		char title[CC_PEER_TITLE_MAX], stem[CC_PEER_TITLE_MAX], cover[CC_PATH_MAX];
		switch (it->kind) {
		case CC_ITEM_WAV: {
			char parent[CC_PATH_MAX];
			cc_path_parent(it->path, parent, sizeof parent);
			stem_of(it->path, stem, sizeof stem);
			const cc_crate_item_t *album = NULL;
			for (uint32_t k = 0; k < ix->count && !album; k++)
				if (ix->items[k].kind == CC_ITEM_ALBUM && cc_str_ieq(ix->items[k].path, parent))
					album = &ix->items[k];
			if (album) {
				CC_FMT(title, sizeof title, "%s - %s", album->name, stem);
				cover_of(album, cover, sizeof cover);
				cat_add(out, CC_SHARE_MUSIC, it->path, title, album->artist, cover);
			} else if (path_contains_folder(it->path, "Bounces")) {
				cat_add(out, CC_SHARE_MUSIC, it->path, stem, "", NULL);
			} else {
				cat_add(out, CC_SHARE_SAMPLES, it->path, stem, "", NULL);
			}
			break;
		}
		case CC_ITEM_XWB:
			stem_of(it->path, stem, sizeof stem);
			cat_add(out, CC_SHARE_SAMPLES, it->path, stem, "", NULL);
			break;
		case CC_ITEM_DVD_VIDEO: {
			char vob[CC_PATH_MAX];
			if (main_vob(it->path, vob, sizeof vob)) {
				cover_of(it, cover, sizeof cover);
				cat_add(out, CC_SHARE_VIDEO, vob, it->name, it->artist, cover);
			}
			break;
		}
		default:
			break;
		}
	}
	for (uint32_t d = 0; d < cc_project_device_count(); d++) {
		char dir[CC_PATH_MAX];
		cc_project_device_dir(d, dir, sizeof dir);
		add_projects(out, dir);
	}
	add_projects(out, CC_PROJECT_DIR);
	return out->count;
}

static cc_peer_catalog_t g_cat[2]; // double buffer: the published one stays valid until the next publish
static uint32_t g_cat_front, g_cat_index_gen = ~0u, g_cat_generation;
static const cc_crate_index_t *g_cat_ix;
static bool g_cat_busy;
static uint32_t g_cat_done;

const cc_peer_catalog_t *cc_storage_peer_catalog(void)
{
	return &g_cat[g_cat_front];
}

static void catalog_job(void *context)
{
	(void)context;
	cc_peer_catalog_build(g_cat_ix, &g_cat[g_cat_front ^ 1u]);
	__atomic_store_n(&g_cat_done, 1, __ATOMIC_RELEASE);
}

static void catalog_tick(void)
{
	if (g_cat_busy && __atomic_load_n(&g_cat_done, __ATOMIC_ACQUIRE)) {
		g_cat_busy = false;
		g_cat_front ^= 1u;
		g_cat[g_cat_front].generation = ++g_cat_generation;
		cc_peer_publish_catalog(&g_cat[g_cat_front]);
	}
	const cc_crate_index_t *ix = cc_browser_index();
	if (g_cat_busy || cc_browser_busy() || ix->generation == g_cat_index_gen)
		return;
	g_cat_ix = ix;
	__atomic_store_n(&g_cat_done, 0, __ATOMIC_RELEASE);
	if (cc_worker_submit(cc_storage_worker(), catalog_job, NULL)) {
		g_cat_busy = true;
		g_cat_index_gen = ix->generation;
	}
}

// --- Clip cache ------------------------------------------------------------------------------------

static pthread_mutex_t g_cache_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_last_cache[CC_PATH_MAX];
static uint8_t g_cache_io[CACHE_IO];

bool cc_clip_should_cache(const char *source)
{
	if (!source || !source[0])
		return false;
	const cc_drive_t d = cc_vfs_drive_of(source);
	if (d == CC_DRIVE_PEER || d == CC_DRIVE_DVD)
		return true;
	char canon[CC_PATH_MAX];
	if (!cc_vfs_normalize(source, canon, sizeof canon))
		return false;
	const char *roots[2] = { CC_RIP_DEFAULT_DEST, NULL };
	static cc_rip_status_t st; // Core 0 (cc_crate_assign); kept off the stack
	cc_ripper_snapshot(&st);
	if (st.dest[0])
		roots[1] = st.dest;
	for (uint32_t i = 0; i < 2; i++) {
		char root[CC_PATH_MAX];
		if (!roots[i] || !cc_vfs_normalize(roots[i], root, sizeof root))
			continue;
		const size_t n = strlen(root);
		if (cc_str_iprefix(canon, root) && (canon[n] == '\\' || canon[n] == 0))
			return true;
	}
	return false;
}

bool cc_clip_cache_write(const char *name, const int16_t *pcm, uint32_t frames, uint32_t channels, uint32_t rate,
	char *out_path, size_t out_size)
{
	if (out_size)
		out_path[0] = 0;
	if (!pcm || !frames || channels < 1 || channels > 2 || !rate)
		return false;
	const uint64_t bytes = (uint64_t)frames * channels * 2u;
	if (bytes > 0x7FFFFFFFu - CC_WAV_HEADER_BYTES)
		return false;
	pthread_mutex_lock(&g_cache_lock);
	// Content hash in the name: two different clips from one source never overwrite each other, and
	// the same clip assigned twice reuses its file.
	const uint32_t total = frames * channels;
	const uint32_t per = CACHE_IO / 2;
	uint32_t crc = cc_crc32_begin();
	for (uint32_t i = 0; i < total; i += per) {
		const uint32_t n = total - i < per ? total - i : per;
		cc_pcm16_host_to_le(g_cache_io, pcm + i, n);
		crc = cc_crc32_update(crc, g_cache_io, 2u * n);
	}
	crc = cc_crc32_end(crc);
	char stem[CC_FATX_NAME_MAX + 1], clean[CC_FATX_NAME_MAX + 1], file[CC_FATX_NAME_MAX + 1], path[CC_PATH_MAX],
		part[CC_PATH_MAX];
	stem_of(name && name[0] ? name : "clip", stem, sizeof stem);
	cc_fatx_name(stem, clean, sizeof clean, CC_FATX_NAME_MAX - 13); // + "_XXXXXXXX.wav"
	CC_FMT(file, sizeof file, "%s_%08X.wav", clean, (unsigned)crc);
	bool ok = cc_path_join(path, sizeof path, CC_CLIP_CACHE_DIR, file) && cc_fmt(part, sizeof part, "%s.part", path);
	uint64_t have = 0;
	if (ok && !(cc_vfs_stat(path, &have, NULL) && have == bytes + CC_WAV_HEADER_BYTES)) {
		cc_file_t f;
		ok = cc_vfs_mkdirs(CC_CLIP_CACHE_DIR) && cc_file_create(&f, part);
		if (ok) {
			uint8_t hdr[CC_WAV_HEADER_BYTES];
			cc_wav_write_header(hdr, rate, (uint16_t)channels, 16, (uint32_t)bytes);
			ok = cc_file_write(&f, hdr, sizeof hdr);
			for (uint32_t i = 0; i < total && ok; i += per) {
				const uint32_t n = total - i < per ? total - i : per;
				cc_pcm16_host_to_le(g_cache_io, pcm + i, n);
				ok = cc_file_write(&f, g_cache_io, 2u * n);
			}
			cc_file_close(&f); // FATX: closed before the rename
			if (!ok || !cc_vfs_rename_replace(part, path)) {
				cc_vfs_remove(part);
				ok = false;
			}
		}
	}
	if (ok) {
		cc_str_copy(g_last_cache, sizeof g_last_cache, path);
		cc_str_copy(out_path, out_size, path);
	}
	pthread_mutex_unlock(&g_cache_lock);
	if (!ok)
		CC_LOGW("cache", "could not cache %s", file);
	return ok;
}

bool cc_storage_last_cache(char *out, size_t cap)
{
	pthread_mutex_lock(&g_cache_lock);
	cc_str_copy(out, cap, g_last_cache);
	pthread_mutex_unlock(&g_cache_lock);
	return cap && out[0];
}

// --- Crate Digger chains (open / preview) ------------------------------------------------------------

typedef enum { STEP_BROWSE = 1, STEP_OPEN_BANK, STEP_LOAD, STEP_LOAD_ENTRY, STEP_PREVIEW } step_t;

static struct {
	uint8_t steps[CHAIN_MAX];
	uint32_t count, next;
	bool waiting; // the last step was issued; check its result once the crate is idle
	char path[CC_PATH_MAX];
	char title[64];
} g_chain;

static bool chain_step_ok(step_t s)
{
	switch (s) {
	case STEP_BROWSE:
		return cc_crate_listing()->count > 0;
	case STEP_OPEN_BANK:
		return cc_crate_bank()->open;
	case STEP_LOAD:
	case STEP_LOAD_ENTRY:
		return cc_crate_lab_ready();
	default:
		return true;
	}
}

static bool chain_issue(step_t s)
{
	switch (s) {
	case STEP_BROWSE:
		return cc_crate_browse(g_chain.path);
	case STEP_OPEN_BANK:
		return cc_crate_listing()->count > 0 && cc_crate_open_bank(0);
	case STEP_LOAD:
		return cc_crate_load_path_named(g_chain.path, 0, g_chain.title);
	case STEP_LOAD_ENTRY: {
		const cc_crate_bank_view_t *b = cc_crate_bank();
		for (uint32_t i = 0; i < b->count; i++)
			if (b->entries[i].decodable)
				return cc_crate_load(b->file_index, i);
		return false;
	}
	case STEP_PREVIEW:
		return cc_crate_preview();
	}
	return false;
}

static void chain_tick(void)
{
	while (g_chain.next <= g_chain.count && g_chain.count) {
		if (cc_crate_busy())
			return;
		if (g_chain.waiting) {
			g_chain.waiting = false;
			if (!chain_step_ok((step_t)g_chain.steps[g_chain.next - 1])) {
				CC_FMT(g_msg, sizeof g_msg, "%s", cc_crate_status());
				g_chain.count = 0;
				return;
			}
		}
		if (g_chain.next == g_chain.count) {
			g_chain.count = 0; // done
			return;
		}
		if (!chain_issue((step_t)g_chain.steps[g_chain.next])) {
			CC_FMT(g_msg, sizeof g_msg, "Could not open %s", g_chain.title);
			g_chain.count = 0;
			return;
		}
		g_chain.next++;
		g_chain.waiting = true;
	}
}

static bool chain_start(const char *path, const step_t *steps, uint32_t n)
{
	if (g_chain.count || cc_crate_busy() || n > CHAIN_MAX)
		return false;
	cc_str_copy(g_chain.path, sizeof g_chain.path, path);
	cc_peer_media_title(path, g_chain.title, sizeof g_chain.title);
	for (uint32_t i = 0; i < n; i++)
		g_chain.steps[i] = (uint8_t)steps[i];
	g_chain.count = n;
	g_chain.next = 0;
	g_chain.waiting = false;
	CC_FMT(g_msg, sizeof g_msg, "Opening %s", g_chain.title);
	chain_tick(); // issues the first step now
	return g_chain.next > 0;
}

// --- Projects --------------------------------------------------------------------------------------

static cc_song_t g_proj_song;
static char g_proj_path[CC_PATH_MAX];
static cc_project_result_t g_proj_result;
static uint32_t g_proj_done;
static bool g_proj_busy, g_proj_ready;

static void project_job(void *context)
{
	(void)context;
	g_proj_result = cc_project_load_ex(g_proj_path, &g_proj_song, true, true);
	__atomic_store_n(&g_proj_done, 1, __ATOMIC_RELEASE);
}

static bool project_open(const char *path)
{
	if (g_proj_busy || !cc_str_copy(g_proj_path, sizeof g_proj_path, path))
		return false;
	g_proj_ready = false;
	__atomic_store_n(&g_proj_done, 0, __ATOMIC_RELEASE);
	if (!cc_worker_submit(cc_storage_worker(), project_job, NULL))
		return false;
	g_proj_busy = true;
	char t[64];
	cc_peer_media_title(path, t, sizeof t);
	CC_FMT(g_msg, sizeof g_msg, "Loading project %s", t);
	return true;
}

static void project_tick(void)
{
	if (!g_proj_busy || !__atomic_load_n(&g_proj_done, __ATOMIC_ACQUIRE))
		return;
	g_proj_busy = false;
	g_proj_ready = g_proj_result == CC_PROJECT_OK;
	cc_slot_flush(); // the project's samples go live with it
	char t[64];
	cc_peer_media_title(g_proj_path, t, sizeof t);
	if (g_proj_ready)
		CC_FMT(g_msg, sizeof g_msg, "Project %s loaded", t);
	else
		CC_FMT(g_msg, sizeof g_msg, "Project %s: %s", t, cc_project_result_name(g_proj_result));
}

bool cc_storage_take_project(cc_song_t *out)
{
	if (!g_proj_ready || !out)
		return false;
	g_proj_ready = false;
	const uint32_t version = out->version;
	memcpy(out, &g_proj_song, sizeof *out);
	out->version = version + 1; // a load is a change the audio thread must pick up
	return true;
}

// --- Streamed playback ("stream" worker) -------------------------------------------------------------

typedef enum { ST_IDLE = 0, ST_LOADING, ST_PLAYING, ST_ENDED, ST_FAILED } stream_state_t;

typedef struct {
	char path[CC_PATH_MAX];
	char title[64];
	char from[CC_PEER_HANDLE_MAX + 8];
} stream_req_t;

static stream_req_t g_sreq[4];      // by serial & 3 (Core 0 writes before submitting)
static uint32_t g_sserial;           // bumped by Core 0 on every play/stop (atomic)
static struct {
	uint32_t serial;                 // the request these fields describe
	uint32_t state;                  // stream_state_t
	uint32_t rate;
	uint32_t total_out;              // track length in 48 kHz frames (32-bit: no 64-bit atomics on Xenon)
	uint32_t pushed;                 // 48 kHz frames handed to the engine
	char msg[96];
} g_sst;                             // written by the stream job, read by Core 0
static uint8_t g_sio[STREAM_IO];
static int16_t g_sconv[STREAM_SRC_MAX * 2];
static int16_t g_sout[(STREAM_CHUNK_OUT + 64) * 2];
static bool g_monitor;

static bool stream_current(uint32_t serial)
{
	return __atomic_load_n(&g_sserial, __ATOMIC_ACQUIRE) == serial;
}

static bool push_all(const int16_t *pcm, uint32_t frames, uint32_t serial)
{
	uint32_t done = 0;
	while (done < frames) {
		done += cc_audio_stream_write(pcm + 2 * done, frames - done);
		if (done < frames) {
			if (!stream_current(serial))
				return false;
			cc_thread_sleep_ms(5);
		}
	}
	__atomic_store_n(&g_sst.pushed, g_sst.pushed + frames, __ATOMIC_RELEASE);
	return true;
}

static void stream_job(void *context)
{
	const uint32_t serial = (uint32_t)(uintptr_t)context;
	if (!stream_current(serial))
		return; // superseded before it started
	const stream_req_t *rq = &g_sreq[serial & 3u];
	__atomic_store_n(&g_sst.state, ST_LOADING, __ATOMIC_RELEASE);
	__atomic_store_n(&g_sst.pushed, 0u, __ATOMIC_RELEASE);
	g_sst.total_out = 0;
	g_sst.rate = 0;
	g_sst.msg[0] = 0;
	__atomic_store_n(&g_sst.serial, serial, __ATOMIC_RELEASE);
	cc_audio_stream_clear(); // this job is the stream input's producer from here on
	cc_file_t f;
	cc_wav_info_t wi;
	const bool opened = cc_file_open_read(&f, rq->path);
	const uint64_t size = opened ? cc_file_size(&f) : 0;
	const size_t got = opened ? cc_file_read(&f, g_sio, 64 * 1024) : 0;
	if (!opened || !cc_wav_parse(g_sio, got, size, &wi) || !wi.rate) {
		if (opened)
			cc_file_close(&f);
		CC_FMT(g_sst.msg, sizeof g_sst.msg, opened ? "Unsupported audio format" : "Cannot open the track");
		__atomic_store_n(&g_sst.state, ST_FAILED, __ATOMIC_RELEASE);
		return;
	}
	const uint32_t ch = cc_wav_out_channels(&wi), unit = wi.block_align, fpu = cc_wav_frame_quantum(&wi);
	g_sst.rate = wi.rate;
	g_sst.total_out = (uint32_t)((uint64_t)wi.frames * CC_AUDIO_RATE / wi.rate);
	__atomic_store_n(&g_sst.state, ST_PLAYING, __ATOMIC_RELEASE);
	const double step = (double)wi.rate / CC_AUDIO_RATE;
	double pos = 0.0;                // in the current chunk's source frames (may start at -1: prev)
	int16_t prev[2] = { 0, 0 };
	uint32_t src_done = 0;
	uint64_t off = wi.data_offset;
	uint32_t max_units = STREAM_IO / unit;
	if (max_units * fpu > STREAM_SRC_MAX)
		max_units = STREAM_SRC_MAX / fpu;
	bool stopped = false;
	while (src_done < wi.frames) {
		if (!stream_current(serial)) {
			stopped = true;
			break;
		}
		const uint32_t fill = cc_audio_stream_fill();
		if (fill >= STREAM_TARGET) {
			cc_thread_sleep_ms(10);
			continue;
		}
		uint32_t want_out = STREAM_TARGET - fill;
		if (want_out > STREAM_CHUNK_OUT)
			want_out = STREAM_CHUNK_OUT;
		uint32_t want_src = (uint32_t)(want_out * step) + 2;
		if (want_src > wi.frames - src_done)
			want_src = wi.frames - src_done;
		uint32_t units = (want_src + fpu - 1) / fpu;
		if (units > max_units)
			units = max_units;
		if (!units)
			units = 1;
		const size_t r = cc_file_pread(&f, g_sio, (size_t)units * unit, off);
		const uint32_t ok_units = (uint32_t)(r / unit);
		if (!ok_units)
			break; // read error / truncated: play what was decoded
		uint32_t n = ok_units * fpu;
		if (n > wi.frames - src_done)
			n = wi.frames - src_done;
		n = cc_wav_convert(&wi, g_sio, n, g_sconv);
		off += (uint64_t)ok_units * unit;
		src_done += n;
		if (!n)
			break;
		// To 48 kHz stereo: a straight copy at 48 kHz, else linear interpolation carried across chunks.
		uint32_t out = 0;
		if (wi.rate == CC_AUDIO_RATE) {
			for (uint32_t i = 0; i < n; i++) {
				g_sout[2 * out] = g_sconv[i * ch];
				g_sout[2 * out + 1] = g_sconv[i * ch + ch - 1];
				if (++out == STREAM_CHUNK_OUT + 64) {
					if (!push_all(g_sout, out, serial)) {
						stopped = true;
						break;
					}
					out = 0;
				}
			}
		} else {
			while (pos < (double)n - 1.0) {
				const int32_t i0 = pos < 0.0 ? -1 : (int32_t)pos;
				const float t = (float)(pos - i0);
				for (uint32_t c = 0; c < 2; c++) {
					const uint32_t cc = ch == 1 ? 0 : c;
					const float a = i0 < 0 ? prev[c] : g_sconv[(uint32_t)i0 * ch + cc];
					const float b = g_sconv[(uint32_t)(i0 + 1) * ch + cc];
					g_sout[2 * out + c] = (int16_t)(a + (b - a) * t);
				}
				pos += step;
				if (++out == STREAM_CHUNK_OUT + 64) {
					if (!push_all(g_sout, out, serial)) {
						stopped = true;
						break;
					}
					out = 0;
				}
			}
			pos -= (double)n;
			prev[0] = g_sconv[(n - 1) * ch];
			prev[1] = g_sconv[(n - 1) * ch + ch - 1];
		}
		if (stopped || (out && !push_all(g_sout, out, serial))) {
			stopped = true;
			break;
		}
	}
	cc_file_close(&f);
	if (!stopped) {
		// End of the track: let the engine play out what is buffered.
		while (cc_audio_stream_fill() > 0 && stream_current(serial))
			cc_thread_sleep_ms(10);
		stopped = !stream_current(serial);
	}
	if (stopped)
		cc_audio_stream_clear();
	__atomic_store_n(&g_sst.state, stopped ? ST_IDLE : ST_ENDED, __ATOMIC_RELEASE);
}

bool cc_storage_play_media(const char *path, const char *title)
{
	if (!path || !path[0] || !cc_stream_worker()->started)
		return false;
	g_monitor = false; // one producer for the stream input: the song wins over the movie scrub
	const uint32_t serial = __atomic_load_n(&g_sserial, __ATOMIC_RELAXED) + 1;
	stream_req_t *rq = &g_sreq[serial & 3u];
	cc_str_copy(rq->path, sizeof rq->path, path);
	if (title && title[0])
		cc_str_copy(rq->title, sizeof rq->title, title);
	else
		cc_peer_media_title(path, rq->title, sizeof rq->title);
	cc_peer_media_label(path, rq->from, sizeof rq->from);
	__atomic_store_n(&g_sserial, serial, __ATOMIC_RELEASE);
	if (!cc_worker_submit(cc_stream_worker(), stream_job, (void *)(uintptr_t)serial))
		return false;
	CC_FMT(g_msg, sizeof g_msg, "Streaming %s", rq->title);
	return true;
}

bool cc_storage_play_remote(uint32_t slot, uint32_t item_id)
{
	char path[CC_PATH_MAX];
	const cc_peer_item_t *it = remote_item(slot, item_id);
	if (!cc_storage_remote_path(slot, item_id, path, sizeof path) || !cc_path_has_ext(path, ".wav"))
		return false;
	return cc_storage_play_media(path, it ? it->title : NULL);
}

void cc_storage_stop_remote(void)
{
	__atomic_add_fetch(&g_sserial, 1, __ATOMIC_ACQ_REL); // the running job sees it and clears the input
}

bool cc_storage_remote_playing(void)
{
	const uint32_t serial = __atomic_load_n(&g_sserial, __ATOMIC_ACQUIRE);
	const uint32_t running = __atomic_load_n(&g_sst.serial, __ATOMIC_ACQUIRE);
	if (!cc_worker_idle(cc_stream_worker()) && running != serial)
		return true; // queued, not started yet
	const uint32_t st = __atomic_load_n(&g_sst.state, __ATOMIC_ACQUIRE);
	return running == serial && (st == ST_LOADING || st == ST_PLAYING);
}

static void fmt_mmss(char *out, size_t cap, uint64_t frames)
{
	const uint64_t s = frames / CC_AUDIO_RATE;
	CC_FMT(out, cap, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

void cc_storage_remote_status(char *out, size_t cap)
{
	if (!cap)
		return;
	out[0] = 0;
	const uint32_t serial = __atomic_load_n(&g_sserial, __ATOMIC_ACQUIRE);
	const stream_req_t *rq = &g_sreq[serial & 3u];
	const bool remote = cc_vfs_drive_of(rq->path) == CC_DRIVE_PEER;
	if (__atomic_load_n(&g_sst.serial, __ATOMIC_ACQUIRE) != serial) {
		if (!cc_worker_idle(cc_stream_worker()))
			CC_FMT(out, cap, "BUFFERING  %s", rq->title);
		return;
	}
	const uint32_t st = __atomic_load_n(&g_sst.state, __ATOMIC_ACQUIRE);
	if (st == ST_FAILED) {
		CC_FMT(out, cap, "STREAM FAILED  %s  %s", rq->title, g_sst.msg);
		return;
	}
	if (st != ST_PLAYING && st != ST_LOADING)
		return;
	const uint32_t fill = cc_audio_stream_fill();
	const uint32_t pushed = __atomic_load_n(&g_sst.pushed, __ATOMIC_ACQUIRE);
	const uint32_t played = pushed > fill ? pushed - fill : 0;
	char at[16], len[16], from[48];
	fmt_mmss(at, sizeof at, played);
	fmt_mmss(len, sizeof len, g_sst.total_out);
	from[0] = 0;
	if (remote)
		CC_FMT(from, sizeof from, "  from %s", rq->from + (cc_str_iprefix(rq->from, "PEER ") ? 5 : 0));
	CC_FMT(out, cap, "%s  %s%s  %s / %s  BUF %u%%", remote ? "STREAMING" : "PLAYING", rq->title, from, at, len,
		(unsigned)((uint64_t)fill * 100u / STREAM_TARGET > 100 ? 100 : (uint64_t)fill * 100u / STREAM_TARGET));
}

// --- Movie scrub monitor and movie slice assign --------------------------------------------------------

void cc_storage_movie_monitor(bool on)
{
	if (on && !g_monitor) {
		cc_storage_stop_remote();
		g_monitor = true;
	} else if (!on) {
		g_monitor = false;
	}
}

bool cc_storage_movie_monitoring(void)
{
	return g_monitor;
}

static bool g_monitor_owner; // Core 0 is the stream input's producer right now

static void monitor_tick(void)
{
	static int16_t buf[MONITOR_MAX * 2];
	// Core 0 may produce only while the streamer is idle (one producer at a time).
	const bool can = g_monitor && cc_worker_idle(cc_stream_worker()) && !cc_movie_busy();
	if (!can) {
		if (g_monitor_owner && cc_worker_idle(cc_stream_worker()))
			cc_audio_stream_clear();
		g_monitor_owner = false;
		return;
	}
	if (!g_monitor_owner) {
		cc_audio_stream_clear();
		g_monitor_owner = true;
	}
	const uint32_t fill = cc_audio_stream_fill();
	if (fill >= MONITOR_AHEAD)
		return;
	uint32_t n = MONITOR_AHEAD - fill;
	if (n > MONITOR_MAX)
		n = MONITOR_MAX;
	cc_movie_render(cc_movie(), buf, n, CC_AUDIO_RATE);
	cc_audio_stream_write(buf, n);
}

static char g_movie_title[64]; // catalogue title of the movie opened here ("" = use the file name)
static char g_movie_file[64];  // ... and the file name it was opened from (cc_movie()->name once loaded)

static struct {
	uint32_t a, b, channels, rate, slot;
	bool reverse, ok, busy;
	char name[64];
	char cache[CC_PATH_MAX];
	uint32_t done;
} g_mv;

static void movie_assign_job(void *context)
{
	(void)context;
	const cc_movie_t *m = cc_movie();
	const uint32_t n = g_mv.b - g_mv.a, ch = g_mv.channels;
	uint32_t ticket;
	int16_t *dst = cc_slot_reserve(n, ch, &ticket);
	g_mv.ok = false;
	g_mv.cache[0] = 0;
	if (dst) {
		if (!g_mv.reverse) {
			memcpy(dst, m->pcm + (size_t)g_mv.a * ch, (size_t)n * ch * sizeof(int16_t));
		} else {
			for (uint32_t i = 0; i < n; i++)
				for (uint32_t c = 0; c < ch; c++)
					dst[(size_t)i * ch + c] = m->pcm[(size_t)(g_mv.b - 1 - i) * ch + c];
		}
		if (cc_clip_cache_write(g_mv.name, dst, n, ch, g_mv.rate, g_mv.cache, sizeof g_mv.cache))
			cc_slot_set_source(ticket, g_mv.cache);
		g_mv.ok = cc_slot_commit_deferred(g_mv.slot, ticket, n, ch, g_mv.rate, 60);
	}
	__atomic_store_n(&g_mv.done, 1, __ATOMIC_RELEASE);
}

int32_t cc_storage_movie_assign(cc_song_t *song, uint32_t track)
{
	cc_movie_t *m = cc_movie();
	// Not while a Crate Digger export is in flight: both pick "the first free slot" before either commits.
	if (!song || track >= CC_DRUMKIT_TRACKS || g_mv.busy || cc_movie_busy() || cc_crate_busy() || !m->frames)
		return -1;
	const uint32_t in = m->in_set ? m->in : 0;
	const uint32_t out = m->out_set ? m->out : m->frames;
	const bool reverse = out < in;
	uint32_t a = reverse ? out : in, b = reverse ? in : out;
	if (b > m->frames)
		b = m->frames;
	if (b <= a + 1)
		return -1;
	const cc_track_t *t = &song->tracks[track];
	const uint32_t slot = (t->kit == CC_KIT_USER_WAV && t->sample_slot < CC_CRATE_PREVIEW_SLOT) ? t->sample_slot :
		cc_slot_find_free(0);
	if (slot >= CC_CRATE_PREVIEW_SLOT)
		return -1;
	g_mv.a = a;
	g_mv.b = b;
	g_mv.reverse = reverse;
	g_mv.channels = m->channels;
	g_mv.rate = m->rate;
	g_mv.slot = slot;
	char stem[48];
	stem_of(g_movie_title[0] && !strcmp(m->name, g_movie_file) ? g_movie_title : m->name, stem, sizeof stem);
	CC_FMT(g_mv.name, sizeof g_mv.name, "%s_%us", stem, (unsigned)(a / (m->rate ? m->rate : 1)));
	__atomic_store_n(&g_mv.done, 0, __ATOMIC_RELEASE);
	if (!cc_worker_submit(cc_storage_worker(), movie_assign_job, NULL))
		return -1;
	g_mv.busy = true;
	cc_lab_assign(song, track, slot, false);
	return (int32_t)slot;
}

bool cc_storage_movie_assign_busy(void)
{
	return g_mv.busy;
}

static void movie_assign_tick(void)
{
	if (!g_mv.busy || !__atomic_load_n(&g_mv.done, __ATOMIC_ACQUIRE))
		return;
	g_mv.busy = false;
	cc_slot_flush();
	if (g_mv.ok)
		CC_FMT(g_msg, sizeof g_msg, g_mv.cache[0] ? "Movie slice in slot %u, cached" : "Movie slice in slot %u",
			(unsigned)g_mv.slot);
	else
		CC_FMT(g_msg, sizeof g_msg, "Slot memory full (slot %u)", (unsigned)g_mv.slot);
}

// --- Open / preview dispatch -------------------------------------------------------------------------

static bool is_audio_bank(const char *p)
{
	return cc_path_has_ext(p, ".xwb");
}

static bool is_video(const char *p)
{
	return cc_path_has_ext(p, ".vob") || cc_path_has_ext(p, ".mpg") || cc_path_has_ext(p, ".mpeg");
}

static bool is_project(const char *p)
{
	return cc_path_has_ext(p, ".x360g") || cc_path_has_ext(p, ".x360gb");
}

bool cc_storage_open_media(const char *path)
{
	if (!path || !path[0])
		return false;
	if (is_video(path)) {
		if (!cc_movie_open(path, 0.0f))
			return false;
		cc_peer_media_title(path, g_movie_title, sizeof g_movie_title);
		cc_str_copy(g_movie_file, sizeof g_movie_file, cc_path_basename(path));
		CC_FMT(g_msg, sizeof g_msg, "Loading movie audio: %s", g_movie_title);
		return true;
	}
	if (is_project(path))
		return project_open(path);
	if (cc_path_has_ext(path, ".wav")) {
		const cc_peer_item_t *it = remote_item_of(path);
		if (it && it->category == CC_SHARE_MUSIC)
			return cc_storage_play_media(path, it->title);
		static const step_t steps[] = { STEP_BROWSE };
		return chain_start(path, steps, 1);
	}
	if (is_audio_bank(path)) {
		static const step_t steps[] = { STEP_BROWSE, STEP_OPEN_BANK };
		return chain_start(path, steps, 2);
	}
	CC_FMT(g_msg, sizeof g_msg, "Unsupported file: %s", cc_path_basename(path));
	return false;
}

bool cc_storage_preview_media(const char *path)
{
	if (!path || !path[0])
		return false;
	if (cc_path_has_ext(path, ".wav")) {
		static const step_t steps[] = { STEP_BROWSE, STEP_LOAD, STEP_PREVIEW };
		return chain_start(path, steps, 3);
	}
	if (is_audio_bank(path)) {
		static const step_t steps[] = { STEP_BROWSE, STEP_OPEN_BANK, STEP_LOAD_ENTRY, STEP_PREVIEW };
		return chain_start(path, steps, 4);
	}
	return false;
}

bool cc_storage_open_remote(uint32_t slot, uint32_t item_id)
{
	char path[CC_PATH_MAX];
	if (!cc_storage_remote_path(slot, item_id, path, sizeof path)) {
		CC_FMT(g_msg, sizeof g_msg, "Item not in the peer's library (refresh it)");
		return false;
	}
	return cc_storage_open_media(path);
}

bool cc_storage_preview_remote(uint32_t slot, uint32_t item_id)
{
	char path[CC_PATH_MAX];
	return cc_storage_remote_path(slot, item_id, path, sizeof path) && cc_storage_preview_media(path);
}

// --- Wiring ---------------------------------------------------------------------------------------------

void cc_peer_media_init(void)
{
	g_cat_front = 0;
	g_cat[0].count = 0;
	g_cat[0].generation = ++g_cat_generation;
	g_cat_index_gen = ~0u;
	g_cat_busy = false;
	g_chain.count = 0;
	g_proj_busy = g_proj_ready = false;
	g_mv.busy = false;
	g_monitor = g_monitor_owner = false;
	g_msg[0] = 0;
	cc_peer_publish_catalog(&g_cat[0]); // once at start-up: an empty library until the index is read
}

void cc_peer_media_tick(void)
{
	catalog_tick();
	chain_tick();
	project_tick();
	movie_assign_tick();
	monitor_tick();
}

void cc_peer_media_shutdown(void)
{
	g_monitor = false;
	cc_storage_stop_remote();
	if (g_monitor_owner)
		cc_audio_stream_clear();
	g_monitor_owner = false;
}
