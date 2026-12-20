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
