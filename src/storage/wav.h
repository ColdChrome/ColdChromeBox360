// ColdChromeBox360 - RIFF WAV reader and writer (storage_crate).
//
// Reads everything a crate dig turns up: PCM 8 (unsigned) / 16 / 24 / 32-bit, IEEE float 32/64,
// WAVE_FORMAT_EXTENSIBLE wrapping any of those, and Xbox ADPCM (0x0069), mono to any channel count
// (more than two keep the front pair), at any rate. Chunks are walked by their declared sizes with
// RIFF's pad byte after odd-sized chunks; LIST/fact/cue and unknown chunks are skipped; a data
// chunk running past the end of the file (truncated rips) is clamped. All fields are little-endian
// and read through cc_endian.h.
//
// Output is host-order int16, interleaved, 1 or 2 channels - the sampler's cc_sample_t layout.
// The writer produces the bounce's 44-byte canonical header (16- or 24-bit PCM).
#ifndef CC_WAV_H
#define CC_WAV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	CC_WAVE_PCM = 0x0001,
	CC_WAVE_FLOAT = 0x0003,
	CC_WAVE_XBOX_ADPCM = 0x0069,
	CC_WAVE_EXTENSIBLE = 0xFFFE,
	CC_WAV_HEADER_BYTES = 44,
};

typedef struct {
	uint16_t format;      // resolved: PCM, FLOAT or XBOX_ADPCM (EXTENSIBLE is unwrapped)
	uint16_t channels;    // in the file
	uint32_t rate;
	uint16_t bits;        // container bits per sample (4 for ADPCM)
	uint16_t block_align; // bytes per frame (PCM/float) or per block (ADPCM)
	uint32_t data_offset; // from the start of the file
	uint32_t data_bytes;  // clamped to the file
	uint32_t frames;      // decodable frames
} cc_wav_info_t;

// Parses the header. buf holds the first buf_len bytes of a file of file_len bytes (pass the same
// value twice for a file in memory). Fails on anything it cannot decode.
bool cc_wav_parse(const uint8_t *buf, size_t buf_len, uint64_t file_len, cc_wav_info_t *info);
// Channels in the decoded output: 1 for mono, else 2.
static inline uint32_t cc_wav_out_channels(const cc_wav_info_t *info)
{
	return info->channels == 1 ? 1u : 2u;
}
// Bytes of raw data holding `frames` frames (ADPCM: rounded up to whole blocks).
uint32_t cc_wav_frames_to_bytes(const cc_wav_info_t *info, uint32_t frames);
// Granularity of conversion calls in frames (1, or 64 for ADPCM).
uint32_t cc_wav_frame_quantum(const cc_wav_info_t *info);
// Converts `frames` frames of raw data (a multiple of the quantum, except at the end of the data)
// into dst (out_channels interleaved). Returns frames written.
uint32_t cc_wav_convert(const cc_wav_info_t *info, const uint8_t *raw, uint32_t frames, int16_t *dst);
// Whole file in memory -> dst (at most max_frames). Returns frames written.
uint32_t cc_wav_decode(const uint8_t *buf, size_t len, const cc_wav_info_t *info, int16_t *dst, uint32_t max_frames);

// 44-byte header for PCM data (bits 16 or 24).
void cc_wav_write_header(uint8_t out[CC_WAV_HEADER_BYTES], uint32_t rate, uint16_t channels, uint16_t bits,
	uint32_t data_bytes);
// A whole 16-bit WAV image from interleaved host samples; returns bytes written (0 if it doesn't fit).
size_t cc_wav_build16(uint8_t *out, size_t cap, const int16_t *pcm, uint32_t frames, uint16_t channels, uint32_t rate);

#endif
