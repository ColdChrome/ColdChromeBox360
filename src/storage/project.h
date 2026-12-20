// ColdChromeBox360 - project (storage_crate). Scheduled for Phase 6.
//
// .x360g / .x360gb big-endian project files (magic X36G, version, CRC32) and the offline little-endian 48 kHz Master + 8 Stem WAV bounce.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 6 (docs/ROADMAP.md).
#ifndef CC_PROJECT_H
#define CC_PROJECT_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_project_init(void);

#endif
