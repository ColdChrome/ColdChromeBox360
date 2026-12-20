// ColdChromeBox360 - crate_digger (storage_crate). Scheduled for Phase 4.
//
// Xbox 360 (.xex / GOD STFS-SVOD) and OG Xbox (.xbe) audio extraction: XWB wave banks, WAV, Xbox ADPCM (XMA/XMA2 stretch goal).
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 4 (docs/ROADMAP.md).
#ifndef CC_CRATE_DIGGER_H
#define CC_CRATE_DIGGER_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_crate_digger_init(void);

#endif
