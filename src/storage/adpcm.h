// ColdChromeBox360 - Xbox ADPCM decoder (storage_crate).
//
// Xbox ADPCM (WAVE_FORMAT_XBOX_ADPCM 0x0069, OG Xbox XACT banks, many .wav files on OG discs) is IMA
// ADPCM with a fixed block: per channel a 4-byte header (int16 LE predictor, uint8 step index,
// uint8 reserved) and 32 bytes = 64 4-bit codes, so 36 bytes per channel per block. The header's
// predictor is the block's first output sample and only the first 63 codes are used, giving 64
// samples per channel per block (the even count the Xbox SDK documents; the 64th code is padding).
// Stereo blocks are 72 bytes: both headers, then the codes interleaved in 4-byte (8-sample) groups
// L, R, L, R ... as in Microsoft's IMA ADPCM layout.
#ifndef CC_ADPCM_H
#define CC_ADPCM_H

#include <stdbool.h>
#include <stdint.h>

enum {
	CC_XADPCM_BLOCK_BYTES = 36, // per channel
	CC_XADPCM_BLOCK_SAMPLES = 64,
};

// Frames decodable from `bytes` of data (whole blocks only).
uint32_t cc_xadpcm_frames(uint32_t bytes, uint32_t channels);
// Decodes whole blocks: src holds `blocks` blocks of 36 * channels bytes; dst receives
// 64 * blocks interleaved frames of `channels` (1 or 2) int16 samples. Returns frames written.
uint32_t cc_xadpcm_decode(const uint8_t *src, uint32_t blocks, uint32_t channels, int16_t *dst);

// The IMA tables (shared with the test's reference encoder).
extern const int16_t cc_ima_step_table[89];
extern const int8_t cc_ima_index_table[16];
// One IMA decode step; updates *predictor and *index. Returns the new sample.
int16_t cc_ima_step(int32_t *predictor, int32_t *index, uint8_t code);

#endif
