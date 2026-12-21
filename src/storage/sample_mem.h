// ColdChromeBox360 - sample RAM: Chop Lab buffers and the sampler slot heap (storage_crate).
//
// CC_ARENA_SAMPLE (96 MB) is carved once at start-up into fixed regions:
//   lab source  decoded audio the Crate Digger / Chop Lab works on (one file or bank entry)
//   lab work    time-stretch output and export scratch
//   movie ring  the Trigger-Reverse movie sampler's decoded-audio window
//   slot heap   the rest: the PCM behind the 64 sampler slots (exported slices, bundle samples)
//
// The slot heap is a first-fit allocator over a fixed table of blocks (no malloc, ever). A block
// carries its own cc_sample_t descriptor, so the audio thread's pointer stays valid as long as
// the block does. Replacing a slot does not free the old block at once: it "retires" and becomes
// reusable only after CC_SLOT_RETIRE_US, by which time the audio thread has applied the
// replacement (cc_audio_set_sample takes effect at the next 5.3 ms block boundary). Blocks never
// move. The block table is guarded by a mutex held only for bookkeeping, so Core 0 and the
// Core 2 worker may both install slots.
#ifndef CC_SAMPLE_MEM_H
#define CC_SAMPLE_MEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../audio/sampler.h"
#include "../core/cc_pool.h"
#include "vfs.h"

enum {
	CC_LAB_SOURCE_BYTES = 24u * 1024u * 1024u, // 6.3 M samples: ~65 s stereo / 130 s mono at 48 kHz
	CC_LAB_WORK_BYTES = 8u * 1024u * 1024u,
	CC_MOVIE_RING_BYTES = 8u * 1024u * 1024u,
	CC_SLOT_BLOCKS = 256,
	CC_SLOT_RETIRE_US = 100000,
};

typedef struct {
	int16_t *lab_source;
	uint32_t lab_source_samples;
	int16_t *lab_work;
	uint32_t lab_work_samples;
	int16_t *movie_ring;
	uint32_t movie_ring_samples;
	uint8_t *heap;
	size_t heap_bytes;
} cc_sample_regions_t;

// Carves the regions from an arena (CC_ARENA_SAMPLE in the app; a test buffer in tests). The heap
// gets what is left after the fixed regions; with a small arena the fixed regions shrink to share
// it (tests). Returns false if the arena has less than 1 MB.
bool cc_sample_mem_init(cc_arena_t *arena);
const cc_sample_regions_t *cc_sample_regions(void);

// How a finished slot is handed to an engine. Default: cc_audio_set_sample (the live Core 1
// engine). Tests install their own.
typedef bool (*cc_slot_installer_t)(uint32_t slot, const cc_sample_t *sample);
void cc_slot_set_installer(cc_slot_installer_t fn);

// Two-phase install: reserve memory for frames x channels samples, fill it, commit. A reservation
// that is never committed is returned with cc_slot_abort. ticket identifies the reservation.
int16_t *cc_slot_reserve(uint32_t frames, uint32_t channels, uint32_t *ticket);
const cc_sample_t *cc_slot_commit(uint32_t slot, uint32_t ticket, uint32_t frames, uint32_t channels, uint32_t rate,
	uint8_t root_note);
void cc_slot_abort(uint32_t ticket);
// From the Core 2 worker: the engine's command ring has one producer, Core 0, so a worker commit
// only queues the slot; Core 0's cc_slot_flush() (cc_storage_tick) installs it. Returns false on a
// bad reservation.
bool cc_slot_commit_deferred(uint32_t slot, uint32_t ticket, uint32_t frames, uint32_t channels, uint32_t rate,
	uint8_t root_note);
// Core 0: installs deferred commits; returns how many.
uint32_t cc_slot_flush(void);
// Copy-in convenience.
const cc_sample_t *cc_slot_install(uint32_t slot, const int16_t *pcm, uint32_t frames, uint32_t channels, uint32_t rate,
	uint8_t root_note);
void cc_slot_clear(uint32_t slot);
// The file that holds the same PCM as a reservation (the clip cache WAV, peer_media.h): set before
// committing; it travels with the sample, so a project save can refer to it (SREF chunk, project.h).
void cc_slot_set_source(uint32_t ticket, const char *path);
// The live slot's source file. False (out = "") if none.
bool cc_slot_source(uint32_t slot, char *out, size_t cap);
const cc_sample_t *cc_slot_get(uint32_t slot);
// The 64 descriptors (NULL = empty), e.g. for the offline bounce engine.
const cc_sample_t *const *cc_slot_table(void);
uint32_t cc_slot_used_count(void);
// Free bytes in the heap (counting retired blocks past their delay).
size_t cc_slot_heap_free(void);
// The first empty slot at or after `from`, or CC_SAMPLER_SLOTS if none.
uint32_t cc_slot_find_free(uint32_t from);

#endif
