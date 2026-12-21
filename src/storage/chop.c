#include "chop.h"

#include <math.h>
#include <string.h>

#include "../audio/dsp_drum.h"
#include "../audio/dsp_drumkit.h"
#include "peer_media.h"
#include "sample_mem.h"

// --- Transients ----------------------------------------------------------------------------------

uint32_t cc_chop_transients(const int16_t *pcm, uint32_t frames, uint32_t channels, uint32_t rate, float sensitivity,
	uint32_t *out, uint32_t max_out)
{
	if (!pcm || frames < 4 || channels < 1 || channels > 2 || rate == 0 || !out || max_out == 0)
		return 0;
	if (sensitivity < 0.0f)
		sensitivity = 0.0f;
	if (sensitivity > 1.0f)
		sensitivity = 1.0f;
	const uint32_t hop = rate / 200 > 32 ? rate / 200 : 32;    // 5 ms
	const uint32_t min_gap = rate / 20;                          // 50 ms between onsets
	const double ratio = 1.5 + (1.0 - sensitivity) * 4.0;       // 3.5x the local average at 0.5
	// Absolute floor: a difference signal of ~0.3% full scale (noise, dither) never triggers.
	const double floor_e = (double)hop * (100.0 * 100.0);
	enum { HIST = 8 };
	double hist[HIST] = { 0 };
	uint32_t hist_n = 0, hist_pos = 0;
	uint32_t count = 0;
	uint64_t last = 0;
	bool have_last = false, armed = true;
	int32_t prev = 0;
	for (uint32_t k = 0; (uint64_t)k * hop < frames; k++) {
		const uint32_t a = k * hop, b = a + hop < frames ? a + hop : frames;
		double e = 0.0;
		for (uint32_t i = a; i < b; i++) {
			const int32_t m = channels == 2 ? ((int32_t)pcm[2 * i] + pcm[2 * i + 1]) / 2 : pcm[i];
			const int32_t d = m - prev;
			prev = m;
			e += (double)d * d;
		}
		double avg = 0.0;
		for (uint32_t i = 0; i < hist_n; i++)
			avg += hist[i];
		avg = hist_n ? avg / hist_n : 0.0;
		const bool hit = e > ratio * avg + floor_e;
		if (hit && armed && (!have_last || a >= last + min_gap)) {
			// Refine inside this hop and the previous one: the first sample whose difference
			// reaches 20% of the span's largest.
			const uint32_t s0 = a >= hop ? a - hop + 1 : 1;
			int32_t peak = 0, p = 0;
			for (uint32_t i = s0 - 1; i < b; i++) {
				const int32_t m = channels == 2 ? ((int32_t)pcm[2 * i] + pcm[2 * i + 1]) / 2 : pcm[i];
				if (i >= s0) {
					const int32_t d = m - p < 0 ? p - m : m - p;
					if (d > peak)
						peak = d;
				}
				p = m;
			}
			uint32_t onset = a;
			p = channels == 2 ? ((int32_t)pcm[2 * (s0 - 1)] + pcm[2 * (s0 - 1) + 1]) / 2 : pcm[s0 - 1];
			for (uint32_t i = s0; i < b; i++) {
				const int32_t m = channels == 2 ? ((int32_t)pcm[2 * i] + pcm[2 * i + 1]) / 2 : pcm[i];
				const int32_t d = m - p < 0 ? p - m : m - p;
				p = m;
				if (d * 5 >= peak) {
					onset = i;
					break;
				}
			}
			if (!have_last || onset >= last + min_gap) {
				out[count++] = onset;
				last = onset;
				have_last = true;
				if (count == max_out)
					break;
			}
			armed = false;
		} else if (!hit) {
			armed = true; // re-arm once the energy falls back
		}
		hist[hist_pos] = e;
		hist_pos = (hist_pos + 1) % HIST;
		if (hist_n < HIST)
			hist_n++;
	}
	return count;
}

