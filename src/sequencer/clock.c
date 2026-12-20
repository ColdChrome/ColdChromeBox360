// ColdChromeBox360 - 960 PPQN clock, groove engine and sequencer (seq_theory).
//
// Runs inside the Core 1 audio render. Shape of one cc_sequencer_process() call:
//   1. work out the exact tick span of the block (integer tick + numerator, no float drift);
//   2. schedule every 16th step whose grid time is within one step of the block's end: resolve
//      where that step sits in the song (pattern loop or chain block), run the energy gate, apply
//      swing, expand chords/ratchets/flams, and insert the results into a small sorted queue;
//   3. emit the queued events that fall inside the block, converting tick -> sample offset with
//      the same exact rational arithmetic, dropping muted/stuttered ones on the way out.
// Scheduling one step ahead is what lets swing move notes EARLY (Pushed, Dilla) without missing
// them, and keeping events in ticks until emission is what makes tempo changes seamless.
//
// Real-time: no allocation, no locks, no I/O; every loop is bounded by a constant (tracks,
// pattern length, queue capacity, a per-call step cap).
#include "clock.h"

#include <string.h>

#include "pattern.h"
#include "theory.h"

enum {
	LOOKAHEAD_TICKS = CC_TICKS_PER_STEP, // schedule a step this long before its grid time
	MAX_EARLY = 200,                     // earliest any offset may pull a note (< LOOKAHEAD_TICKS)
	MAX_LATE = 180,
	FLAM_TICKS = 18,                     // grace note before the main hit (~9 ms at 126 BPM)
	CHUNK_FRAMES = 256,                  // internal slice so the queue never sees more than ~2 steps
	STEPS_PER_CHUNK_MAX = 64,
	STUTTER_GRID = CC_TICKS_PER_STEP / 2, // 1/32 note
};

// --- Tempo maths ----------------------------------------------------------------------------

static uint32_t bpm_milli(float bpm)
{
	if (!(bpm >= 20.0f)) // also NaN
		bpm = 20.0f;
	if (bpm > 400.0f)
		bpm = 400.0f;
	return (uint32_t)(bpm * 1000.0f + 0.5f);
}

static inline uint64_t den_of(uint32_t sample_rate)
{
	return (uint64_t)sample_rate * 60000u;
}

static inline uint64_t inc_of(float bpm)
{
	return (uint64_t)bpm_milli(bpm) * CC_PPQN;
}

double cc_samples_per_tick(float bpm, uint32_t sample_rate)
{
	return (double)sample_rate * 60.0 / ((double)bpm * CC_PPQN);
}

uint64_t cc_seq_tick_to_sample(uint64_t tick, float bpm, uint32_t sample_rate)
{
	const uint64_t inc = inc_of(bpm), den = den_of(sample_rate ? sample_rate : 48000);
	// First sample k with k * inc >= tick * den. Split the product so a day of ticks still fits.
	const uint64_t q = tick / inc, r = tick % inc;
	return q * den + (r * den + inc - 1) / inc;
}

uint32_t cc_seq_drum_gate_ticks(uint32_t track)
{
	switch (track) {
	case CC_TRACK_CHAT: return CC_TICKS_PER_STEP / 2;
	case CC_TRACK_OHAT: return CC_TICKS_PER_STEP * 2;
	default: return CC_TICKS_PER_STEP;
	}
}

// --- Swing ----------------------------------------------------------------------------------

static inline int32_t amount_pm(float a)
{
	if (!(a > 0.0f))
		return 500;
	if (a > 1.0f)
		a = 1.0f;
	return (int32_t)(a * 1000.0f + 0.5f);
}

// Roger Linn's even-16th delay: (amount - 50%) of an 8th note, i.e. x 480 ticks; rounded.
static inline int32_t linn_delay(int32_t pm)
{
	const int32_t d = (pm - 500) * 2 * CC_TICKS_PER_STEP;
	return d >= 0 ? (d + 500) / 1000 : -((-d + 500) / 1000);
}

static int32_t dilla_knot(uint64_t seed, uint32_t k)
{
	return (int32_t)(cc_hash64(seed, 0xD21F700000000ull + k) % 17u) - 8; // +-8 ticks
}

