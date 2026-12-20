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

#endif
