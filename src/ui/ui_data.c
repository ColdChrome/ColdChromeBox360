#include "ui_data.h"

#include <stddef.h>

// The reference renders' contents, verbatim. Game titles are the user's library examples from
// ui_concepts/02 and 12; cover art is procedural (no scraped artwork is bundled).
static cc_ui_data_t g_placeholder = {
	.storage = "HDD1:\\Games\\",
	.samples_loaded = 42,
	.game_count = 6,
	.games = {
		{ "Halo 3", "[HDD1:\\Games\\Halo3]", 3, 0x3E5A3A },
		{ "Gears of War", "[HDD1:\\Games\\GearsOfWar]", 7, 0x6A2A1C },
		{ "Grand Theft Auto IV", "[HDD1:\\Games\\GTA4]", 11, 0x8A7A52 },
		{ "BioShock", "[HDD1:\\Games\\BioShock]", 13, 0x2E4A52 },
		{ "Mass Effect", "[USB0:\\Content\\00007000\\] (GOD)", 17, 0x1C2C4A },
		{ "Project Gotham Racing 3", "[DVD:\\]", 19, 0x9A2A22 },
	},
	.file_count = 6,
	.files = {
		{ "bgm_ambient_01.xwb [14 tracks]", true },
		{ "sfx_weapon_impact.xwb [48 hits]", true },
		{ "sfx_ambient_drone_loop.wav", false },
		{ "sfx_coin_pickup_03.wav", false },
		{ "sfx_machinery_clank.xwb", true },
		{ "sfx_character_grunt_02.wav", false },
	},
	.slice_start_s = 0.12f,
	.slice_end_s = 0.84f,
	.slice_len_s = 1.0f,
	.slice_pitch = 2,
	.sample_rate_khz = 44.1f,
	.drive = "Dvd:\\ [AUDIO CD: 12 TRACKS]",
	.current = "TRACK 04 - SYNTH_RIFF_92BPM.WAV",
	.cd_track_count = 5,
	.cd_tracks = {
		{ "Track 01 - Intro.cda [2:14] (Ripped)", 1 },
		{ "Track 02 - Breakbeat_Linn.cda [4:02] (Ripped)", 1 },
		{ "Track 03 - Bassline_Acid.cda [3:45] (Ripped)", 1 },
		{ "Track 04 - Synth_Riff_92BPM.cda [4:11]", 2 },
		{ "Track 05 - Drum_Loop_Break.cda [2:58]", 0 },
	},
	.rip = { true, false, "AUDIO CD", "Dvd:\\", "HDD1:\\Samples\\Ripped\\", 0.78f, 8.4f, 52, 8.2f },
	.extraction = { true, false, "Halo 3 [Xbox 360 Disc]", "Hdd1:\\Games\\Halo3\\", "Hdd1:\\Games\\Halo3\\", 0.68f,
		12.4f, 252, 0.0f },
	.server = "COLDCHROME-NET",
	.users_online = 342,
	.shared_songs = 1842,
	.gamertag = "CHROME_STRIKER_360",
	.beat_count = 5,
	.beats = {
		{ "DAFT_PUMP_909", "@FrenchTouch360", "FRENCH HOUSE", 124, 5.0f, "#A4B2C891", 8, true,
			"[Sidechain] [909] [Filter Disco]", 1240, 184, 0.84f },
		{ "LOFI_RAINY_NIGHT", "@DillaKid360", "LO-FI HIP-HOP", 82, 4.8f, "#22C1A8FD", 12, false,
			"[Tape] [MPC3000] [Rhodes]", 980, 152, 0.45f },
		{ "MINIMAL_CHROME_SUB", "@BerlinRGH", "MINIMAL HOUSE", 126, 4.5f, "#7B3E4F20", 6, true,
			"[Cold] [303 Acid] [909]", 760, 121, 0.68f },
		{ "TRAP_XENON_SLIDE", "@SubBassJunkie", "TRAP", 142, 4.7f, "#D82F51B9", 15, true,
			"[808 Boom] [HiHat Rolls]", 640, 98, 0.92f },
		{ "NEON_BLADES_JUMPER", "@J_D_GROOVE", "FRENCH HOUSE", 122, 5.0f, "#C85D217E", 9, true,
			"[Blades] [Disco]", 410, 77, 0.78f },
	},
	.producer_count = 5,
	.producers = {
		{ "CHROME_STRIKER_360 (YOU)", "[JAMMING]", "", 0, true, true },
		{ "DILLA_360", "Online", "Lo-Fi Beats", 1, true, false },
		{ "FRENCH_VIBE", "Online", "French House", 2, true, false },
		{ "ACID_XENON", "Online", "Techno/Acid", 3, true, false },
		{ "SUB_BOUNCE", "Offline", "Trap", 4, false, false },
	},
	.hub_server = "PERMALAN STEALTH ONLINE",
	.hub_users_online = 142,
	.hub_count = 5,
	.hub = {
		{ "Disco_Filter_Pulse", "FRENCH_VIBE", "FRENCH HOUSE", 124, 5.0f, "#F48C19A3", 12, true, "", 42, 0, 0.84f },
		{ "Rainy_Day_Chords", "DILLA_360", "LO-FI HIP-HOP", 82, 5.0f, "#A93E84C2", 9, true, "", 68, 0, 0.45f },
		{ "Cold_Steel_Minimal", "ACID_XENON", "COLD STEREO HOUSE", 126, 4.0f, "#3D29FB12", 7, true, "", 29, 0, 0.68f },
		{ "808_Southern_Rattle", "SUB_BOUNCE", "TRAP / SOUTHERN", 138, 4.0f, "#7B420CFF", 14, false, "", 34, 0, 0.92f },
		{ "Neon_Blades_Jumper", "J_D_GROOVE", "FRENCH HOUSE", 122, 5.0f, "#C85D217E", 10, true, "", 18, 0, 0.78f },
	},
	.vault_source = "HDD1:\\Games\\",
	.vault_total = 24,
	.vault_count = 6,
	.vault = {
		{ "Halo 3", 2007, "X360 Disc Rip", "Hdd1:\\Games\\Halo3", "RIPPED", false, 3, 0x3E5A3A },
		{ "Gears of War", 2006, "X360 GOD", "Hdd1:\\Games\\GoW", NULL, false, 7, 0x6A2A1C },
		{ "BioShock", 2007, "X360 Disc Rip", "Hdd1:\\Games\\BioShock", "EXTRACTED \xE2\x80\xA2 6.2 GB", false, 13,
			0x2E4A52 },
		{ "Halo: CE", 2001, "OG Xbox (.xbe)", "Hdd1:\\Games\\OG\\HaloCE", "XBOX 1", true, 5, 0x4A6A3A },
		{ "Jet Set Radio Future", 2002, "OG Xbox (.xbe)", "Hdd1:\\Games\\OG\\JSRF", NULL, true, 23, 0xD8502A },
		{ "Grand Theft Auto IV", 2008, "X360 Disc Rip", "Hdd1:\\Games\\GTA4", NULL, false, 11, 0x8A7A52 },
	},
};

