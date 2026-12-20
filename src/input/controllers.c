#include "controllers.h"

#include <math.h>
#include <string.h>

#include "../core/cc_log.h"
#include "../core/cc_platform.h"

#if CC_TARGET_XBOX360
#include "xsdk/kernel.h"
#endif

// XInput's button bits (xenia:src/xenia/hid/input.h, mirrored by xsdk's kernel.h).
enum {
	XI_DPAD_UP = 0x0001,
	XI_DPAD_DOWN = 0x0002,
	XI_DPAD_LEFT = 0x0004,
	XI_DPAD_RIGHT = 0x0008,
	XI_START = 0x0010,
	XI_BACK = 0x0020,
	XI_LS = 0x0040,
	XI_RS = 0x0080,
	XI_LB = 0x0100,
	XI_RB = 0x0200,
	XI_GUIDE = 0x0400,
	XI_A = 0x1000,
	XI_B = 0x2000,
	XI_X = 0x4000,
	XI_Y = 0x8000,
};

static const struct {
	uint16_t xi;
	uint32_t cc;
} k_xinput_map[] = {
	{ XI_DPAD_UP, CC_BTN_DPAD_UP },
	{ XI_DPAD_DOWN, CC_BTN_DPAD_DOWN },
	{ XI_DPAD_LEFT, CC_BTN_DPAD_LEFT },
	{ XI_DPAD_RIGHT, CC_BTN_DPAD_RIGHT },
	{ XI_START, CC_BTN_START },
	{ XI_BACK, CC_BTN_BACK },
	{ XI_LS, CC_BTN_LS },
	{ XI_RS, CC_BTN_RS },
	{ XI_LB, CC_BTN_LB },
	{ XI_RB, CC_BTN_RB },
	{ XI_GUIDE, CC_BTN_GUIDE },
	{ XI_A, CC_BTN_A },
	{ XI_B, CC_BTN_B },
	{ XI_X, CC_BTN_X },
	{ XI_Y, CC_BTN_Y },
};

static cc_pad_state_t g_pads[CC_MAX_PADS];
static uint32_t g_last_result[CC_MAX_PADS];

cc_stick_t cc_stick_normalize(int16_t raw_x, int16_t raw_y, int32_t deadzone)
{
	cc_stick_t s = { 0.0f, 0.0f };
	const float x = (float)raw_x;
	const float y = (float)raw_y;
	const float magnitude = sqrtf(x * x + y * y);
	if (magnitude <= (float)deadzone)
		return s;
	float clipped = magnitude > 32767.0f ? 32767.0f : magnitude;
	const float scaled = (clipped - (float)deadzone) / (32767.0f - (float)deadzone);
	s.x = x / magnitude * scaled;
	s.y = y / magnitude * scaled;
	if (s.x > 1.0f)
		s.x = 1.0f;
	if (s.x < -1.0f)
		s.x = -1.0f;
	if (s.y > 1.0f)
		s.y = 1.0f;
	if (s.y < -1.0f)
		s.y = -1.0f;
	return s;
}

static float trigger_normalize(uint8_t raw)
{
	if (raw <= CC_TRIGGER_DEADZONE)
		return 0.0f;
	return (float)(raw - CC_TRIGGER_DEADZONE) / (float)(255 - CC_TRIGGER_DEADZONE);
}

