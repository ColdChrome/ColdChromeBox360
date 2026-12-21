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
	CC_PAD_BUTTON_BITS = 18, // cc_button_t bits 0..17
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
	uint32_t repeat;   // pressed, plus auto-repeat pulses for held buttons in the repeat mask
	                   // (default: the D-pad; cc_input_set_repeat_mask)
	uint32_t repeat_all; // pressed, plus auto-repeat pulses for EVERY held button (cc_pad_repeated)
	float lt, rt;      // 0..1, deadzoned
	cc_stick_t ls, rs;
	uint32_t packet;   // driver packet counter (changes when the state changes)
	uint64_t poll_us;  // cc_time_us() of this poll
	// Internal, per button bit: when it went down and when its next repeat pulse is due (cc_time_us).
	uint64_t down_us[CC_PAD_BUTTON_BITS];
	uint64_t next_repeat_us[CC_PAD_BUTTON_BITS];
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
// Auto-repeat is time based (cc_time_us), so it feels the same at 60, 30 or a hitching frame rate:
// the first repeat comes CC_REPEAT_DELAY_MS after the press, then one every CC_REPEAT_RATE_MS
// (at most one pulse per poll; a long frame doesn't burst). Defaults are the Xbox dashboard's feel.
#define CC_REPEAT_DELAY_MS 300
#define CC_REPEAT_RATE_MS 60
#define CC_REPEAT_DEFAULT_MASK (CC_BTN_DPAD_UP | CC_BTN_DPAD_DOWN | CC_BTN_DPAD_LEFT | CC_BTN_DPAD_RIGHT)

void cc_input_init(void);
// Polls every source; call once per frame from Core 0.
void cc_input_poll(void);
const cc_pad_state_t *cc_input_pad(uint32_t index);
// The first connected pad, or pad 0 if none is.
const cc_pad_state_t *cc_input_primary(void);
// Rumble, 0..1 per motor (XInput only for now).
void cc_input_rumble(uint32_t index, float low, float high);

// Which buttons pulse in pad->repeat (all pads). repeat_all always covers every button.
void cc_input_set_repeat_mask(uint32_t buttons);
uint32_t cc_input_repeat_mask(void);
// Repeat timing for all pads (0 = keep the current value).
void cc_input_set_repeat_timing(uint32_t delay_ms, uint32_t rate_ms);

// Platform-independent: folds a raw XInput sample into a pad state (edges, deadzones, repeat),
// timed at cc_time_us(). The _at form takes the time explicitly (tests).
void cc_pad_apply_xinput(cc_pad_state_t *pad, const cc_xinput_raw_t *raw, bool connected);
void cc_pad_apply_xinput_at(cc_pad_state_t *pad, const cc_xinput_raw_t *raw, bool connected, uint64_t now_us);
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
// Any button: true on the press and then on every auto-repeat pulse while held (e.g. hold RT to
// keep nudging BPM, hold LB/RB in a list to page). Independent of the repeat mask.
static inline bool cc_pad_repeated(const cc_pad_state_t *p, uint32_t b)
{
	return (p->repeat_all & b) != 0;
}
// How long a button has been held, in ms (0 when up): long-press actions.
static inline uint32_t cc_pad_held_ms(const cc_pad_state_t *p, uint32_t b)
{
	if (!(p->buttons & b))
		return 0;
	for (uint32_t i = 0; i < CC_PAD_BUTTON_BITS; i++)
		if (b & (1u << i))
			return (uint32_t)((p->poll_us - p->down_us[i]) / 1000u);
	return 0;
}

#endif
