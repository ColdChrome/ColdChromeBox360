// ColdChromeBox360 - unified gamepad abstraction (io_net).
//
// Every input source - native Xbox 360 XInput pads (Phase 1), and later wired HID/GIP pads
// (DualShock 4, DualSense, Xbox One, Series X|S, Brook/Mayflash adapters) and the PermaLAN UDP
// bridge (Phase 6) - is normalised into cc_pad_state_t. UI code reads only this struct.
#ifndef CC_CONTROLLERS_H
#define CC_CONTROLLERS_H

#include <stdbool.h>
#include <stdint.h>

enum {
	CC_MAX_PADS = 4,
};

// Logical buttons. Bit positions are ours (not XInput's) so HID mappers can target them directly.
typedef enum {
	CC_BTN_DPAD_UP = 1u << 0,
	CC_BTN_DPAD_DOWN = 1u << 1,
	CC_BTN_DPAD_LEFT = 1u << 2,
	CC_BTN_DPAD_RIGHT = 1u << 3,
	CC_BTN_START = 1u << 4,
	CC_BTN_BACK = 1u << 5, // Select / Share / View
	CC_BTN_LS = 1u << 6,
	CC_BTN_RS = 1u << 7,
	CC_BTN_LB = 1u << 8,
	CC_BTN_RB = 1u << 9,
	CC_BTN_GUIDE = 1u << 10,
	CC_BTN_A = 1u << 12, // Cross
	CC_BTN_B = 1u << 13, // Circle
	CC_BTN_X = 1u << 14, // Square
	CC_BTN_Y = 1u << 15, // Triangle
	// Digital versions of the analog triggers, past CC_TRIGGER_THRESHOLD.
	CC_BTN_LT = 1u << 16,
	CC_BTN_RT = 1u << 17,
} cc_button_t;

typedef enum {
	CC_PAD_SOURCE_NONE = 0,
	CC_PAD_SOURCE_XINPUT,     // native Xbox 360 controller (wired or wireless)
	CC_PAD_SOURCE_HID_DS4,    // Phase 6
	CC_PAD_SOURCE_HID_DUALSENSE,
	CC_PAD_SOURCE_GIP_XBONE,
	CC_PAD_SOURCE_GIP_SERIES,
	CC_PAD_SOURCE_HID_ADAPTER, // Brook / Mayflash
	CC_PAD_SOURCE_PERMALAN,    // UDP bridge
} cc_pad_source_t;

typedef struct {
	float x, y; // -1..1, deadzoned and rescaled, +y is up
} cc_stick_t;

typedef struct {
	bool connected;
	cc_pad_source_t source;
	uint32_t buttons;  // currently held (cc_button_t bits)
	uint32_t pressed;  // went down this poll
	uint32_t released; // went up this poll
	uint32_t repeat;   // pressed, plus auto-repeat pulses for held D-pad (menu navigation)
	float lt, rt;      // 0..1, deadzoned
	cc_stick_t ls, rs;
	uint32_t packet;   // driver packet counter (changes when the state changes)
	// Internal: auto-repeat timers per D-pad direction, in polls.
	uint16_t repeat_timer[4];
} cc_pad_state_t;

// Raw values as XInput reports them, kept platform-neutral so the normaliser can be unit tested.
typedef struct {
	uint16_t buttons; // XInput button bits
	uint8_t left_trigger, right_trigger;
	int16_t thumb_lx, thumb_ly, thumb_rx, thumb_ry;
	uint32_t packet;
} cc_xinput_raw_t;

// Deadzones (XInput's recommended values) and thresholds.
#define CC_LS_DEADZONE 7849
#define CC_RS_DEADZONE 8689
#define CC_TRIGGER_DEADZONE 30
#define CC_TRIGGER_THRESHOLD 0.5f
// D-pad auto-repeat: first repeat after 18 polls (300 ms at 60 Hz), then every 4 (66 ms).
#define CC_REPEAT_DELAY 18
#define CC_REPEAT_RATE 4

void cc_input_init(void);
// Polls every source; call once per frame from Core 0.
void cc_input_poll(void);
const cc_pad_state_t *cc_input_pad(uint32_t index);
// The first connected pad, or pad 0 if none is.
const cc_pad_state_t *cc_input_primary(void);
// Rumble, 0..1 per motor (XInput only for now).
void cc_input_rumble(uint32_t index, float low, float high);

// Platform-independent: folds a raw XInput sample into a pad state (edges, deadzones, repeat).
void cc_pad_apply_xinput(cc_pad_state_t *pad, const cc_xinput_raw_t *raw, bool connected);
// Radial deadzone with rescale to the full -1..1 range.
cc_stick_t cc_stick_normalize(int16_t x, int16_t y, int32_t deadzone);

static inline bool cc_pad_held(const cc_pad_state_t *p, uint32_t b)
{
	return (p->buttons & b) != 0;
}
static inline bool cc_pad_pressed(const cc_pad_state_t *p, uint32_t b)
{
	return (p->pressed & b) != 0;
}

#endif