void cc_pad_apply_xinput(cc_pad_state_t *pad, const cc_xinput_raw_t *raw, bool connected)
{
	const uint32_t previous = pad->buttons;
	uint32_t now = 0;
	if (connected) {
		for (uint32_t i = 0; i < CC_ARRAY_COUNT(k_xinput_map); i++)
			if (raw->buttons & k_xinput_map[i].xi)
				now |= k_xinput_map[i].cc;
		pad->lt = trigger_normalize(raw->left_trigger);
		pad->rt = trigger_normalize(raw->right_trigger);
		if (pad->lt >= CC_TRIGGER_THRESHOLD)
			now |= CC_BTN_LT;
		if (pad->rt >= CC_TRIGGER_THRESHOLD)
			now |= CC_BTN_RT;
		pad->ls = cc_stick_normalize(raw->thumb_lx, raw->thumb_ly, CC_LS_DEADZONE);
		pad->rs = cc_stick_normalize(raw->thumb_rx, raw->thumb_ry, CC_RS_DEADZONE);
		pad->packet = raw->packet;
		pad->source = CC_PAD_SOURCE_XINPUT;
	} else {
		pad->lt = pad->rt = 0.0f;
		pad->ls = pad->rs = (cc_stick_t){ 0.0f, 0.0f };
		pad->source = CC_PAD_SOURCE_NONE;
	}
	pad->connected = connected;
	pad->buttons = now;
	pad->pressed = now & ~previous;
	pad->released = previous & ~now;

	// D-pad auto-repeat for menu and grid navigation.
	pad->repeat = pad->pressed;
	static const uint32_t dirs[4] = { CC_BTN_DPAD_UP, CC_BTN_DPAD_DOWN, CC_BTN_DPAD_LEFT, CC_BTN_DPAD_RIGHT };
	for (uint32_t i = 0; i < 4; i++) {
		if (!(now & dirs[i])) {
			pad->repeat_timer[i] = 0;
			continue;
		}
		const uint16_t t = ++pad->repeat_timer[i];
		if (t >= CC_REPEAT_DELAY && (t - CC_REPEAT_DELAY) % CC_REPEAT_RATE == 0)
			pad->repeat |= dirs[i];
	}
}

void cc_input_init(void)
{
	memset(g_pads, 0, sizeof g_pads);
	for (uint32_t i = 0; i < CC_MAX_PADS; i++)
		g_last_result[i] = 0xFFFFFFFFu;
}

void cc_input_poll(void)
{
	for (uint32_t i = 0; i < CC_MAX_PADS; i++) {
		cc_xinput_raw_t raw;
		memset(&raw, 0, sizeof raw);
		bool connected = false;
#if CC_TARGET_XBOX360
		INPUT_STATE state;
		memset(&state, 0, sizeof state);
		const uint32_t result = XamInputGetState(i, 0, &state);
		// A missing pad fails every poll; log only changes (connect / disconnect).
		if (result != g_last_result[i]) {
			if (result == ERROR_SUCCESS)
				CC_LOGI("input", "pad %u connected (XInput)", (unsigned)i);
			else if (g_last_result[i] == ERROR_SUCCESS)
				CC_LOGI("input", "pad %u disconnected: 0x%08X", (unsigned)i, (unsigned)result);
			g_last_result[i] = result;
		}
		if (result == ERROR_SUCCESS) {
			connected = true;
			// INPUT_STATE is filled by the kernel in host (big-endian) order already.
			raw.buttons = state.gamepad.buttons;
			raw.left_trigger = state.gamepad.left_trigger;
			raw.right_trigger = state.gamepad.right_trigger;
			raw.thumb_lx = state.gamepad.thumb_lx;
			raw.thumb_ly = state.gamepad.thumb_ly;
			raw.thumb_rx = state.gamepad.thumb_rx;
			raw.thumb_ry = state.gamepad.thumb_ry;
			raw.packet = state.packet_number;
		}
#endif
		cc_pad_apply_xinput(&g_pads[i], &raw, connected);
	}
}

const cc_pad_state_t *cc_input_pad(uint32_t index)
{
	return index < CC_MAX_PADS ? &g_pads[index] : &g_pads[0];
}

const cc_pad_state_t *cc_input_primary(void)
{
	for (uint32_t i = 0; i < CC_MAX_PADS; i++)
		if (g_pads[i].connected)
			return &g_pads[i];
	return &g_pads[0];
}

void cc_input_rumble(uint32_t index, float low, float high)
{
#if CC_TARGET_XBOX360
	if (index >= CC_MAX_PADS || !g_pads[index].connected)
		return;
	INPUT_VIBRATION v;
	v.left_motor_speed = (uint16_t)(low < 0 ? 0 : low > 1 ? 65535 : low * 65535.0f);
	v.right_motor_speed = (uint16_t)(high < 0 ? 0 : high > 1 ? 65535 : high * 65535.0f);
	(void)XamInputSetState(index, 0, &v);
#else
	CC_UNUSED(index);
	CC_UNUSED(low);
	CC_UNUSED(high);
#endif
}
