#include "file_browser.h"

#include <stdio.h>
#include <string.h>

#include "../core/cc_endian.h"
#include "../core/cc_log.h"
#include "crc32.h"
#include "meta_json.h"
#include "title_hdr.h"
#include "worker.h"

// ------------------------------------------------------------------------------------------------
// Crawl state (worker side). Static: one scan at a time, no allocation.

typedef struct {
	char name[CC_NAME_MAX];
	uint8_t is_dir;
} entry_t;

typedef struct {
	entry_t e[CC_SCAN_DIR_ENTRIES];
	uint32_t n;
} level_t;

enum { HASH_SLOTS = 8192 }; // > 2 x CC_CRATE_MAX_ITEMS: open addressing stays short

typedef struct {
	const cc_scan_config_t *cfg;
	cc_crate_index_t *out;
	const bool *cancel;
	cc_spsc_t *progress;
	uint32_t dirs;
	bool pinned_root;
	uint64_t last_report_us;
	uint32_t hash[HASH_SLOTS]; // FNV-1a of the path, 0 = empty
} scan_t;

static level_t g_levels[CC_SCAN_DEPTH_MAX + 2]; // + 1 for a GOD title's 00007000 listing
static scan_t g_scan;
static uint8_t g_hdr_scratch[CC_XEX_HEADER_READ];
static char g_meta_buf[CC_META_JSON_MAX];

static const char *const g_skip[] = { "$SystemUpdate", "Cache", "SystemAux", "$RECYCLE.BIN", "System Volume Information" };

static bool skipped(const char *name)
{
	for (size_t i = 0; i < sizeof g_skip / sizeof g_skip[0]; i++)
		if (cc_str_ieq(name, g_skip[i]))
			return true;
	return false;
}

static bool cancelled(const scan_t *s)
{
	return s->cancel && __atomic_load_n(s->cancel, __ATOMIC_ACQUIRE);
}

static uint32_t path_hash(const char *p)
{
	uint32_t h = 2166136261u;
	for (; *p; p++) {
		char c = *p;
		if (c >= 'A' && c <= 'Z')
			c = (char)(c - 'A' + 'a');
		h = (h ^ (uint8_t)c) * 16777619u;
	}
	return h ? h : 1u;
}

// Returns false if the path is already indexed (pinned folders overlapping a scanned drive).
static bool hash_insert(scan_t *s, const char *path)
{
	const uint32_t h = path_hash(path);
	for (uint32_t i = 0, slot = h & (HASH_SLOTS - 1); i < HASH_SLOTS; i++, slot = (slot + 1) & (HASH_SLOTS - 1)) {
		if (s->hash[slot] == 0) {
			s->hash[slot] = h;
			return true;
		}
		if (s->hash[slot] == h) {
			// Same hash: confirm against the stored paths (collisions are rare; a linear check is fine).
			for (uint32_t k = 0; k < s->out->count; k++)
				if (cc_str_ieq(s->out->items[k].path, path))
					return false;
		}
	}
	return true;
}

static cc_crate_item_t *add_item(scan_t *s, cc_item_kind_t kind, const char *path, const char *name, uint32_t depth)
{
	if (!hash_insert(s, path))
		return NULL;
	if (s->out->count >= CC_CRATE_MAX_ITEMS) {
		s->out->truncated++;
		return NULL;
	}
	cc_crate_item_t *it = &s->out->items[s->out->count++];
	memset(it, 0, sizeof *it);
	it->kind = (uint8_t)kind;
	it->drive = (uint8_t)cc_vfs_drive_of(path);
	it->depth = (uint8_t)depth;
	it->flags = s->pinned_root ? CC_ITEM_PINNED : 0;
	cc_str_copy(it->path, sizeof it->path, path);
	cc_str_copy(it->name, sizeof it->name, name);
	return it;
}

static void report(scan_t *s, const char *dir, bool force)
{
	if (!s->progress)
		return;
	const uint64_t now = cc_time_us();
	if (!force && now - s->last_report_us < 50000)
		return; // ~20 updates a second is plenty for a progress line
	s->last_report_us = now;
	cc_scan_progress_t p;
	memset(&p, 0, sizeof p);
	p.dirs = s->dirs;
	p.items = s->out->count;
	cc_vfs_display(dir, p.current, sizeof p.current);
	(void)cc_spsc_push(s->progress, &p); // lossy by design: a full ring drops an intermediate update
}

