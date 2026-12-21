#include "song.h"

#include <stdio.h>
#include <string.h>

#include "../core/cc_platform.h"

static const char *const k_swing_names[CC_SWING_COUNT] = {
	"LINEAR (50%)", "MPC 3000 (54%)", "MPC 3000 (58%)", "MPC 3000 (62%)", "MPC 3000 (66%)", "MPC 3000 (71%)",
	"MPC 3000 (CUSTOM)", "SP-1200 CRUNCH", "J DILLA DRUNK", "PUSHED (<50%)",
};
static const char *const k_genre_names[CC_GENRE_COUNT] = {
	"FRENCH HOUSE", "LO-FI HIP-HOP", "COLD MINIMAL HOUSE", "TRAP / SOUTHERN 808",
};
static const char *const k_kit_names[CC_KIT_COUNT] = { "808", "909", "HYBRID", "SYNTH", "USER WAV" };
static const char *const k_scale_names[CC_SCALE_COUNT] = {
	"MAJOR", "MINOR", "DORIAN", "PHRYGIAN", "LYDIAN", "PENTATONIC MAJ", "PENTATONIC MIN",
};

const char *cc_swing_name(cc_swing_profile_t p)
{
	return (unsigned)p < CC_SWING_COUNT ? k_swing_names[p] : "?";
}
const char *cc_genre_name(cc_genre_t g)
{
	return (unsigned)g < CC_GENRE_COUNT ? k_genre_names[g] : "?";
}
const char *cc_kit_name(cc_kit_t k)
{
	return (unsigned)k < CC_KIT_COUNT ? k_kit_names[k] : "?";
}
const char *cc_scale_name(cc_scale_t s)
{
	return (unsigned)s < CC_SCALE_COUNT ? k_scale_names[s] : "?";
}

void cc_song_slot_name(uint32_t slot, char out[4])
{
	snprintf(out, 4, "%c%u", slot < 16 ? 'A' : 'B', (unsigned)(slot % 16) + 1);
}

uint32_t cc_song_chain_bars(const cc_song_t *song)
{
	uint32_t bars = 0;
	for (uint32_t i = 0; i < song->chain_length && i < CC_CHAIN_MAX; i++)
		bars += song->chain[i].bars;
	return bars;
}

void cc_song_init_default(cc_song_t *song)
{
	memset(song, 0, sizeof *song);
	strncpy(song->name, "FRENCH_GROOVE_V1", sizeof song->name - 1);
	song->bpm = 126.0f;
	song->swing_profile = CC_SWING_MPC_58;
	song->swing_amount = 0.58f;
	song->genre = CC_GENRE_FRENCH_HOUSE;
	song->root_key = 9; // A
	song->scale = CC_SCALE_MINOR;
	song->seed = 0x8C42F19E00000000ull | 0x5EEDu;
	song->energy = 0.74f;
	song->master_vibe = CC_VIBE_WARM_FRENCH;
	song->master_volume = 0.8f;
	song->master_filter = 1.0f;
	song->master_resonance = 0.2f;
	song->delay_mix = 0.15f;
	song->sidechain_pump = 0.35f;
	static const uint8_t kits[CC_TRACKS] = { CC_KIT_808, CC_KIT_909, CC_KIT_909, CC_KIT_808, CC_KIT_808, CC_KIT_SYNTH,
		CC_KIT_SYNTH, CC_KIT_SYNTH };
	for (uint32_t t = 0; t < CC_TRACKS; t++) {
		cc_track_t *tr = &song->tracks[t];
		tr->kit = kits[t];
		tr->volume = 0.8f;
		tr->pan = 0.0f;
		for (uint32_t p = 0; p < CC_TRACK_PARAMS; p++)
			tr->params[p] = 0.5f;
	}
	for (uint32_t s = 0; s < CC_PATTERN_SLOTS; s++) {
		char name[4];
		cc_song_slot_name(s, name);
		cc_pattern_clear(&song->patterns[s], name);
	}
	cc_pattern_load_demo(&song->patterns[0]);
	// Demo arrangement (ui_concepts/05): Intro A1, Verse A2, Build A3, Drop B1, Chorus B2 ...
	static const uint8_t blocks[][2] = { { 0, 8 }, { 1, 16 }, { 2, 8 }, { 16, 16 }, { 17, 16 }, { 18, 8 }, { 19, 8 },
		{ 0, 8 } };
	song->chain_length = (uint16_t)CC_ARRAY_COUNT(blocks);
	for (uint32_t i = 0; i < song->chain_length; i++) {
		song->chain[i].pattern = blocks[i][0];
		song->chain[i].bars = blocks[i][1];
		song->chain[i].energy_start = 0.4f + 0.06f * (float)i;
		song->chain[i].energy_end = 0.46f + 0.06f * (float)i;
		song->chain[i].filter_start = 1.0f;
		song->chain[i].filter_end = 1.0f;
	}
}