static const cc_ui_data_t *(*g_provider)(void);

const cc_ui_data_t *cc_ui_data(void)
{
	return g_provider ? g_provider() : &g_placeholder;
}

void cc_ui_data_bind(const cc_ui_data_t *(*provider)(void))
{
	g_provider = provider;
}

void cc_ui_data_extraction_pause(bool paused)
{
	g_placeholder.extraction.paused = paused;
}

void cc_ui_data_extraction_cancel(void)
{
	g_placeholder.extraction.active = false;
}

void cc_ui_data_extraction_reset(bool active, float progress)
{
	g_placeholder.extraction.active = active;
	g_placeholder.extraction.paused = false;
	g_placeholder.extraction.progress = progress;
	g_placeholder.extraction.eta_s = 252;
}

void cc_ui_data_tick(float dt)
{
	// Slow simulated progress (wraps) so the toast and card are alive on the console.
	cc_ui_rip_t *x = &g_placeholder.extraction;
	if (x->active && !x->paused) {
		x->progress += dt * 0.0015f;
		if (x->progress > 0.995f)
			x->progress = 0.40f;
		const float remaining_mb = (1.0f - x->progress) * 6800.0f;
		x->eta_s = (uint32_t)(remaining_mb / (x->mb_per_s > 0.1f ? x->mb_per_s : 0.1f));
	}
}
