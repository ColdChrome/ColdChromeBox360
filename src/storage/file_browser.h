// ColdChromeBox360 - Crate Digger drive crawler, pinned folders and the index cache (storage_crate).
//
// The scanner walks hdd:, usb0:..usb2: and dvd: (Auto-Scan All Drives) and/or the user's pinned
// folders (Pinned Folders Only), to a configurable depth (default 5), so folder names never
// matter. It skips $SystemUpdate, Cache, SystemAux (and $RECYCLE.BIN / System Volume Information),
// case-insensitively, and classifies what it finds:
//
//   X360_TITLE  a folder holding default.xex with a retail title ID (XEX2 header parsed)
//   X360_GOD    Games on Demand: <TitleID>\00007000\<hash> (an SVOD "LIVE"/"CON " header) with its
//               <hash>.data\Data0000.. parts beside it; name and ID from the STFS header
//   XBOX_TITLE  a folder holding default.xbe (OG Xbox / Aurora layout); name and ID from the XBE
//               certificate
//   HOMEBREW    default.xex with a non-retail title ID, or any other .xex
//   WAV/XWB/MP3 standalone audio (outside title folders; a title's own banks are listed on demand
//               by the Crate Digger, see crate_digger.h)
//   ALBUM       a folder of >= 2 audio tracks (ripped CDs, Media Vault "CDs")
//   DVD_VIDEO   a folder holding VIDEO_TS (ripped DVDs, Media Vault "DVDs")
// A title/album/DVD folder's meta.json (title, year, artist) overrides the parsed name, and a
// cover.jpg beside it is noted for the vault.
//
// The crawl runs on the Core 2 storage worker into a back buffer, reporting progress through an
// SPSC ring; Core 0 swaps the finished index in from cc_browser_poll() (it never waits on the
// worker). The result is cached in game:\crate_index.bin (big-endian, versioned, CRC32) and loaded
// at start-up, so the Crate Digger is populated before the first rescan finishes.
#ifndef CC_FILE_BROWSER_H
#define CC_FILE_BROWSER_H

#include <stdbool.h>
#include <stdint.h>

#include "../core/cc_spsc.h"
#include "vfs.h"

enum {
	CC_CRATE_MAX_ITEMS = 4096,
	CC_PINNED_MAX = 16,
	CC_SCAN_DEPTH_DEFAULT = 5,
	CC_SCAN_DEPTH_MAX = 8,
	CC_SCAN_DIR_ENTRIES = 384,   // directory entries kept per level (dirs + interesting files)
	CC_INDEX_VERSION = 1,
	CC_INDEX_MAGIC = 0x43434958, // "CCIX"
};

#define CC_INDEX_PATH "game:\\crate_index.bin"

typedef enum {
	CC_ITEM_NONE = 0,
	CC_ITEM_X360_TITLE,
	CC_ITEM_X360_GOD,
	CC_ITEM_XBOX_TITLE,
	CC_ITEM_HOMEBREW,
	CC_ITEM_WAV,
	CC_ITEM_XWB,
	CC_ITEM_MP3,
	CC_ITEM_ALBUM,
	CC_ITEM_DVD_VIDEO,
	CC_ITEM_KIND_COUNT,
} cc_item_kind_t;

enum {
	CC_ITEM_HAS_COVER = 1u << 0,
	CC_ITEM_HAS_META = 1u << 1,
	CC_ITEM_PINNED = 1u << 2, // found under a pinned folder
};

typedef struct {
	uint8_t kind;    // cc_item_kind_t
	uint8_t drive;   // cc_drive_t
	uint8_t depth;
	uint8_t flags;   // CC_ITEM_*
	uint32_t title_id;
	uint32_t year;
	uint64_t bytes;  // audio files: size
	char name[64];   // display name (meta.json > header > folder/file name)
	char artist[48]; // meta.json artist (albums)
	char path[CC_PATH_MAX]; // title/album/DVD: its folder; GOD: the SVOD header file; audio: the file
} cc_crate_item_t;

