// ColdChromeBox360 - synth_mono_bass (dsp_audio). Scheduled for Phase 2.
//
// Mono bass: sub-oscillator (-1/-2 oct), FM growl/drive, 24 dB/oct resonant ladder (TB-303 acid), glide, velocity accent.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 2 (docs/ROADMAP.md).
#ifndef CC_SYNTH_MONO_BASS_H
#define CC_SYNTH_MONO_BASS_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_mono_bass_init(void);

#endif