// meta.json / cover.jpg beside a title, album or DVD folder.
static void apply_meta(cc_crate_item_t *it, const char *folder, const level_t *lv)
{
	bool have_meta = false, have_cover = false;
	for (uint32_t i = 0; i < lv->n; i++) {
		if (lv->e[i].is_dir)
			continue;
		if (cc_str_ieq(lv->e[i].name, "meta.json"))
			have_meta = true;
		if (cc_str_ieq(lv->e[i].name, "cover.jpg") || cc_str_ieq(lv->e[i].name, "cover.png"))
			have_cover = true;
	}
	if (have_cover)
		it->flags |= CC_ITEM_HAS_COVER;
	if (!have_meta)
		return;
	char path[CC_PATH_MAX];
	size_t len = 0;
	cc_meta_t m;
	if (cc_path_join(path, sizeof path, folder, "meta.json") && cc_vfs_read_all(path, g_meta_buf, sizeof g_meta_buf, &len) &&
		cc_meta_parse(g_meta_buf, len, &m)) {
		it->flags |= CC_ITEM_HAS_META;
		if (m.has_title && m.title[0])
			cc_str_copy(it->name, sizeof it->name, m.title);
		if (m.has_artist)
			cc_str_copy(it->artist, sizeof it->artist, m.artist);
		if (m.has_year)
			it->year = m.year;
		if (m.has_title_id && !it->title_id)
			it->title_id = m.title_id;
	}
}

static bool is_hex8(const char *s)
{
	if (strlen(s) != 8)
		return false;
	for (int i = 0; i < 8; i++) {
		const char c = s[i];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
			return false;
	}
	return true;
}

static bool is_audio(const char *name, cc_item_kind_t *kind)
{
	if (cc_path_has_ext(name, ".wav")) {
		*kind = CC_ITEM_WAV;
		return true;
	}
	if (cc_path_has_ext(name, ".xwb")) {
		*kind = CC_ITEM_XWB;
		return true;
	}
	if (cc_path_has_ext(name, ".mp3")) {
		*kind = CC_ITEM_MP3;
		return true;
	}
	return false;
}

// Files the classifier cares about; everything else is not even stored.
static bool interesting_file(const char *name)
{
	cc_item_kind_t k;
	return is_audio(name, &k) || cc_path_has_ext(name, ".xex") || cc_path_has_ext(name, ".xbe") ||
		cc_str_ieq(name, "meta.json") || cc_str_ieq(name, "cover.jpg") || cc_str_ieq(name, "cover.png") ||
		!strchr(name, '.'); // extension-less files: possible STFS/SVOD headers
}

static bool read_level(scan_t *s, const char *dir, level_t *lv)
{
	cc_dir_t d;
	lv->n = 0;
	if (!cc_dir_open(&d, dir))
		return false;
	cc_dirent_t e;
	uint32_t dropped = 0;
	while (cc_dir_next(&d, &e)) {
		if (e.is_dir ? skipped(e.name) : !interesting_file(e.name))
			continue;
		if (lv->n >= CC_SCAN_DIR_ENTRIES) {
			dropped++;
			continue;
		}
		cc_str_copy(lv->e[lv->n].name, sizeof lv->e[0].name, e.name);
		lv->e[lv->n].is_dir = e.is_dir;
		lv->n++;
	}
	cc_dir_close(&d); // closed before recursing: FATX can't rename/remove anything held open
	s->dirs++;
	if (dropped)
		CC_LOGW("crawler", "%s: %u entries over the per-folder limit skipped", dir, (unsigned)dropped);
	return true;
}

static int find_entry(const level_t *lv, const char *name, bool dir)
{
	for (uint32_t i = 0; i < lv->n; i++)
		if (lv->e[i].is_dir == dir && cc_str_ieq(lv->e[i].name, name))
			return (int)i;
	return -1;
}

// <TitleID>\00007000\<hash> + <hash>.data: one GOD item per header found.
static bool scan_god(scan_t *s, const char *title_dir, uint32_t depth)
{
	char content[CC_PATH_MAX];
	if (!cc_path_join(content, sizeof content, title_dir, "00007000") || depth + 1 > CC_SCAN_DEPTH_MAX + 1)
		return false;
	level_t *lv = &g_levels[depth + 1];
	if (!read_level(s, content, lv))
		return false;
	bool found = false;
	for (uint32_t i = 0; i < lv->n; i++) {
		if (lv->e[i].is_dir || strchr(lv->e[i].name, '.'))
			continue;
		char data_dir[CC_NAME_MAX + 8];
		snprintf(data_dir, sizeof data_dir, "%s.data", lv->e[i].name);
		if (find_entry(lv, data_dir, true) < 0)
			continue;
		char header[CC_PATH_MAX];
		cc_title_info_t ti;
		if (!cc_path_join(header, sizeof header, content, lv->e[i].name) ||
			!cc_title_read(header, 2, g_hdr_scratch, sizeof g_hdr_scratch, &ti))
			continue;
		cc_crate_item_t *it = add_item(s, CC_ITEM_X360_GOD, header, ti.name[0] ? ti.name : lv->e[i].name, depth);
		if (it) {
			it->title_id = ti.title_id;
			found = true;
		}
	}
	return found;
}

