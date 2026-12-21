// ColdChromeBox360 - frame phase timing, the perf log breakdown and the on-screen perf HUD.
//
// Every frame main.c (and tools/perf) times the frame's phases with cc_perf_add; the draw phases
// are timed inside cc_blades_draw, text inside cc_text and the GPU hand-off inside the renderer's
// flush, so TEXT and GPU are parts of the draw phases they happen in (listed after them as "of
// which"). The console clock is the PowerPC time base (mftb, 49.875 MHz): a read is a few cycles,
// cheap enough to bracket every string.
//
// The HUD (off by default; hold Back and click the right stick to toggle it) shows the last
// second's average and worst of each phase over the frame, plus vertices, indices, draws and
// missed vblanks. Opening it costs ~2k vertices and a few snprintf calls a frame.
#ifndef CC_PERF_HUD_H
#define CC_PERF_HUD_H

#include <stdbool.h>
#include <stdint.h>

#include "../core/cc_platform.h"

#if !CC_TARGET_XBOX360
#include <time.h>
#endif

typedef enum {
	CC_PERF_INPUT = 0, // cc_input_poll + cc_blades_input
	CC_PERF_STORAGE,   // cc_storage_tick: worker results, the UI data provider's refresh
	CC_PERF_NET,       // cc_peer_tick
	CC_PERF_UPDATE,    // cc_theme_update + cc_blades_update (animation, meters, screens' update)
	CC_PERF_DATA,      // ... of which UI data snapshots (cc_ui_data_tick, peers snapshot)
	CC_PERF_BACKDROP,  // draw: the backdrop
	CC_PERF_TABS,      // draw: the blade tab fan
	CC_PERF_PAGE,      // draw: the current blade's page (and the previous one in a transition)
	CC_PERF_FOOTER,    // draw: the legend footer
	CC_PERF_OVERLAY,   // draw: Quick Menu, Media Vault, toast, modals, perf HUD
	CC_PERF_TEXT,      // ... of the draw phases: text layout and glyph quads
	CC_PERF_GPU,       // ... of the draw phases: vertex / index copies into GPU memory, draw packets
	CC_PERF_PRESENT,   // resolve + present_end
	CC_PERF_FRAME,     // the whole CPU frame (present_begin returned .. present_end returned)
	CC_PERF_PHASES,
} cc_perf_phase_t;

#if CC_TARGET_XBOX360
#define CC_PERF_TICKS_PER_US 49.875f
static inline uint64_t cc_perf_now(void)
{
	uint32_t upper, lower, check;
	do {
		__asm__ volatile("mftbu %0" : "=r"(upper));
		__asm__ volatile("mftb %0" : "=r"(lower));
		__asm__ volatile("mftbu %0" : "=r"(check));
	} while (upper != check);
	return (uint64_t)upper << 32 | lower;
}
#else
#define CC_PERF_TICKS_PER_US 1000.0f
static inline uint64_t cc_perf_now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
#endif

// Adds `ticks` (cc_perf_now differences) to a phase of the current frame.
void cc_perf_add(cc_perf_phase_t phase, uint64_t ticks);
// Closes the frame: its phase times go into the running window (and the HUD's 1 s window).
void cc_perf_frame_end(void);
// This frame's time in a phase so far, microseconds.
float cc_perf_frame_us(cc_perf_phase_t phase);

typedef struct {
	uint32_t frames;
	float avg_us[CC_PERF_PHASES];
	float max_us[CC_PERF_PHASES];
} cc_perf_window_t;
// The window since the last reset (main.c logs it every 10 s, then resets).
void cc_perf_window(cc_perf_window_t *out, bool reset);
const char *cc_perf_phase_name(cc_perf_phase_t phase);

// --- HUD ------------------------------------------------------------------------------------------
typedef struct {
	uint32_t vertices, indices, draws;
	uint32_t missed_vblanks; // since start
	uint32_t overflow_frames;
} cc_perf_hud_info_t;
void cc_perf_hud_set_info(const cc_perf_hud_info_t *info);
bool cc_perf_hud_visible(void);
void cc_perf_hud_toggle(void);
// Draws the HUD (top right) if visible. Call last in the frame, under no layer.
void cc_perf_hud_draw(void);

#endif
