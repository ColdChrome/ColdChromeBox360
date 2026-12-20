// ColdChromeBox360 - reactive 3D visualizer (ui_blades), ui_concepts/03 "REACTIVE VISUALIZER".
//
// A perspective stage drawn with the 2D renderer: a receding floor grid, extruded spectrum bars,
// a pulsing speaker ring with two orbiting ellipses, glowing sine ribbons driven by the scope, a
// spiky peak trace and drifting particles. All geometry is computed per frame from the audio meter
// (spectrum, scope, beat pulse); nothing is allocated.
#ifndef CC_VISUALIZER_H
#define CC_VISUALIZER_H

#include <stdbool.h>

// Kept for the Phase 1 module table; always succeeds now.
bool cc_visualizer_init(void);

#endif