static void walk(scan_t *s, const char *dir, uint32_t depth)
{
	if (cancelled(s) || depth > CC_SCAN_DEPTH_MAX)
		return;
	level_t *lv = &g_levels[depth];
	if (!read_level(s, dir, lv))
		return;
	report(s, dir, false);

	// Title folders: classify and stop (their contents are browsed on demand).
	const int xex = find_entry(lv, "default.xex", false);
	const int xbe = find_entry(lv, "default.xbe", false);
	const char *folder_name = cc_path_basename(dir);
	char root_name[24];
	if (!folder_name[0] || folder_name[0] == '\\' || strchr(folder_name, ':')) {
		// A drive root (a disc in the tray, a USB stick holding VIDEO_TS / tracks at its top level):
		// name it after the drive, not "\".
		const cc_drive_t d = cc_vfs_drive_of(dir);
		const char *disp = (unsigned)d < CC_DRIVE_COUNT ? cc_vfs_drive_display(d) : "Drive";
		size_t n = strlen(disp);
		if (n && disp[n - 1] == ':')
			n--;
		snprintf(root_name, sizeof root_name, "%.*s %s", (int)n, disp, d == CC_DRIVE_DVD ? "Disc" : "Root");
		folder_name = root_name;
	}
	if (xex >= 0 || xbe >= 0) {
		char exe[CC_PATH_MAX];
		cc_title_info_t ti;
		memset(&ti, 0, sizeof ti);
		const bool is_xex = xex >= 0;
		const bool parsed = cc_path_join(exe, sizeof exe, dir, is_xex ? "default.xex" : "default.xbe") &&
			cc_title_read(exe, is_xex ? 1 : 0, g_hdr_scratch, sizeof g_hdr_scratch, &ti);
		cc_item_kind_t kind = CC_ITEM_XBOX_TITLE;
		if (is_xex)
			kind = parsed && cc_title_id_is_retail(ti.title_id) ? CC_ITEM_X360_TITLE : CC_ITEM_HOMEBREW;
		// XBE certificates carry the real name; an XEX's name is its folder unless meta.json says.
		const char *name = (!is_xex && parsed && ti.name[0]) ? ti.name : folder_name;
		cc_crate_item_t *it = add_item(s, kind, dir, name, depth);
		if (it) {
			it->title_id = ti.title_id;
			apply_meta(it, dir, lv);
		}
		return;
	}
	if (is_hex8(folder_name) && find_entry(lv, "00007000", true) >= 0) {
		if (scan_god(s, dir, depth))
			return;
	}

	// Loose executables (homebrew) and audio.
	uint32_t audio_tracks = 0;
	for (uint32_t i = 0; i < lv->n && !cancelled(s); i++) {
		if (lv->e[i].is_dir)
			continue;
		char path[CC_PATH_MAX];
		if (!cc_path_join(path, sizeof path, dir, lv->e[i].name))
			continue;
		cc_item_kind_t kind;
		if (cc_path_has_ext(lv->e[i].name, ".xex")) {
			add_item(s, CC_ITEM_HOMEBREW, path, lv->e[i].name, depth);
		} else if (is_audio(lv->e[i].name, &kind)) {
			cc_crate_item_t *it = add_item(s, kind, path, lv->e[i].name, depth);
			if (it)
				cc_vfs_stat(path, &it->bytes, NULL);
			if (kind != CC_ITEM_XWB)
				audio_tracks++;
		}
	}
	if (audio_tracks >= 2) {
		cc_crate_item_t *it = add_item(s, CC_ITEM_ALBUM, dir, folder_name, depth);
		if (it)
			apply_meta(it, dir, lv);
	}
	if (find_entry(lv, "VIDEO_TS", true) >= 0) {
		cc_crate_item_t *it = add_item(s, CC_ITEM_DVD_VIDEO, dir, folder_name, depth);
		if (it)
			apply_meta(it, dir, lv);
	}

	// Depth counts folder levels below the root: max_depth 5 reads down to root\1\2\3\4\5.
	if (depth >= s->cfg->max_depth)
		return;
	// Recurse. The level buffer for this depth stays valid: deeper calls use deeper levels.
	for (uint32_t i = 0; i < lv->n && !cancelled(s); i++) {
		if (!lv->e[i].is_dir || cc_str_ieq(lv->e[i].name, "VIDEO_TS"))
			continue;
		char sub[CC_PATH_MAX];
		if (cc_path_join(sub, sizeof sub, dir, lv->e[i].name))
			walk(s, sub, depth + 1);
	}
}

