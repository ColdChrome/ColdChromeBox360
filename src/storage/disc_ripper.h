// ColdChromeBox360 - disc_ripper (storage_crate). Scheduled for Phase 5.
//
// Core 2 background ripper: audio CD, DVD VIDEO_TS/ISO, Xbox 360 and OG Xbox discs; internal Dvd: and external USB SCSI-MMC backends.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 5 (docs/ROADMAP.md).
#ifndef CC_DISC_RIPPER_H
#define CC_DISC_RIPPER_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_disc_ripper_init(void);

#endif
