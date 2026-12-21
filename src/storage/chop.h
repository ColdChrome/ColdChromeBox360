// ColdChromeBox360 - Time Stretch & Chop Lab (storage_crate).
//
// Song Player blade (ui_concepts/03, "TIME STRETCH & CHOP LAB") and the Crate Digger's slicer
// (ui_concepts/02: start/end markers, pitch, loop, "ASSIGN TO TRACK"):
//
//   * transient detection: high-passed (first-difference) energy in 5 ms hops against its local
//     average, peak-picked with a minimum gap, then refined to the sample where the attack starts;
//   * 16th-note grid slicing at a BPM between the region's markers, optionally snapped to nearby
//     transients;
//   * pitch-locked time stretch to a target BPM: WSOLA (waveform-similarity overlap-add): 40 ms
//     periodic-Hann grains at 50% overlap on the output side, each taken from the input near its
//     ideal position at the offset (+-10 ms) whose waveform best continues the previous grain
//     (cross-correlation on a 4x decimated mono mix, refined at full rate). Duration changes, pitch
//     does not;
//   * export: the region (stretched or not), transposed by the pitch control (resampled: a
//     sampler's pitch changes duration too), copied into a sampler slot (sample_mem.h) and put
//     live with cc_audio_set_sample; assignment sets a drum track to the USER WAV kit on that slot.
//
// The algorithms are pure functions on caller buffers (unit tested); cc_chop_lab_t is the editing
// state the UI drives. Heavy steps (stretch, export) take tens of milliseconds for long regions:
// the Crate Digger runs them on the Core 2 worker (crate_digger.h); they are also callable directly.
#ifndef CC_CHOP_H
#define CC_CHOP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../audio/sampler.h"
#include "../sequencer/song.h"

enum {
	CC_CHOP_MAX_SLICES = 64,
	CC_CHOP_NAME_MAX = 64,
};

// --- Pure DSP ---------------------------------------------------------------------------------------
// Onset positions (frames) in pcm. sensitivity 0..1 (0.5 default; higher finds softer hits).
uint32_t cc_chop_transients(const int16_t *pcm, uint32_t frames, uint32_t channels, uint32_t rate, float sensitivity,
	uint32_t *out, uint32_t max_out);
// Grid points from start (inclusive) to end (exclusive) every 1/division note at bpm (division 16 =
// 16ths). Points within snap_frames of a transient move onto it (transients may be NULL).
uint32_t cc_chop_grid(uint32_t start, uint32_t end, uint32_t rate, float bpm, uint32_t division,
	const uint32_t *transients, uint32_t transient_count, uint32_t snap_frames, uint32_t *out, uint32_t max_out);
// Tempo of a loop of `frames` assuming a whole number of bars (1, 2, 4, 8, 16 ...) in 4/4, folded
// into 80..160 BPM.
float cc_chop_loop_bpm(uint32_t frames, uint32_t rate);
// Output frames for a stretch ratio (= output length / input length).
uint32_t cc_stretch_out_frames(uint32_t in_frames, float ratio);
// WSOLA time stretch. Returns frames written (<= out_cap_frames). Not real-time; no allocation.
uint32_t cc_stretch_wsola(const int16_t *in, uint32_t in_frames, uint32_t channels, uint32_t rate, float ratio,
	int16_t *out, uint32_t out_cap_frames);
// Transposition by resampling (cubic Hermite). Output length = in / 2^(semitones/12).
uint32_t cc_pitch_out_frames(uint32_t in_frames, float semitones);
uint32_t cc_resample_pitch(const int16_t *in, uint32_t in_frames, uint32_t channels, float semitones, int16_t *out,
	uint32_t out_cap_frames);

// --- Lab state (Core 0) --------------------------------------------------------------------------
typedef struct {
	// Source: decoded audio owned by the crate (lab source region).
	const int16_t *src;
	uint32_t src_frames;
	uint32_t channels;
	uint32_t rate;
	char name[CC_CHOP_NAME_MAX];
	// Edit.
	uint32_t start, end;   // region in source frames
	int32_t pitch;         // semitones, -24..24, applied at export
	bool loop;
	float source_bpm;      // detected or set; 0 = unknown
	float target_bpm;      // 0 = no stretch
	// Slices (frame positions in the source, ascending; slice i = [slices[i], slices[i+1] or end)).
	uint32_t slice_count;
	uint32_t slices[CC_CHOP_MAX_SLICES];
	uint32_t selected;
	// Stretch result (work region).
	int16_t *work;
	uint32_t work_cap_frames;
	uint32_t work_frames;
	bool work_valid;       // stretch of the current region at target_bpm
} cc_chop_lab_t;

void cc_lab_init(cc_chop_lab_t *lab, int16_t *work, uint32_t work_cap_samples);
void cc_lab_set_source(cc_chop_lab_t *lab, const int16_t *src, uint32_t frames, uint32_t channels, uint32_t rate,
	const char *name);
// Markers in seconds (the slicer's numeric fields) or frames.
void cc_lab_set_region(cc_chop_lab_t *lab, uint32_t start, uint32_t end);
void cc_lab_nudge(cc_chop_lab_t *lab, bool end_marker, float seconds);
void cc_lab_set_pitch(cc_chop_lab_t *lab, int32_t semitones);
void cc_lab_set_loop(cc_chop_lab_t *lab, bool loop);
// Chop & Slice: by transients within the region, or on a grid (bpm 0 = the region's loop BPM).
uint32_t cc_lab_chop_transients(cc_chop_lab_t *lab, float sensitivity);
uint32_t cc_lab_chop_grid(cc_chop_lab_t *lab, float bpm, uint32_t division, bool snap);
// Selects slice i (wraps) and moves the markers onto it.
bool cc_lab_select_slice(cc_chop_lab_t *lab, uint32_t index);
// Stretches the region to target_bpm (from source_bpm, detected if 0). False if it doesn't fit.
bool cc_lab_stretch(cc_chop_lab_t *lab, float target_bpm);
// The audio an export would take: the stretched work if valid, else the source region.
const int16_t *cc_lab_region(const cc_chop_lab_t *lab, uint32_t *frames);
// Exports the (stretched, transposed) region into a sampler slot and makes it live (from_worker:
// queued for Core 0's cc_slot_flush, see sample_mem.h).
bool cc_lab_export(cc_chop_lab_t *lab, uint32_t slot, bool from_worker);
// As cc_lab_export; with cache_name (worker only) the exported PCM is also written to the clip cache
// (peer_media.h, cc_clip_cache_write) and tagged as the slot's source file. cache_path (may be NULL)
// receives the cache file ("" if the write failed: the export itself still succeeds).
bool cc_lab_export_ex(cc_chop_lab_t *lab, uint32_t slot, bool from_worker, const char *cache_name, char *cache_path,
	size_t cache_path_size);
// Points a drum track (0..4) at a slot with the USER WAV kit, loop as set. False for melodic tracks.
bool cc_lab_assign(cc_song_t *song, uint32_t track, uint32_t slot, bool loop);
// Min/max envelope of the source region for the slicer's waveform (columns values each, -1..1).
uint32_t cc_lab_waveform(const cc_chop_lab_t *lab, bool whole_source, float *mins, float *maxs, uint32_t columns);
static inline float cc_lab_seconds(const cc_chop_lab_t *lab, uint32_t frames)
{
	return lab->rate ? (float)frames / (float)lab->rate : 0.0f;
}

#endif