typedef struct {
	uint32_t count;
	uint32_t generation; // bumps each time a new index is swapped in
	uint32_t dirs_scanned;
	uint32_t truncated;  // items dropped because the index was full
	uint8_t drives_found; // bit per cc_drive_t whose root opened during the scan (not in the cache:
	                      // a loaded index derives it from its items)
	cc_crate_item_t items[CC_CRATE_MAX_ITEMS];
} cc_crate_index_t;

typedef enum {
	CC_SCAN_AUTO_ALL = 0,
	CC_SCAN_PINNED_ONLY,
} cc_scan_mode_t;

typedef struct {
	uint8_t mode;       // cc_scan_mode_t
	uint8_t max_depth;  // 1..CC_SCAN_DEPTH_MAX
	uint8_t drive_mask; // bit per cc_drive_t scanned in AUTO mode (default hdd, usb0-2, dvd)
	uint8_t pinned_count;
	char pinned[CC_PINNED_MAX][CC_PATH_MAX];
} cc_scan_config_t;

typedef struct {
	uint32_t dirs;
	uint32_t items;
	uint8_t done;     // last message of a scan
	uint8_t ok;
	uint8_t cancelled;
	uint8_t reserved;
	char current[96]; // directory being read (display form)
} cc_scan_progress_t;

// --- Core 0 API ----------------------------------------------------------------------------------
// Defaults, and queues loading game:\crate_index.bin on the storage worker (the worker must be
// running; see storage.h). Without a cache the first scan starts by itself.
void cc_browser_init(void);
cc_scan_config_t *cc_browser_config(void);  // edit, then cc_browser_scan() to apply
bool cc_browser_pin(const char *path);      // File Browser "PIN FOLDER"
bool cc_browser_unpin(uint32_t index);
void cc_browser_set_mode(cc_scan_mode_t mode);
void cc_browser_set_depth(uint32_t depth);
// Starts a rescan (Crate Digger Y "RESCAN"). False if one is already running or queued.
bool cc_browser_scan(void);
void cc_browser_cancel(void);
bool cc_browser_busy(void);
// Drains progress; swaps a finished index in. Returns true when the index changed. Call once
// per frame (cc_storage_tick does).
bool cc_browser_poll(void);
const cc_scan_progress_t *cc_browser_progress(void);
const cc_crate_index_t *cc_browser_index(void);
// What the current index covers, for empty-state text: "HDD1, USB0" (the drives that were present
// when it was scanned, plus "N PINNED" in pinned-only mode), "NO DRIVES" if none, "" before the
// first index. Core 0.
void cc_browser_scanned_summary(char *out, size_t cap);
// Generation of the last index swapped in, and whether at least one scan or cache load finished.
bool cc_browser_has_index(void);

// --- Worker-side building blocks (also used directly by tests) ------------------------------------
void cc_scan_config_default(cc_scan_config_t *cfg);
// Crawls synchronously into out. cancel may be NULL; progress may be NULL.
bool cc_scan_run(const cc_scan_config_t *cfg, cc_crate_index_t *out, const bool *cancel, cc_spsc_t *progress);
// Index cache (de)serialisation. The file holds the config too (pinned folders persist).
bool cc_index_save(const char *path, const cc_crate_index_t *index, const cc_scan_config_t *cfg);
bool cc_index_load(const char *path, cc_crate_index_t *index, cc_scan_config_t *cfg);
// In-memory forms (buf must hold cc_index_max_bytes()).
uint32_t cc_index_max_bytes(void);
uint32_t cc_index_encode(const cc_crate_index_t *index, const cc_scan_config_t *cfg, uint8_t *buf, uint32_t cap);
bool cc_index_decode(const uint8_t *buf, uint32_t len, cc_crate_index_t *index, cc_scan_config_t *cfg);

const char *cc_item_kind_name(cc_item_kind_t kind); // "X360 GOD", "OG Xbox (.xbe)" ...
bool cc_item_is_title(cc_item_kind_t kind);         // X360 / GOD / OG Xbox

#endif
