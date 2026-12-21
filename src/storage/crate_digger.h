// ColdChromeBox360 - Crate Digger: a title's audio, wave-bank contents, decoding into the Chop Lab
// (storage_crate). ui_concepts/02_CRATE_DIGGER_BLADE.png.
//
//   BROWSE GAMES (left list)   the crawler's titles (file_browser.h)
//   AUDIO BANKS / XWB CONTENTS cc_crate_browse(title): the title folder's .xwb banks (entry counts
//                              from their headers), .wav and .xma files, found recursively; then
//                              cc_crate_open_bank(file) lists a bank's entries with codec and length
//   A (preview)                cc_crate_load(file, entry) decodes into the Chop Lab source, then
//                              cc_crate_preview() exports the region to the preview slot
//   slicer (start/end/pitch/loop) cc_crate_lab() + chop.h editing calls
//   X (assign to track)        cc_crate_assign(song, track): export to a free slot, USER WAV kit
//                              (a source on a peer drive, dvd: or a fresh rip is also written to the
//                              clip cache, peer_media.h, so a saved project refers to the local copy)
// Any path above may be on a peer drive ("peer2:\1A2B3C4D.xwb", peer_media.h): the jobs run on the
// worker, where the vfs reads it from the remote console.
//
// Every file read and decode runs on the Core 2 storage worker; Core 0 polls (cc_crate_poll) and
// only then swaps in the finished listing / bank view / lab source. GOD titles keep their files
// inside an SVOD image (Data0000..): listing those needs the GDFX file system reader, which is not
// in this release - the browse reports it instead of listing nothing silently.
#ifndef CC_CRATE_DIGGER_H
#define CC_CRATE_DIGGER_H

#include <stdbool.h>
#include <stdint.h>

#include "../sequencer/song.h"
#include "chop.h"
#include "file_browser.h"
#include "xwb.h"

enum {
	CC_CRATE_MAX_FILES = 256,
	CC_CRATE_MAX_ENTRIES = 1024,
	CC_CRATE_BROWSE_DEPTH = 6,
	CC_CRATE_PREVIEW_SLOT = 63, // the A-button audition slot
};

typedef enum {
	CC_CFILE_WAV = 0,
	CC_CFILE_XWB,
	CC_CFILE_XMA,  // raw XMA streams: listed, not decodable
	CC_CFILE_MP3,  // listed, not decodable (no MP3 decoder in this build)
} cc_crate_file_kind_t;

typedef struct {
	char name[64];
	char path[CC_PATH_MAX];
	uint8_t kind;          // cc_crate_file_kind_t
	bool decodable;        // WAV in a supported format, or a bank with >= 1 decodable entry
	uint32_t entries;      // banks: entries; WAV: 1
	uint32_t decodable_entries;
	uint32_t frames, rate; // WAV only
	uint64_t bytes;
} cc_crate_file_t;

typedef struct {
	uint32_t generation;
	char folder[CC_PATH_MAX];
	char status[96];
	uint32_t count;
	cc_crate_file_t files[CC_CRATE_MAX_FILES];
} cc_crate_listing_t;

typedef struct {
	uint32_t generation;
	bool open;
	uint32_t file_index;
	cc_xwb_bank_t bank;
	uint32_t count;
	cc_xwb_entry_t entries[CC_CRATE_MAX_ENTRIES];
} cc_crate_bank_view_t;

// Core 0 API ---------------------------------------------------------------------------------------
// Needs cc_sample_mem_init first (storage.h does both).
bool cc_crate_init(void);
bool cc_crate_busy(void);
// Drains finished jobs (and installs worker exports). True when listing, bank or lab changed.
bool cc_crate_poll(void);
const char *cc_crate_status(void);

bool cc_crate_browse(const char *folder);
bool cc_crate_browse_item(const cc_crate_item_t *item); // titles, albums, single files, GOD (reports)
bool cc_crate_open_bank(uint32_t file_index);
void cc_crate_close_bank(void);
// Decodes a WAV file (entry ignored) or a bank entry into the lab.
bool cc_crate_load(uint32_t file_index, uint32_t entry_index);
bool cc_crate_load_path(const char *path, uint32_t entry_index); // any .wav / .xwb path
// Same, with the name the lab (and a clip cache file) shows - e.g. a peer item's catalogue title.
bool cc_crate_load_path_named(const char *path, uint32_t entry_index, const char *name);
// The file the lab's source was decoded from ("" if none). Peer paths ("peer2:\...") included.
const char *cc_crate_lab_source_path(void);
// Stretch the lab region to a BPM (worker).
bool cc_crate_stretch(float target_bpm);
// Exports the lab region to the preview slot (worker), for an A-button audition.
bool cc_crate_preview(void);
// Exports to a slot (the track's own USER WAV slot if it has one, else the first free one below the
// preview slot) and points the drum track at it. Returns the slot, or -1.
int32_t cc_crate_assign(cc_song_t *song, uint32_t track);

const cc_crate_listing_t *cc_crate_listing(void);
const cc_crate_bank_view_t *cc_crate_bank(void);
// The lab (Core 0 edits it while !cc_crate_busy()).
cc_chop_lab_t *cc_crate_lab(void);
bool cc_crate_lab_ready(void);

// Worker-side building blocks, synchronous (tests use them directly) ---------------------------------
bool cc_crate_list_folder(const char *folder, cc_crate_listing_t *out);
bool cc_crate_read_bank(const char *path, cc_crate_bank_view_t *out);
// Decodes into dst (max_samples int16). Returns frames, sets channels/rate; 0 on failure (msg set).
uint32_t cc_crate_decode_file(const char *path, uint32_t entry_index, int16_t *dst, uint32_t max_samples,
	uint32_t *channels, uint32_t *rate, char *msg, uint32_t msg_size);

#endif
