// ColdChromeBox360 - kb_mouse (io_net). Scheduled for Phase 6.
//
// USB HID boot-protocol keyboard (ASDF piano keys, Space, R, Ctrl+S, text entry) and mouse with the Vista-glass cursor.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 6 (docs/ROADMAP.md).
#ifndef CC_KB_MOUSE_H
#define CC_KB_MOUSE_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_kb_mouse_init(void);

#endif
