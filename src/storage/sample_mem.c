#include "sample_mem.h"

#include <pthread.h>
#include <string.h>

#include "../audio/audio_thread.h"
#include "../core/cc_log.h"
#include "../core/cc_thread.h"

enum { B_FREE = 0, B_RESERVED, B_USED, B_RETIRED, B_UNUSED_ENTRY };
enum { NIL = 0xFFFF };

typedef struct {
	cc_sample_t desc; // first: what the audio thread points at
	size_t offset, size;
	uint64_t retire_us;
	uint16_t prev, next; // address order
	uint8_t state;
	char source[CC_PATH_MAX]; // file holding the same PCM (clip cache / original), "" if none
} block_t;

static cc_sample_regions_t g_regions;
static block_t g_blocks[CC_SLOT_BLOCKS];
static uint16_t g_head = NIL;
static uint16_t g_slot_block[CC_SAMPLER_SLOTS];
static const cc_sample_t *g_slot_desc[CC_SAMPLER_SLOTS];
static uint16_t g_pending[CC_SAMPLER_SLOTS]; // deferred commits waiting for cc_slot_flush (Core 0)
static cc_slot_installer_t g_installer = cc_audio_set_sample;
static bool g_ready;
// Taken around block-table changes only (never while copying sample data): the Crate Digger exports
// from the Core 2 worker while Core 0 may load a bundle or bounce a movie slice.
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

bool cc_sample_mem_init(cc_arena_t *arena)
{
	memset(&g_regions, 0, sizeof g_regions);
	const size_t avail = arena ? arena->size - arena->used : 0;
	if (avail < (1u << 20))
		return false;
	size_t src = CC_LAB_SOURCE_BYTES, work = CC_LAB_WORK_BYTES, movie = CC_MOVIE_RING_BYTES;
	if (src + work + movie + (8u << 20) > avail) {
		// Small arena (tests): split it 3/8 source, 1/4 work, 1/8 movie, 1/4 heap.
		src = avail / 8 * 3 & ~(size_t)127;
		work = avail / 4 & ~(size_t)127;
		movie = avail / 8 & ~(size_t)127;
	}
	g_regions.lab_source = cc_arena_alloc(arena, src, 128);
	g_regions.lab_work = cc_arena_alloc(arena, work, 128);
	g_regions.movie_ring = cc_arena_alloc(arena, movie, 128);
	const size_t rest = (arena->size - arena->used) & ~(size_t)127;
	g_regions.heap = cc_arena_alloc(arena, rest > 256 ? rest - 128 : 0, 128);
	if (!g_regions.lab_source || !g_regions.lab_work || !g_regions.movie_ring || !g_regions.heap)
		return false;
	g_regions.lab_source_samples = (uint32_t)(src / 2);
	g_regions.lab_work_samples = (uint32_t)(work / 2);
	g_regions.movie_ring_samples = (uint32_t)(movie / 2);
	g_regions.heap_bytes = rest - 128;

	memset(g_blocks, 0, sizeof g_blocks);
	for (uint32_t i = 0; i < CC_SLOT_BLOCKS; i++)
		g_blocks[i].state = B_UNUSED_ENTRY;
	g_blocks[0].state = B_FREE;
	g_blocks[0].offset = 0;
	g_blocks[0].size = g_regions.heap_bytes;
	g_blocks[0].prev = g_blocks[0].next = NIL;
	g_head = 0;
	for (uint32_t s = 0; s < CC_SAMPLER_SLOTS; s++) {
		g_pending[s] = NIL;
		g_slot_block[s] = NIL;
		g_slot_desc[s] = NULL;
	}
	g_ready = true;
	CC_LOGI("samples", "lab %u KB, work %u KB, movie %u KB, slot heap %u KB", (unsigned)(src >> 10),
		(unsigned)(work >> 10), (unsigned)(movie >> 10), (unsigned)(g_regions.heap_bytes >> 10));
	return true;
}

const cc_sample_regions_t *cc_sample_regions(void)
{
	return &g_regions;
}

void cc_slot_set_installer(cc_slot_installer_t fn)
{
	g_installer = fn ? fn : cc_audio_set_sample;
}

static uint16_t spare_entry(void)
{
	for (uint16_t i = 0; i < CC_SLOT_BLOCKS; i++)
		if (g_blocks[i].state == B_UNUSED_ENTRY)
			return i;
	return NIL;
}

