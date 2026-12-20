// ColdChromeBox360 - Blades dashboard shell (ui_blades).
//
// Six main blades in the 2005 Xbox 360 Dashboard style, switched with LB / RB. A switch slides the
// content panel along a curved vertical path and fades it, eased with cc_ease_out (the spec's
// t * (2 - t)) over CC_BLADE_SLIDE_SECONDS, while the coloured blade tabs on the left re-fan.
//
// Phase 1 draws the shell (backdrop, blade tabs, chrome header with live master VU, glass content
// panel, controller legend) and a working Sequencer grid editor that auditions steps through the
// Core 1 audio engine. The other blades show their layout frames; their contents arrive in the
// phases listed in docs/ROADMAP.md.
#ifndef CC_BLADES_H
#define CC_BLADES_H

#include <stdbool.h>
#include <stdint.h>

#include "../audio/audio_thread.h"
#include "../input/controllers.h"
#include "../sequencer/pattern.h"

typedef enum {
	CC_BLADE_SONG_PLAYER = 0,
	CC_BLADE_SEQUENCER,
	CC_BLADE_DRUM_SYNTHS,
	CC_BLADE_CRATE_DIGGER,
	CC_BLADE_ARRANGER,
	CC_BLADE_COMMUNITY,
	CC_BLADE_COUNT,
} cc_blade_id_t;

#define CC_BLADE_SLIDE_SECONDS 0.38f

typedef struct {
	cc_blade_id_t current;
	cc_blade_id_t previous;
	float slide_t;      // 0..1 progress of the current transition (1 = settled)
	int slide_dir;      // +1 moving right (RB), -1 moving left (LB)
	// Sequencer editor
	uint32_t cursor_track;
	uint32_t cursor_step;
	float step_flash[CC_TRACKS][CC_STEPS_PER_PAGE]; // 0..1 glow after a toggle
	cc_pattern_t pattern;
	// Live meters (smoothed)
	float vu_l, vu_r, peak_hold_l, peak_hold_r;
	float dsp_load;
	uint32_t underruns;
	uint32_t active_voices;
	bool test_tone;
	float time;
} cc_ui_t;

void cc_blades_init(cc_ui_t *ui);
// Applies one frame of input; returns true if the user asked to exit (hold Back + Start).
bool cc_blades_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void cc_blades_update(cc_ui_t *ui, float dt, const cc_audio_meter_t *meter);
void cc_blades_draw(const cc_ui_t *ui);
const char *cc_blade_name(cc_blade_id_t id);

#endif
