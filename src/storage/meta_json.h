// ColdChromeBox360 - meta.json for the Media Vault (storage_crate).
//
// The metadata scraper (io_net) and the manual-override editor cache a title's facts beside it as
// meta.json (with cover.jpg). This is a small, strict-enough JSON reader for that file: one
// top-level object; the keys below are taken, every other value (nested objects and arrays
// included) is skipped; strings support the standard escapes (\uXXXX outside ASCII becomes '?');
// nothing is allocated, nesting is bounded, and malformed input fails cleanly.
//
//   { "title": "Halo 3", "year": 2007, "artist": "", "kind": "X360 Disc Rip",
//     "notes": "...", "title_id": "4D5307E6", "cover": "cover.jpg" }
#ifndef CC_META_JSON_H
#define CC_META_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	CC_META_JSON_MAX = 8192, // larger files are rejected
};

typedef struct {
	char title[64];
	char artist[64];
	char kind[32];
	char notes[160];
	char cover[48];
	uint32_t year;
	uint32_t title_id;
	bool has_title, has_artist, has_kind, has_notes, has_cover, has_year, has_title_id;
} cc_meta_t;

bool cc_meta_parse(const char *json, size_t len, cc_meta_t *out);
// Serialises the fields that are set; returns the length written (0 if it doesn't fit).
size_t cc_meta_write(const cc_meta_t *m, char *out, size_t cap);

#endif
