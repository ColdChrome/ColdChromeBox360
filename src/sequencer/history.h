// ColdChromeBox360 - history (seq_theory). Scheduled for Phase 3.
//
// 64-step Undo/Redo command ring buffer feeding the Quick Menu's step-flash feedback.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 3 (docs/ROADMAP.md).
#ifndef CC_HISTORY_H
#define CC_HISTORY_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_history_init(void);

#endif