uint32_t cc_chop_grid(uint32_t start, uint32_t end, uint32_t rate, float bpm, uint32_t division,
	const uint32_t *transients, uint32_t transient_count, uint32_t snap_frames, uint32_t *out, uint32_t max_out)
{
	if (end <= start || rate == 0 || !(bpm >= 20.0f && bpm <= 400.0f) || division == 0 || !out)
		return 0;
	const double step = (double)rate * 60.0 / bpm * 4.0 / (double)division;
	uint32_t n = 0;
	for (uint32_t i = 0; n < max_out; i++) {
		uint32_t pos = start + (uint32_t)llround(step * i);
		if (pos >= end)
			break;
		if (transients && transient_count && snap_frames) {
			// Nearest transient (sorted list: binary search).
			uint32_t lo = 0, hi = transient_count;
			while (lo < hi) {
				const uint32_t mid = (lo + hi) / 2;
				if (transients[mid] < pos)
					lo = mid + 1;
				else
					hi = mid;
			}
			uint32_t best = pos, best_d = snap_frames + 1;
			for (uint32_t c = lo > 0 ? lo - 1 : 0; c <= lo && c < transient_count; c++) {
				const uint32_t t = transients[c];
				const uint32_t d = t > pos ? t - pos : pos - t;
				if (d < best_d && t >= start && t < end) {
					best = t;
					best_d = d;
				}
			}
			if (best_d <= snap_frames)
				pos = best;
		}
		if (n && pos <= out[n - 1])
			continue; // snapping must keep slices ordered and distinct
		out[n++] = pos;
	}
	return n;
}

float cc_chop_loop_bpm(uint32_t frames, uint32_t rate)
{
	if (frames == 0 || rate == 0)
		return 0.0f;
	double bpm = 60.0 * rate / frames; // one beat
	while (bpm < 80.0)
		bpm *= 2.0;
	while (bpm > 160.0)
		bpm *= 0.5;
	return (float)bpm;
}

// --- WSOLA ---------------------------------------------------------------------------------------

enum { WS_MAX_N = 4096 };
static float g_win[WS_MAX_N];
static float g_acc[2][WS_MAX_N];
static uint32_t g_win_n;

uint32_t cc_stretch_out_frames(uint32_t in_frames, float ratio)
{
	if (!(ratio > 0.0f))
		return 0;
	const double n = (double)in_frames * ratio + 0.5;
	return n > 4.0e9 ? 0 : (uint32_t)n;
}

static inline float mono_at(const int16_t *in, uint32_t frames, uint32_t ch, int64_t i)
{
	if (i < 0 || i >= frames)
		return 0.0f;
	return ch == 2 ? 0.5f * ((float)in[2 * i] + (float)in[2 * i + 1]) : (float)in[i];
}

// Normalised similarity of the grain starting at cand with the natural continuation at ref.
static float similarity(const int16_t *in, uint32_t frames, uint32_t ch, int64_t ref, int64_t cand, uint32_t len,
	uint32_t stride)
{
	double dot = 0.0, energy = 1e-3;
	for (uint32_t n = 0; n < len; n += stride) {
		const float a = mono_at(in, frames, ch, ref + n);
		const float b = mono_at(in, frames, ch, cand + n);
		dot += (double)a * b;
		energy += (double)b * b;
	}
	return (float)(dot / sqrt(energy));
}

