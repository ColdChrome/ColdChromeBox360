// ColdChromeBox360 - Vibe FX racks (dsp_audio): per-channel inserts and the master rack.
//
// A rack runs one cc_vibe_t (song.h) at a time on a stereo signal, in place:
//   NONE           bypass. Bit-transparent: the buffers are not touched.
//   LO-FI TAPE     wow (0.6 Hz) and flutter (7 Hz) through a modulated delay, sample-rate
//                  reducer (zero-order hold at 18 kHz, aliasing kept on purpose), 12-bit word
//                  length, tape soft clip, 9 kHz head roll-off and a breath of hiss.
//   COLD STERILE   surgical EQ (100 Hz high-pass, -6 dB notch at 300 Hz mud, +3 dB presence at
//   HOUSE          3 kHz), tight noise gate (-40 dBFS threshold, 20 ms hold, fast close) and a
//                  clean tempo-synced 1/8 ping-pong delay.
//   WARM ANALOG /  sidechain ducking keyed from the track 1 kick (the engine passes the duck
//   PUMPING FRENCH envelope), a resonant lowpass (the master rack's is the master_filter macro,
//   HOUSE          handled by the engine with extra resonance) and asymmetric tube warmth.
//
// Racks own their delay memory (no heap): CC_VIBE_DELAY frames per channel, 0.5 s. Changing the
// rack's vibe clears its state so no stale echo or tape wobble leaks across.
#ifndef CC_FX_VIBE_H
#define CC_FX_VIBE_H

#include <stdbool.h>
#include <stdint.h>

#include "dsp_common.h"

enum {
	CC_VIBE_DELAY = 24000,
};

typedef struct {
	float bpm;
	const float *duck;  // per-sample duck envelope 0..1 for this block, or NULL
	float duck_depth;   // WARM: gain = 1 - duck_depth * duck[i]
	bool warm_lp;       // WARM: run the rack's own resonant lowpass (inserts yes, master no)
} cc_vibe_ctx_t;

typedef struct {
	uint8_t vibe;
	uint32_t noise;
	// Lo-Fi Tape
	float hold_l, hold_r, hold_acc;
	float roll_l, roll_r;
	float wow_ph, flutter_ph;
	float tape_delay, tape_df;
	uint32_t tape_di, tape_ctl;
	// Cold Sterile
	cc_svf_t hp[2], notch[2], pres[2];
	float gate_env, gate_gain;
	uint32_t gate_hold;
	float fb_l, fb_r;
	// Warm
	cc_svf_t lp[2];
	float dc_l, dc_r;
	// Shared delay line (tape wobble or ping-pong; only one vibe runs at a time).
	float buf[2][CC_VIBE_DELAY];
	uint32_t pos;
} cc_vibe_rack_t;

// Kept from the Phase 1 contract: always true now.
bool cc_fx_vibe_init(void);

void cc_vibe_rack_init(cc_vibe_rack_t *r);
void cc_vibe_rack_set(cc_vibe_rack_t *r, uint8_t vibe);
// Processes n samples of l/r in place. Real-time safe.
void cc_vibe_rack_process(cc_vibe_rack_t *r, float *l, float *rr, uint32_t n, const cc_vibe_ctx_t *ctx);
const char *cc_vibe_name(uint8_t vibe); // "LO-FI TAPE" ...

#endif