// Slow drift shared by every track (the whole band leans ahead/behind together), linear between
// one random knot per bar: correlated from 16th to 16th, different every bar.
static int32_t dilla_drift(uint64_t seed, uint32_t bar, uint32_t step)
{
	const int32_t a = dilla_knot(seed, bar), b = dilla_knot(seed, bar + 1);
	return a + (b - a) * (int32_t)(step & 15) / 16;
}

int32_t cc_swing_offset_ticks(const cc_song_t *song, uint32_t track, uint32_t step, uint32_t bar)
{
	static const int16_t k_mpc_pm[5] = { 540, 580, 620, 660, 710 };
	const bool odd = step & 1;
	int32_t off = 0;
	switch (song->swing_profile) {
	case CC_SWING_MPC_54:
	case CC_SWING_MPC_58:
	case CC_SWING_MPC_62:
	case CC_SWING_MPC_66:
	case CC_SWING_MPC_71:
		off = odd ? linn_delay(k_mpc_pm[song->swing_profile - CC_SWING_MPC_54]) : 0;
		break;
	case CC_SWING_MPC_CUSTOM: {
		int32_t pm = amount_pm(song->swing_amount);
		pm = pm < 500 ? 500 : pm > 750 ? 750 : pm;
		off = odd ? linn_delay(pm) : 0;
		break;
	}
	case CC_SWING_SP1200:
		// 58% delay, then snapped to the SP-1200's 96 PPQN grid (10 of our ticks): 38.4 -> 40.
		off = odd ? (linn_delay(580) + 5) / 10 * 10 : 0;
		break;
	case CC_SWING_DILLA: {
		static const int8_t k_micro[CC_TRACKS] = { 10, -7, -5, -9, -6, 7, 3, -3 }; // kick late, snare/hats early
		const uint32_t t = track < CC_TRACKS ? track : 0;
		const int32_t base = odd ? 24 : 0;                                          // a loose ~55% lilt
		const int32_t per_track = (int32_t)(cc_hash64(song->seed, 0xD11A00u + t) % 7u) - 3;
		const int32_t per_hit =
			(int32_t)(cc_hash64(song->seed ^ ((uint64_t)bar * 0x9E3779B97F4A7C15ull), 0xD11A10000ull | (t << 8) | step)
				% 7u)
			- 3;
		off = base + k_micro[t] + per_track + per_hit + dilla_drift(song->seed, bar, step);
		break;
	}
	case CC_SWING_PUSHED: {
		// Odd 16ths early by (50% - amount). An amount above 50% is read mirrored (58 -> 42).
		int32_t pm = amount_pm(song->swing_amount);
		if (pm > 500)
			pm = 1000 - pm;
		pm = pm < 400 ? 400 : pm;
		off = odd ? linn_delay(pm) : 0;
		break;
	}
	default:
		break;
	}
	return off < -MAX_EARLY ? -MAX_EARLY : off > MAX_LATE ? MAX_LATE : off;
}

// --- Lifecycle ------------------------------------------------------------------------------

static void loc_clear(cc_sequencer_t *seq)
{
	for (uint32_t i = 0; i < CC_SEQ_LOC_RING; i++)
		seq->loc[i].step = UINT64_MAX;
}

void cc_sequencer_init(cc_sequencer_t *seq, uint32_t sample_rate)
{
	memset(seq, 0, sizeof *seq);
	seq->sample_rate = sample_rate ? sample_rate : 48000;
	seq->den = den_of(seq->sample_rate);
	seq->inc = inc_of(120.0f);
	seq->samples_per_tick = cc_samples_per_tick(120.0f, seq->sample_rate);
	seq->last_current = 0xFF;
	seq->pos.filter = 1.0f;
	loc_clear(seq);
}

