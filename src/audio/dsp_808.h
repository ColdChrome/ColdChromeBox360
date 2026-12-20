// ColdChromeBox360 - dsp_808 (dsp_audio). Scheduled for Phase 2.
//
// TR-808 clone: bridged-T self-oscillating kick, dual-tone filtered noise snare, 6-oscillator metallic hats and cowbell.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 2 (docs/ROADMAP.md).
#ifndef CC_DSP_808_H
#define CC_DSP_808_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_dsp808_init(void);

#endif
