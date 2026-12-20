// ColdChromeBox360 - 64-step Undo/Redo (seq_theory). Phase 3.
//
// A ring of 64 commands. Each command stores the minimal before/after delta it needs (a step, a
// track's parameters, or a whole pattern for pattern-level operations) in fixed-size storage: no
// allocation. Undo/redo report which cells changed so the UI can flash them.
#ifndef CC_HISTORY_H
#define CC_HISTORY_H

#include <stdbool.h>
#include <stdint.h>

#include "song.h"

enum {
	CC_HISTORY_DEPTH = 64,
};

typedef enum {
	CC_CMD_STEP = 0,        // one step of one track
	CC_CMD_TRACK_PARAMS,    // a track's cc_track_t
	CC_CMD_PATTERN,         // a whole pattern slot (paste, reset track, generate)
	CC_CMD_SONG_SETTINGS,   // bpm, swing, genre, key, scale, seed, energy, vibe
	CC_CMD_CHAIN,           // the arranger chain
	CC_CMD_SONG,            // the whole song (Reroll / Generate / genre change / project load)
} cc_cmd_kind_t;

typedef struct {
	uint8_t kind;      // cc_cmd_kind_t
	uint8_t slot;      // pattern slot
	uint8_t track;
	uint8_t step;
	char label[40];    // "Step 08 Toggle", "Paste Pattern A2" (shown in the Quick Menu)
} cc_cmd_info_t;

typedef struct {
	uint8_t kind, slot, track, step; // what changed (for the step-flash)
	bool whole_pattern;
} cc_history_flash_t;

void cc_history_init(void);
// Call BEFORE mutating the song: records the "before" state for the command; then mutate, then
// cc_history_commit() records "after". Begin without commit is discarded by the next begin.
void cc_history_begin(const cc_song_t *song, const cc_cmd_info_t *info);
void cc_history_commit(const cc_song_t *song);
bool cc_history_undo(cc_song_t *song, cc_history_flash_t *flash);
bool cc_history_redo(cc_song_t *song, cc_history_flash_t *flash);
uint32_t cc_history_count(void);      // undoable commands (0..64)
uint32_t cc_history_redo_count(void);
// i = 0 is the most recent undoable command.
const cc_cmd_info_t *cc_history_peek(uint32_t i);
const cc_cmd_info_t *cc_history_peek_redo(void);
void cc_history_clear(void);

bool cc_history_init_ok(void); // returns true

// --- Additions (seq_theory) ---
// Fills info->label with the default label for its kind ("Step 08 <verb>", "Track 03 <verb>",
// "<verb> Pattern A2", ...). cc_history_begin does this itself when the label is empty, with the
// verb "Edit". Steps and tracks are numbered from 1, as the Sequencer blade shows them.
void cc_history_default_label(cc_cmd_info_t *info, const char *verb);
enum {
	CC_HISTORY_SONG_SLOTS = 8, // whole-song commands kept (each holds two ~70 KB songs)
};

// Notes: commands whose after-state equals their before-state are not recorded (and do not clear
// the redo list). Only CC_HISTORY_SONG_SLOTS whole-song commands fit; recording another one drops
// the oldest history up to and including the oldest whole-song command. Core 0 only.

#endif