static void reset_transport(cc_sequencer_t *seq)
{
	const uint8_t mode = seq->pos.mode;
	memset(&seq->pos, 0, sizeof seq->pos);
	seq->pos.mode = mode;
	seq->pos.filter = 1.0f;
	seq->frac = 0;
	seq->tick_phase = 0.0;
	seq->next_step = 0;
	seq->pending_count = 0;
	seq->prev_chord_count = 0;
	seq->stutter_code = 0;
	seq->stutter_mask = 0;
	seq->bar_in_block = 0;
	seq->sched_step = 0;
	seq->sched_step_in_block = 0;
	seq->chain_bar_base = 0;
	seq->block_start_step = 0;
	seq->last_current = 0xFF;
	seq->need_base = 0;
	loc_clear(seq);
}

void cc_sequencer_play(cc_sequencer_t *seq, cc_play_mode_t mode, uint32_t start)
{
	if (mode != CC_PLAY_PATTERN && mode != CC_PLAY_SONG) {
		cc_sequencer_stop(seq);
		return;
	}
	seq->pos.mode = (uint8_t)mode;
	reset_transport(seq);
	seq->pos.playing = true;
	if (mode == CC_PLAY_PATTERN) {
		seq->sched_pattern = (uint8_t)(start < CC_PATTERN_SLOTS ? start : 0);
		seq->pos.pattern = seq->sched_pattern;
	} else {
		seq->sched_block = (uint16_t)(start < CC_CHAIN_MAX ? start : 0);
		seq->pos.chain_block = seq->sched_block;
		seq->need_base = 1;
		seq->sched_pattern = 0xFF; // empty chain fallback: follow song->current_pattern
	}
}

void cc_sequencer_stop(cc_sequencer_t *seq)
{
	seq->pos.mode = CC_PLAY_STOPPED;
	reset_transport(seq); // stop returns to the top, like the MPC
}

void cc_sequencer_set_live(cc_sequencer_t *seq, const cc_live_t *live)
{
	seq->live = *live;
}

bool cc_clock_init(void)
{
	return true;
}

// --- Scheduling -----------------------------------------------------------------------------

static bool pending_push(cc_sequencer_t *seq, const cc_seq_pending_t *ev)
{
	if (seq->pending_count >= CC_SEQ_PENDING_MAX)
		return false; // cannot happen with the chunking above; drop rather than overrun
	uint32_t i = seq->pending_count++;
	while (i > 0) {
		const cc_seq_pending_t *p = &seq->pending[i - 1];
		if (p->tick < ev->tick || (p->tick == ev->tick && p->track <= ev->track))
			break;
		seq->pending[i] = *p;
		i--;
	}
	seq->pending[i] = *ev;
	return true;
}

static inline uint32_t clamp_bars(uint8_t bars)
{
	return bars < 1 ? 1 : bars > 16 ? 16 : bars;
}

static inline uint32_t chain_len(const cc_song_t *song)
{
	return song->chain_length < CC_CHAIN_MAX ? song->chain_length : CC_CHAIN_MAX;
}

static void next_block(cc_sequencer_t *seq, const cc_song_t *song, uint64_t next_abs_step)
{
	const uint32_t n = chain_len(song);
	seq->chain_bar_base += clamp_bars(song->chain[seq->sched_block].bars);
	seq->sched_block++;
	seq->sched_step_in_block = 0;
	seq->block_start_step = next_abs_step;
	if (seq->sched_block >= n) { // end of the arrangement: loop to the first block
		seq->sched_block = 0;
		seq->chain_bar_base = 0;
	}
}

