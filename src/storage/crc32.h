// ColdChromeBox360 - CRC-32 (IEEE 802.3, reflected, poly 0xEDB88320) (storage_crate).
//
// The checksum of .x360g/.x360gb payloads and of game:\crate_index.bin. Same polynomial, init and
// final XOR as zlib's crc32(), so the files can be checked with any PC tool.
#ifndef CC_CRC32_H
#define CC_CRC32_H

#include <stddef.h>
#include <stdint.h>

// One-shot.
uint32_t cc_crc32(const void *data, size_t bytes);
// Incremental: state = cc_crc32_begin(); state = cc_crc32_update(state, ...); crc = cc_crc32_end(state).
static inline uint32_t cc_crc32_begin(void)
{
	return 0xFFFFFFFFu;
}
uint32_t cc_crc32_update(uint32_t state, const void *data, size_t bytes);
static inline uint32_t cc_crc32_end(uint32_t state)
{
	return state ^ 0xFFFFFFFFu;
}

#endif
