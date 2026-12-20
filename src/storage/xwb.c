#include "xwb.h"

#include <stdio.h>
#include <string.h>

#include "../core/cc_endian.h"
#include "adpcm.h"

typedef struct {
	const uint8_t *buf;
	size_t len;
	bool be;
} rd_t;

static uint32_t r32(const rd_t *r, uint64_t off)
{
	if (off + 4 > r->len)
		return 0;
	return r->be ? cc_rd_be32(r->buf + off) : cc_rd_le32(r->buf + off);
}

enum { SEG_BANK = 0, SEG_META, SEG_NAMES, SEG_EXTRA, SEG_DATA, SEG_COUNT };

typedef struct {
	uint32_t start;        // offset of the first segment entry
	uint8_t order[5];      // segment roles in file order
	uint8_t count;
} layout_t;

// Known segment orders (see xwb.h). Tried in this order after version preference.
static const layout_t g_layouts[] = {
	{ 0x0C, { SEG_BANK, SEG_META, SEG_EXTRA, SEG_NAMES, SEG_DATA }, 5 }, // XACT3 (v >= 42)
	{ 0x08, { SEG_BANK, SEG_META, SEG_NAMES, SEG_DATA, 0 }, 4 },         // XACT1.1 (OG Xbox)
	{ 0x08, { SEG_BANK, SEG_META, SEG_EXTRA, SEG_NAMES, SEG_DATA }, 5 }, // XACT2.2
	{ 0x08, { SEG_BANK, SEG_META, SEG_NAMES, SEG_EXTRA, SEG_DATA }, 5 }, // XACT2.0/2.1
};

typedef struct {
	uint32_t off[SEG_COUNT], len[SEG_COUNT];
	uint32_t flags, count, elem, align, compact_format;
	char name[CC_XWB_NAME_MAX + 1];
} parsed_t;

static void copy_name(char *dst, const uint8_t *src, size_t n)
{
	size_t i = 0;
	for (; i < n && src[i]; i++)
		dst[i] = (src[i] >= 0x20 && src[i] < 0x7F) ? (char)src[i] : '_';
	dst[i] = 0;
}

static bool try_layout(const rd_t *r, uint64_t file_len, const layout_t *l, uint32_t version, parsed_t *p)
{
	memset(p, 0, sizeof *p);
	if (l->start + 8u * l->count > r->len)
		return false;
	for (uint32_t i = 0; i < l->count; i++) {
		p->off[l->order[i]] = r32(r, l->start + 8u * i);
		p->len[l->order[i]] = r32(r, l->start + 8u * i + 4);
	}
	// Bank data: flags, count, name, element size, name size, alignment, compact format.
	const uint32_t name_len = version <= 3 ? 16u : 64u;
	const uint64_t bank = p->off[SEG_BANK];
	if (bank < l->start + 8u * l->count || bank + 8 + name_len + 16 > r->len)
		return false;
	p->flags = r32(r, bank);
	p->count = r32(r, bank + 4);
	copy_name(p->name, r->buf + bank + 8, name_len);
	p->elem = r32(r, bank + 8 + name_len);
	p->align = r32(r, bank + 8 + name_len + 8);
	p->compact_format = r32(r, bank + 8 + name_len + 12);
	if (p->count == 0 || p->count > 65536)
		return false;
	const bool compact = (p->flags & CC_XWB_FLAG_COMPACT) != 0;
	if (compact ? p->elem != 4 : (p->elem < 0x14 || p->elem > 0x40))
		return false;
	const uint64_t meta_end = (uint64_t)p->off[SEG_META] + (uint64_t)p->count * p->elem;
	if (p->off[SEG_META] < bank || p->len[SEG_META] < (uint64_t)p->count * p->elem || meta_end > r->len)
		return false;
	if (p->off[SEG_DATA] == 0 || p->off[SEG_DATA] > file_len || p->off[SEG_DATA] < meta_end)
		return false;
	if (p->len[SEG_NAMES] && (uint64_t)p->off[SEG_NAMES] + p->len[SEG_NAMES] > file_len)
		return false;
	if (compact && (p->align == 0 || p->align > 0x10000))
		return false;
	return true;
}