void cc_scan_config_default(cc_scan_config_t *cfg)
{
	memset(cfg, 0, sizeof *cfg);
	cfg->mode = CC_SCAN_AUTO_ALL;
	cfg->max_depth = CC_SCAN_DEPTH_DEFAULT;
	cfg->drive_mask = (uint8_t)(1u << CC_DRIVE_HDD | 1u << CC_DRIVE_USB0 | 1u << CC_DRIVE_USB1 | 1u << CC_DRIVE_USB2 |
		1u << CC_DRIVE_DVD);
}

// The final progress message of a scan (Core 0 swaps the index in when it arrives).
static void push_done(cc_spsc_t *progress, const cc_crate_index_t *out, bool was_cancelled)
{
	cc_scan_progress_t p;
	memset(&p, 0, sizeof p);
	p.dirs = out->dirs_scanned;
	p.items = out->count;
	p.done = 1;
	p.ok = !was_cancelled;
	p.cancelled = was_cancelled;
	cc_str_copy(p.current, sizeof p.current, p.cancelled ? "Scan cancelled" : "Scan complete");
	// The final message must arrive: wait for room (Core 0 drains every frame).
	for (uint32_t tries = 0; !cc_spsc_push(progress, &p) && tries < 2000; tries++)
		cc_thread_sleep_ms(1);
}

static bool scan_run(const cc_scan_config_t *cfg, cc_crate_index_t *out, const bool *cancel, cc_spsc_t *progress,
	bool send_done)
{
	scan_t *s = &g_scan;
	memset(s, 0, sizeof *s);
	s->cfg = cfg;
	s->out = out;
	s->cancel = cancel;
	s->progress = progress;
	out->count = 0;
	out->truncated = 0;
	out->drives_found = 0;
	cc_scan_config_t c = *cfg;
	if (c.max_depth < 1)
		c.max_depth = 1;
	if (c.max_depth > CC_SCAN_DEPTH_MAX)
		c.max_depth = CC_SCAN_DEPTH_MAX;
	s->cfg = &c;
	if (c.mode == CC_SCAN_AUTO_ALL) {
		for (uint32_t d = 0; d < CC_DRIVE_COUNT && !cancelled(s); d++) {
			if (!(c.drive_mask & (1u << d)))
				continue;
			char root[16];
			snprintf(root, sizeof root, "%s\\", cc_vfs_drive_prefix((cc_drive_t)d));
			cc_dir_t probe;
			if (cc_dir_open(&probe, root)) {
				cc_dir_close(&probe);
				out->drives_found |= (uint8_t)(1u << d);
			}
			walk(s, root, 0); // a missing drive just fails to open (ENOENT)
		}
	}
	s->pinned_root = true;
	for (uint32_t i = 0; i < c.pinned_count && i < CC_PINNED_MAX && !cancelled(s); i++)
		if (c.pinned[i][0]) {
			const cc_drive_t pd = cc_vfs_drive_of(c.pinned[i]);
			cc_dir_t probe;
			if ((unsigned)pd < CC_DRIVE_COUNT && cc_dir_open(&probe, c.pinned[i])) {
				cc_dir_close(&probe);
				out->drives_found |= (uint8_t)(1u << pd);
			}
			walk(s, c.pinned[i], 0);
		}
	out->dirs_scanned = s->dirs;
	if (progress && send_done)
		push_done(progress, out, cancelled(s));
	return !cancelled(s);
}

bool cc_scan_run(const cc_scan_config_t *cfg, cc_crate_index_t *out, const bool *cancel, cc_spsc_t *progress)
{
	return scan_run(cfg, out, cancel, progress, true);
}

