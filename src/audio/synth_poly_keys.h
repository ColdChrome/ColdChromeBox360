// ColdChromeBox360 - synth_poly_keys (dsp_audio). Scheduled for Phase 2.
//
// 6-voice poly synth: dual detuned VA oscillators (saw/square/tri/sine/super-saw), FM electric piano mode, stereo unison, chorus, ADSR amp/filter.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 2 (docs/ROADMAP.md).
#ifndef CC_SYNTH_POLY_KEYS_H
#define CC_SYNTH_POLY_KEYS_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_poly_keys_init(void);

#endif
