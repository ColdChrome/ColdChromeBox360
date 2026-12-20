#include "vault.h"

#include <stdlib.h>
#include <string.h>

#include "../core/cc_log.h"
#include "../core/cc_platform.h"

#if CC_TARGET_XBOX360
#include "xsdk/xam.h"
#endif

static cc_vault_entry_t g_entries[CC_VAULT_COUNT][CC_VAULT_MAX];
static uint32_t g_counts[CC_VAULT_COUNT];
static uint32_t g_generation;

const char *cc_vault_cat_name(cc_vault_cat_t cat)
{
	static const char *const names[CC_VAULT_COUNT] = { "CDs", "DVDs", "GAMES", "HOMEBREW" };
	return (unsigned)cat < CC_VAULT_COUNT ? names[cat] : "";
}

static uint32_t hash32(const char *s)
{
	uint32_t h = 2166136261u;
	for (; *s; s++)
		h = (h ^ (uint8_t)*s) * 16777619u;
	return h;
}

static int by_title(const void *a, const void *b)
{
	const cc_vault_entry_t *x = a, *y = b;
	for (const char *p = x->title, *q = y->title;; p++, q++) {
		char c = *p, d = *q;
		if (c >= 'a' && c <= 'z')
			c = (char)(c - 32);
		if (d >= 'a' && d <= 'z')
			d = (char)(d - 32);
		if (c != d || !c)
			return (int)(unsigned char)c - (int)(unsigned char)d;
	}
}

static bool contains_ci(const char *s, const char *needle)
{
	for (; *s; s++)
		if (cc_str_iprefix(s, needle))
			return true;
	return false;
}

void cc_vault_build(const cc_crate_index_t *index)
{
	memset(g_counts, 0, sizeof g_counts);
	for (uint32_t i = 0; index && i < index->count; i++) {
		const cc_crate_item_t *it = &index->items[i];
		cc_vault_cat_t cat;
		const char *kind;
		switch (it->kind) {
		case CC_ITEM_ALBUM:
			cat = CC_VAULT_CDS;
			kind = "Audio CD";
			break;
		case CC_ITEM_DVD_VIDEO:
			cat = CC_VAULT_DVDS;
			kind = "DVD Video";
			break;
		case CC_ITEM_X360_TITLE:
			cat = CC_VAULT_GAMES;
			kind = "X360 Disc Rip";
			break;
		case CC_ITEM_X360_GOD:
			cat = CC_VAULT_GAMES;
			kind = "X360 GOD";
			break;
		case CC_ITEM_XBOX_TITLE:
			cat = CC_VAULT_GAMES;
			kind = "OG Xbox (.xbe)";
			break;
		case CC_ITEM_HOMEBREW:
			cat = CC_VAULT_HOMEBREW;
			kind = "Homebrew (.xex)";
			break;
		default:
			continue;
		}
		if (g_counts[cat] >= CC_VAULT_MAX)
			continue;
		cc_vault_entry_t *e = &g_entries[cat][g_counts[cat]++];
		memset(e, 0, sizeof *e);
		cc_str_copy(e->title, sizeof e->title, it->name);
		cc_str_copy(e->artist, sizeof e->artist, it->artist);
		cc_str_copy(e->kind, sizeof e->kind, kind);
		cc_str_copy(e->path, sizeof e->path, it->path);
		cc_vfs_display(it->path, e->display_path, sizeof e->display_path);
		e->year = it->year;
		e->title_id = it->title_id;
		e->item_kind = it->kind;
		e->og = it->kind == CC_ITEM_XBOX_TITLE;
		e->has_cover = (it->flags & CC_ITEM_HAS_COVER) != 0;
		if (e->og)
			cc_str_copy(e->badge, sizeof e->badge, "XBOX 1");
		else if (contains_ci(it->path, "\\Ripped\\"))
			cc_str_copy(e->badge, sizeof e->badge, "RIPPED");
		// Procedural cover until art is cached: a stable seed and a muted colour from the path.
		e->art_seed = hash32(it->path);
		const uint32_t h = e->art_seed * 2654435761u;
		e->art_color = ((0x30 + (h & 0x5F)) << 16) | ((0x30 + ((h >> 8) & 0x5F)) << 8) | (0x30 + ((h >> 16) & 0x5F));
	}
	for (uint32_t c = 0; c < CC_VAULT_COUNT; c++)
		qsort(g_entries[c], g_counts[c], sizeof g_entries[c][0], by_title);
	g_generation++;
}

uint32_t cc_vault_count(cc_vault_cat_t cat)
{
	return (unsigned)cat < CC_VAULT_COUNT ? g_counts[cat] : 0;
}

uint32_t cc_vault_generation(void)
{
	return g_generation;
}

const cc_vault_entry_t *cc_vault_get(cc_vault_cat_t cat, uint32_t i)
{
	return (unsigned)cat < CC_VAULT_COUNT && i < g_counts[cat] ? &g_entries[cat][i] : NULL;
}