static void decode_format(uint32_t version, bool be, uint32_t fmt, cc_xwb_entry_t *e)
{
	uint32_t tag;
	if (version <= 3) {
		tag = fmt & 0x3;
		e->channels = (uint8_t)((fmt >> 2) & 0x7);
		e->rate = (fmt >> 5) & 0x3FFFFFF;
		e->bits = (fmt >> 31) ? 16 : 8;
		e->codec = tag == 0 ? CC_XWB_PCM : (tag == 1 ? CC_XWB_XBOX_ADPCM : (tag == 2 ? CC_XWB_WMA : CC_XWB_UNKNOWN));
	} else {
		tag = fmt & 0x3;
		e->channels = (uint8_t)((fmt >> 2) & 0x7);
		e->rate = (fmt >> 5) & 0x3FFFF;
		e->block_align = (uint16_t)((fmt >> 23) & 0xFF);
		e->bits = (fmt >> 31) ? 16 : 8;
		static const uint8_t map[4] = { CC_XWB_PCM, CC_XWB_XMA, CC_XWB_MSADPCM, CC_XWB_WMA };
		e->codec = map[tag];
	}
	e->big_endian = be && e->codec == CC_XWB_PCM && e->bits == 16;
	if (e->codec == CC_XWB_XBOX_ADPCM)
		e->block_align = (uint16_t)(CC_XADPCM_BLOCK_BYTES * e->channels);
}

static void finish_entry(cc_xwb_entry_t *e, uint32_t duration)
{
	const bool rate_ok = e->rate >= 1000 && e->rate <= 200000 && e->channels >= 1;
	switch (e->codec) {
	case CC_XWB_PCM:
		e->frames = rate_ok ? e->bytes / (e->channels * (e->bits / 8u)) : 0;
		e->decodable = rate_ok && e->frames > 0;
		break;
	case CC_XWB_XBOX_ADPCM:
		e->frames = rate_ok && e->channels <= 2 ? cc_xadpcm_frames(e->bytes, e->channels) : 0;
		e->decodable = e->frames > 0;
		break;
	default:
		e->frames = duration; // XMA/WMA: the header's duration, for display
		e->decodable = false;
		break;
	}
}

bool cc_xwb_parse(const uint8_t *buf, size_t buf_len, uint64_t file_len, cc_xwb_bank_t *bank, cc_xwb_entry_t *entries,
	uint32_t max_entries)
{
	memset(bank, 0, sizeof *bank);
	if (!buf || buf_len < 16 || file_len < buf_len)
		return false;
	const uint32_t sig = cc_rd_fourcc(buf);
	rd_t r = { buf, buf_len, false };
	if (sig == CC_FOURCC('W', 'B', 'N', 'D'))
		r.be = false;
	else if (sig == CC_FOURCC('D', 'N', 'B', 'W'))
		r.be = true;
	else
		return false;
	bank->big_endian = r.be;
	bank->version = r32(&r, 4);

	parsed_t p;
	bool ok = false;
	if (bank->version <= 1) {
		// XACT 1.0 (earliest OG Xbox banks): fixed header - count at 0x0C, 16-byte name, 0x14-byte
		// entries from 0x50, wave data right after them.
		memset(&p, 0, sizeof p);
		p.count = r32(&r, 0x0C);
		copy_name(p.name, buf + 0x10, 16);
		p.elem = 0x14;
		p.off[SEG_META] = 0x50;
		p.off[SEG_DATA] = 0x50 + p.count * 0x14;
		ok = p.count > 0 && p.count <= 65536 && (uint64_t)p.off[SEG_DATA] <= file_len && p.off[SEG_DATA] <= buf_len;
		if (ok)
			p.len[SEG_DATA] = (uint32_t)(file_len - p.off[SEG_DATA]);
	} else {
		// Version preference: XACT3 first for >= 42, otherwise the 0x08-based tables first.
		const uint32_t n = (uint32_t)(sizeof g_layouts / sizeof g_layouts[0]);
		for (uint32_t k = 0; k < n && !ok; k++) {
			const uint32_t i = bank->version >= 42 ? k : (k + 1) % n;
			ok = try_layout(&r, file_len, &g_layouts[i], bank->version, &p);
			if (ok && g_layouts[i].start == 0x0C)
				bank->header_version = r32(&r, 8);
		}
	}
	if (!ok)
		return false;
	bank->flags = p.flags;
	memcpy(bank->name, p.name, sizeof bank->name);
	bank->entry_count = p.count;
	bank->data_offset = p.off[SEG_DATA];
	bank->data_bytes = p.len[SEG_DATA];
	if ((uint64_t)bank->data_offset + bank->data_bytes > file_len)
		bank->data_bytes = (uint32_t)(file_len - bank->data_offset);

	const bool compact = (p.flags & CC_XWB_FLAG_COMPACT) != 0;
	const uint32_t n = p.count < max_entries ? p.count : max_entries;
	const bool names = p.len[SEG_NAMES] >= p.count * 64u && (uint64_t)p.off[SEG_NAMES] + p.count * 64u <= buf_len;
	for (uint32_t i = 0; entries && i < n; i++) {
		cc_xwb_entry_t *e = &entries[i];
		memset(e, 0, sizeof *e);
		const uint64_t m = (uint64_t)p.off[SEG_META] + (uint64_t)i * p.elem;
		uint32_t duration = 0, fmt, off, len;
		if (compact) {
			const uint32_t v = r32(&r, m);
			fmt = p.compact_format;
			off = (v & 0x1FFFFF) * p.align;
			const uint32_t deviation = v >> 21;
			// Length runs to the next entry (or the end of the data), less the deviation.
			uint32_t next = bank->data_bytes;
			if (i + 1 < p.count)
				next = (r32(&r, m + 4) & 0x1FFFFF) * p.align;
			len = next > off + deviation ? next - off - deviation : 0;
		} else if (p.elem >= 0x18) {
			duration = r32(&r, m) >> 4;
			fmt = r32(&r, m + 4);
			off = r32(&r, m + 8);
			len = r32(&r, m + 12);
			e->loop_start = r32(&r, m + 16);
			e->loop_length = r32(&r, m + 20);
		} else {
			fmt = r32(&r, m);
			off = r32(&r, m + 4);
			len = r32(&r, m + 8);
			e->loop_start = r32(&r, m + 12);
			e->loop_length = r32(&r, m + 16);
		}
		decode_format(bank->version, r.be, fmt, e);
		// Clamp the entry to the data segment (and the file): corrupt tables must never send a
		// read past the end.
		if (off > bank->data_bytes)
			off = bank->data_bytes, len = 0;
		if (len > bank->data_bytes - off)
			len = bank->data_bytes - off;
		e->offset = bank->data_offset + off;
		e->bytes = len;
		finish_entry(e, duration);
		if (names)
			copy_name(e->name, buf + p.off[SEG_NAMES] + (size_t)i * 64, 63);
		if (!e->name[0])
			snprintf(e->name, sizeof e->name, "entry_%03u", (unsigned)i);
		if (e->decodable)
			bank->decodable++;
	}
	bank->entries_read = entries ? n : 0;
	return true;
}

