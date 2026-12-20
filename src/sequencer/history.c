// ColdChromeBox360 - 64-step Undo/Redo (seq_theory).
//
// A ring of 64 commands in static storage. Each command keeps a before and an after snapshot of
// exactly what it touched, in a union sized for the largest delta (a whole pattern or the whole
// arranger chain, ~2.6 KB each way), so undo and redo are plain copies with no allocation. The
// rare whole-song commands (Reroll regenerates all 32 slots) would make every ring entry ~140 KB,
// so they keep their snapshots in a separate pool of CC_HISTORY_SONG_SLOTS pairs instead.
//
// Layout: entries [first, first + total) in ring order, oldest first. cursor counts how many of
// them are applied: [0, cursor) can be undone, [cursor, total) redone. Core 0 only.
#include "history.h"

#include <stdio.h>
#include <string.h>

typedef struct {
	char name[32];
	float bpm;
	uint8_t swing_profile, genre, root_key, scale;
	float swing_amount;
	uint64_t seed;
	float energy;
	uint8_t seed_locked, master_vibe;
	float master_volume, master_filter, master_resonance, delay_mix, sidechain_pump;
} hist_settings_t;

typedef struct {
	cc_chain_block_t chain[CC_CHAIN_MAX];
	uint16_t chain_length;
} hist_chain_t;

typedef union {
	cc_step_t step;
	cc_track_t track;
	cc_pattern_t pattern;
	hist_settings_t settings;
	hist_chain_t chain;
} hist_snap_t;

typedef struct {
	cc_cmd_info_t info;
	int8_t big; // whole-song pool slot, -1 if none
	hist_snap_t before, after;
} hist_entry_t;

typedef struct {
	cc_song_t before, after;
} hist_big_t;

static hist_entry_t g_ring[CC_HISTORY_DEPTH];
static uint32_t g_first, g_total, g_cursor;

static bool g_staged;
static cc_cmd_info_t g_stage_info;
static hist_snap_t g_stage;
static cc_song_t g_big_stage;
static hist_big_t g_big[CC_HISTORY_SONG_SLOTS];
static bool g_big_used[CC_HISTORY_SONG_SLOTS];

static inline hist_entry_t *entry_at(uint32_t i) // i: 0 = oldest
{
	return &g_ring[(g_first + i) % CC_HISTORY_DEPTH];
}

// --- Snapshots --------------------------------------------------------------------------------

static void settings_capture(hist_settings_t *s, const cc_song_t *song)
{
	memset(s, 0, sizeof *s);
	memcpy(s->name, song->name, sizeof s->name);
	s->bpm = song->bpm;
	s->swing_profile = song->swing_profile;
	s->genre = song->genre;
	s->root_key = song->root_key;
	s->scale = song->scale;
	s->swing_amount = song->swing_amount;
	s->seed = song->seed;
	s->energy = song->energy;
	s->seed_locked = song->seed_locked;
	s->master_vibe = song->master_vibe;
	s->master_volume = song->master_volume;
	s->master_filter = song->master_filter;
	s->master_resonance = song->master_resonance;
	s->delay_mix = song->delay_mix;
	s->sidechain_pump = song->sidechain_pump;
}

static void settings_restore(const hist_settings_t *s, cc_song_t *song)
{
	memcpy(song->name, s->name, sizeof song->name);
	song->bpm = s->bpm;
	song->swing_profile = s->swing_profile;
	song->genre = s->genre;
	song->root_key = s->root_key;
	song->scale = s->scale;
	song->swing_amount = s->swing_amount;
	song->seed = s->seed;
	song->energy = s->energy;
	song->seed_locked = s->seed_locked;
	song->master_vibe = s->master_vibe;
	song->master_volume = s->master_volume;
	song->master_filter = s->master_filter;
	song->master_resonance = s->master_resonance;
	song->delay_mix = s->delay_mix;
	song->sidechain_pump = s->sidechain_pump;
}

// Size of the union member a kind uses (so comparisons ignore the rest of the union).
static size_t snap_size(uint8_t kind)
{
	switch (kind) {
	case CC_CMD_STEP: return sizeof(cc_step_t);
	case CC_CMD_TRACK_PARAMS: return sizeof(cc_track_t);
	case CC_CMD_PATTERN: return sizeof(cc_pattern_t);
	case CC_CMD_SONG_SETTINGS: return sizeof(hist_settings_t);
	case CC_CMD_CHAIN: return sizeof(hist_chain_t);
	default: return 0;
	}
}