uint32_t cc_stretch_wsola(const int16_t *in, uint32_t in_frames, uint32_t channels, uint32_t rate, float ratio,
	int16_t *out, uint32_t out_cap_frames)
{
	if (!in || !out || in_frames == 0 || channels < 1 || channels > 2 || !(ratio >= 0.25f && ratio <= 4.0f))
		return 0;
	uint32_t out_frames = cc_stretch_out_frames(in_frames, ratio);
	if (out_frames > out_cap_frames)
		out_frames = out_cap_frames;
	uint32_t N = (uint32_t)(rate * 0.040f) & ~1u;
	if (N > WS_MAX_N)
		N = WS_MAX_N;
	if (N < 64)
		N = 64;
	const uint32_t Hs = N / 2;
	const double Ha = (double)Hs / ratio;
	int32_t tol = (int32_t)(rate * 0.010f);
	if (tol > (int32_t)Hs / 2)
		tol = (int32_t)Hs / 2;
	if (g_win_n != N) {
		// Periodic Hann: overlapping by N/2 the windows sum to exactly 1.
		for (uint32_t n = 0; n < N; n++)
			g_win[n] = 0.5f - 0.5f * cosf(6.28318530718f * (float)n / (float)N);
		g_win_n = N;
	}
	memset(g_acc, 0, sizeof g_acc);
	int64_t prev = 0;
	for (uint32_t k = 0;; k++) {
		const uint64_t opos = (uint64_t)k * Hs;
		if (opos >= out_frames)
			break;
		int64_t pos = 0;
		if (k > 0) {
			const int64_t ideal = (int64_t)llround(Ha * k);
			const int64_t natural = prev + Hs;
			// Coarse search (offsets and samples every 4th), then refine around the best.
			int64_t best = ideal;
			float best_s = -1e30f;
			for (int32_t d = -tol; d <= tol; d += 4) {
				const int64_t c = ideal + d < 0 ? 0 : ideal + d;
				const float s = similarity(in, in_frames, channels, natural, c, Hs, 4);
				if (s > best_s) {
					best_s = s;
					best = c;
				}
			}
			const int64_t coarse = best;
			best_s = -1e30f;
			for (int32_t d = -3; d <= 3; d++) {
				const int64_t c = coarse + d < 0 ? 0 : coarse + d;
				const float s = similarity(in, in_frames, channels, natural, c, Hs, 1);
				if (s > best_s) {
					best_s = s;
					best = c;
				}
			}
			pos = best;
		}
		prev = pos;
		for (uint32_t c = 0; c < channels; c++)
			for (uint32_t n = 0; n < N; n++) {
				const int64_t i = pos + n;
				// The first grain has no predecessor to cross-fade with: full weight on its first half.
				const float w = (k == 0 && n < Hs) ? 1.0f : g_win[n];
				const float x = (i >= 0 && i < in_frames) ? (float)in[i * channels + c] : 0.0f;
				g_acc[c][n] += w * x;
			}
		for (uint32_t n = 0; n < Hs && opos + n < out_frames; n++)
			for (uint32_t c = 0; c < channels; c++) {
				const float v = g_acc[c][n];
				out[(opos + n) * channels + c] = (int16_t)(v > 32767.0f ? 32767 : (v < -32768.0f ? -32768 : lrintf(v)));
			}
		for (uint32_t c = 0; c < channels; c++) {
			memmove(g_acc[c], g_acc[c] + Hs, (N - Hs) * sizeof(float));
			memset(g_acc[c] + (N - Hs), 0, Hs * sizeof(float));
		}
	}
	return out_frames;
}

// --- Pitch ----------------------------------------------------------------------------------------

uint32_t cc_pitch_out_frames(uint32_t in_frames, float semitones)
{
	const double r = pow(2.0, semitones / 12.0);
	return (uint32_t)((double)in_frames / r);
}

uint32_t cc_resample_pitch(const int16_t *in, uint32_t in_frames, uint32_t channels, float semitones, int16_t *out,
	uint32_t out_cap_frames)
{
	if (!in || !out || in_frames < 2 || channels < 1 || channels > 2)
		return 0;
	const double r = pow(2.0, semitones / 12.0);
	uint32_t n = cc_pitch_out_frames(in_frames, semitones);
	if (n > out_cap_frames)
		n = out_cap_frames;
	for (uint32_t i = 0; i < n; i++) {
		const double pos = i * r;
		const int64_t i1 = (int64_t)pos;
		const float t = (float)(pos - (double)i1);
		for (uint32_t c = 0; c < channels; c++) {
#define CC_AT(j) ((j) < 0 ? (float)in[c] : ((j) >= (int64_t)in_frames ? (float)in[(in_frames - 1) * channels + c] : (float)in[(j) * channels + c]))
			const float y0 = CC_AT(i1 - 1), y1 = CC_AT(i1), y2 = CC_AT(i1 + 1), y3 = CC_AT(i1 + 2);
#undef CC_AT
			// Cubic Hermite (Catmull-Rom).
			const float c1 = 0.5f * (y2 - y0);
			const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
			const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
			const float v = ((c3 * t + c2) * t + c1) * t + y1;
			out[i * channels + c] = (int16_t)(v > 32767.0f ? 32767 : (v < -32768.0f ? -32768 : lrintf(v)));
		}
	}
	return n;
}

