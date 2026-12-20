// ColdChromeBox360 - lock-free single-producer / single-consumer ring buffer (sys_arch, dsp_audio).
//
// Used between Core 0 (UI/input) and Core 1 (audio DSP) in both directions:
//   UI -> audio : cc_audio_cmd_t events (note on/off, parameter changes, panic, theme-agnostic)
//   audio -> UI : cc_audio_meter_t frames (VU levels, CPU load, underrun counts)
// and later between Core 2 (ripper) and Core 0 for progress reports.
//
// Properties:
//   * Fixed capacity (power of two), fixed element size, storage supplied by the caller from a
//     static pool: no allocation, ever.
//   * Wait-free push and pop. Each side owns exactly one index; the other side only reads it.
//   * Acquire/release ordering via GCC __atomic builtins. On PowerPC these compile to lwsync /
//     isync barriers; plain 32-bit aligned loads/stores are single-copy atomic on Xenon.
//   * Head and tail are on separate 128-byte cache lines to avoid false sharing between cores.
#ifndef CC_SPSC_H
#define CC_SPSC_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "cc_platform.h"

typedef struct {
	// Written by the producer only.
	CC_ALIGNED(CC_CACHE_LINE) uint32_t head;
	uint8_t pad0[CC_CACHE_LINE - sizeof(uint32_t)];
	// Written by the consumer only.
	CC_ALIGNED(CC_CACHE_LINE) uint32_t tail;
	uint8_t pad1[CC_CACHE_LINE - sizeof(uint32_t)];
	// Immutable after init.
	uint8_t *storage;
	uint32_t mask;
	uint32_t elem_bytes;
} cc_spsc_t;

// capacity must be a power of two >= 2; storage must hold capacity * elem_bytes bytes.
static inline bool cc_spsc_init(cc_spsc_t *q, void *storage, uint32_t capacity, uint32_t elem_bytes)
{
	if (!q || !storage || capacity < 2 || (capacity & (capacity - 1)) != 0 || elem_bytes == 0)
		return false;
	memset(q, 0, sizeof *q);
	q->storage = (uint8_t *)storage;
	q->mask = capacity - 1;
	q->elem_bytes = elem_bytes;
	return true;
}

static inline uint32_t cc_spsc_capacity(const cc_spsc_t *q)
{
	return q->mask + 1;
}

// Producer side. Returns false (and drops nothing) if the ring is full.
static inline bool cc_spsc_push(cc_spsc_t *q, const void *elem)
{
	const uint32_t head = q->head; // own index: relaxed
	const uint32_t tail = __atomic_load_n(&q->tail, __ATOMIC_ACQUIRE);
	if (head - tail > q->mask)
		return false;
	memcpy(q->storage + (head & q->mask) * q->elem_bytes, elem, q->elem_bytes);
	__atomic_store_n(&q->head, head + 1, __ATOMIC_RELEASE);
	return true;
}

// Consumer side. Returns false if the ring is empty.
static inline bool cc_spsc_pop(cc_spsc_t *q, void *elem)
{
	const uint32_t tail = q->tail; // own index: relaxed
	const uint32_t head = __atomic_load_n(&q->head, __ATOMIC_ACQUIRE);
	if (head == tail)
		return false;
	memcpy(elem, q->storage + (tail & q->mask) * q->elem_bytes, q->elem_bytes);
	__atomic_store_n(&q->tail, tail + 1, __ATOMIC_RELEASE);
	return true;
}

// Approximate fill level; exact only when called from one of the two owning threads.
static inline uint32_t cc_spsc_count(const cc_spsc_t *q)
{
	const uint32_t head = __atomic_load_n(&q->head, __ATOMIC_ACQUIRE);
	const uint32_t tail = __atomic_load_n(&q->tail, __ATOMIC_ACQUIRE);
	return head - tail;
}

#endif
