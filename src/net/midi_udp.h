// ColdChromeBox360 - midi_udp (io_net). Scheduled for Phase 6.
//
// PermaLAN MIDI-over-UDP note input and clock sync; all packet fields byte-swapped through cc_endian.h.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 6 (docs/ROADMAP.md).
#ifndef CC_MIDI_UDP_H
#define CC_MIDI_UDP_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_midi_udp_init(void);

#endif