// --- Lab --------------------------------------------------------------------------------------------

void cc_lab_init(cc_chop_lab_t *lab, int16_t *work, uint32_t work_cap_samples)
{
	memset(lab, 0, sizeof *lab);
	lab->work = work;
	lab->work_cap_frames = work_cap_samples / 2; // room for stereo
}

void cc_lab_set_source(cc_chop_lab_t *lab, const int16_t *src, uint32_t frames, uint32_t channels, uint32_t rate,
	const char *name)
{
	lab->src = src;
	lab->src_frames = frames;
	lab->channels = channels;
	lab->rate = rate;
	size_t i = 0;
	for (; name && name[i] && i + 1 < sizeof lab->name; i++)
		lab->name[i] = name[i];
	lab->name[i] = 0;
	lab->start = 0;
	lab->end = frames;
	lab->pitch = 0;
	lab->loop = false;
	lab->slice_count = 0;
	lab->selected = 0;
	lab->work_valid = false;
	lab->target_bpm = 0.0f;
	lab->source_bpm = cc_chop_loop_bpm(frames, rate);
}

void cc_lab_set_region(cc_chop_lab_t *lab, uint32_t start, uint32_t end)
{
	if (end > lab->src_frames)
		end = lab->src_frames;
	if (start >= end)
		start = end > 1 ? end - 1 : 0;
	lab->start = start;
	lab->end = end;
	lab->work_valid = false;
}

void cc_lab_nudge(cc_chop_lab_t *lab, bool end_marker, float seconds)
{
	const int64_t d = (int64_t)llroundf(seconds * (float)lab->rate);
	int64_t s = lab->start, e = lab->end;
	if (end_marker)
		e += d;
	else
		s += d;
	if (s < 0)
		s = 0;
	if (e > lab->src_frames)
		e = lab->src_frames;
	const int64_t min_len = lab->rate / 100 > 1 ? lab->rate / 100 : 1; // 10 ms
	if (e - s < min_len) {
		if (end_marker)
			e = s + min_len;
		else
			s = e - min_len;
	}
	if (s < 0)
		s = 0;
	if (e > lab->src_frames)
		e = lab->src_frames;
	cc_lab_set_region(lab, (uint32_t)s, (uint32_t)e);
}

void cc_lab_set_pitch(cc_chop_lab_t *lab, int32_t semitones)
{
	lab->pitch = semitones < -24 ? -24 : (semitones > 24 ? 24 : semitones);
}

void cc_lab_set_loop(cc_chop_lab_t *lab, bool loop)
{
	lab->loop = loop;
}

uint32_t cc_lab_chop_transients(cc_chop_lab_t *lab, float sensitivity)
{
	lab->slice_count = 0;
	if (!lab->src || lab->end <= lab->start)
		return 0;
	const int16_t *p = lab->src + (size_t)lab->start * lab->channels;
	const uint32_t n = cc_chop_transients(p, lab->end - lab->start, lab->channels, lab->rate, sensitivity, lab->slices,
		CC_CHOP_MAX_SLICES);
	for (uint32_t i = 0; i < n; i++)
		lab->slices[i] += lab->start;
	// The region start is always a slice boundary.
	if (n == 0 || lab->slices[0] > lab->start + lab->rate / 100) {
		const uint32_t m = n < CC_CHOP_MAX_SLICES ? n : CC_CHOP_MAX_SLICES - 1;
		memmove(lab->slices + 1, lab->slices, m * sizeof lab->slices[0]);
		lab->slices[0] = lab->start;
		lab->slice_count = m + 1;
	} else {
		lab->slices[0] = lab->start;
		lab->slice_count = n;
	}
	lab->selected = 0;
	return lab->slice_count;
}

