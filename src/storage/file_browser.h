// ColdChromeBox360 - file_browser (storage_crate). Scheduled for Phase 4.
//
// Recursive scanner across Hdd1:/Usb0-2:/Dvd: with max depth, pinned paths, skip list ($SystemUpdate, Cache, SystemAux), cached to game:\\crate_index.bin.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 4 (docs/ROADMAP.md).
#ifndef CC_FILE_BROWSER_H
#define CC_FILE_BROWSER_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_file_browser_init(void);

#endif
