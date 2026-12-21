// ColdChromeBox360 - .x360g / .x360gb projects and the offline Master + Stem WAV bounce
// (storage_crate). Arranger blade, ui_concepts/05_ARRANGER_BLADE.png; Quick Menu "Quick Save".
//
// File format (all multi-byte fields BIG-ENDIAN, the console's own order):
//   0x00 "X36G"   0x04 u16 major (1)   0x06 u16 minor (0)   0x08 u32 flags (bit 0: bundle)
//   0x0C u32 chunk count   0x10 u32 payload bytes   0x14 u32 CRC-32 of the payload (zlib's)
//   payload: chunks { fourcc, u32 length, data, zero pad to 4 bytes }. Readers skip chunks they
//   don't know and ignore bytes past the fields they know inside a known chunk, so a newer minor
//   version stays loadable; a newer major version is refused.
//     SONG  name[32], bpm f32, swing profile/genre/key/scale u8, swing amount f32, seed u64,
//           energy f32, seed lock/master vibe/current pattern/pad u8, master volume, filter,
//           resonance, delay mix, sidechain pump f32                                      (80 B)
//     TRAK  count u8 + 3 pad, then per track: kit, mute, solo, sample slot u8, volume f32,
//           pan f32, 16 params f32, insert vibe u8 + 3 pad                               (80 B each)
//     PATN  one per non-empty or used pattern: slot u8, length u8, name[8], 2 pad, then
//           8 tracks x 64 steps x {velocity, pitch, flags, chord}                         (2060 B)
//     CHAN  length u16 + 2 pad, then per block: pattern, bars, mute mask, pad u8, energy start/
//           end, filter start/end f32                                                     (20 B each)
//     SREF  (.x360g, optional) slot, channels, root note, pad u8, rate u32, frames u32, then a
//           NUL-terminated vfs path of a 16-bit WAV holding that slot's sample (the clip cache,
//           peer_media.h: clips from a peer, a rip or a movie bounce). Loading reads the WAV into the
//           slot; a missing file leaves the slot empty (not an error). Older readers skip it.
//     SMPL  (.x360gb only) slot, channels, root note, pad u8, rate u32, frames u32, WAV bytes u32,
//           then the sample as a complete little-endian RIFF WAV (16-bit), so a bundle's samples
//           can be pulled out with any tool.
// Loading validates everything (magic, version, sizes, CRC, every enum and index, finite floats
// within range) into a scratch song and only then copies it out: a corrupt file is refused with a
// reason and never half-applied. Saving writes "<path>.part" and renames it (FATX-safe atomic).
//
// Offline bounce: the song chain rendered by a private cc_engine_t (same code as the live engine,
// so the result is sample-identical to playback) on the Core 2 worker at full speed, to 48 kHz
// stereo little-endian RIFF WAV: <name>_MASTER.wav (16-bit, or 24-bit carrying the same 16-bit
// mix) and, optionally, 8 stems <name>_0N_<TRACK>.wav from the engine's per-track float buses (true
// 24-bit when asked). Progress, cancel, and a tail after the last bar.
#ifndef CC_PROJECT_H
#define CC_PROJECT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../audio/sampler.h"
#include "../sequencer/song.h"
#include "vfs.h"

enum {
	CC_X36G_MAGIC = 0x58333647, // "X36G"
	CC_X36G_MAJOR = 1,
	CC_X36G_MINOR = 0,
	CC_X36G_HEADER = 24,
	CC_X36G_FLAG_BUNDLE = 1u << 0,
	CC_X36G_MAX_BYTES = 128u * 1024u, // a project without samples always fits
};

#define CC_PROJECT_DIR "game:\\Projects"

typedef enum {
	CC_PROJECT_OK = 0,
	CC_PROJECT_ERR_IO,
	CC_PROJECT_ERR_MAGIC,
	CC_PROJECT_ERR_VERSION,
	CC_PROJECT_ERR_SIZE,
	CC_PROJECT_ERR_CRC,
	CC_PROJECT_ERR_CHUNK,
	CC_PROJECT_ERR_VALUE,
	CC_PROJECT_ERR_MISSING,
	CC_PROJECT_ERR_MEMORY,
} cc_project_result_t;