uint32_t cc_lab_chop_grid(cc_chop_lab_t *lab, float bpm, uint32_t division, bool snap)
{
	lab->slice_count = 0;
	if (!lab->src || lab->end <= lab->start)
		return 0;
	if (bpm <= 0.0f)
		bpm = lab->source_bpm > 0.0f ? lab->source_bpm : cc_chop_loop_bpm(lab->end - lab->start, lab->rate);
	static uint32_t transients[256];
	uint32_t tn = 0;
	if (snap) {
		tn = cc_chop_transients(lab->src + (size_t)lab->start * lab->channels, lab->end - lab->start, lab->channels,
			lab->rate, 0.5f, transients, 256);
		for (uint32_t i = 0; i < tn; i++)
			transients[i] += lab->start;
	}
	const double step = (double)lab->rate * 60.0 / bpm * 4.0 / (double)(division ? division : 16);
	lab->slice_count = cc_chop_grid(lab->start, lab->end, lab->rate, bpm, division ? division : 16, transients, tn,
		(uint32_t)(step / 4.0), lab->slices, CC_CHOP_MAX_SLICES);
	lab->selected = 0;
	return lab->slice_count;
}

bool cc_lab_select_slice(cc_chop_lab_t *lab, uint32_t index)
{
	if (!lab->slice_count)
		return false;
	index %= lab->slice_count;
	lab->selected = index;
	// The slice list is kept even when the markers move onto one slice.
	const uint32_t a = lab->slices[index];
	uint32_t b = index + 1 < lab->slice_count ? lab->slices[index + 1] : lab->end;
	if (b <= a)
		b = lab->src_frames;
	lab->start = a;
	lab->end = b > lab->src_frames ? lab->src_frames : b;
	lab->work_valid = false;
	return true;
}

bool cc_lab_stretch(cc_chop_lab_t *lab, float target_bpm)
{
	lab->work_valid = false;
	lab->target_bpm = target_bpm;
	if (!lab->src || lab->end <= lab->start || !lab->work || !(target_bpm >= 40.0f && target_bpm <= 300.0f))
		return false;
	const uint32_t frames = lab->end - lab->start;
	float src_bpm = lab->source_bpm;
	if (!(src_bpm > 0.0f))
		src_bpm = cc_chop_loop_bpm(frames, lab->rate);
	const float ratio = src_bpm / target_bpm;
	const uint32_t need = cc_stretch_out_frames(frames, ratio);
	if (need == 0 || need > lab->work_cap_frames * 2 / lab->channels)
		return false;
	lab->work_frames = cc_stretch_wsola(lab->src + (size_t)lab->start * lab->channels, frames, lab->channels, lab->rate,
		ratio, lab->work, need);
	lab->work_valid = lab->work_frames > 0;
	return lab->work_valid;
}

const int16_t *cc_lab_region(const cc_chop_lab_t *lab, uint32_t *frames)
{
	if (lab->work_valid) {
		*frames = lab->work_frames;
		return lab->work;
	}
	*frames = lab->end > lab->start ? lab->end - lab->start : 0;
	return lab->src ? lab->src + (size_t)lab->start * lab->channels : NULL;
}

bool cc_lab_export(cc_chop_lab_t *lab, uint32_t slot, bool from_worker)
{
	return cc_lab_export_ex(lab, slot, from_worker, NULL, NULL, 0);
}

