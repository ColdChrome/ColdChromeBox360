// ColdChromeBox360 - clock (seq_theory). Scheduled for Phase 2.
//
// 960 PPQN clock with MPC3000 (50-75%), SP-1200, J Dilla drunk and Reverse/Pushed swing; runs inside the Core 1 render loop for sample-accurate timing.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 2 (docs/ROADMAP.md).
#ifndef CC_CLOCK_H
#define CC_CLOCK_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_clock_init(void);

#endif