static void resolve_step(cc_sequencer_t *seq, const cc_song_t *song, uint64_t s, cc_seq_loc_t *L)
{
	memset(L, 0, sizeof *L);
	L->step = s;
	L->mode = seq->pos.mode;
	const uint32_t n = chain_len(song);
	if (seq->pos.mode == CC_PLAY_SONG && n > 0) {
		if (seq->need_base || seq->sched_block >= n) {
			if (seq->sched_block >= n)
				seq->sched_block = 0;
			seq->chain_bar_base = 0;
			for (uint32_t i = 0; i < seq->sched_block; i++)
				seq->chain_bar_base += clamp_bars(song->chain[i].bars);
			seq->sched_step_in_block = 0;
			seq->block_start_step = s;
			seq->need_base = 0;
		}
		// The UI may shorten the block under the playhead: move on instead of overrunning.
		if (seq->sched_step_in_block >= clamp_bars(song->chain[seq->sched_block].bars) * CC_STEPS_PER_BAR)
			next_block(seq, song, s);
		const cc_chain_block_t *blk = &song->chain[seq->sched_block];
		const uint32_t bsteps = clamp_bars(blk->bars) * CC_STEPS_PER_BAR;
		const uint32_t slot = blk->pattern < CC_PATTERN_SLOTS ? blk->pattern : 0;
		const uint32_t len = cc_pattern_length(&song->patterns[slot]);
		L->pattern = (uint8_t)slot;
		L->step_in_pattern = (uint8_t)(seq->sched_step_in_block % len);
		L->chain_block = seq->sched_block;
		L->bar_in_block = (uint16_t)(seq->sched_step_in_block / CC_STEPS_PER_BAR);
		L->bar = seq->chain_bar_base + L->bar_in_block;
		L->mute_mask = blk->mute_mask;
		L->block_start_step = seq->block_start_step;
		L->block_steps = bsteps;
		L->e0 = blk->energy_start;
		L->e1 = blk->energy_end;
		L->f0 = blk->filter_start;
		L->f1 = blk->filter_end;
		if (++seq->sched_step_in_block >= bsteps)
			next_block(seq, song, s + 1);
		return;
	}
	// Pattern mode (also song mode with an empty chain).
	if (seq->last_current == 0xFF) {
		seq->last_current = song->current_pattern;
		if (seq->sched_pattern >= CC_PATTERN_SLOTS)
			seq->sched_pattern = song->current_pattern < CC_PATTERN_SLOTS ? song->current_pattern : 0;
	} else if ((s % CC_STEPS_PER_BAR) == 0 && song->current_pattern != seq->last_current) {
		seq->last_current = song->current_pattern;
		if (song->current_pattern < CC_PATTERN_SLOTS) {
			seq->sched_pattern = song->current_pattern; // queued change lands on the bar line
			seq->sched_step = 0;
		}
	}
	const uint32_t slot = seq->sched_pattern < CC_PATTERN_SLOTS ? seq->sched_pattern : 0;
	const uint32_t len = cc_pattern_length(&song->patterns[slot]);
	if (seq->sched_step >= len)
		seq->sched_step = 0;
	L->pattern = (uint8_t)slot;
	L->step_in_pattern = seq->sched_step;
	L->bar = (uint32_t)(s / CC_STEPS_PER_BAR);
	seq->sched_step = (uint8_t)((seq->sched_step + 1) % len);
}

static float lerpf(float a, float b, float t)
{
	return a + (b - a) * t;
}

static float clamp01(float x)
{
	return !(x > 0.0f) ? 0.0f : x > 1.0f ? 1.0f : x;
}

// Energy for a step: chain automation in song mode (ramped across the block), the slider otherwise.
static float loc_energy_at(const cc_seq_loc_t *L, const cc_song_t *song, uint64_t tick)
{
	if (!L->block_steps)
		return clamp01(song->energy);
	const uint64_t start = L->block_start_step * CC_TICKS_PER_STEP;
	const float t = tick <= start ? 0.0f : (float)(tick - start) / (float)(L->block_steps * CC_TICKS_PER_STEP);
	return clamp01(lerpf(L->e0, L->e1, t > 1.0f ? 1.0f : t));
}

static float loc_filter_at(const cc_seq_loc_t *L, const cc_song_t *song, uint64_t tick)
{
	float f = 1.0f;
	if (L->block_steps) {
		const uint64_t start = L->block_start_step * CC_TICKS_PER_STEP;
		const float t = tick <= start ? 0.0f : (float)(tick - start) / (float)(L->block_steps * CC_TICKS_PER_STEP);
		f = clamp01(lerpf(L->f0, L->f1, t > 1.0f ? 1.0f : t));
	}
	return f * clamp01(song->master_filter);
}

