// ColdChromeBox360 - metadata_scraper (io_net). Scheduled for Phase 5.
//
// Cover art and metadata scraper: GameTDB/TheGamesDB, Discogs/MusicBrainz CAA, TMDB, Wikipedia REST; caches cover.jpg + meta.json with manual override.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 5 (docs/ROADMAP.md).
#ifndef CC_METADATA_SCRAPER_H
#define CC_METADATA_SCRAPER_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_metadata_scraper_init(void);

#endif