static void capture(const cc_cmd_info_t *info, const cc_song_t *song, hist_snap_t *s)
{
	memset(s, 0, snap_size(info->kind));
	switch (info->kind) {
	case CC_CMD_STEP:
		s->step = song->patterns[info->slot].steps[info->track][info->step];
		break;
	case CC_CMD_TRACK_PARAMS:
		memcpy(&s->track, &song->tracks[info->track], sizeof s->track);
		break;
	case CC_CMD_PATTERN:
		memcpy(&s->pattern, &song->patterns[info->slot], sizeof s->pattern);
		break;
	case CC_CMD_SONG_SETTINGS:
		settings_capture(&s->settings, song);
		break;
	case CC_CMD_CHAIN:
		memcpy(s->chain.chain, song->chain, sizeof s->chain.chain);
		s->chain.chain_length = song->chain_length;
		break;
	default:
		break;
	}
}

static void restore(const cc_cmd_info_t *info, const hist_snap_t *s, cc_song_t *song)
{
	switch (info->kind) {
	case CC_CMD_STEP:
		song->patterns[info->slot].steps[info->track][info->step] = s->step;
		break;
	case CC_CMD_TRACK_PARAMS:
		memcpy(&song->tracks[info->track], &s->track, sizeof s->track);
		break;
	case CC_CMD_PATTERN:
		memcpy(&song->patterns[info->slot], &s->pattern, sizeof s->pattern);
		break;
	case CC_CMD_SONG_SETTINGS:
		settings_restore(&s->settings, song);
		break;
	case CC_CMD_CHAIN:
		memcpy(song->chain, s->chain.chain, sizeof song->chain);
		song->chain_length = s->chain.chain_length;
		break;
	default:
		break;
	}
}

static void song_restore(const cc_song_t *from, cc_song_t *song)
{
	const uint32_t version = song->version; // the publish counter keeps counting forward
	memcpy(song, from, sizeof *song);
	song->version = version;
}

// --- Ring management ------------------------------------------------------------------------

static void release(hist_entry_t *e)
{
	if (e->big >= 0 && e->big < CC_HISTORY_SONG_SLOTS)
		g_big_used[e->big] = false;
	e->big = -1;
}

static void drop_oldest(void)
{
	if (!g_total)
		return;
	release(entry_at(0));
	g_first = (g_first + 1) % CC_HISTORY_DEPTH;
	g_total--;
	if (g_cursor)
		g_cursor--;
}

static void drop_redo(void)
{
	for (uint32_t i = g_cursor; i < g_total; i++)
		release(entry_at(i));
	g_total = g_cursor;
}

static int alloc_big(void)
{
	for (uint32_t guard = 0; guard <= CC_HISTORY_DEPTH; guard++) {
		for (int i = 0; i < CC_HISTORY_SONG_SLOTS; i++)
			if (!g_big_used[i]) {
				g_big_used[i] = true;
				return i;
			}
		// Pool full: forget history from the oldest end until a whole-song command goes.
		drop_oldest();
	}
	return -1;
}

void cc_history_clear(void)
{
	memset(g_big_used, 0, sizeof g_big_used);
	for (uint32_t i = 0; i < CC_HISTORY_DEPTH; i++)
		g_ring[i].big = -1;
	g_first = g_total = g_cursor = 0;
	g_staged = false;
}

void cc_history_init(void)
{
	cc_history_clear();
}

bool cc_history_init_ok(void)
{
	return true;
}

void cc_history_default_label(cc_cmd_info_t *info, const char *verb)
{
	if (!verb || !verb[0])
		verb = "Edit";
	char slot[4];
	cc_song_slot_name(info->slot % CC_PATTERN_SLOTS, slot);
	switch (info->kind) {
	case CC_CMD_STEP:
		snprintf(info->label, sizeof info->label, "Step %02u %s", (unsigned)info->step + 1, verb);
		break;
	case CC_CMD_TRACK_PARAMS:
		snprintf(info->label, sizeof info->label, "Track %02u %s", (unsigned)info->track + 1, verb);
		break;
	case CC_CMD_PATTERN:
		snprintf(info->label, sizeof info->label, "%s Pattern %s", verb, slot);
		break;
	case CC_CMD_SONG_SETTINGS:
		snprintf(info->label, sizeof info->label, "%s Song Settings", verb);
		break;
	case CC_CMD_CHAIN:
		snprintf(info->label, sizeof info->label, "%s Song Chain", verb);
		break;
	default:
		snprintf(info->label, sizeof info->label, "%s Song", verb);
		break;
	}
}

