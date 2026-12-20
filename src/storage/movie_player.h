// ColdChromeBox360 - movie_player (storage_crate / ui_blades). Scheduled for Phase 5.
//
// Trigger-Reverse Movie Sampler: LT reverse / RT forward analog scrub, D-pad frame step, X/Y IN/OUT markers, A bounces the slice to the sampler.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 5 (docs/ROADMAP.md).
#ifndef CC_MOVIE_PLAYER_H
#define CC_MOVIE_PLAYER_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_movie_player_init(void);

#endif