// Retired blocks past their delay become free; adjacent free blocks merge.
static void reclaim(void)
{
	const uint64_t now = cc_time_us();
	for (uint16_t i = g_head; i != NIL; i = g_blocks[i].next)
		if (g_blocks[i].state == B_RETIRED && now - g_blocks[i].retire_us >= CC_SLOT_RETIRE_US)
			g_blocks[i].state = B_FREE;
	for (uint16_t i = g_head; i != NIL;) {
		block_t *b = &g_blocks[i];
		const uint16_t n = b->next;
		if (b->state == B_FREE && n != NIL && g_blocks[n].state == B_FREE) {
			b->size += g_blocks[n].size;
			b->next = g_blocks[n].next;
			if (b->next != NIL)
				g_blocks[b->next].prev = i;
			g_blocks[n].state = B_UNUSED_ENTRY;
			continue; // try merging the following one too
		}
		i = n;
	}
}

static int16_t *reserve_locked(uint32_t frames, uint32_t channels, uint32_t *ticket)
{
	if (!g_ready || frames == 0 || channels < 1 || channels > 2)
		return NULL;
	const size_t need = ((size_t)frames * channels * sizeof(int16_t) + 127) & ~(size_t)127;
	reclaim();
	for (uint16_t i = g_head; i != NIL; i = g_blocks[i].next) {
		block_t *b = &g_blocks[i];
		if (b->state != B_FREE || b->size < need)
			continue;
		if (b->size > need) {
			const uint16_t r = spare_entry();
			if (r != NIL) {
				// Split: the remainder becomes a free block after this one.
				block_t *rb = &g_blocks[r];
				memset(rb, 0, sizeof *rb);
				rb->state = B_FREE;
				rb->offset = b->offset + need;
				rb->size = b->size - need;
				rb->prev = i;
				rb->next = b->next;
				if (b->next != NIL)
					g_blocks[b->next].prev = r;
				b->next = r;
				b->size = need;
			}
		}
		b->state = B_RESERVED;
		b->source[0] = 0;
		*ticket = i;
		return (int16_t *)(void *)(g_regions.heap + b->offset);
	}
	CC_LOGW("samples", "slot heap full (%u frames x %u ch requested)", (unsigned)frames, (unsigned)channels);
	return NULL;
}

int16_t *cc_slot_reserve(uint32_t frames, uint32_t channels, uint32_t *ticket)
{
	pthread_mutex_lock(&g_lock);
	int16_t *p = reserve_locked(frames, channels, ticket);
	pthread_mutex_unlock(&g_lock);
	return p;
}

static void abort_locked(uint32_t ticket)
{
	if (ticket < CC_SLOT_BLOCKS && g_blocks[ticket].state == B_RESERVED)
		g_blocks[ticket].state = B_FREE;
}

void cc_slot_abort(uint32_t ticket)
{
	pthread_mutex_lock(&g_lock);
	abort_locked(ticket);
	pthread_mutex_unlock(&g_lock);
}

static void retire_slot(uint32_t slot)
{
	const uint16_t old = g_slot_block[slot];
	if (old != NIL) {
		g_blocks[old].state = B_RETIRED;
		g_blocks[old].retire_us = cc_time_us();
	}
	g_slot_block[slot] = NIL;
	g_slot_desc[slot] = NULL;
}

static block_t *fill_desc(uint32_t ticket, uint32_t frames, uint32_t channels, uint32_t rate, uint8_t root_note)
{
	block_t *b = &g_blocks[ticket];
	b->desc.data = (const int16_t *)(const void *)(g_regions.heap + b->offset);
	b->desc.frames = frames;
	b->desc.rate = rate;
	b->desc.channels = (uint8_t)channels;
	b->desc.root_note = root_note ? root_note : 60;
	b->state = B_USED;
	return b;
}

static bool valid_reservation(uint32_t slot, uint32_t ticket)
{
	return slot < CC_SAMPLER_SLOTS && ticket < CC_SLOT_BLOCKS && g_blocks[ticket].state == B_RESERVED;
}

const cc_sample_t *cc_slot_commit(uint32_t slot, uint32_t ticket, uint32_t frames, uint32_t channels, uint32_t rate,
	uint8_t root_note)
{
	pthread_mutex_lock(&g_lock);
	if (!valid_reservation(slot, ticket)) {
		abort_locked(ticket);
		pthread_mutex_unlock(&g_lock);
		return NULL;
	}
	block_t *b = fill_desc(ticket, frames, channels, rate, root_note);
	// Publish the new descriptor, then retire the old one: the engine swaps at a block boundary
	// and the old buffer outlives that by CC_SLOT_RETIRE_US.
	retire_slot(slot);
	g_slot_block[slot] = (uint16_t)ticket;
	g_slot_desc[slot] = &b->desc;
	pthread_mutex_unlock(&g_lock);
	if (!g_installer(slot, &b->desc))
		CC_LOGW("samples", "slot %u: engine command ring full; sample not live yet", (unsigned)slot);
	return &b->desc;
}

