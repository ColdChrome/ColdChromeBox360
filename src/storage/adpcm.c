#include "adpcm.h"

#include "../core/cc_endian.h"

const int16_t cc_ima_step_table[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
	107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724,
	796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026,
	4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500,
	20350, 22385, 24623, 27086, 29794, 32767,
};

const int8_t cc_ima_index_table[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };

int16_t cc_ima_step(int32_t *predictor, int32_t *index, uint8_t code)
{
	const int32_t step = cc_ima_step_table[*index];
	// The reference IMA formula (shifts, not a multiply), so output is bit-exact with the
	// Xbox SDK's and every common decoder's.
	int32_t diff = step >> 3;
	if (code & 1)
		diff += step >> 2;
	if (code & 2)
		diff += step >> 1;
	if (code & 4)
		diff += step;
	int32_t p = *predictor + ((code & 8) ? -diff : diff);
	if (p > 32767)
		p = 32767;
	if (p < -32768)
		p = -32768;
	*predictor = p;
	int32_t i = *index + cc_ima_index_table[code & 15];
	*index = i < 0 ? 0 : (i > 88 ? 88 : i);
	return (int16_t)p;
}

uint32_t cc_xadpcm_frames(uint32_t bytes, uint32_t channels)
{
	if (channels == 0)
		return 0;
	return bytes / (CC_XADPCM_BLOCK_BYTES * channels) * CC_XADPCM_BLOCK_SAMPLES;
}

uint32_t cc_xadpcm_decode(const uint8_t *src, uint32_t blocks, uint32_t channels, int16_t *dst)
{
	if (channels < 1 || channels > 2)
		return 0;
	const uint32_t block_bytes = CC_XADPCM_BLOCK_BYTES * channels;
	for (uint32_t b = 0; b < blocks; b++) {
		const uint8_t *blk = src + (size_t)b * block_bytes;
		int16_t *out = dst + (size_t)b * CC_XADPCM_BLOCK_SAMPLES * channels;
		for (uint32_t c = 0; c < channels; c++) {
			const uint8_t *hdr = blk + 4 * c;
			int32_t pred = cc_rd_le16s(hdr);
			int32_t index = hdr[2] > 88 ? 88 : hdr[2]; // corrupt data must not index past the table
			out[c] = (int16_t)pred;
			const uint8_t *codes = blk + 4 * channels;
			for (uint32_t s = 1; s < CC_XADPCM_BLOCK_SAMPLES; s++) {
				const uint32_t n = s - 1;               // code number 0..62
				const uint32_t group = n / 8;            // 8 codes = 4 bytes per channel per group
				const uint32_t byte = group * 4 * channels + 4 * c + (n % 8) / 2;
				const uint8_t code = (n & 1) ? (uint8_t)(codes[byte] >> 4) : (uint8_t)(codes[byte] & 0x0F);
				out[s * channels + c] = cc_ima_step(&pred, &index, code);
			}
		}
	}
	return blocks * CC_XADPCM_BLOCK_SAMPLES;
}