// --- Editing API ------------------------------------------------------------------------------

static float clampf_sane(float v, float lo, float hi, float fallback)
{
	if (v != v)
		return fallback;
	return v < lo ? lo : v > hi ? hi : v;
}

float cc_song_set_bpm(cc_song_t *song, float bpm)
{
	if (bpm == bpm) {
		bpm = clampf_sane(bpm, 40.0f, 300.0f, 120.0f);
		song->bpm = (float)(int32_t)(bpm * 10.0f + 0.5f) / 10.0f;
	}
	return song->bpm;
}

float cc_song_nudge_bpm(cc_song_t *song, float delta)
{
	return cc_song_set_bpm(song, clampf_sane(song->bpm, 40.0f, 300.0f, 120.0f) + delta);
}

void cc_song_set_swing(cc_song_t *song, cc_swing_profile_t profile, float amount)
{
	static const float k_default[CC_SWING_COUNT] = { 0.50f, 0.54f, 0.58f, 0.62f, 0.66f, 0.71f, 0.60f, 0.58f, 0.58f,
		0.46f };
	if ((unsigned)profile >= CC_SWING_COUNT)
		return;
	if (profile == CC_SWING_MPC_CUSTOM) {
		const float cur = song->swing_profile == CC_SWING_MPC_CUSTOM ? song->swing_amount : k_default[profile];
		song->swing_amount = clampf_sane(amount >= 0.0f ? amount : cur, 0.50f, 0.75f, 0.60f);
	} else if (profile == CC_SWING_PUSHED) {
		const float cur = song->swing_profile == CC_SWING_PUSHED ? song->swing_amount : k_default[profile];
		song->swing_amount = clampf_sane(amount >= 0.0f ? amount : cur, 0.40f, 0.50f, 0.46f);
	} else {
		song->swing_amount = k_default[profile];
	}
	song->swing_profile = (uint8_t)profile;
}

cc_swing_profile_t cc_song_cycle_swing(cc_song_t *song, int32_t dir)
{
	const int32_t n = CC_SWING_COUNT;
	int32_t p = song->swing_profile < CC_SWING_COUNT ? (int32_t)song->swing_profile : 0;
	p = ((p + (dir < 0 ? -1 : 1)) % n + n) % n;
	cc_song_set_swing(song, (cc_swing_profile_t)p, -1.0f);
	return (cc_swing_profile_t)p;
}

float cc_song_set_energy(cc_song_t *song, float energy)
{
	song->energy = clampf_sane(energy, 0.0f, 1.0f, song->energy);
	return song->energy;
}

void cc_song_set_seed_lock(cc_song_t *song, bool locked)
{
	song->seed_locked = locked ? 1 : 0;
}

bool cc_song_select_pattern(cc_song_t *song, uint32_t slot)
{
	if (slot >= CC_PATTERN_SLOTS)
		return false;
	song->current_pattern = (uint8_t)slot;
	return true;
}

uint32_t cc_song_set_pattern_length(cc_song_t *song, uint32_t slot, uint32_t steps)
{
	if (slot >= CC_PATTERN_SLOTS)
		return 0;
	cc_pattern_set_length(&song->patterns[slot], steps);
	return cc_pattern_length(&song->patterns[slot]);
}

uint32_t cc_song_step_pattern_pages(cc_song_t *song, uint32_t slot, int32_t dir)
{
	if (slot >= CC_PATTERN_SLOTS)
		return 0;
	int32_t len = (int32_t)cc_pattern_length(&song->patterns[slot]) + (dir < 0 ? -16 : dir > 0 ? 16 : 0);
	len = len < 16 ? 16 : len > CC_STEPS_MAX ? CC_STEPS_MAX : len;
	return cc_song_set_pattern_length(song, slot, (uint32_t)len);
}

static uint8_t cycle_vibe(uint8_t v, int32_t dir)
{
	const int32_t n = CC_VIBE_COUNT;
	const int32_t cur = v < CC_VIBE_COUNT ? (int32_t)v : 0;
	return (uint8_t)(((cur + (dir < 0 ? -1 : 1)) % n + n) % n);
}