static void push_note(cc_sequencer_t *seq, int64_t tick, uint32_t gate, uint32_t track, uint8_t note, uint8_t vel,
	uint8_t flags, const uint8_t *chord, uint32_t chord_count, bool stutter)
{
	cc_seq_pending_t ev;
	memset(&ev, 0, sizeof ev);
	ev.tick = tick;
	ev.gate_ticks = gate ? gate : 1;
	ev.track = (uint8_t)track;
	ev.note = note;
	ev.velocity = vel ? vel : 1;
	ev.flags = flags;
	ev.stutter = stutter;
	if (chord && chord_count) {
		ev.chord_count = (uint8_t)(chord_count > CC_CHORD_NOTES_MAX ? CC_CHORD_NOTES_MAX : chord_count);
		memcpy(ev.chord_notes, chord, ev.chord_count);
	}
	pending_push(seq, &ev);
}

static void schedule_drum(cc_sequencer_t *seq, const cc_song_t *song, cc_seq_loc_t *L, const cc_step_t *st,
	uint32_t t, float energy, int64_t base)
{
	uint8_t v = st->velocity, rat = 0;
	const bool hit = seq->live.fill ? cc_theory_fill_hit(song, t, L->step_in_pattern, L->bar, true, &v, &rat)
	                                : cc_theory_step_gate(song, t, L->step_in_pattern, L->bar, energy, &v, &rat);
	if (!hit)
		return;
	uint8_t flags = 0;
	if (st->velocity) {
		const uint8_t prog = st->chord > 3 ? 3 : st->chord; // drum tracks: programmed ratchet count
		rat = prog > rat ? prog : rat;
		flags = st->flags & (CC_STEP_ACCENT | CC_STEP_FLAM);
	}
	if (rat > 3)
		rat = 3;
	if (flags & CC_STEP_ACCENT)
		v = (uint8_t)(v + 16 > 127 ? 127 : v + 16);
	const uint8_t note = cc_theory_note(song, t, st->pitch);
	const int64_t T = base + cc_swing_offset_ticks(song, t, L->step_in_pattern, L->bar);
	const uint32_t hits = 1u + rat;
	const uint32_t spacing = CC_TICKS_PER_STEP / hits; // 1/32, 1/16 triplet (1/48), 1/64
	uint32_t gate = cc_seq_drum_gate_ticks(t);
	if (hits > 1 && gate > spacing)
		gate = spacing;
	if (flags & CC_STEP_FLAM)
		push_note(seq, T - FLAM_TICKS, FLAM_TICKS, t, note, (uint8_t)(v * 11 / 20), CC_STEP_FLAM, NULL, 0, false);
	for (uint32_t i = 0; i < hits; i++) {
		// Rolls settle a touch below the lead hit so they read as a roll, not a flam of accents.
		const uint8_t vi = i ? (uint8_t)(v * 13 / 16) : v;
		push_note(seq, T + (int64_t)(i * spacing), gate, t, note, vi ? vi : 1,
			(uint8_t)(i ? flags & ~(CC_STEP_ACCENT | CC_STEP_FLAM) : flags & ~CC_STEP_FLAM), NULL, 0, false);
	}
	L->drum_vel[t] = v;
	L->drum_note[t] = note;
}

