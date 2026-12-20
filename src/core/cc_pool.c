#include "cc_pool.h"

#include <stdlib.h>
#include <string.h>

#include "cc_log.h"
#include "cc_platform.h"

void cc_arena_init(cc_arena_t *arena, const char *name, void *memory, size_t size)
{
	arena->base = (uint8_t *)memory;
	arena->size = size;
	arena->used = 0;
	arena->high_water = 0;
	arena->name = name;
}

void *cc_arena_alloc(cc_arena_t *arena, size_t bytes, size_t align)
{
	if (align == 0)
		align = 1;
	if ((align & (align - 1)) != 0) {
		CC_LOGE("pool", "%s: alignment %u is not a power of two", arena->name, (unsigned)align);
		return NULL;
	}
	const uintptr_t start = ((uintptr_t)arena->base + arena->used + (align - 1)) & ~(uintptr_t)(align - 1);
	const size_t offset = (size_t)(start - (uintptr_t)arena->base);
	if (offset > arena->size || bytes > arena->size - offset) {
		CC_LOGE("pool", "%s exhausted: wanted %u bytes, %u of %u used", arena->name, (unsigned)bytes,
			(unsigned)arena->used, (unsigned)arena->size);
		return NULL;
	}
	arena->used = offset + bytes;
	if (arena->used > arena->high_water)
		arena->high_water = arena->used;
	return (void *)start;
}

void *cc_arena_calloc(cc_arena_t *arena, size_t bytes, size_t align)
{
	void *p = cc_arena_alloc(arena, bytes, align);
	if (p)
		memset(p, 0, bytes);
	return p;
}

void cc_arena_reset_to(cc_arena_t *arena, size_t mark)
{
	if (mark <= arena->used)
		arena->used = mark;
}

// --- Block pool -------------------------------------------------------------------------------

static inline uint64_t pack(uint32_t tag, uint32_t index_plus_one)
{
	return (uint64_t)tag << 32 | index_plus_one;
}

bool cc_block_pool_init(
	cc_block_pool_t *pool, void *memory, uint32_t block_bytes, uint32_t block_count, uint32_t *next_links)
{
	if (!pool || !memory || !next_links || block_bytes == 0 || block_count == 0)
		return false;
	pool->base = (uint8_t *)memory;
	pool->block_bytes = block_bytes;
	pool->block_count = block_count;
	pool->next = next_links;
	pool->in_use = 0;
	for (uint32_t i = 0; i < block_count; i++)
		next_links[i] = i + 1 < block_count ? i + 2 : 0;
	pool->free_head = pack(0, 1);
	return true;
}

void *cc_block_pool_alloc(cc_block_pool_t *pool)
{
	uint64_t head = __atomic_load_n(&pool->free_head, __ATOMIC_ACQUIRE);
	for (;;) {
		const uint32_t index_plus_one = (uint32_t)head;
		if (index_plus_one == 0)
			return NULL;
		const uint32_t next = __atomic_load_n(&pool->next[index_plus_one - 1], __ATOMIC_RELAXED);
		const uint64_t want = pack((uint32_t)(head >> 32) + 1, next);
		if (__atomic_compare_exchange_n(&pool->free_head, &head, want, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
			__atomic_add_fetch(&pool->in_use, 1, __ATOMIC_RELAXED);
			return pool->base + (size_t)(index_plus_one - 1) * pool->block_bytes;
		}
	}
}

void cc_block_pool_free(cc_block_pool_t *pool, void *block)
{
	if (!block)
		return;
	const size_t offset = (size_t)((uint8_t *)block - pool->base);
	const uint32_t index = (uint32_t)(offset / pool->block_bytes);
	if (offset % pool->block_bytes != 0 || index >= pool->block_count) {
		CC_LOGE("pool", "free of a pointer that isn't a block of this pool");
		return;
	}
	uint64_t head = __atomic_load_n(&pool->free_head, __ATOMIC_ACQUIRE);
	for (;;) {
		__atomic_store_n(&pool->next[index], (uint32_t)head, __ATOMIC_RELAXED);
		const uint64_t want = pack((uint32_t)(head >> 32) + 1, index + 1);
		if (__atomic_compare_exchange_n(&pool->free_head, &head, want, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
			break;
	}
	__atomic_sub_fetch(&pool->in_use, 1, __ATOMIC_RELAXED);
}

// --- Global arenas ----------------------------------------------------------------------------
// The small, hot arenas are static .bss (elf2xex leaves zero pages out of the .xex). The two large
// ones are reserved from the heap exactly once, here at start-up, so the title's image stays small
// for the loader; nothing is ever freed or re-allocated afterwards.

static CC_ALIGNED(4096) uint8_t g_core_mem[CC_ARENA_CORE_BYTES];
static CC_ALIGNED(4096) uint8_t g_audio_mem[CC_ARENA_AUDIO_BYTES];

static cc_arena_t g_arenas[CC_ARENA_COUNT];

static void *reserve_once(const char *name, size_t bytes)
{
	// One-time, start-up only: the single sanctioned heap use outside the host tests.
	uint8_t *raw = malloc(bytes + 4096);
	if (!raw) {
		CC_LOGE("pool", "could not reserve %u MiB for the %s arena", (unsigned)(bytes >> 20), name);
		return NULL;
	}
	return (void *)(((uintptr_t)raw + 4095) & ~(uintptr_t)4095);
}

void cc_pools_init(void)
{
	cc_arena_init(&g_arenas[CC_ARENA_CORE], "core", g_core_mem, sizeof g_core_mem);
	cc_arena_init(&g_arenas[CC_ARENA_AUDIO], "audio", g_audio_mem, sizeof g_audio_mem);
	void *sample = reserve_once("sample", CC_ARENA_SAMPLE_BYTES);
	void *worker = reserve_once("worker", CC_ARENA_WORKER_BYTES);
	cc_arena_init(&g_arenas[CC_ARENA_SAMPLE], "sample", sample, sample ? CC_ARENA_SAMPLE_BYTES : 0);
	cc_arena_init(&g_arenas[CC_ARENA_WORKER], "worker", worker, worker ? CC_ARENA_WORKER_BYTES : 0);
}

cc_arena_t *cc_pool_arena(cc_arena_id_t id)
{
	return (unsigned)id < CC_ARENA_COUNT ? &g_arenas[id] : NULL;
}

void cc_pools_log_usage(void)
{
	for (uint32_t i = 0; i < CC_ARENA_COUNT; i++) {
		const cc_arena_t *a = &g_arenas[i];
		CC_LOGI("pool", "%-6s %8u / %8u bytes (high water %u)", a->name, (unsigned)a->used, (unsigned)a->size,
			(unsigned)a->high_water);
	}
}
