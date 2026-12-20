#include "pattern.h"

#include <string.h>

const cc_track_info_t cc_track_info[CC_TRACKS] = {
	{ "01: KICK", "808", 36 },
	{ "02: SNARE", "909", 38 },
	{ "03: CLAP", "909", 39 },
	{ "04: CH.HAT", "808", 42 },
	{ "05: OH.HAT", "808", 46 },
	{ "06: BASS", "SUB", 36 },
	{ "07: CHORD", "M9", 60 },
	{ "08: LEAD", "303", 72 },
};

void cc_pattern_clear(cc_pattern_t *p, const char *name)
{
	memset(p, 0, sizeof *p);
	strncpy(p->name, name, sizeof p->name - 1);
	p->length = CC_STEPS_PER_PAGE;
}

bool cc_pattern_toggle(cc_pattern_t *p, uint32_t track, uint32_t step)
{
	if (track >= CC_TRACKS || step >= CC_STEPS_MAX)
		return false;
	cc_step_t *s = &p->steps[track][step];
	s->velocity = s->velocity ? 0 : 100;
	return s->velocity != 0;
}

void cc_pattern_load_demo(cc_pattern_t *p)
{
	cc_pattern_clear(p, "A1");
	// x = accent (127), o = normal (100), . = off; one row per track, 16 steps.
	static const char *const rows[CC_TRACKS] = {
		"x...o...x...o...", // kick: four on the floor
		"..o.......o.....", // snare
		"x.......o....o..", // clap
		"o.o.o.o.o.o.o.oo", // closed hat
		"..x...x...x...x.", // open hat off-beats
		"x..o..o.x..o.o..", // bass
		"x.....o...o.o..o", // chord stabs
		"x...o.....x.o...", // lead
	};
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		for (uint32_t s = 0; s < CC_STEPS_PER_PAGE; s++) {
			const char c = rows[t][s];
			p->steps[t][s].velocity = c == 'x' ? 127 : c == 'o' ? 100 : 0;
		}
}

uint32_t cc_pattern_length(const cc_pattern_t *p)
{
	const uint32_t len = p->length;
	if (len == 0 || len > CC_STEPS_MAX)
		return CC_STEPS_PER_PAGE;
	return (len + CC_STEPS_PER_PAGE - 1) / CC_STEPS_PER_PAGE * CC_STEPS_PER_PAGE;
}

void cc_pattern_set_length(cc_pattern_t *p, uint32_t steps)
{
	if (steps < CC_STEPS_PER_PAGE)
		steps = CC_STEPS_PER_PAGE;
	if (steps > CC_STEPS_MAX)
		steps = CC_STEPS_MAX;
	p->length = (uint8_t)((steps + CC_STEPS_PER_PAGE - 1) / CC_STEPS_PER_PAGE * CC_STEPS_PER_PAGE);
}

void cc_pattern_clear_track(cc_pattern_t *p, uint32_t track)
{
	if (track < CC_TRACKS)
		memset(p->steps[track], 0, sizeof p->steps[track]);
}

void cc_pattern_copy_bar(cc_pattern_t *p, uint32_t from_bar, uint32_t to_bar)
{
	const uint32_t bars = CC_STEPS_MAX / CC_STEPS_PER_PAGE;
	if (from_bar >= bars || to_bar >= bars || from_bar == to_bar)
		return;
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		memcpy(&p->steps[t][to_bar * CC_STEPS_PER_PAGE], &p->steps[t][from_bar * CC_STEPS_PER_PAGE],
			CC_STEPS_PER_PAGE * sizeof(cc_step_t));
}