static void schedule_melodic(cc_sequencer_t *seq, const cc_song_t *song, const cc_seq_loc_t *L,
	const cc_pattern_t *pat, uint32_t len, uint32_t t, float energy, int64_t base)
{
	const uint32_t sip = L->step_in_pattern;
	const cc_step_t *st = &pat->steps[t][sip];
	if (!st->velocity)
		return;
	// A tie continues the previous note: no event (the earlier event's gate already covers it).
	if ((st->flags & CC_STEP_TIE) && pat->steps[t][(sip + len - 1) % len].velocity)
		return;
	uint8_t v = st->velocity, rat = 0;
	if (!cc_theory_step_gate(song, t, sip, L->bar, energy, &v, &rat))
		return;
	if (st->flags & CC_STEP_ACCENT)
		v = (uint8_t)(v + 16 > 127 ? 127 : v + 16);

	// Look ahead (within the pattern, wrapping) for the tie chain and the next note.
	uint32_t ties = 0, d_next = len;
	bool chain = true;
	for (uint32_t k = 1; k < len; k++) {
		const cc_step_t *ns = &pat->steps[t][(sip + k) % len];
		if (!ns->velocity) {
			chain = false;
			continue;
		}
		if ((ns->flags & CC_STEP_TIE) && chain) {
			ties++;
			continue;
		}
		d_next = k;
		break;
	}
	const uint32_t held = 1 + ties;
	const bool next_slides =
		d_next == held && d_next < len && (pat->steps[t][(sip + d_next) % len].flags & CC_STEP_SLIDE);
	const uint32_t step_t = CC_TICKS_PER_STEP;
	const uint32_t held_t = held * step_t - 12; // a hair short so a retrigger is always clean
	const uint32_t to_next = (d_next < 16 ? d_next : 16) * step_t - 12;
	uint32_t gate;
	switch (t) {
	case CC_TRACK_BASS:
		if (song->genre == CC_GENRE_TRAP || song->tracks[CC_TRACK_BASS].kit == CC_KIT_808)
			gate = (d_next < 8 ? d_next : 8) * step_t - 12; // long 808 boom until the next note
		else
			gate = ties ? held_t : step_t * 55 / 100;
		break;
	case CC_TRACK_CHORD:
		if (song->genre == CC_GENRE_LOFI_HIPHOP || song->genre == CC_GENRE_TRAP)
			gate = to_next; // pads / keys ring until the next chord
		else if (song->genre == CC_GENRE_MINIMAL_HOUSE)
			gate = ties ? held_t : step_t * 40 / 100; // short cold stabs
		else
			gate = ties ? held_t : step_t * 62 / 100; // filter-disco stabs
		break;
	default:
		gate = ties ? held_t : (d_next == 1 ? step_t * 3 / 4 : step_t * 85 / 100);
		break;
	}
	if (next_slides)
		gate = held * step_t + 24; // overlap the next note so the mono synth glides
	const uint8_t flags =
		(uint8_t)((st->flags & (CC_STEP_ACCENT | CC_STEP_SLIDE)) | (ties ? CC_STEP_TIE : 0));
	const int64_t T = base + cc_swing_offset_ticks(song, t, sip, L->bar);
	if (t == CC_TRACK_CHORD) {
		const uint8_t root = cc_theory_note(song, t, st->pitch);
		const cc_chord_quality_t q = st->chord < CC_CHORD_COUNT
			? (cc_chord_quality_t)st->chord
			: cc_theory_diatonic_quality((cc_scale_t)song->scale, st->pitch, true);
		uint8_t notes[CC_CHORD_NOTES_MAX];
		const uint32_t n = cc_theory_chord(root, q, seq->prev_chord, seq->prev_chord_count, notes, CC_CHORD_NOTES_MAX);
		memcpy(seq->prev_chord, notes, n);
		seq->prev_chord_count = (uint8_t)n;
		push_note(seq, T, gate, t, notes[0], v, flags, notes, n, false);
	} else {
		push_note(seq, T, gate, t, cc_theory_note(song, t, st->pitch), v, flags, NULL, 0, false);
	}
}

static void schedule_step(cc_sequencer_t *seq, const cc_song_t *song, uint64_t s)
{
	cc_seq_loc_t *L = &seq->loc[s % CC_SEQ_LOC_RING];
	resolve_step(seq, song, s, L);
	const cc_pattern_t *pat = &song->patterns[L->pattern];
	const uint32_t len = cc_pattern_length(pat);
	const int64_t base = (int64_t)(s * CC_TICKS_PER_STEP);
	const float energy = loc_energy_at(L, song, s * CC_TICKS_PER_STEP);
	for (uint32_t t = 0; t < CC_TRACKS; t++) {
		if ((L->mute_mask >> t) & 1)
			continue;
		if (t < CC_SEQ_DRUM_TRACKS)
			schedule_drum(seq, song, L, &pat->steps[t][L->step_in_pattern], t, energy, base);
		else
			schedule_melodic(seq, song, L, pat, len, t, energy, base);
	}
}

// --- Stutter (live beat repeat) -------------------------------------------------------------