// ------------------------------------------------------------------------------------------------
// Index cache: big-endian, versioned, CRC32 over the payload.
//   0x00 "CCIX"  0x04 version  0x08 flags  0x0C item count  0x10 payload bytes  0x14 CRC32(payload)
//   payload: config (mode, depth, drive mask, pinned count, pinned paths as u16 length + bytes),
//   then per item: kind, drive, depth, flags (u8), title ID, year (u32), bytes (u64),
//   name / artist (u8 length + bytes), path (u16 length + bytes).

enum { INDEX_HEADER = 24 };

uint32_t cc_index_max_bytes(void)
{
	return INDEX_HEADER + 4 + CC_PINNED_MAX * (2 + CC_PATH_MAX) +
		CC_CRATE_MAX_ITEMS * (4 + 4 + 4 + 8 + 1 + 64 + 1 + 48 + 2 + CC_PATH_MAX);
}

typedef struct {
	uint8_t *buf;
	uint32_t cap, pos;
	bool ok;
} wr_t;

static void w_bytes(wr_t *w, const void *p, uint32_t n)
{
	if (!w->ok || w->pos + n > w->cap) {
		w->ok = false;
		return;
	}
	memcpy(w->buf + w->pos, p, n);
	w->pos += n;
}
static void w_u8(wr_t *w, uint8_t v)
{
	w_bytes(w, &v, 1);
}
static void w_u16(wr_t *w, uint16_t v)
{
	uint8_t b[2];
	cc_wr_be16(b, v);
	w_bytes(w, b, 2);
}
static void w_u32(wr_t *w, uint32_t v)
{
	uint8_t b[4];
	cc_wr_be32(b, v);
	w_bytes(w, b, 4);
}
static void w_u64(wr_t *w, uint64_t v)
{
	uint8_t b[8];
	cc_wr_be64(b, v);
	w_bytes(w, b, 8);
}
static void w_str8(wr_t *w, const char *s, uint32_t max)
{
	uint32_t n = (uint32_t)strlen(s);
	if (n > max)
		n = max;
	w_u8(w, (uint8_t)n);
	w_bytes(w, s, n);
}
static void w_str16(wr_t *w, const char *s, uint32_t max)
{
	uint32_t n = (uint32_t)strlen(s);
	if (n > max)
		n = max;
	w_u16(w, (uint16_t)n);
	w_bytes(w, s, n);
}

uint32_t cc_index_encode(const cc_crate_index_t *index, const cc_scan_config_t *cfg, uint8_t *buf, uint32_t cap)
{
	wr_t w = { buf, cap, INDEX_HEADER, cap >= INDEX_HEADER };
	w_u8(&w, cfg->mode);
	w_u8(&w, cfg->max_depth);
	w_u8(&w, cfg->drive_mask);
	const uint8_t pins = cfg->pinned_count <= CC_PINNED_MAX ? cfg->pinned_count : CC_PINNED_MAX;
	w_u8(&w, pins);
	for (uint32_t i = 0; i < pins; i++)
		w_str16(&w, cfg->pinned[i], CC_PATH_MAX - 1);
	const uint32_t count = index->count <= CC_CRATE_MAX_ITEMS ? index->count : CC_CRATE_MAX_ITEMS;
	for (uint32_t i = 0; i < count; i++) {
		const cc_crate_item_t *it = &index->items[i];
		w_u8(&w, it->kind);
		w_u8(&w, it->drive);
		w_u8(&w, it->depth);
		w_u8(&w, it->flags);
		w_u32(&w, it->title_id);
		w_u32(&w, it->year);
		w_u64(&w, it->bytes);
		w_str8(&w, it->name, sizeof it->name - 1);
		w_str8(&w, it->artist, sizeof it->artist - 1);
		w_str16(&w, it->path, CC_PATH_MAX - 1);
	}
	if (!w.ok)
		return 0;
	const uint32_t payload = w.pos - INDEX_HEADER;
	cc_wr_be32(buf + 0x00, CC_INDEX_MAGIC);
	cc_wr_be32(buf + 0x04, CC_INDEX_VERSION);
	cc_wr_be32(buf + 0x08, 0);
	cc_wr_be32(buf + 0x0C, count);
	cc_wr_be32(buf + 0x10, payload);
	cc_wr_be32(buf + 0x14, cc_crc32(buf + INDEX_HEADER, payload));
	return w.pos;
}

typedef struct {
	const uint8_t *buf;
	uint32_t len, pos;
	bool ok;
} rd_t;