void cc_song_set_master_vibe(cc_song_t *song, cc_vibe_t vibe)
{
	if ((unsigned)vibe < CC_VIBE_COUNT)
		song->master_vibe = (uint8_t)vibe;
}

cc_vibe_t cc_song_cycle_master_vibe(cc_song_t *song, int32_t dir)
{
	song->master_vibe = cycle_vibe(song->master_vibe, dir);
	return (cc_vibe_t)song->master_vibe;
}

bool cc_song_set_insert_vibe(cc_song_t *song, uint32_t track, cc_vibe_t vibe)
{
	if (track >= CC_TRACKS || (unsigned)vibe >= CC_VIBE_COUNT)
		return false;
	song->tracks[track].insert_vibe = (uint8_t)vibe;
	return true;
}

cc_vibe_t cc_song_cycle_insert_vibe(cc_song_t *song, uint32_t track, int32_t dir)
{
	if (track >= CC_TRACKS)
		return CC_VIBE_NONE;
	song->tracks[track].insert_vibe = cycle_vibe(song->tracks[track].insert_vibe, dir);
	return (cc_vibe_t)song->tracks[track].insert_vibe;
}

const char *cc_vibe_display_name(cc_vibe_t vibe)
{
	static const char *const k[CC_VIBE_COUNT] = { "OFF", "LO-FI TAPE", "COLD STERILE", "WARM FRENCH" };
	return (unsigned)vibe < CC_VIBE_COUNT ? k[vibe] : "?";
}

static float *master_field(cc_song_t *song, cc_master_param_t p)
{
	switch (p) {
	case CC_MASTER_VOLUME:
		return &song->master_volume;
	case CC_MASTER_FILTER:
		return &song->master_filter;
	case CC_MASTER_RESONANCE:
		return &song->master_resonance;
	case CC_MASTER_DELAY_MIX:
		return &song->delay_mix;
	case CC_MASTER_SIDECHAIN:
		return &song->sidechain_pump;
	default:
		return NULL;
	}
}

float cc_song_master_param(const cc_song_t *song, cc_master_param_t p)
{
	const float *f = master_field((cc_song_t *)song, p);
	return f ? *f : 0.0f;
}

float cc_song_set_master_param(cc_song_t *song, cc_master_param_t p, float value)
{
	float *f = master_field(song, p);
	if (!f)
		return 0.0f;
	*f = clampf_sane(value, 0.0f, p == CC_MASTER_VOLUME ? 1.5f : 1.0f, *f);
	return *f;
}

const char *cc_master_param_name(cc_master_param_t p)
{
	static const char *const k[CC_MASTER_PARAM_COUNT] = { "MASTER VOL", "FILTER", "RESONANCE", "DELAY MIX",
		"SIDECHAIN PUMP" };
	return (unsigned)p < CC_MASTER_PARAM_COUNT ? k[p] : "?";
}

bool cc_song_set_track_volume(cc_song_t *song, uint32_t track, float volume)
{
	if (track >= CC_TRACKS)
		return false;
	song->tracks[track].volume = clampf_sane(volume, 0.0f, 1.5f, song->tracks[track].volume);
	return true;
}

bool cc_song_set_track_pan(cc_song_t *song, uint32_t track, float pan)
{
	if (track >= CC_TRACKS)
		return false;
	song->tracks[track].pan = clampf_sane(pan, -1.0f, 1.0f, song->tracks[track].pan);
	return true;
}

static cc_chain_block_t *block_at(cc_song_t *song, uint32_t block)
{
	const uint32_t n = song->chain_length < CC_CHAIN_MAX ? song->chain_length : CC_CHAIN_MAX;
	return block < n ? &song->chain[block] : NULL;
}

bool cc_song_block_set_mute(cc_song_t *song, uint32_t block, uint32_t track, bool muted)
{
	cc_chain_block_t *b = block_at(song, block);
	if (!b || track >= CC_TRACKS)
		return false;
	if (muted)
		b->mute_mask |= (uint8_t)(1u << track);
	else
		b->mute_mask &= (uint8_t)~(1u << track);
	return true;
}

bool cc_song_block_toggle_mute(cc_song_t *song, uint32_t block, uint32_t track)
{
	return cc_song_block_set_mute(song, block, track, !cc_song_block_muted(song, block, track));
}