void cc_history_begin(const cc_song_t *song, const cc_cmd_info_t *info)
{
	g_staged = false; // an earlier begin without commit is discarded
	if (!song || !info || info->kind > CC_CMD_SONG)
		return;
	if (info->slot >= CC_PATTERN_SLOTS || info->track >= CC_TRACKS || info->step >= CC_STEPS_MAX)
		return;
	g_stage_info = *info;
	g_stage_info.label[sizeof g_stage_info.label - 1] = 0;
	if (!g_stage_info.label[0])
		cc_history_default_label(&g_stage_info, "Edit");
	if (info->kind == CC_CMD_SONG)
		memcpy(&g_big_stage, song, sizeof g_big_stage);
	else
		capture(&g_stage_info, song, &g_stage);
	g_staged = true;
}

void cc_history_commit(const cc_song_t *song)
{
	if (!g_staged || !song)
		return;
	g_staged = false;
	const uint8_t kind = g_stage_info.kind;
	if (kind == CC_CMD_SONG) {
		g_big_stage.version = song->version;
		if (memcmp(&g_big_stage, song, sizeof *song) == 0)
			return;
	} else {
		hist_snap_t after;
		capture(&g_stage_info, song, &after);
		if (memcmp(&g_stage, &after, snap_size(kind)) == 0)
			return; // no change, nothing to undo
	}
	drop_redo();
	if (g_total == CC_HISTORY_DEPTH)
		drop_oldest();
	int big = -1;
	if (kind == CC_CMD_SONG) {
		big = alloc_big();
		if (big < 0)
			return;
		memcpy(&g_big[big].before, &g_big_stage, sizeof g_big_stage);
		memcpy(&g_big[big].after, song, sizeof *song);
	}
	hist_entry_t *e = entry_at(g_total);
	e->info = g_stage_info;
	e->big = (int8_t)big;
	if (kind != CC_CMD_SONG) {
		const size_t n = snap_size(kind);
		memcpy(&e->before, &g_stage, n);
		capture(&g_stage_info, song, &e->after);
	}
	g_total++;
	g_cursor = g_total;
}

static void fill_flash(const hist_entry_t *e, cc_history_flash_t *flash)
{
	if (!flash)
		return;
	flash->kind = e->info.kind;
	flash->slot = e->info.slot;
	flash->track = e->info.track;
	flash->step = e->info.step;
	flash->whole_pattern = e->info.kind == CC_CMD_PATTERN || e->info.kind == CC_CMD_SONG;
}

bool cc_history_undo(cc_song_t *song, cc_history_flash_t *flash)
{
	if (!song || !g_cursor)
		return false;
	const hist_entry_t *e = entry_at(g_cursor - 1);
	if (e->info.kind == CC_CMD_SONG)
		song_restore(&g_big[e->big].before, song);
	else
		restore(&e->info, &e->before, song);
	g_cursor--;
	g_staged = false;
	fill_flash(e, flash);
	return true;
}

bool cc_history_redo(cc_song_t *song, cc_history_flash_t *flash)
{
	if (!song || g_cursor >= g_total)
		return false;
	const hist_entry_t *e = entry_at(g_cursor);
	if (e->info.kind == CC_CMD_SONG)
		song_restore(&g_big[e->big].after, song);
	else
		restore(&e->info, &e->after, song);
	g_cursor++;
	g_staged = false;
	fill_flash(e, flash);
	return true;
}

uint32_t cc_history_count(void)
{
	return g_cursor;
}

uint32_t cc_history_redo_count(void)
{
	return g_total - g_cursor;
}

const cc_cmd_info_t *cc_history_peek(uint32_t i)
{
	return i < g_cursor ? &entry_at(g_cursor - 1 - i)->info : NULL;
}

const cc_cmd_info_t *cc_history_peek_redo(void)
{
	return g_cursor < g_total ? &entry_at(g_cursor)->info : NULL;
}