bool cc_lab_export_ex(cc_chop_lab_t *lab, uint32_t slot, bool from_worker, const char *cache_name, char *cache_path,
	size_t cache_path_size)
{
	if (cache_path && cache_path_size)
		cache_path[0] = 0;
	uint32_t frames = 0;
	const int16_t *region = cc_lab_region(lab, &frames);
	if (!region || frames < 2 || slot >= CC_SAMPLER_SLOTS)
		return false;
	const uint32_t out_frames = lab->pitch ? cc_pitch_out_frames(frames, (float)lab->pitch) : frames;
	if (out_frames < 2)
		return false;
	uint32_t ticket;
	int16_t *dst = cc_slot_reserve(out_frames, lab->channels, &ticket);
	if (!dst)
		return false;
	uint32_t n = out_frames;
	if (lab->pitch)
		n = cc_resample_pitch(region, frames, lab->channels, (float)lab->pitch, dst, out_frames);
	else
		memcpy(dst, region, (size_t)frames * lab->channels * sizeof(int16_t));
	if (cache_name) {
		// Remote / freshly ripped source: keep a local copy the project can refer to (peer_media.h).
		// Written from the reservation before it goes live, so nothing can replace it meanwhile.
		char path[CC_PATH_MAX];
		if (cc_clip_cache_write(cache_name, dst, n, lab->channels, lab->rate, path, sizeof path)) {
			cc_slot_set_source(ticket, path);
			if (cache_path)
				cc_str_copy(cache_path, cache_path_size, path);
		}
	}
	if (from_worker)
		return cc_slot_commit_deferred(slot, ticket, n, lab->channels, lab->rate, 60);
	return cc_slot_commit(slot, ticket, n, lab->channels, lab->rate, 60) != NULL;
}

bool cc_lab_assign(cc_song_t *song, uint32_t track, uint32_t slot, bool loop)
{
	if (!song || track >= CC_DRUMKIT_TRACKS || slot >= CC_SAMPLER_SLOTS)
		return false;
	cc_track_t *t = &song->tracks[track];
	t->kit = CC_KIT_USER_WAV;
	t->sample_slot = (uint8_t)slot;
	// USER WAV parameter meanings (audio/dsp_drumkit.h): centred tuning, play to the end marker,
	// from the start, loop above 0.75.
	t->params[CC_DP_TUNING] = 0.5f;
	t->params[CC_DP_DECAY] = 1.0f;
	t->params[CC_DP_START] = 0.0f;
	t->params[CC_DP_VARIANT] = 1.0f;
	t->params[CC_DP_HYBRID] = loop ? 1.0f : 0.0f;
	if (t->params[CC_DP_LEVEL] < 0.05f)
		t->params[CC_DP_LEVEL] = 0.8f;
	return true;
}

uint32_t cc_lab_waveform(const cc_chop_lab_t *lab, bool whole_source, float *mins, float *maxs, uint32_t columns)
{
	if (!lab->src || !columns)
		return 0;
	const uint32_t a = whole_source ? 0 : lab->start;
	const uint32_t b = whole_source ? lab->src_frames : lab->end;
	if (b <= a)
		return 0;
	const double per = (double)(b - a) / columns;
	for (uint32_t c = 0; c < columns; c++) {
		uint32_t i0 = a + (uint32_t)(per * c), i1 = a + (uint32_t)(per * (c + 1));
		if (i1 <= i0)
			i1 = i0 + 1;
		if (i1 > b)
			i1 = b;
		int32_t lo = 32767, hi = -32768;
		// Long columns are sampled (at most ~256 reads each) so a 60 s source draws in a frame.
		// Odd stride: an even one would read only every other sample of a high-frequency signal and
		// draw one side of the waveform.
		const uint32_t stride = ((i1 - i0) / 256) | 1u;
		for (uint32_t i = i0; i < i1; i += stride)
			for (uint32_t ch = 0; ch < lab->channels; ch++) {
				const int32_t v = lab->src[(size_t)i * lab->channels + ch];
				if (v < lo)
					lo = v;
				if (v > hi)
					hi = v;
			}
		mins[c] = lo / 32768.0f;
		maxs[c] = hi / 32768.0f;
	}
	return columns;
}
