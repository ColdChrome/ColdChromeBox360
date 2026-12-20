// ColdChromeBox360 - synth_lead_arp (dsp_audio). Scheduled for Phase 2.
//
// Lead + arpeggiator (Up, Down, Up/Down, Random) locked to the 960 PPQN swing clock, LFO vibrato.
//
// Phase 1 fixes this module's place in the build and its entry point; the implementation lands in
// Phase 2 (docs/ROADMAP.md).
#ifndef CC_SYNTH_LEAD_ARP_H
#define CC_SYNTH_LEAD_ARP_H

#include <stdbool.h>

// Returns false until the module is implemented.
bool cc_lead_arp_init(void);

#endif