static const uint8_t *r_bytes(rd_t *r, uint32_t n)
{
	if (!r->ok || n > r->len - r->pos) {
		r->ok = false;
		return NULL;
	}
	const uint8_t *p = r->buf + r->pos;
	r->pos += n;
	return p;
}
static uint8_t r_u8(rd_t *r)
{
	const uint8_t *p = r_bytes(r, 1);
	return p ? *p : 0;
}
static uint16_t r_u16(rd_t *r)
{
	const uint8_t *p = r_bytes(r, 2);
	return p ? cc_rd_be16(p) : 0;
}
static uint32_t r_u32(rd_t *r)
{
	const uint8_t *p = r_bytes(r, 4);
	return p ? cc_rd_be32(p) : 0;
}
static uint64_t r_u64(rd_t *r)
{
	const uint8_t *p = r_bytes(r, 8);
	return p ? cc_rd_be64(p) : 0;
}
static void r_str(rd_t *r, uint32_t n, char *dst, size_t cap)
{
	const uint8_t *p = r_bytes(r, n);
	if (!p || n >= cap) {
		r->ok = false;
		dst[0] = 0;
		return;
	}
	for (uint32_t i = 0; i < n; i++) {
		if (p[i] == 0) {
			r->ok = false; // embedded NULs never come from our writer
			break;
		}
		dst[i] = (char)p[i];
	}
	dst[n] = 0;
}

bool cc_index_decode(const uint8_t *buf, uint32_t len, cc_crate_index_t *index, cc_scan_config_t *cfg)
{
	if (len < INDEX_HEADER || cc_rd_be32(buf) != CC_INDEX_MAGIC || cc_rd_be32(buf + 4) != CC_INDEX_VERSION)
		return false;
	const uint32_t count = cc_rd_be32(buf + 0x0C);
	const uint32_t payload = cc_rd_be32(buf + 0x10);
	if (count > CC_CRATE_MAX_ITEMS || payload != len - INDEX_HEADER ||
		cc_crc32(buf + INDEX_HEADER, payload) != cc_rd_be32(buf + 0x14))
		return false;
	rd_t r = { buf, len, INDEX_HEADER, true };
	cc_scan_config_t c;
	memset(&c, 0, sizeof c);
	c.mode = r_u8(&r);
	c.max_depth = r_u8(&r);
	c.drive_mask = r_u8(&r);
	c.pinned_count = r_u8(&r);
	if (c.mode > CC_SCAN_PINNED_ONLY || c.max_depth < 1 || c.max_depth > CC_SCAN_DEPTH_MAX || c.pinned_count > CC_PINNED_MAX)
		return false;
	for (uint32_t i = 0; i < c.pinned_count && r.ok; i++)
		r_str(&r, r_u16(&r), c.pinned[i], sizeof c.pinned[i]);
	for (uint32_t i = 0; i < count && r.ok; i++) {
		cc_crate_item_t *it = &index->items[i];
		memset(it, 0, sizeof *it);
		it->kind = r_u8(&r);
		it->drive = r_u8(&r);
		it->depth = r_u8(&r);
		it->flags = r_u8(&r);
		it->title_id = r_u32(&r);
		it->year = r_u32(&r);
		it->bytes = r_u64(&r);
		r_str(&r, r_u8(&r), it->name, sizeof it->name);
		r_str(&r, r_u8(&r), it->artist, sizeof it->artist);
		r_str(&r, r_u16(&r), it->path, sizeof it->path);
		if (it->kind == CC_ITEM_NONE || it->kind >= CC_ITEM_KIND_COUNT)
			r.ok = false;
	}
	if (!r.ok || r.pos != len)
		return false;
	index->count = count;
	index->truncated = 0;
	if (cfg)
		*cfg = c;
	return true;
}

static uint8_t g_index_buf[INDEX_HEADER + 4 + CC_PINNED_MAX * (2 + CC_PATH_MAX) +
	CC_CRATE_MAX_ITEMS * (4 + 4 + 4 + 8 + 1 + 64 + 1 + 48 + 2 + CC_PATH_MAX)];
CC_STATIC_ASSERT(sizeof(g_index_buf) >= INDEX_HEADER, "index buffer");

bool cc_index_save(const char *path, const cc_crate_index_t *index, const cc_scan_config_t *cfg)
{
	const uint32_t n = cc_index_encode(index, cfg, g_index_buf, sizeof g_index_buf);
	char dir[CC_PATH_MAX];
	cc_path_parent(path, dir, sizeof dir);
	cc_vfs_mkdirs(dir);
	return n && cc_vfs_write_atomic(path, g_index_buf, n);
}