bool cc_slot_commit_deferred(uint32_t slot, uint32_t ticket, uint32_t frames, uint32_t channels, uint32_t rate,
	uint8_t root_note)
{
	pthread_mutex_lock(&g_lock);
	if (!valid_reservation(slot, ticket)) {
		abort_locked(ticket);
		pthread_mutex_unlock(&g_lock);
		return false;
	}
	fill_desc(ticket, frames, channels, rate, root_note);
	if (g_pending[slot] != NIL) {
		// A newer export replaces one never installed: that one was never live, free it now.
		g_blocks[g_pending[slot]].state = B_FREE;
	}
	g_pending[slot] = (uint16_t)ticket;
	pthread_mutex_unlock(&g_lock);
	return true;
}

uint32_t cc_slot_flush(void)
{
	uint32_t n = 0;
	for (uint32_t slot = 0; slot < CC_SAMPLER_SLOTS; slot++) {
		pthread_mutex_lock(&g_lock);
		const uint16_t t = g_pending[slot];
		const cc_sample_t *desc = NULL;
		if (t != NIL) {
			g_pending[slot] = NIL;
			retire_slot(slot);
			g_slot_block[slot] = t;
			g_slot_desc[slot] = desc = &g_blocks[t].desc;
		}
		pthread_mutex_unlock(&g_lock);
		if (desc) {
			if (!g_installer(slot, desc))
				CC_LOGW("samples", "slot %u: engine command ring full; sample not live yet", (unsigned)slot);
			n++;
		}
	}
	return n;
}

const cc_sample_t *cc_slot_install(uint32_t slot, const int16_t *pcm, uint32_t frames, uint32_t channels, uint32_t rate,
	uint8_t root_note)
{
	uint32_t ticket;
	int16_t *dst = cc_slot_reserve(frames, channels, &ticket);
	if (!dst)
		return NULL;
	memcpy(dst, pcm, (size_t)frames * channels * sizeof(int16_t));
	return cc_slot_commit(slot, ticket, frames, channels, rate, root_note);
}

void cc_slot_clear(uint32_t slot)
{
	if (slot >= CC_SAMPLER_SLOTS || g_slot_block[slot] == NIL)
		return;
	g_installer(slot, NULL);
	pthread_mutex_lock(&g_lock);
	retire_slot(slot);
	pthread_mutex_unlock(&g_lock);
}

void cc_slot_set_source(uint32_t ticket, const char *path)
{
	pthread_mutex_lock(&g_lock);
	if (ticket < CC_SLOT_BLOCKS && g_blocks[ticket].state == B_RESERVED)
		cc_str_copy(g_blocks[ticket].source, sizeof g_blocks[ticket].source, path ? path : "");
	pthread_mutex_unlock(&g_lock);
}

bool cc_slot_source(uint32_t slot, char *out, size_t cap)
{
	if (cap)
		out[0] = 0;
	if (slot >= CC_SAMPLER_SLOTS)
		return false;
	pthread_mutex_lock(&g_lock);
	const uint16_t b = g_slot_block[slot];
	if (b != NIL)
		cc_str_copy(out, cap, g_blocks[b].source);
	pthread_mutex_unlock(&g_lock);
	return cap && out[0];
}

const cc_sample_t *cc_slot_get(uint32_t slot)
{
	return slot < CC_SAMPLER_SLOTS ? g_slot_desc[slot] : NULL;
}

const cc_sample_t *const *cc_slot_table(void)
{
	return g_slot_desc;
}

uint32_t cc_slot_used_count(void)
{
	uint32_t n = 0;
	for (uint32_t s = 0; s < CC_SAMPLER_SLOTS; s++)
		n += g_slot_desc[s] != NULL;
	return n;
}

size_t cc_slot_heap_free(void)
{
	if (!g_ready)
		return 0;
	pthread_mutex_lock(&g_lock);
	reclaim();
	size_t n = 0;
	for (uint16_t i = g_head; i != NIL; i = g_blocks[i].next)
		if (g_blocks[i].state == B_FREE)
			n += g_blocks[i].size;
	pthread_mutex_unlock(&g_lock);
	return n;
}

uint32_t cc_slot_find_free(uint32_t from)
{
	for (uint32_t s = from; s < CC_SAMPLER_SLOTS; s++)
		if (!g_slot_desc[s])
			return s;
	return CC_SAMPLER_SLOTS;
}
