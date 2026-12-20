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
