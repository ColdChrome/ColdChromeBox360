// ColdChromeBox360 - kb_mouse (io_net): USB keyboard and mouse.
//
// Not available on this toolchain, deliberately a clean no-op:
//
//   * xsdk exposes no USB host / HID access (no USB class driver interface in include/xsdk), so a
//     boot-protocol keyboard or mouse can't be read directly.
//   * The console's own path for keyboards and chatpads is XAM's XamInputGetKeystrokeEx (xam.xex
//     ordinal 0x198). xsdk's import table (xsdk imports/imports.txt) doesn't list it and no header
//     declares it; xsdk docs/PARITY.md lists "Chatpad and USB keyboard: No" and
//     docs/scope/57-text-and-ui.md keeps physical keyboards out of scope. Adding the import is an
//     xsdk change, outside this repository.
//   * XAM has no mouse input at all.
//
// Text entry therefore goes through XAM's on-screen keyboard (xsdk_xam_keyboard, owned by the UI),
// and every function here reports "no device". When xsdk gains XamInputGetKeystrokeEx, this module
// maps its virtual keys onto cc_kb_event_t (ASDF piano row, Space play/stop, R reroll, Ctrl+S save,
// typed characters) without any change to callers.
#ifndef CC_KB_MOUSE_H
#define CC_KB_MOUSE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
	uint16_t vkey;    // Windows virtual-key code, as XAM reports keystrokes
	uint16_t unicode; // the typed character, 0 if none
	bool down;
	bool ctrl, shift, alt;
} cc_kb_event_t;

// False: no keyboard/mouse path on this platform (see above). Safe to call any number of times.
bool cc_kb_mouse_init(void);
bool cc_kb_available(void);
// Pops pending key events into out (up to max). Always 0 for now. Core 0, once a frame.
uint32_t cc_kb_poll(cc_kb_event_t *out, uint32_t max);
// Mouse: never present (XAM has no mouse input).
bool cc_mouse_available(void);

#endif
