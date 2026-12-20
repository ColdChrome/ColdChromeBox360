// ColdChromeBox360 - dsp_909 (dsp_audio). Scheduled for Phase 2.
//
// TR-909 clone: pitch-envelope triangle kick with click and overdrive, multi-burst noise clap/snare, hybrid metallic cymbals/hats.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 2 (docs/ROADMAP.md).
#ifndef CC_DSP_909_H
#define CC_DSP_909_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_dsp909_init(void);

#endif
