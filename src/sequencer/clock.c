// Placeholder until seq_theory lands Phase 2 (keeps the tree building). Replace wholesale.
#include "clock.h"

#include <string.h>

void cc_sequencer_init(cc_sequencer_t *seq, uint32_t sample_rate)
{
	memset(seq, 0, sizeof *seq);
	seq->sample_rate = sample_rate;
}
void cc_sequencer_play(cc_sequencer_t *seq, cc_play_mode_t mode, uint32_t start)
{
	(void)start;
	seq->pos.playing = mode != CC_PLAY_STOPPED;
	seq->pos.mode = (uint8_t)mode;
}
void cc_sequencer_stop(cc_sequencer_t *seq)
{
	seq->pos.playing = false;
	seq->pos.mode = CC_PLAY_STOPPED;
}
void cc_sequencer_set_live(cc_sequencer_t *seq, const cc_live_t *live)
{
	seq->live = *live;
}
uint32_t cc_sequencer_process(cc_sequencer_t *seq, const cc_song_t *song, uint32_t frames, cc_seq_event_t *out,
	uint32_t max_events)
{
	(void)seq;
	(void)song;
	(void)frames;
	(void)out;
	(void)max_events;
	return 0;
}
int32_t cc_swing_offset_ticks(const cc_song_t *song, uint32_t track, uint32_t step, uint32_t bar)
{
	(void)song;
	(void)track;
	(void)step;
	(void)bar;
	return 0;
}
double cc_samples_per_tick(float bpm, uint32_t sample_rate)
{
	return (double)sample_rate * 60.0 / ((double)bpm * CC_PPQN);
}
bool cc_clock_init(void)
{
	return true;
}