bool cc_index_load(const char *path, cc_crate_index_t *index, cc_scan_config_t *cfg)
{
	size_t len = 0;
	if (!cc_vfs_read_all(path, g_index_buf, sizeof g_index_buf, &len))
		return false;
	return cc_index_decode(g_index_buf, (uint32_t)len, index, cfg);
}

// ------------------------------------------------------------------------------------------------
// Core 0 front end.

static cc_crate_index_t g_index_a, g_index_b;
static cc_crate_index_t *g_front = &g_index_a, *g_back = &g_index_b;
static cc_scan_config_t g_config;      // Core 0's copy (edited by the File Browser)
static cc_scan_config_t g_job_config;  // the worker's copy for the running job
static cc_scan_config_t g_loaded_config;
static cc_scan_progress_t g_progress_ring_storage[32];
static cc_spsc_t g_progress_ring;
static cc_scan_progress_t g_progress;
static bool g_cancel;
static bool g_busy;          // Core 0: a job is queued or running
static bool g_job_is_load;   // the job in flight loads the cache instead of scanning
static bool g_job_ok;        // written by the worker before its final progress message
static bool g_initialised;

static void scan_job(void *context)
{
	(void)context;
	// Core 0 swaps g_back as soon as the final progress message lands: the cache is written and the
	// result logged before that message, from this job's own index.
	cc_crate_index_t *const out = g_back;
	g_job_ok = scan_run(&g_job_config, out, &g_cancel, &g_progress_ring, false);
	if (g_job_ok && !cc_index_save(CC_INDEX_PATH, out, &g_job_config))
		CC_LOGW("crawler", "could not write %s", CC_INDEX_PATH);
	CC_LOGI("crawler", "scan %s: %u items in %u folders", g_job_ok ? "done" : "cancelled", (unsigned)out->count,
		(unsigned)out->dirs_scanned);
	push_done(&g_progress_ring, out, !g_job_ok);
}

static void load_job(void *context)
{
	(void)context;
	g_job_ok = cc_index_load(CC_INDEX_PATH, g_back, &g_loaded_config);
	if (g_job_ok) {
		g_back->drives_found = 0;
		for (uint32_t i = 0; i < g_back->count; i++)
			if (g_back->items[i].drive < CC_DRIVE_COUNT)
				g_back->drives_found |= (uint8_t)(1u << g_back->items[i].drive);
	}
	cc_scan_progress_t p;
	memset(&p, 0, sizeof p);
	p.done = 1;
	p.ok = g_job_ok;
	p.items = g_job_ok ? g_back->count : 0;
	cc_str_copy(p.current, sizeof p.current, g_job_ok ? "Index loaded" : "No index cache");
	for (uint32_t tries = 0; !cc_spsc_push(&g_progress_ring, &p) && tries < 2000; tries++)
		cc_thread_sleep_ms(1);
}

void cc_browser_init(void)
{
	if (!g_initialised) {
		cc_scan_config_default(&g_config);
		cc_spsc_init(&g_progress_ring, g_progress_ring_storage, 32, sizeof(cc_scan_progress_t));
		memset(&g_progress, 0, sizeof g_progress);
		g_initialised = true;
	}
	if (!g_busy && cc_storage_worker()->started) {
		g_job_is_load = true;
		g_busy = cc_worker_submit(cc_storage_worker(), load_job, NULL);
	}
}

cc_scan_config_t *cc_browser_config(void)
{
	return &g_config;
}

bool cc_browser_pin(const char *path)
{
	char canon[CC_PATH_MAX];
	if (!cc_vfs_normalize(path, canon, sizeof canon))
		return false;
	for (uint32_t i = 0; i < g_config.pinned_count; i++)
		if (cc_str_ieq(g_config.pinned[i], canon))
			return true;
	if (g_config.pinned_count >= CC_PINNED_MAX)
		return false;
	cc_str_copy(g_config.pinned[g_config.pinned_count++], CC_PATH_MAX, canon);
	return true;
}

bool cc_browser_unpin(uint32_t index)
{
	if (index >= g_config.pinned_count)
		return false;
	for (uint32_t i = index; i + 1 < g_config.pinned_count; i++)
		memcpy(g_config.pinned[i], g_config.pinned[i + 1], CC_PATH_MAX);
	g_config.pinned_count--;
	return true;
}

void cc_browser_set_mode(cc_scan_mode_t mode)
{
	g_config.mode = mode == CC_SCAN_PINNED_ONLY ? CC_SCAN_PINNED_ONLY : CC_SCAN_AUTO_ALL;
}

