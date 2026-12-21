// ColdChromeBox360 - Blades dashboard shell (ui_blades).
//
// The 2005 Xbox 360 Dashboard / Vista "Blades" UI at 1280x720, matched screen by screen to the
// reference renders in ui_concepts/ (see docs/UI_REFERENCE_MAP in README.md):
//
//   view                 reference                                   reached with
//   Song Player          03_SONG_PLAYER_RIPPER_BLADE.png              LB / RB
//   Sequencer            01_SEQUENCER_BLADE.png                       LB / RB (start-up blade)
//   Drum Synths          04_DRUM_SYNTHS_BLADE.png                     LB / RB
//   Synth Rack           08_QUICK_MENU_UNDO_REDO_v1.png (*)           LB / RB, or LS click on Drum Synths
//   Crate Digger         02_CRATE_DIGGER_BLADE.png                    LB / RB, Y from the Sequencer
//   Arranger             05_ARRANGER_BLADE.png                        LB / RB
//   Community feed       09_QUICK_MENU_UNDO_REDO_v2.png (*)           LB / RB
//   Community hub        06_SYNTH_RACK_BLADE_v1.png (*)               LS click on Community
//   Quick Menu overlay   07, 10, 11 (*)                               Back / Select
//   Media Vault          12_MEDIA_VAULT_LAUNCHER_BLADE.png            Start
//   (*) the files' contents don't match their names; the mapping above follows the pictures.
//
// Motion follows video_refs/ in shape (RB slides the content in from the right while the old
// content leaves left, LB sweeps a chrome blade across left to right, the tab fan re-orders with the
// same curve, the Quick Menu pops out of the top-left tab corner (scale 0.35 -> 1) over a dimmed
// backdrop, toasts slide in from the right, undo/redo flash the cells they touched, and the Media
// Vault swings in like a door from the right edge), at the Xbox 360 dashboard's pace: every move
// is a fast-start cubic ease-out of a quarter second or less, timed by measured frame time, and
// input is never locked while one runs (a new press re-targets from where it is).
// The UI owns the authoritative song (Core 0) and publishes it to Core 1 after every edit.
#ifndef CC_BLADES_H
#define CC_BLADES_H

#include <stdbool.h>
#include <stdint.h>

#include "../audio/audio_thread.h"
#include "../input/controllers.h"
#include "../net/midi_udp.h"
#include "../sequencer/clock.h"
#include "../sequencer/pattern.h"
#include "../sequencer/song.h"

typedef enum {
	CC_BLADE_SONG_PLAYER = 0,
	CC_BLADE_SEQUENCER,
	CC_BLADE_DRUM_SYNTHS,
	CC_BLADE_CRATE_DIGGER,
	CC_BLADE_ARRANGER,
	CC_BLADE_COMMUNITY,
	CC_BLADE_COUNT,
} cc_blade_id_t;

// Screens with their own reference layout. LB / RB cycle the first CC_VIEW_CAROUSEL of them.
typedef enum {
	CC_VIEW_SONG_PLAYER = 0,
	CC_VIEW_SEQUENCER,
	CC_VIEW_DRUM_SYNTHS,
	CC_VIEW_SYNTH_RACK,
	CC_VIEW_CRATE_DIGGER,
	CC_VIEW_ARRANGER,
	CC_VIEW_COMMUNITY,
	CC_VIEW_CAROUSEL,
	CC_VIEW_COMMUNITY_HUB = CC_VIEW_CAROUSEL,
	CC_VIEW_COUNT,
} cc_view_t;

typedef enum {
	CC_TRANS_NONE = 0,
	CC_TRANS_SLIDE, // RB: new content in from the right
	CC_TRANS_SWEEP, // LB: a chrome blade sweeps left to right, revealing the new content
} cc_transition_t;

// Dashboard-paced (the reference videos' 0.9-1.2 s moves read as lag on the console).
#define CC_BLADE_SLIDE_SECONDS 0.24f
#define CC_BLADE_SWEEP_SECONDS 0.28f
#define CC_QM_POP_SECONDS 0.20f
#define CC_QM_CLOSE_SECONDS 0.14f
#define CC_TOAST_SECONDS 0.25f
#define CC_VAULT_SECONDS 0.32f
#define CC_VAULT_CLOSE_SECONDS 0.22f
#define CC_FLASH_SECONDS 0.60f
// trans_t at which a blade move is half way (cc_blade_ease(t) = 0.5): previews and tests use it to
// show the same mid-transition frame whatever the curve.
#define CC_BLADE_T_HALF 0.2062995f

// The blade slide / sweep / tab fan curve: cubic ease-out (fast start, soft landing).
static inline float cc_blade_ease(float t)
{
	t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
	const float u = 1.0f - t;
	return 1.0f - u * u * u;
}

enum {
	CC_QM_ITEMS = 8,
	CC_SPECTRUM_BARS = 32,
	CC_SCOPE_POINTS = 128,
};