const char *cc_project_result_name(cc_project_result_t r);

// Device picker targets, in the order the Arranger's picker lists them: hdd:, usb0:..usb2:, game:.
uint32_t cc_project_device_count(void);
cc_drive_t cc_project_device(uint32_t index);
// "<drive>\Projects" for a picker entry.
void cc_project_device_dir(uint32_t index, char *out, size_t out_size);

// --- In memory -----------------------------------------------------------------------------------
// Encodes a .x360g (no samples). Returns bytes written, 0 if cap is too small.
size_t cc_project_encode(const cc_song_t *song, uint8_t *buf, size_t cap);
// Decodes and validates. Bundles decode too (samples ignored here). song is untouched on failure.
cc_project_result_t cc_project_decode(const uint8_t *buf, size_t len, cc_song_t *song);

// --- Files -----------------------------------------------------------------------------------------
// Saves <dir>\<name>.x360g (bundle: .x360gb with every USER WAV sample the song's tracks use, from
// slots; plain: an SREF path for every used slot whose sample has a source file, cc_slot_source).
// Creates the folder. out_path receives the full path. slots may be NULL for no samples.
cc_project_result_t cc_project_save(const cc_song_t *song, const char *dir, const char *name, bool bundle,
	const cc_sample_t *const *slots, char *out_path, size_t out_size);
// Loads either kind. With install_samples, a bundle's samples go into their slots (sample_mem.h)
// only after the whole file validated.
cc_project_result_t cc_project_load(const char *path, cc_song_t *song, bool install_samples);
// As cc_project_load; from_worker queues the sample installs for Core 0's cc_slot_flush
// (cc_storage_tick) instead of sending engine commands from the worker. path may be on a peer drive.
cc_project_result_t cc_project_load_ex(const char *path, cc_song_t *song, bool install_samples, bool from_worker);
// Quick Menu "Quick Save (.x360g)": game:\Projects\<song name>.x360g. Synchronous (one ~10-70 KB
// write).
bool cc_project_quick_save(const cc_song_t *song, char *out_path, size_t n);

// --- Offline bounce --------------------------------------------------------------------------------
typedef struct {
	char dir[CC_PATH_MAX];  // destination folder (created)
	char name[32];          // base file name (FATX-sanitised; default: the song's name)
	uint8_t bits;           // 16 or 24
	bool stems;             // also write the 8 track stems
	float tail_seconds;     // rendered after the chain with the transport stopped (default 2)
} cc_bounce_opts_t;

typedef enum {
	CC_BOUNCE_IDLE = 0,
	CC_BOUNCE_RUNNING,
	CC_BOUNCE_DONE,
	CC_BOUNCE_FAILED,
	CC_BOUNCE_CANCELLED,
} cc_bounce_state_t;

typedef struct {
	uint32_t state;         // cc_bounce_state_t (atomic)
	uint64_t frames_done;   // (atomic, relaxed)
	uint64_t frames_total;
	char master_path[CC_PATH_MAX];
	char message[96];
} cc_bounce_status_t;

void cc_bounce_default_opts(cc_bounce_opts_t *opts, const cc_song_t *song);
// Frames the bounce renders: the chain (or the current pattern when the chain is empty) plus the tail.
uint64_t cc_bounce_chain_frames(const cc_song_t *song);
uint64_t cc_bounce_total_frames(const cc_song_t *song, float tail_seconds);
// Synchronous render (the worker job calls this; tests too). slots: the sampler slot table (NULL
// for none). cancel may be NULL.
bool cc_bounce_run(const cc_song_t *song, const cc_bounce_opts_t *opts, const cc_sample_t *const *slots,
	const bool *cancel, cc_bounce_status_t *status);
// Core 0: snapshots the song and the slot table, queues the render on the storage worker.
bool cc_bounce_start(const cc_song_t *song, const cc_bounce_opts_t *opts);
void cc_bounce_cancel(void);
const cc_bounce_status_t *cc_bounce_status(void);
float cc_bounce_progress(void); // 0..1

#endif