void cc_browser_set_depth(uint32_t depth)
{
	g_config.max_depth = (uint8_t)(depth < 1 ? 1 : (depth > CC_SCAN_DEPTH_MAX ? CC_SCAN_DEPTH_MAX : depth));
}

bool cc_browser_scan(void)
{
	if (!g_initialised)
		cc_browser_init();
	if (g_busy)
		return false;
	g_job_config = g_config; // the worker reads its own copy; Core 0 may keep editing g_config
	__atomic_store_n(&g_cancel, false, __ATOMIC_RELEASE);
	g_job_is_load = false;
	memset(&g_progress, 0, sizeof g_progress);
	cc_str_copy(g_progress.current, sizeof g_progress.current, "Scanning...");
	g_busy = cc_worker_submit(cc_storage_worker(), scan_job, NULL);
	return g_busy;
}

void cc_browser_cancel(void)
{
	__atomic_store_n(&g_cancel, true, __ATOMIC_RELEASE);
}

bool cc_browser_busy(void)
{
	return g_busy;
}

bool cc_browser_poll(void)
{
	if (!g_initialised)
		return false;
	bool changed = false;
	cc_scan_progress_t p;
	while (cc_spsc_pop(&g_progress_ring, &p)) {
		g_progress = p;
		if (!p.done)
			continue;
		// The final message is pushed after the job's last write to the back index (release in
		// the ring), so Core 0 now owns it: swap.
		const bool was_load = g_job_is_load;
		if (p.ok) {
			cc_crate_index_t *t = g_front;
			g_front = g_back;
			g_back = t;
			g_front->generation = g_back->generation + 1;
			changed = true;
			if (was_load) {
				g_config = g_loaded_config; // pinned folders and mode persist with the cache
				memcpy(g_progress.current, "Index loaded", sizeof "Index loaded");
			}
		}
		g_busy = false;
		g_job_is_load = false;
		if (was_load && !p.ok)
			cc_browser_scan(); // no cache yet: crawl once
	}
	return changed;
}

const cc_scan_progress_t *cc_browser_progress(void)
{
	return &g_progress;
}

const cc_crate_index_t *cc_browser_index(void)
{
	return g_front;
}

bool cc_browser_has_index(void)
{
	return g_front->generation != 0;
}

void cc_browser_scanned_summary(char *out, size_t cap)
{
	if (!cap)
		return;
	out[0] = 0;
	if (!cc_browser_has_index())
		return;
	size_t used = 0;
	for (uint32_t d = 0; d < CC_DRIVE_COUNT; d++) {
		if (!(g_front->drives_found & (1u << d)))
			continue;
		char name[16];
		cc_str_copy(name, sizeof name, cc_vfs_drive_display((cc_drive_t)d));
		const size_t nl = strlen(name);
		if (nl && name[nl - 1] == ':')
			name[nl - 1] = 0; // "HDD1:" -> "HDD1"
		const int n = snprintf(out + used, cap - used, "%s%s", used ? ", " : "", name);
		if (n < 0 || (size_t)n >= cap - used)
			break;
		used += (size_t)n;
	}
	if (g_config.mode == CC_SCAN_PINNED_ONLY && used < cap) {
		const int n = snprintf(out + used, cap - used, "%s%u PINNED", used ? ", " : "", (unsigned)g_config.pinned_count);
		if (n > 0 && (size_t)n < cap - used)
			used += (size_t)n;
	}
	if (!used)
		cc_str_copy(out, cap, "NO DRIVES");
}

const char *cc_item_kind_name(cc_item_kind_t kind)
{
	switch (kind) {
	case CC_ITEM_X360_TITLE:
		return "X360 Title";
	case CC_ITEM_X360_GOD:
		return "X360 GOD";
	case CC_ITEM_XBOX_TITLE:
		return "OG Xbox (.xbe)";
	case CC_ITEM_HOMEBREW:
		return "Homebrew (.xex)";
	case CC_ITEM_WAV:
		return "WAV";
	case CC_ITEM_XWB:
		return "XACT Wave Bank";
	case CC_ITEM_MP3:
		return "MP3";
	case CC_ITEM_ALBUM:
		return "Audio Album";
	case CC_ITEM_DVD_VIDEO:
		return "DVD Video";
	default:
		return "";
	}
}

bool cc_item_is_title(cc_item_kind_t kind)
{
	return kind == CC_ITEM_X360_TITLE || kind == CC_ITEM_X360_GOD || kind == CC_ITEM_XBOX_TITLE;
}
