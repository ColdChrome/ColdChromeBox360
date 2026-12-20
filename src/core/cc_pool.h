// ColdChromeBox360 - fixed memory pools (sys_arch).
//
// The console has 512 MB of unified GDDR3. We carve every long-lived buffer out of statically
// sized arenas at start-up and never call malloc/free afterwards. Two primitives:
//
//   cc_arena_t      - bump allocator over a static byte array. Allocation only during init (or
//                     per-phase scratch with mark/reset). Thread-confined: one owner thread.
//   cc_block_pool_t - fixed-size block pool with a lock-free free list (Treiber stack with an
//                     ABA tag packed in 64 bits), safe for one thread allocating while another
//                     frees - e.g. the Core 2 ripper handing sample buffers to Core 0.
//
// GPU memory is separate: xsdk_gpu_alloc hands out write-combined memory in >= 64 KiB pieces, so
// the renderer allocates one block at start-up and sub-allocates it (src/ui/renderer.c).
#ifndef CC_POOL_H
#define CC_POOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
	uint8_t *base;
	size_t size;
	size_t used;
	size_t high_water;
	const char *name;
} cc_arena_t;

void cc_arena_init(cc_arena_t *arena, const char *name, void *memory, size_t size);
// Returns NULL when exhausted (and logs it). align must be a power of two.
void *cc_arena_alloc(cc_arena_t *arena, size_t bytes, size_t align);
// Zero-filled variant.
void *cc_arena_calloc(cc_arena_t *arena, size_t bytes, size_t align);
static inline size_t cc_arena_mark(const cc_arena_t *arena)
{
	return arena->used;
}
void cc_arena_reset_to(cc_arena_t *arena, size_t mark);

typedef struct {
	uint8_t *base;
	uint32_t block_bytes;
	uint32_t block_count;
	// Packed {tag:32, index+1:32}; index+1 == 0 means empty.
	uint64_t free_head;
	uint32_t *next; // next[i] = index+1 of the next free block
	uint32_t in_use;
} cc_block_pool_t;

// memory must hold block_bytes * block_count bytes; next_links must hold block_count entries.
bool cc_block_pool_init(cc_block_pool_t *pool, void *memory, uint32_t block_bytes, uint32_t block_count,
	uint32_t *next_links);
void *cc_block_pool_alloc(cc_block_pool_t *pool);
void cc_block_pool_free(cc_block_pool_t *pool, void *block);

// --- The application's global arenas ----------------------------------------------------------
// Sizes are budgets from the spec's memory plan; tune here only.
enum {
	CC_ARENA_CORE_BYTES = 8u * 1024u * 1024u,     // UI state, pattern data, history ring
	CC_ARENA_AUDIO_BYTES = 4u * 1024u * 1024u,    // DSP state, delay lines, voice tables
	CC_ARENA_SAMPLE_BYTES = 96u * 1024u * 1024u,  // sample RAM for Crate Digger / Chop Lab (Phase 4)
	CC_ARENA_WORKER_BYTES = 16u * 1024u * 1024u,  // Core 2 ripper / scraper I/O buffers (Phase 5)
};

typedef enum {
	CC_ARENA_CORE,
	CC_ARENA_AUDIO,
	CC_ARENA_SAMPLE,
	CC_ARENA_WORKER,
	CC_ARENA_COUNT,
} cc_arena_id_t;

// Sets up the global arenas from static storage. Call once, first thing in main.
void cc_pools_init(void);
cc_arena_t *cc_pool_arena(cc_arena_id_t id);
void cc_pools_log_usage(void);

#endif
