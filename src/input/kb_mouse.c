// ColdChromeBox360 - kb_mouse (io_net). No keyboard/mouse path exists in xsdk yet; see kb_mouse.h.
#include "kb_mouse.h"

#include "../core/cc_log.h"

static bool g_logged;

bool cc_kb_mouse_init(void)
{
	if (!g_logged) {
		g_logged = true;
		CC_LOGI("kb_mouse", "no USB keyboard/mouse: xsdk has no HID access or XamInputGetKeystrokeEx import");
	}
	return false;
}

bool cc_kb_available(void)
{
	return false;
}

uint32_t cc_kb_poll(cc_kb_event_t *out, uint32_t max)
{
	(void)out;
	(void)max;
	return 0;
}

bool cc_mouse_available(void)
{
	return false;
}