void cc_vault_meta_folder(const cc_vault_entry_t *e, char *out, uint32_t out_size)
{
	if (e->item_kind == CC_ITEM_X360_GOD) {
		// <TitleID>\00007000\<header>: meta.json sits in the TitleID folder.
		char content[CC_PATH_MAX];
		cc_path_parent(e->path, content, sizeof content);
		cc_path_parent(content, out, out_size);
	} else if (e->item_kind == CC_ITEM_HOMEBREW && cc_path_has_ext(e->path, ".xex")) {
		cc_path_parent(e->path, out, out_size);
	} else {
		cc_str_copy(out, out_size, e->path);
	}
}

void cc_vault_cover_path(const cc_vault_entry_t *e, char *out, uint32_t out_size)
{
	char folder[CC_PATH_MAX];
	out[0] = 0;
	if (!e->has_cover)
		return;
	cc_vault_meta_folder(e, folder, sizeof folder);
	cc_path_join(out, out_size, folder, "cover.jpg");
}

bool cc_vault_override(cc_vault_cat_t cat, uint32_t i, const cc_meta_t *m)
{
	cc_vault_entry_t *e = (unsigned)cat < CC_VAULT_COUNT && i < g_counts[cat] ? &g_entries[cat][i] : NULL;
	if (!e || !m)
		return false;
	char folder[CC_PATH_MAX], path[CC_PATH_MAX];
	cc_vault_meta_folder(e, folder, sizeof folder);
	if (!cc_path_join(path, sizeof path, folder, "meta.json"))
		return false;
	// Merge with what is there (the scraper may have written notes or a cover name).
	static char buf[CC_META_JSON_MAX];
	cc_meta_t cur;
	size_t len = 0;
	if (!cc_vfs_read_all(path, buf, sizeof buf, &len) || !cc_meta_parse(buf, len, &cur))
		memset(&cur, 0, sizeof cur);
#define CC_MERGE(field, flag)                                     \
	if (m->flag) {                                               \
		memcpy(&cur.field, &m->field, sizeof cur.field);         \
		cur.flag = true;                                         \
	}
	CC_MERGE(title, has_title)
	CC_MERGE(artist, has_artist)
	CC_MERGE(kind, has_kind)
	CC_MERGE(notes, has_notes)
	CC_MERGE(cover, has_cover)
	CC_MERGE(year, has_year)
	CC_MERGE(title_id, has_title_id)
#undef CC_MERGE
	const size_t n = cc_meta_write(&cur, buf, sizeof buf);
	if (!n || !cc_vfs_write_atomic(path, buf, n))
		return false;
	if (cur.has_title)
		cc_str_copy(e->title, sizeof e->title, cur.title);
	if (cur.has_artist)
		cc_str_copy(e->artist, sizeof e->artist, cur.artist);
	if (cur.has_year)
		e->year = cur.year;
	g_generation++;
	return true;
}

bool cc_vault_launch_path(const cc_vault_entry_t *e, char *out, uint32_t out_size)
{
	out[0] = 0;
	if (!e)
		return false;
	if (e->item_kind == CC_ITEM_X360_TITLE || (e->item_kind == CC_ITEM_HOMEBREW && !cc_path_has_ext(e->path, ".xex")))
		return cc_path_join(out, out_size, e->path, "default.xex");
	if (e->item_kind == CC_ITEM_HOMEBREW)
		return cc_str_copy(out, out_size, e->path);
	return false;
}

bool cc_vault_launch(cc_vault_cat_t cat, uint32_t i, char *msg, uint32_t msg_size)
{
	const cc_vault_entry_t *e = cc_vault_get(cat, i);
	char exe[CC_PATH_MAX];
	if (!e) {
		cc_str_copy(msg, msg_size, "Nothing selected");
		return false;
	}
	if (e->item_kind == CC_ITEM_X360_GOD) {
		cc_str_copy(msg, msg_size, "GOD titles need XAM's package launcher (not exposed by xsdk)");
		return false;
	}
	if (e->item_kind == CC_ITEM_XBOX_TITLE) {
		cc_str_copy(msg, msg_size, "OG Xbox titles need the backward-compatibility loader (not exposed by xsdk)");
		return false;
	}
	if (!cc_vault_launch_path(e, exe, sizeof exe)) {
		cc_str_copy(msg, msg_size, "Not a launchable title");
		return false;
	}
#if CC_TARGET_XBOX360
	CC_LOGI("vault", "launching %s", exe);
	const int r = xsdk_launch(exe, NULL, 0); // ends this title on success
	CC_FMT(msg, msg_size, "Launch failed (%d): %s", r, cc_path_basename(exe));
	return false;
#else
	CC_FMT(msg, msg_size, "Would launch %s (console only)", exe);
	return false;
#endif
}