typedef enum {
	CC_QM_UNDO = 0,
	CC_QM_REDO,
	CC_QM_COPY_PASTE,
	CC_QM_QUICK_SAVE,
	CC_QM_RESET_TRACK,
	CC_QM_PANIC,
	// SONG SETTINGS (D-pad left / right or A change the value; each change is one undoable command)
	CC_QM_TEMPO,          // BPM, 1 a step (LT / RT: 10)
	CC_QM_SWING,          // swing profile
	CC_QM_GENRE,          // genre profile (cc_theory_apply_genre: BPM, swing, kits, vibe, scale)
	CC_QM_ENERGY,         // 0..100 %, 5 a step
	CC_QM_SEED_LOCK,      // Reroll keeps the seed while locked
	CC_QM_PATTERN,        // the pattern the Sequencer edits and pattern mode plays (A1..B16)
	CC_QM_LENGTH,         // its length: 16 / 32 / 48 / 64 steps
	CC_QM_VIBE,           // master Vibe FX
	CC_QM_INSERT_VIBE,    // the cursor track's insert Vibe FX
	CC_QM_THEME,
	CC_QM_SHARE,          // "Share My Library on LAN [ON/OFF]" (peer_stream.h master switch)
	CC_QM_SHARE_MUSIC,    // per-category share toggles, in cc_share_cat_t order
	CC_QM_SHARE_VIDEOS,
	CC_QM_SHARE_SAMPLES,
	CC_QM_SHARE_PROJECTS,
	CC_QM_ADD_PEER,       // manual IP entry (on-screen keyboard / D-pad octet editor)
	CC_QM_REFRESH_PEERS,
	CC_QM_ROW_COUNT,      // selectable rows
	CC_QM_EXTRACTION = CC_QM_ROW_COUNT, // the Background Extraction card (when a rip runs)
} cc_qm_item_t;

typedef struct {
	// Navigation
	cc_view_t view;
	cc_view_t prev_view;
	cc_transition_t transition;
	float trans_t;     // 0..1 progress (1 = settled)
	// Overlays
	bool qm_open;
	float qm_t;        // 0 closed .. 1 open (animated)
	uint32_t qm_sel;
	bool vault_open;
	float vault_t;
	uint32_t vault_cat;  // 0 CDs, 1 DVDs, 2 GAMES, 3 HOMEBREW
	uint32_t vault_sel;
	float toast_t;     // 0 hidden .. 1 docked
	float toast_flash; // pulses when the menu is closed while a rip runs
	// Song (authoritative copy, Core 0)
	cc_song_t song;
	cc_pattern_t clipboard;
	bool clipboard_valid;
	bool paste_next;   // Copy/Paste item alternates
	// Sequencer editor
	uint32_t cursor_track;
	uint32_t cursor_step;   // 0..63
	uint32_t seq_page;      // 16-step page shown
	bool a_edit;            // A held: left stick edits the step's velocity / pitch
	bool a_moved;           // ... and it was used, so releasing A doesn't toggle
	float edit_accum;
	float step_flash[CC_TRACKS][CC_STEPS_MAX]; // 0..1 glow after a toggle / undo / redo
	// Other editors
	uint32_t drum_voice, drum_param;
	uint32_t synth_section, synth_param;
	uint32_t crate_focus, crate_game, crate_file;
	uint32_t song_track;
	uint32_t arr_block, arr_slot, arr_focus;
	uint32_t comm_sel, comm_focus;
	// Transport (from the audio meter)
	bool playing;
	uint8_t play_mode;    // cc_play_mode_t
	uint32_t play_step;   // step in the playing pattern
	uint32_t play_bar;
	uint16_t play_block;
	float play_frac;      // 0..1 within the step (smooth playhead)
	float step_clock;     // seconds since the step changed
	// Live performance (triggers)
	cc_live_t live;
	cc_live_t live_sent;
	// Macros (left/right stick), rate-limited publish
	float publish_timer;
	bool song_dirty;
	// Meters (smoothed)
	float vu_l, vu_r, peak_hold_l, peak_hold_r;
	float track_level[CC_TRACKS];
	float spectrum[CC_SPECTRUM_BARS];
	float scope[CC_SCOPE_POINTS];
	float dsp_load;
	uint32_t underruns;
	uint32_t active_voices;
	float beat_pulse;     // 1 on every beat, decays
	bool test_tone;
	// Status toast (every action's result): text, seconds left, and its whole duration.
	char status[160];
	float status_t;
	float status_dur;
	uint32_t status_seq;  // bumped on every new message (the toast restarts its entrance)
	float time;
	// Input bookkeeping
	float cursor_idle;    // seconds since the last D-pad / A use (the cell cursor fades out)
	bool chord_back;      // Back was part of a Back + Start chord: its release opens nothing
	bool chord_start;
	bool edit_open;       // a history command is open for the A + stick edit
	float toast_hold;     // seconds the toast stays after the Quick Menu closes
	float sweep_dir;      // reserved
	uint32_t vault_scroll;
	uint32_t demo;        // non-zero: preview / screenshot state (no idle fades)
	uint32_t qm_scroll;   // first visible Quick Menu row
	// NETWORK PEERS views (peer_stream.h): LS toggles each between the local library and the peers'.
	bool vault_net, crate_net, song_net;
	uint32_t crate_net_sel, song_net_sel;
	// Crate Digger slicer: the control D-pad up / down picks while the slicer has focus.
	uint32_t crate_ctl;       // 0 START, 1 END, 2 PITCH, 3 TRIM, 4 LOOP, 5 ASSIGN
	bool crate_autopreview;   // audition the lab once the decode A started finishes
	// Song Player: Trigger-Reverse Movie Sampler in place of the Chop Lab (DVD / .VOB sources).
	bool movie_mode;
	// Manual peer IP entry (modal): D-pad octet editor, Y the console's on-screen keyboard.
	bool ip_open;
	uint8_t ip_oct[4];
	uint32_t ip_field;
	char ip_msg[64];
	// Media Vault metadata override (modal).
	bool meta_open;
	uint32_t meta_cat, meta_index, meta_year, meta_field;
	char meta_title[64];
	// Arranger device picker (modal): SAVE / LOAD / BOUNCE to a present drive.
	bool pick_open;
	uint32_t pick_action;     // 0 save, 1 load, 2 bounce
	uint32_t pick_sel, pick_count, pick_stage; // stage 1: LOAD's project list
	uint8_t pick_dev[8];      // cc_project_device indices of present drives
	bool pick_bundle;
	// Seconds since the previous input poll (main.c sets it before cc_blades_input): held-stick
	// edits and macros move by time, not by frame, so a late frame never slows them.
	float frame_dt;
	bool perf_hud_toggled;    // Back held + RS click this poll (main.c toggles the perf HUD)
	// D-pad auto-repeat by time (not by polls): seconds each direction has been held, and the time of
	// its next repeat pulse. Every screen sees the result in pad->repeat.
	float nav_held[4], nav_next[4];
	// Back + Start: "Exit ColdChromeBox360?" (A exit, X save then exit, B cancel).
	bool quit_open;
	bool quit_after_save;
	// Quick Menu SONG SETTINGS: a held D-pad change is one history command until released.
	bool qm_edit;
	// Crate Digger slicer waveform: 0 the whole sample, 1 the region (LT / RT).
	uint32_t crate_zoom;
	// Song Player Chop Lab: next Chop & Slice mode (0 transients, 1 16th grid), the stretch target
	// (LT / RT) and the seconds until it is rendered (debounced while the trigger is tapped).
	uint32_t chop_mode;
	float stretch_bpm;
	float stretch_due;
	// Arranger mutes row: the track whose mute A toggles in the selected block.
	uint32_t arr_track;
	// Sequencer: A lit an empty cell on its press (the release then doesn't toggle it back).
	bool a_toggled;
	// Producers hub: what to do once a LAN project opened from it has loaded (1 play, 2 reroll).
	uint8_t hub_after_load;
	// Song Player: X held (a hold rips the entire disc, a tap the selected entry).
	float song_x_held;
	bool song_x_fired;
} cc_ui_t;

