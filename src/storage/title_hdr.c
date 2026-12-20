#include "title_hdr.h"

#include <string.h>

#include "../core/cc_endian.h"
#include "vfs.h"

static void utf16_to_ascii(const uint8_t *src, size_t chars, bool be, char *dst, size_t dst_size)
{
	size_t n = 0;
	for (size_t i = 0; i < chars && n + 1 < dst_size; i++) {
		const uint16_t c = be ? cc_rd_be16(src + 2 * i) : cc_rd_le16(src + 2 * i);
		if (c == 0)
			break;
		dst[n++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
	}
	// Trim trailing spaces (fixed-width fields are often space padded).
	while (n && dst[n - 1] == ' ')
		n--;
	dst[n] = 0;
}

bool cc_xbe_parse(const uint8_t *buf, size_t len, cc_title_info_t *out)
{
	memset(out, 0, sizeof *out);
	if (len < 0x178 || cc_rd_fourcc(buf) != CC_FOURCC('X', 'B', 'E', 'H'))
		return false;
	const uint32_t base = cc_rd_le32(buf + 0x104);
	const uint32_t cert = cc_rd_le32(buf + 0x118);
	if (cert < base)
		return false;
	const uint64_t off = (uint64_t)cert - base;
	if (off + 0x0C + 80 > len)
		return false;
	out->title_id = cc_rd_le32(buf + off + 0x08);
	utf16_to_ascii(buf + off + 0x0C, 40, false, out->name, sizeof out->name);
	return true;
}

bool cc_xex_parse(const uint8_t *buf, size_t len, cc_title_info_t *out)
{
	memset(out, 0, sizeof *out);
	if (len < 0x18 || cc_rd_fourcc(buf) != CC_FOURCC('X', 'E', 'X', '2'))
		return false;
	const uint32_t count = cc_rd_be32(buf + 0x14);
	if (count > 64 || 0x18 + (uint64_t)count * 8 > len)
		return false;
	bool have_id = false;
	for (uint32_t i = 0; i < count; i++) {
		const uint32_t key = cc_rd_be32(buf + 0x18 + 8 * i);
		const uint32_t value = cc_rd_be32(buf + 0x18 + 8 * i + 4);
		if (key == 0x00040006 && (uint64_t)value + 0x18 <= len) {
			out->title_id = cc_rd_be32(buf + value + 0x0C);
			have_id = true;
		} else if (key == 0x000183FF && (uint64_t)value + 4 <= len) {
			// Original PE name ("default.exe"): only used when nothing better names the title.
			const uint32_t size = cc_rd_be32(buf + value);
			if (size > 4 && (uint64_t)value + size <= len && !out->name[0]) {
				size_t n = 0;
				for (uint32_t k = 4; k < size && buf[value + k] && n + 1 < sizeof out->name; k++)
					out->name[n++] = (buf[value + k] >= 0x20 && buf[value + k] < 0x7F) ? (char)buf[value + k] : '?';
				out->name[n] = 0;
			}
		}
	}
	return have_id;
}

bool cc_stfs_parse(const uint8_t *buf, size_t len, cc_title_info_t *out)
{
	memset(out, 0, sizeof *out);
	if (len < 0x412 + 0x80)
		return false;
	const uint32_t magic = cc_rd_fourcc(buf);
	if (magic != CC_FOURCC('C', 'O', 'N', ' ') && magic != CC_FOURCC('L', 'I', 'V', 'E') &&
		magic != CC_FOURCC('P', 'I', 'R', 'S'))
		return false;
	memcpy(out->magic, buf, 4);
	out->content_type = cc_rd_be32(buf + 0x344);
	out->title_id = cc_rd_be32(buf + 0x360);
	out->descriptor = (uint8_t)cc_rd_be32(buf + 0x3A9);
	// Title name first (the game's), then the package display name.
	if (len >= 0x1691 + 0x80)
		utf16_to_ascii(buf + 0x1691, 0x40, true, out->name, sizeof out->name);
	if (!out->name[0])
		utf16_to_ascii(buf + 0x411, 0x40, true, out->name, sizeof out->name);
	return true;
}

bool cc_title_id_is_retail(uint32_t title_id)
{
	const uint8_t a = (uint8_t)(title_id >> 24), b = (uint8_t)(title_id >> 16);
	return a >= 'A' && a <= 'Z' && b >= 'A' && b <= 'Z';
}

bool cc_title_read(const char *path, int kind, uint8_t *scratch, size_t scratch_size, cc_title_info_t *out)
{
	memset(out, 0, sizeof *out);
	const size_t want = kind == 0 ? CC_XBE_HEADER_READ : (kind == 1 ? CC_XEX_HEADER_READ : CC_STFS_HEADER_READ);
	cc_file_t f;
	if (!cc_file_open_read(&f, path))
		return false;
	const size_t got = cc_file_read(&f, scratch, want < scratch_size ? want : scratch_size);
	cc_file_close(&f);
	switch (kind) {
	case 0:
		return cc_xbe_parse(scratch, got, out);
	case 1:
		return cc_xex_parse(scratch, got, out);
	default:
		return cc_stfs_parse(scratch, got, out);
	}
}
