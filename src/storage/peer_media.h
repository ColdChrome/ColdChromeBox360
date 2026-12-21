// ColdChromeBox360 - remote (peer console) media in the storage layer (storage_crate).
//
// The rest of storage reads files through vfs.h. A peer's item is a vfs path on a "peerN:" drive:
//   "peer<slot>:\<ID8HEX><ext>"   e.g. "peer2:\1A2B3C4D.vob"
// cc_file_open_read / cc_file_pread / cc_file_size on such a path go through cc_peer_read_at (blocking
// Range GETs), so the existing WAV / XWB / VOB / project loaders run unchanged on the Core 2 worker
// against a remote console. Opening a peer path is refused on Core 0 and Core 1 (it would block).
//
// Core 0 calls below only queue worker jobs and return at once.
#ifndef CC_PEER_MEDIA_H
#define CC_PEER_MEDIA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../net/peer_stream.h"
#include "../sequencer/song.h"
#include "file_browser.h"

// "peer2:\1A2B3C4D.vob"
void cc_peer_media_path(uint32_t slot, uint32_t item_id, const char *ext, char *out, size_t cap);
// Parses one back. False if path is not on a peer drive.
bool cc_peer_media_parse(const char *path, uint32_t *slot, uint32_t *item_id);

// The local shareable catalogue, rebuilt from the crate index / vault on Core 0 when they change and
// handed to cc_peer_publish_catalog by cc_storage_tick (double buffered).
const cc_peer_catalog_t *cc_storage_peer_catalog(void);

// Opens a remote item where it belongs (Core 0, queues a worker job):
//   MUSIC    album -> its track list in the Song Player; a track -> streamed playback (Song Player)
//   VIDEO    .vob/.mpg -> Trigger-Reverse movie player (audio decoded from the peer stream)
//   SAMPLES  .wav/.xwb -> Crate Digger audio banks / Chop Lab preview
//   PROJECTS .x360g -> loads into the arranger (as Load Project does)
bool cc_storage_open_remote(uint32_t slot, uint32_t item_id);
// Crate Digger preview (A on a remote sample row): decodes into the Chop Lab, auditions it.
bool cc_storage_preview_remote(uint32_t slot, uint32_t item_id);
// Streamed music playback from a peer (Song Player): decodes ahead into the engine's stream input.
bool cc_storage_play_remote(uint32_t slot, uint32_t item_id);
void cc_storage_stop_remote(void);
bool cc_storage_remote_playing(void);
// Status line for the UI ("STREAMING  Halo 3 OST - 01  from CHROMEKID  1:12 / 4:05  BUF 87%").
void cc_storage_remote_status(char *out, size_t cap);

// When a slice whose source is remote (or a fresh rip) is assigned to a Groovebox slot, the PCM is
// also written to "hdd:\ColdChromeBox360\Cache\<name>.wav" so the project re-opens without the
// peer. Automatic inside the assign path; this reports the last cache write.
bool cc_storage_last_cache(char *out, size_t cap);

// --- Additions (storage_crate; everything above is unchanged) -------------------------------------
//
// Catalogue rules (cc_storage_peer_catalog): id = cc_crc32 of the item's canonical vfs path.
//   MUSIC     every .wav of an album folder (ripped CDs; title "<album> - <track>", artist from its
//             meta.json) and .wav files under a "Bounces" folder (offline bounces)
//   VIDEO     a DVD rip's main title: the largest VTS_xx_N.VOB under VIDEO_TS (else any .VOB/.MPG)
//   SAMPLES   other .wav files (one-shots, sample folders) and .xwb wave banks
//   PROJECTS  .x360g files in "<device>\Projects" (the Arranger's device picker) and game:\Projects
// cover_path is "<folder>\cover.jpg" when the crawler saw one beside the album / DVD.

// Synchronous build from a crawler index (the "storage" worker runs it; tests call it directly).
// Reads album / VIDEO_TS / project folders and WAV headers. Returns the item count.
uint32_t cc_peer_catalog_build(const cc_crate_index_t *index, cc_peer_catalog_t *out);

