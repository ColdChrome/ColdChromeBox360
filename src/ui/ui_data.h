// ColdChromeBox360 - data sources the blades display (ui_blades).
//
// Later phases own the real data: the Crate Digger index and XWB parser (storage_crate, Phase 4),
// the disc ripper (Phase 5), the Media Vault catalogue and scraper (Phase 5), and the Community
// feed (io_net, Phase 6). Until they land, cc_ui_data() returns a fixed placeholder set with the
// exact contents of the reference renders, through the same structures those modules will fill, so
// binding them later changes no drawing code: replace the provider (cc_ui_data_bind).
#ifndef CC_UI_DATA_H
#define CC_UI_DATA_H

#include <stdbool.h>
#include <stdint.h>

enum {
	CC_UI_MAX_GAMES = 8,
	CC_UI_MAX_FILES = 8,
	CC_UI_MAX_CD_TRACKS = 8,
	CC_UI_MAX_FEED = 8,
	CC_UI_MAX_PRODUCERS = 6,
	CC_UI_MAX_VAULT = 8,
};

typedef struct {
	const char *title;
	const char *path;
	uint32_t art_seed;   // procedural cover art until scraped art is cached
	uint32_t art_color;  // dominant colour 0xRRGGBB
} cc_ui_game_t;

typedef struct {
	const char *name;    // "bgm_ambient_01.xwb [14 tracks]"
	bool is_bank;        // .xwb bank (file icon) or a single wave (waveform icon)
} cc_ui_file_t;

typedef struct {
	const char *name;    // "Track 01 - Intro.cda [2:14]"
	uint8_t state;       // 0 pending, 1 ripped, 2 playing
} cc_ui_cd_track_t;

typedef struct {
	bool active;
	bool paused;
	const char *title;     // "Halo 3 [Xbox 360 Disc]"
	const char *source;    // "Hdd1:\Games\Halo3\"
	const char *dest;      // "HDD1:\Samples\Ripped\"
	float progress;        // 0..1
	float mb_per_s;
	uint32_t eta_s;
	float speed_x;         // CD read speed
} cc_ui_rip_t;

typedef struct {
	const char *title;     // "DAFT_PUMP_909"
	const char *author;    // "@FrenchTouch360"
	const char *genre;
	uint32_t bpm;
	float stars;
	const char *seed;      // "#A4B2C891"
	uint32_t size_kb;
	bool online;
	const char *tags;      // "[Sidechain] [909] [Filter Disco]"
	uint32_t downloads, upvotes;
	float energy;
} cc_ui_beat_t;

typedef struct {
	const char *name;
	const char *status;    // "Online", "Offline", "[JAMMING]"
	const char *style;     // "Lo-Fi Beats"
	uint8_t avatar;        // icon index: 0 helmet, 1 gamepad, 2 gear, 3 helmet2, 4 skull
	bool online;
	bool you;
} cc_ui_producer_t;

typedef struct {
	const char *title;
	uint32_t year;
	const char *kind;      // "X360 Disc Rip", "X360 GOD", "OG Xbox (.xbe)"
	const char *path;
	const char *badge;     // "RIPPED", "EXTRACTED - 6.2 GB", "XBOX 1" or NULL
	bool og;               // original Xbox title (green "XBOX" banner)
	uint32_t art_seed, art_color;
} cc_ui_title_t;

typedef struct {
	// Crate Digger
	const char *storage;
	uint32_t samples_loaded;
	uint32_t game_count;
	cc_ui_game_t games[CC_UI_MAX_GAMES];
	uint32_t file_count;
	cc_ui_file_t files[CC_UI_MAX_FILES];
	float slice_start_s, slice_end_s, slice_len_s;
	int32_t slice_pitch;
	float sample_rate_khz;
	// Song Player / ripper
	const char *drive;
	const char *current;
	uint32_t cd_track_count;
	cc_ui_cd_track_t cd_tracks[CC_UI_MAX_CD_TRACKS];
	cc_ui_rip_t rip;          // disc rip shown in the Song Player
	cc_ui_rip_t extraction;   // background extraction (Quick Menu card + toast)
	// Community
	const char *server;
	uint32_t users_online, shared_songs;
	const char *gamertag;
	uint32_t beat_count;
	cc_ui_beat_t beats[CC_UI_MAX_FEED];
	uint32_t producer_count;
	cc_ui_producer_t producers[CC_UI_MAX_PRODUCERS];
	// PermaLAN producer hub (seed exchange list).
	const char *hub_server;
	uint32_t hub_users_online;
	uint32_t hub_count;
	cc_ui_beat_t hub[CC_UI_MAX_FEED];
	// Media Vault
	const char *vault_source;
	uint32_t vault_total;
	uint32_t vault_count;
	cc_ui_title_t vault[CC_UI_MAX_VAULT];
} cc_ui_data_t;

const cc_ui_data_t *cc_ui_data(void);
// Later phases bind their live provider here (NULL restores the placeholders).
void cc_ui_data_bind(const cc_ui_data_t *(*provider)(void));
// Placeholder animation: advances the simulated background extraction (so the toast's progress
// and shimmer are live until the Core 2 ripper exists).
void cc_ui_data_tick(float dt);
// Placeholder controls for the simulated background extraction (Quick Menu card: X pause, Y cancel).
void cc_ui_data_extraction_pause(bool paused);
void cc_ui_data_extraction_cancel(void);
// Restarts (or stops) the simulated extraction at a given progress (preview screenshots, tests).
void cc_ui_data_extraction_reset(bool active, float progress);

#endif
