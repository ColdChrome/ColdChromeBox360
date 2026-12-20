#include "crc32.h"

// Byte-wise table, generated at compile time from the polynomial: no init call, no race on first
// use from two cores, and 1 KB of .rodata.
#define CC_CRC_STEP(c) (((c) & 1u) ? 0xEDB88320u ^ ((c) >> 1) : (c) >> 1)
#define CC_CRC_8(c) CC_CRC_STEP(CC_CRC_STEP(CC_CRC_STEP(CC_CRC_STEP(CC_CRC_STEP(CC_CRC_STEP(CC_CRC_STEP(CC_CRC_STEP(c))))))))
#define CC_CRC_E(n) CC_CRC_8((uint32_t)(n))
#define CC_CRC_R4(n) CC_CRC_E(n), CC_CRC_E((n) + 1), CC_CRC_E((n) + 2), CC_CRC_E((n) + 3)
#define CC_CRC_R16(n) CC_CRC_R4(n), CC_CRC_R4((n) + 4), CC_CRC_R4((n) + 8), CC_CRC_R4((n) + 12)
#define CC_CRC_R64(n) CC_CRC_R16(n), CC_CRC_R16((n) + 16), CC_CRC_R16((n) + 32), CC_CRC_R16((n) + 48)

static const uint32_t g_crc_table[256] = {
	CC_CRC_R64(0), CC_CRC_R64(64), CC_CRC_R64(128), CC_CRC_R64(192),
};

uint32_t cc_crc32_update(uint32_t state, const void *data, size_t bytes)
{
	const uint8_t *p = (const uint8_t *)data;
	for (size_t i = 0; i < bytes; i++)
		state = g_crc_table[(state ^ p[i]) & 0xFFu] ^ (state >> 8);
	return state;
}

uint32_t cc_crc32(const void *data, size_t bytes)
{
	return cc_crc32_end(cc_crc32_update(cc_crc32_begin(), data, bytes));
}
