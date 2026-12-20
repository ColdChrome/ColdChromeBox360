#include "wav.h"

#include <math.h>
#include <string.h>

#include "../core/cc_endian.h"
#include "adpcm.h"

bool cc_wav_parse(const uint8_t *buf, size_t buf_len, uint64_t file_len, cc_wav_info_t *info)
{
	memset(info, 0, sizeof *info);
	if (!buf || buf_len < 12 || file_len < buf_len)
		return false;
	if (cc_rd_fourcc(buf) != CC_FOURCC('R', 'I', 'F', 'F') || cc_rd_fourcc(buf + 8) != CC_FOURCC('W', 'A', 'V', 'E'))
		return false;
	bool have_fmt = false, have_data = false;
	uint64_t pos = 12;
	uint16_t tag = 0;
	while (pos + 8 <= file_len && pos + 8 <= buf_len) {
		const uint32_t id = cc_rd_fourcc(buf + pos);
		const uint32_t size = cc_rd_le32(buf + pos + 4);
		const uint64_t body = pos + 8;
		if (id == CC_FOURCC('f', 'm', 't', ' ')) {
			if (size < 16 || body + 16 > buf_len)
				return false;
			const uint8_t *f = buf + body;
			tag = cc_rd_le16(f);
			info->channels = cc_rd_le16(f + 2);
			info->rate = cc_rd_le32(f + 4);
			info->block_align = cc_rd_le16(f + 12);
			info->bits = cc_rd_le16(f + 14);
			if (tag == CC_WAVE_EXTENSIBLE) {
				// cbSize(2) validBits(2) channelMask(4) SubFormat GUID(16): the GUID's first two bytes
				// are the real format tag.
				if (size < 40 || body + 40 > buf_len)
					return false;
				tag = cc_rd_le16(f + 24);
			}
			have_fmt = true;
		} else if (id == CC_FOURCC('d', 'a', 't', 'a')) {
			info->data_offset = (uint32_t)body;
			const uint64_t avail = file_len > body ? file_len - body : 0;
			info->data_bytes = (uint32_t)(size < avail ? size : avail);
			have_data = true;
			if (have_fmt)
				break; // the data chunk is usually last and may be huge: don't walk past it
		}
		// Chunks are padded to an even size.
		pos = body + (uint64_t)size + (size & 1u);
	}
	if (!have_fmt || !have_data || info->channels == 0 || info->channels > 32 || info->rate < 1000 ||
		info->rate > 384000)
		return false;
	info->format = tag;
	switch (tag) {
	case CC_WAVE_PCM:
		if (info->bits != 8 && info->bits != 16 && info->bits != 24 && info->bits != 32)
			return false;
		break;
	case CC_WAVE_FLOAT:
		if (info->bits != 32 && info->bits != 64)
			return false;
		break;
	case CC_WAVE_XBOX_ADPCM:
		if (info->channels > 2)
			return false;
		info->bits = 4;
		info->block_align = (uint16_t)(CC_XADPCM_BLOCK_BYTES * info->channels);
		info->frames = cc_xadpcm_frames(info->data_bytes, info->channels);
		return info->frames > 0;
	default:
		return false;
	}
	// Some writers leave block_align wrong; derive it.
	info->block_align = (uint16_t)(info->channels * (info->bits / 8));
	info->frames = info->data_bytes / info->block_align;
	return info->frames > 0;
}

uint32_t cc_wav_frame_quantum(const cc_wav_info_t *info)
{
	return info->format == CC_WAVE_XBOX_ADPCM ? CC_XADPCM_BLOCK_SAMPLES : 1u;
}

uint32_t cc_wav_frames_to_bytes(const cc_wav_info_t *info, uint32_t frames)
{
	if (info->format == CC_WAVE_XBOX_ADPCM)
		return (frames + CC_XADPCM_BLOCK_SAMPLES - 1) / CC_XADPCM_BLOCK_SAMPLES * info->block_align;
	return frames * info->block_align;
}