static void purge_stutter_events(cc_sequencer_t *seq)
{
	uint32_t w = 0;
	for (uint32_t i = 0; i < seq->pending_count; i++)
		if (!seq->pending[i].stutter)
			seq->pending[w++] = seq->pending[i];
	seq->pending_count = w;
}

static void update_stutter(cc_sequencer_t *seq, const cc_song_t *song, uint64_t tick, uint64_t frac)
{
	const uint8_t code = seq->live.stutter > 4 ? 4 : seq->live.stutter;
	if (code == seq->stutter_code)
		return;
	purge_stutter_events(seq);
	seq->stutter_code = code;
	if (!code)
		return;
	// The repeat starts on the next 1/32 line and loops the drum hits of the step under the
	// playhead (or the most recent step that had any).
	const uint64_t now = tick + (frac ? 1 : 0);
	seq->stutter_start = (int64_t)((now + STUTTER_GRID - 1) / STUTTER_GRID * STUTTER_GRID);
	seq->stutter_next = seq->stutter_start;
	seq->stutter_len = (uint32_t)code * STUTTER_GRID;
	seq->stutter_mask = 0;
	const uint64_t cur = tick / CC_TICKS_PER_STEP;
	for (uint32_t back = 0; back < CC_SEQ_LOC_RING / 2 && back <= cur && !seq->stutter_mask; back++) {
		const cc_seq_loc_t *L = &seq->loc[(cur - back) % CC_SEQ_LOC_RING];
		if (L->step != cur - back)
			continue;
		for (uint32_t t = 0; t < CC_SEQ_DRUM_TRACKS; t++)
			if (L->drum_vel[t]) {
				seq->stutter_mask |= (uint8_t)(1u << t);
				seq->stutter_vel[t] = L->drum_vel[t];
				seq->stutter_note[t] = L->drum_note[t];
			}
	}
	if (!seq->stutter_mask) { // nothing played yet: stutter the kick
		seq->stutter_mask = 1;
		seq->stutter_vel[0] = 110;
		seq->stutter_note[0] = cc_theory_note(song, CC_TRACK_KICK, 0);
	}
}

static void schedule_stutter(cc_sequencer_t *seq, uint64_t horizon)
{
	for (uint32_t guard = 0; seq->stutter_code && seq->stutter_next <= (int64_t)horizon && guard < 64; guard++) {
		for (uint32_t t = 0; t < CC_SEQ_DRUM_TRACKS; t++) {
			if (!((seq->stutter_mask >> t) & 1))
				continue;
			uint32_t gate = cc_seq_drum_gate_ticks(t);
			if (gate > seq->stutter_len)
				gate = seq->stutter_len;
			push_note(seq, seq->stutter_next, gate, t, seq->stutter_note[t], seq->stutter_vel[t], 0, NULL, 0, true);
		}
		seq->stutter_next += seq->stutter_len;
	}
}

// --- Process --------------------------------------------------------------------------------

static bool event_dropped(const cc_sequencer_t *seq, const cc_song_t *song, const cc_seq_pending_t *ev, bool any_solo)
{
	const uint32_t t = ev->track;
	if ((seq->live.mute_mask >> t) & 1)
		return true;
	if (song->tracks[t].mute)
		return true;
	if (any_solo && !song->tracks[t].solo)
		return true;
	if (seq->stutter_code && t < CC_SEQ_DRUM_TRACKS && !ev->stutter && ev->tick >= seq->stutter_start)
		return true; // the beat repeat replaces the drums while it is held
	return false;
}