void cc_blades_init(cc_ui_t *ui);
// Applies one frame of input; returns true if the user asked to exit (hold Back + Start).
bool cc_blades_input(cc_ui_t *ui, const cc_pad_state_t *pad);
void cc_blades_update(cc_ui_t *ui, float dt, const cc_audio_meter_t *meter);
void cc_blades_draw(const cc_ui_t *ui);
const char *cc_blade_name(cc_blade_id_t id);
const char *cc_view_name(cc_view_t view);
cc_blade_id_t cc_view_blade(cc_view_t view);
// Jumps straight to a view (no transition) - start-up, tests and the preview tool.
void cc_blades_show(cc_ui_t *ui, cc_view_t view);
// Deterministic demo state for screenshots (tools/preview): meters, playhead, selections as in the
// reference renders.
void cc_blades_demo_state(cc_ui_t *ui);
// Waits (sleeping) for the UI's background file job (Quick Save, the Arranger picker's save / load /
// listing / drive probe) and applies its result; for tests and shutdown. False on timeout.
bool cc_blades_io_wait(cc_ui_t *ui, uint32_t timeout_ms);
// Quick Save (.x360g): cc_project_quick_save (storage). Returns success; path_out gets the path.
bool cc_ui_quick_save(const cc_song_t *song, char *path_out, uint32_t path_size);
// PermaLAN MIDI over UDP (net/midi_udp.h), once a frame from main.c: Start / Continue / Stop drive
// the transport, a running clock sets the tempo, note-ons play on the cursor's track.
void cc_blades_midi(cc_ui_t *ui, const cc_midi_msg_t *msgs, uint32_t count, const cc_midi_clock_t *clock);
// Shows a message in the status toast (the same as every in-UI action's result).
void cc_blades_status(cc_ui_t *ui, const char *text);

#endif
