// ColdChromeBox360 - sampler (dsp_audio / storage_crate). Scheduled for Phase 4.
//
// Sample voices; RIFF WAV, XWB and Xbox ADPCM decoding through cc_endian.h readers; Time Stretch & Chop Lab.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 4 (docs/ROADMAP.md).
#ifndef CC_SAMPLER_H
#define CC_SAMPLER_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_sampler_init(void);

#endif