static int16_t sample_at(const cc_wav_info_t *info, const uint8_t *p)
{
	if (info->format == CC_WAVE_FLOAT) {
		double v;
		if (info->bits == 32) {
			v = (double)cc_rd_le_f32(p);
		} else {
			const uint64_t bits = cc_rd_le64(p);
			memcpy(&v, &bits, sizeof v);
		}
		if (!(v == v))
			v = 0.0; // NaN
		v = v * 32767.0;
		if (v > 32767.0)
			v = 32767.0;
		if (v < -32768.0)
			v = -32768.0;
		return (int16_t)lrint(v);
	}
	switch (info->bits) {
	case 8:
		return (int16_t)(((int32_t)p[0] - 128) * 256);
	case 16:
		return cc_rd_le16s(p);
	case 24: {
		// Round the 24-bit value to 16 bits (with saturation at the top).
		const int32_t v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8;
		const int32_t r = (v + 128) >> 8;
		return (int16_t)(r > 32767 ? 32767 : r);
	}
	default: { // 32-bit int
		const int32_t v = cc_rd_le32s(p);
		const int64_t r = ((int64_t)v + 32768) >> 16;
		return (int16_t)(r > 32767 ? 32767 : r);
	}
	}
}

uint32_t cc_wav_convert(const cc_wav_info_t *info, const uint8_t *raw, uint32_t frames, int16_t *dst)
{
	const uint32_t out_ch = cc_wav_out_channels(info);
	if (info->format == CC_WAVE_XBOX_ADPCM) {
		const uint32_t blocks = frames / CC_XADPCM_BLOCK_SAMPLES;
		if (info->channels == out_ch)
			return cc_xadpcm_decode(raw, blocks, info->channels, dst);
		return 0;
	}
	const uint32_t bps = info->bits / 8;
	for (uint32_t i = 0; i < frames; i++) {
		const uint8_t *f = raw + (size_t)i * info->block_align;
		dst[i * out_ch] = sample_at(info, f);
		if (out_ch == 2)
			dst[i * 2 + 1] = sample_at(info, f + bps);
	}
	return frames;
}

uint32_t cc_wav_decode(const uint8_t *buf, size_t len, const cc_wav_info_t *info, int16_t *dst, uint32_t max_frames)
{
	if ((uint64_t)info->data_offset + info->data_bytes > len)
		return 0;
	uint32_t frames = info->frames < max_frames ? info->frames : max_frames;
	if (info->format == CC_WAVE_XBOX_ADPCM)
		frames -= frames % CC_XADPCM_BLOCK_SAMPLES;
	return cc_wav_convert(info, buf + info->data_offset, frames, dst);
}

void cc_wav_write_header(uint8_t out[CC_WAV_HEADER_BYTES], uint32_t rate, uint16_t channels, uint16_t bits,
	uint32_t data_bytes)
{
	const uint16_t align = (uint16_t)(channels * (bits / 8));
	cc_wr_be32(out + 0, CC_FOURCC('R', 'I', 'F', 'F'));
	cc_wr_le32(out + 4, 36u + data_bytes + (data_bytes & 1u));
	cc_wr_be32(out + 8, CC_FOURCC('W', 'A', 'V', 'E'));
	cc_wr_be32(out + 12, CC_FOURCC('f', 'm', 't', ' '));
	cc_wr_le32(out + 16, 16);
	cc_wr_le16(out + 20, CC_WAVE_PCM);
	cc_wr_le16(out + 22, channels);
	cc_wr_le32(out + 24, rate);
	cc_wr_le32(out + 28, rate * align);
	cc_wr_le16(out + 32, align);
	cc_wr_le16(out + 34, bits);
	cc_wr_be32(out + 36, CC_FOURCC('d', 'a', 't', 'a'));
	cc_wr_le32(out + 40, data_bytes);
}

size_t cc_wav_build16(uint8_t *out, size_t cap, const int16_t *pcm, uint32_t frames, uint16_t channels, uint32_t rate)
{
	const size_t data = (size_t)frames * channels * 2u;
	if (cap < CC_WAV_HEADER_BYTES + data || data > 0xFFFFFFF0u)
		return 0;
	cc_wav_write_header(out, rate, channels, 16, (uint32_t)data);
	cc_pcm16_host_to_le(out + CC_WAV_HEADER_BYTES, pcm, frames * channels);
	return CC_WAV_HEADER_BYTES + data;
}
