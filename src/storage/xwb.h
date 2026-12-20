// ColdChromeBox360 - XACT wave bank (.xwb) reader (storage_crate).
//
// Wave banks hold most of the music and sound effects of OG Xbox and Xbox 360 games. Layout (from
// the public XACT headers xact2wb.h / xact3wb.h and the reverse-engineering notes of the open
// vgmstream project):
//
//   "WBND" (little-endian banks: OG Xbox, PC) or "DNBW" (big-endian: Xbox 360), then the tool
//   version, then (version >= 42) a header version, then a table of segments {offset, length}:
//   BANKDATA, ENTRYMETADATA, [SEEKTABLES], [ENTRYNAMES], ENTRYWAVEDATA. Their order changed between
//   XACT releases; rather than trusting one table per version, the reader tries the known orders
//   and keeps the first whose segments are self-consistent (bank data in range, entry table size =
//   count x element size, wave data inside the file).
//   BANKDATA: flags (0x1 streaming, 0x10000 entry names, 0x20000 compact), entry count, bank name
//   (16 bytes in XACT1, 64 later), entry element size, name element size, alignment, compact format.
//   Each entry: [flags:4 | duration:28], format, play offset, play length, loop start, loop length
//   (0x14-byte XACT1 entries drop the first word; compact banks pack offset/deviation in 4 bytes).
//   The format word is a bit-packed MINIWAVEFORMAT:
//     XACT1 (version <= 3):  tag:2 channels:3 rate:26 bits:1    tags: 0 PCM, 1 Xbox ADPCM, 2 WMA
//     XACT2/3 (>= 4):        tag:2 channels:3 rate:18 align:8 bits:1   tags: 0 PCM, 1 XMA, 2 MS ADPCM, 3 xWMA
//   bits: 0 = 8-bit (unsigned), 1 = 16-bit. 16-bit PCM in big-endian (X360) banks is big-endian.
//
// Decodable here: PCM 8/16 (either byte order) and Xbox ADPCM. XMA/XMA2 (the Xbox 360's hardware
// codec, an MDCT/WMA-Pro derivative), MS ADPCM and WMA entries are listed with their codec and
// flagged not decodable; the UI shows them as "unsupported".
#ifndef CC_XWB_H
#define CC_XWB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
	CC_XWB_PCM = 0,
	CC_XWB_XBOX_ADPCM,
	CC_XWB_XMA,
	CC_XWB_MSADPCM,
	CC_XWB_WMA,
	CC_XWB_UNKNOWN,
} cc_xwb_codec_t;

enum {
	CC_XWB_FLAG_STREAMING = 0x00000001,
	CC_XWB_FLAG_ENTRYNAMES = 0x00010000,
	CC_XWB_FLAG_COMPACT = 0x00020000,
	CC_XWB_NAME_MAX = 64,
	// The reader needs the header, entry table and names in memory; banks put them first.
	CC_XWB_HEADER_READ = 512u * 1024u,
};

typedef struct {
	char name[CC_XWB_NAME_MAX];  // from the names segment, else "entry_NNN"
	uint8_t codec;               // cc_xwb_codec_t
	uint8_t channels;
	uint8_t bits;                // 8 or 16 for PCM
	bool big_endian;             // PCM byte order
	bool decodable;
	uint16_t block_align;
	uint32_t rate;
	uint32_t offset;             // absolute file offset of the entry's data
	uint32_t bytes;
	uint32_t frames;             // decoded length (0 if unknown)
	uint32_t loop_start, loop_length;
} cc_xwb_entry_t;

typedef struct {
	uint32_t version;
	uint32_t header_version;
	bool big_endian;
	uint32_t flags;
	char name[CC_XWB_NAME_MAX + 1];
	uint32_t entry_count;   // in the bank
	uint32_t entries_read;  // <= max_entries passed to the parser
	uint32_t decodable;     // entries we can play
	uint32_t data_offset, data_bytes;
} cc_xwb_bank_t;

// Parses a bank: buf holds the first buf_len bytes of a file of file_len bytes (read at least
// CC_XWB_HEADER_READ or the whole file). entries may be NULL (count only).
bool cc_xwb_parse(const uint8_t *buf, size_t buf_len, uint64_t file_len, cc_xwb_bank_t *bank, cc_xwb_entry_t *entries,
	uint32_t max_entries);
// Decodes an entry's raw bytes (entry->bytes, read from entry->offset) into interleaved host int16,
// 1 or 2 channels (more channels keep the first two). Returns frames written; 0 if not decodable.
uint32_t cc_xwb_decode(const cc_xwb_entry_t *entry, const uint8_t *raw, uint32_t raw_bytes, int16_t *dst,
	uint32_t max_frames);
static inline uint32_t cc_xwb_out_channels(const cc_xwb_entry_t *e)
{
	return e->channels == 1 ? 1u : 2u;
}
const char *cc_xwb_codec_name(cc_xwb_codec_t codec);

#endif