uint32_t cc_xwb_decode(const cc_xwb_entry_t *e, const uint8_t *raw, uint32_t raw_bytes, int16_t *dst,
	uint32_t max_frames)
{
	if (!e->decodable || !raw)
		return 0;
	const uint32_t out_ch = cc_xwb_out_channels(e);
	if (e->codec == CC_XWB_XBOX_ADPCM) {
		uint32_t blocks = raw_bytes / e->block_align;
		if (blocks * CC_XADPCM_BLOCK_SAMPLES > max_frames)
			blocks = max_frames / CC_XADPCM_BLOCK_SAMPLES;
		return cc_xadpcm_decode(raw, blocks, e->channels, dst);
	}
	const uint32_t bps = e->bits / 8u;
	const uint32_t frame_bytes = e->channels * bps;
	uint32_t frames = raw_bytes / frame_bytes;
	if (frames > max_frames)
		frames = max_frames;
	for (uint32_t i = 0; i < frames; i++) {
		const uint8_t *f = raw + (size_t)i * frame_bytes;
		for (uint32_t c = 0; c < out_ch; c++) {
			const uint8_t *s = f + c * bps;
			int16_t v;
			if (bps == 1)
				v = (int16_t)(((int32_t)s[0] - 128) * 256);
			else
				v = e->big_endian ? (int16_t)cc_rd_be16(s) : cc_rd_le16s(s);
			dst[i * out_ch + c] = v;
		}
	}
	return frames;
}

const char *cc_xwb_codec_name(cc_xwb_codec_t codec)
{
	switch (codec) {
	case CC_XWB_PCM:
		return "PCM";
	case CC_XWB_XBOX_ADPCM:
		return "XBOX ADPCM";
	case CC_XWB_XMA:
		return "XMA";
	case CC_XWB_MSADPCM:
		return "MS ADPCM";
	case CC_XWB_WMA:
		return "WMA";
	default:
		return "UNKNOWN";
	}
}