// The seamless forms: a local path or a peer path alike, dispatched by extension (Core 0, queue work):
//   .wav/.xwb -> Crate Digger (listed in AUDIO BANKS; a bank opens its entries); .vob/.mpg -> movie
//   player; .x360g/.x360gb -> project load (cc_storage_take_project). open_media on a .wav whose
//   catalogue category is MUSIC streams it instead (cc_storage_play_media).
bool cc_storage_open_media(const char *path);
// Decodes into the Chop Lab and auditions it on the preview slot (a bank: its first playable entry).
bool cc_storage_preview_media(const char *path);
// Streamed playback through the engine's stream input (Song Player). title may be NULL.
bool cc_storage_play_media(const char *path, const char *title);
// A peer item's vfs path ("peer2:\1A2B3C4D.wav") from that peer's fetched library. Core 0.
bool cc_storage_remote_path(uint32_t slot, uint32_t item_id, char *out, size_t cap);
// Peer path -> "PEER <handle>" (handle from cc_peer_view, else "PEER<n>"), and the item's catalogue
// title (else its file name). Any path: the drive display for local ones. Core 0.
void cc_peer_media_label(const char *path, char *out, size_t cap);
void cc_peer_media_title(const char *path, char *out, size_t cap);
// A project opened through open_media/open_remote, once loaded: copies it into *out (the UI then
// publishes it as Load Project does) and returns true exactly once per load. Its samples are
// already queued for the slots (installed by cc_storage_tick).
bool cc_storage_take_project(cc_song_t *out);
// Last message of an open/preview/stream/cache action, for a toast ("" if none).
const char *cc_storage_remote_message(void);

// Trigger-Reverse movie scrub audio: while on, cc_storage_tick renders cc_movie() (cc_movie_render)
// ~50 ms ahead into the engine stream input, so LT/RT scrubbing is heard live. Turning it on stops
// streamed music (the stream input has one producer at a time).
void cc_storage_movie_monitor(bool on);
bool cc_storage_movie_monitoring(void);
// Movie IN-OUT slice to a drum track through the assign path (worker): bounced into the track's
// USER WAV slot (or a free one), written to the clip cache, track pointed at it. Slot or -1.
int32_t cc_storage_movie_assign(cc_song_t *song, uint32_t track);
bool cc_storage_movie_assign_busy(void);

// --- Clip cache ------------------------------------------------------------------------------------
#define CC_CLIP_CACHE_DIR "hdd:\\ColdChromeBox360\\Cache"
// Whether a slice from this source is cached on assign: peer drives, dvd:, and fresh rips (under
// CC_RIP_DEFAULT_DEST or the ripper's current destination).
bool cc_clip_should_cache(const char *source_path);
// Worker only. Writes 16-bit PCM as "<CC_CLIP_CACHE_DIR>\<fatx name>_<crc8>.wav" (atomic: .part then
// rename; an identical clip already cached is reused). out_path gets the file. Records it for
// cc_storage_last_cache.
bool cc_clip_cache_write(const char *name, const int16_t *pcm, uint32_t frames, uint32_t channels, uint32_t rate,
	char *out_path, size_t out_size);

// --- Wiring (storage.c) and test hooks -------------------------------------------------------------
void cc_peer_media_init(void);     // from cc_storage_init (publishes the empty catalogue once)
void cc_peer_media_tick(void);     // from cc_storage_tick (Core 0)
void cc_peer_media_shutdown(void); // from cc_storage_shutdown (stops the streamer)
// Where peer libraries and handles come from (default: io_net's cc_peer_library / cc_peer_view).
typedef struct {
	const cc_peer_catalog_t *(*library)(uint32_t slot);
	bool (*handle)(uint32_t slot, char *out, size_t cap);
} cc_peer_media_hooks_t;
void cc_peer_media_set_hooks(const cc_peer_media_hooks_t *hooks); // NULL restores the defaults

#endif