bool cc_song_block_muted(const cc_song_t *song, uint32_t block, uint32_t track)
{
	const cc_chain_block_t *b = block_at((cc_song_t *)song, block);
	return b && track < CC_TRACKS && ((b->mute_mask >> track) & 1u);
}

bool cc_song_block_set_energy(cc_song_t *song, uint32_t block, float start, float end)
{
	cc_chain_block_t *b = block_at(song, block);
	if (!b)
		return false;
	b->energy_start = clampf_sane(start, 0.0f, 1.0f, b->energy_start);
	b->energy_end = clampf_sane(end, 0.0f, 1.0f, b->energy_end);
	return true;
}

bool cc_song_block_set_filter(cc_song_t *song, uint32_t block, float start, float end)
{
	cc_chain_block_t *b = block_at(song, block);
	if (!b)
		return false;
	b->filter_start = clampf_sane(start, 0.0f, 1.0f, b->filter_start);
	b->filter_end = clampf_sane(end, 0.0f, 1.0f, b->filter_end);
	return true;
}

bool cc_song_block_set_bars(cc_song_t *song, uint32_t block, uint32_t bars)
{
	cc_chain_block_t *b = block_at(song, block);
	if (!b)
		return false;
	b->bars = (uint8_t)(bars < 1 ? 1 : bars > 16 ? 16 : bars);
	return true;
}

bool cc_song_block_set_pattern(cc_song_t *song, uint32_t block, uint32_t slot)
{
	cc_chain_block_t *b = block_at(song, block);
	if (!b || slot >= CC_PATTERN_SLOTS)
		return false;
	b->pattern = (uint8_t)slot;
	return true;
}

bool cc_song_block_insert(cc_song_t *song, uint32_t index, uint32_t slot, uint32_t bars)
{
	const uint32_t n = song->chain_length < CC_CHAIN_MAX ? song->chain_length : CC_CHAIN_MAX;
	if (n >= CC_CHAIN_MAX || index > n || slot >= CC_PATTERN_SLOTS)
		return false;
	memmove(&song->chain[index + 1], &song->chain[index], (n - index) * sizeof song->chain[0]);
	cc_chain_block_t *b = &song->chain[index];
	memset(b, 0, sizeof *b);
	b->pattern = (uint8_t)slot;
	b->bars = (uint8_t)(bars < 1 ? 1 : bars > 16 ? 16 : bars);
	b->energy_start = b->energy_end = clampf_sane(song->energy, 0.0f, 1.0f, 0.5f);
	b->filter_start = b->filter_end = 1.0f;
	song->chain_length = (uint16_t)(n + 1);
	return true;
}

bool cc_song_block_delete(cc_song_t *song, uint32_t index)
{
	const uint32_t n = song->chain_length < CC_CHAIN_MAX ? song->chain_length : CC_CHAIN_MAX;
	if (index >= n)
		return false;
	memmove(&song->chain[index], &song->chain[index + 1], (n - index - 1) * sizeof song->chain[0]);
	memset(&song->chain[n - 1], 0, sizeof song->chain[0]);
	song->chain_length = (uint16_t)(n - 1);
	return true;
}

// --- Triple buffer ----------------------------------------------------------------------------
// g_state packs the shared slot index (bits 0-1) and a "fresh" flag (bit 2). The writer owns
// g_back, the reader owns g_front; they swap with the shared slot atomically.
static cc_song_t g_slots[3];
static uint32_t g_state;
static uint32_t g_back = 1;
static uint32_t g_front = 0;
static uint32_t g_version;

void cc_song_exchange_init(const cc_song_t *initial)
{
	for (uint32_t i = 0; i < 3; i++)
		g_slots[i] = *initial;
	g_front = 0;
	g_back = 1;
	__atomic_store_n(&g_state, 2u, __ATOMIC_RELEASE);
}

void cc_song_publish(const cc_song_t *song)
{
	g_slots[g_back] = *song;
	g_slots[g_back].version = ++g_version;
	const uint32_t prev = __atomic_exchange_n(&g_state, g_back | 4u, __ATOMIC_ACQ_REL);
	g_back = prev & 3u;
}

const cc_song_t *cc_song_acquire(void)
{
	if (__atomic_load_n(&g_state, __ATOMIC_ACQUIRE) & 4u) {
		const uint32_t prev = __atomic_exchange_n(&g_state, g_front, __ATOMIC_ACQ_REL);
		g_front = prev & 3u;
	}
	return &g_slots[g_front];
}