static uint32_t process_chunk(cc_sequencer_t *seq, const cc_song_t *song, uint32_t frames, cc_seq_event_t *out,
	uint32_t max_events, uint32_t offset_base, bool any_solo)
{
	const uint64_t inc = seq->inc, den = seq->den;
	const uint64_t start_tick = seq->pos.tick, start_frac = seq->frac;
	const uint64_t total = start_frac + (uint64_t)frames * inc;
	const uint64_t end_tick = start_tick + total / den;

	update_stutter(seq, song, start_tick, start_frac);
	for (uint32_t guard = 0;
		guard < STEPS_PER_CHUNK_MAX && seq->next_step * CC_TICKS_PER_STEP <= end_tick + LOOKAHEAD_TICKS; guard++)
		schedule_step(seq, song, seq->next_step++);
	schedule_stutter(seq, end_tick);

	// Emit everything that is due by the chunk's last sample. Sample k sits at
	// start_tick + (start_frac + k*inc)/den ticks; an event at tick T plays on the first sample
	// at or after T: k = ceil(((T - start_tick)*den - start_frac) / inc), clamped to 0 when late.
	const int64_t last_x = (int64_t)((uint64_t)(frames - 1) * inc);
	uint32_t n = 0, consumed = 0;
	for (; consumed < seq->pending_count; consumed++) {
		const cc_seq_pending_t *ev = &seq->pending[consumed];
		const int64_t x = (ev->tick - (int64_t)start_tick) * (int64_t)den - (int64_t)start_frac;
		if (x > last_x)
			break; // queue is sorted: nothing later is due
		if (event_dropped(seq, song, ev, any_solo))
			continue;
		if (n >= max_events)
			break; // caller's buffer is full: the rest stay queued and play (late) next block
		cc_seq_event_t *o = &out[n++];
		memset(o, 0, sizeof *o);
		o->sample_offset = offset_base + (x <= 0 ? 0u : (uint32_t)(((uint64_t)x + inc - 1) / inc));
		o->track = ev->track;
		o->note = ev->note;
		o->velocity = ev->velocity;
		o->flags = ev->flags;
		const uint64_t g = (uint64_t)ev->gate_ticks * den / inc;
		o->gate_samples = g ? (g > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)g) : 1;
		o->chord_count = ev->chord_count;
		memcpy(o->chord_notes, ev->chord_notes, CC_CHORD_NOTES_MAX);
	}
	if (consumed) {
		seq->pending_count -= consumed;
		memmove(seq->pending, seq->pending + consumed, seq->pending_count * sizeof seq->pending[0]);
	}
	seq->pos.tick = end_tick;
	seq->frac = total % den;
	return n;
}

static void update_transport(cc_sequencer_t *seq, const cc_song_t *song)
{
	const uint64_t tick = seq->pos.tick;
	const uint64_t cur = tick / CC_TICKS_PER_STEP;
	const cc_seq_loc_t *L = &seq->loc[cur % CC_SEQ_LOC_RING];
	seq->tick_phase = (double)seq->frac / (double)seq->den;
	seq->samples_per_tick = (double)seq->den / (double)seq->inc;
	if (L->step != cur)
		return;
	seq->pos.pattern = L->pattern;
	seq->pos.step = L->step_in_pattern;
	seq->pos.chain_block = L->chain_block;
	seq->pos.bar = L->bar;
	seq->pos.block_mute_mask = L->mute_mask;
	seq->pos.energy = loc_energy_at(L, song, tick);
	seq->pos.filter = loc_filter_at(L, song, tick);
	seq->bar_in_block = L->bar_in_block;
	if (song->swing_profile == CC_SWING_DILLA) {
		seq->drift_state = L->bar;
		seq->drift = (float)dilla_drift(song->seed, L->bar, L->step_in_pattern);
	} else {
		seq->drift = 0.0f;
	}
}

uint32_t cc_sequencer_process(cc_sequencer_t *seq, const cc_song_t *song, uint32_t frames, cc_seq_event_t *out,
	uint32_t max_events)
{
	if (!seq->pos.playing || !song || !frames)
		return 0;
	if (!out)
		max_events = 0;
	// Tempo for this block. Events in the queue are in ticks, so they follow the change.
	seq->den = den_of(seq->sample_rate ? seq->sample_rate : 48000);
	seq->inc = inc_of(song->bpm);
	bool any_solo = false;
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		any_solo |= song->tracks[t].solo != 0;
	uint32_t n = 0;
	for (uint32_t done = 0; done < frames;) {
		const uint32_t chunk = frames - done < CHUNK_FRAMES ? frames - done : CHUNK_FRAMES;
		n += process_chunk(seq, song, chunk, out ? out + n : out, max_events - n, done, any_solo);
		done += chunk;
	}
	update_transport(seq, song);
	return n;
}
