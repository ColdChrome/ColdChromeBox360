// ColdChromeBox360 - game executable and container headers (storage_crate).
//
//   XBE  (OG Xbox, little-endian): "XBEH", base address at 0x104, certificate address at 0x118;
//        the certificate (at cert - base in the file) holds the title ID (+0x08) and a 40-character
//        UTF-16LE title name (+0x0C).
//   XEX2 (Xbox 360, big-endian): "XEX2", optional-header table of {key, value} from 0x18; key
//        0x00040006 points at the execution info whose +0x0C is the title ID, and 0x000183FF at the
//        original PE name. The title's display name lives in its (usually encrypted, compressed)
//        XDBF resource, which we don't unpack: callers name XEX titles from meta.json, a GOD
//        container or the folder name.
//   STFS/SVOD (CON / LIVE / PIRS, big-endian; Games on Demand is SVOD content type 0x7000):
//        content type at 0x344, title ID at 0x360, descriptor type at 0x3A9 (0 STFS, 1 SVOD),
//        display name at 0x411 and title name at 0x1691, UTF-16BE.
// Names are converted to printable ASCII (other characters become '?') for the UI's fonts.
#ifndef CC_TITLE_HDR_H
#define CC_TITLE_HDR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	CC_TITLE_NAME_MAX = 64,
	CC_XBE_HEADER_READ = 0x1000, // certificate is inside the first pages in every XBE seen
	CC_XEX_HEADER_READ = 0x4000,
	CC_STFS_HEADER_READ = 0x1712,
	CC_STFS_CONTENT_GOD = 0x00007000,
	CC_STFS_CONTENT_INSTALLED = 0x00004000,
	CC_STFS_CONTENT_ARCADE = 0x000D0000,
};

typedef struct {
	uint32_t title_id;
	char name[CC_TITLE_NAME_MAX];
	uint32_t content_type; // STFS only
	uint8_t descriptor;    // STFS only: 0 STFS, 1 SVOD
	char magic[5];         // STFS only: "CON ", "LIVE", "PIRS"
} cc_title_info_t;

bool cc_xbe_parse(const uint8_t *buf, size_t len, cc_title_info_t *out);
bool cc_xex_parse(const uint8_t *buf, size_t len, cc_title_info_t *out);
bool cc_stfs_parse(const uint8_t *buf, size_t len, cc_title_info_t *out);
// A retail title ID begins with a two-letter publisher code ("MS", "EA" ...); homebrew uses others.
bool cc_title_id_is_retail(uint32_t title_id);
// Reads the first bytes of a file and parses it as XBE / XEX / STFS. scratch must hold
// CC_XEX_HEADER_READ bytes (enough for all three).
bool cc_title_read(const char *path, int kind /* 0 xbe, 1 xex, 2 stfs */, uint8_t *scratch, size_t scratch_size,
	cc_title_info_t *out);

#endif
