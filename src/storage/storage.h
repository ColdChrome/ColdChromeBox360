// ColdChromeBox360 - storage_crate entry points: start-up, the per-frame tick and the UI provider.
//
// main.c wiring (Core 0):
//   after cc_pools_init() and cc_audio_init():   cc_storage_init();      // workers on Core 2
//   after cc_blades_init(&ui):                   cc_storage_ui_bind();   // live crate/rip/vault data
//   once per frame (before drawing):             cc_storage_tick();
//   at exit, before cc_audio_shutdown():         cc_storage_shutdown();
// cc_storage_ui_bind snapshots the placeholder data (Community feed etc., owned by other roles) and
// installs cc_storage_ui_provider, which overrides the Crate Digger, Song Player rip/Chop Lab,
// extraction card/toast and Media Vault fields with live data. Another role that also binds a
// provider can call cc_storage_ui_fill(&its_data) instead to compose both.
#ifndef CC_STORAGE_H
#define CC_STORAGE_H

#include <stdbool.h>
#include <stdint.h>

#include "../core/cc_pool.h"
#include "../ui/ui_data.h"
#include "file_browser.h"

// Carves sample RAM from CC_ARENA_SAMPLE, starts the "storage", "ripper" and "stream" workers on hw
// thread 4 ("stream" on hw 5), starts the non-blocking log ring (cc_log_start), loads the crate index cache (a first scan starts if there is none) and probes dvd:.
bool cc_storage_init(void);
// Same with an explicit sample arena (tests).
bool cc_storage_init_with(cc_arena_t *sample_arena);
void cc_storage_shutdown(void);
// Core 0, once per frame: drains worker results, installs finished slot exports, refreshes the
// vault after a rescan, publishes the peer catalogue when the index changed (peer_media.h), feeds
// the movie scrub monitor, and rebuilds the UI strings.
void cc_storage_tick(void);

// UI data. cc_storage_tick rebuilds the bound cc_ui_data_t only when something it shows changed
// (index / listing / bank / lab / disc / rip state / scroll; scan and rip progress at most 10 Hz).
// The provider just returns the last build: it never ticks.
void cc_storage_ui_fill(cc_ui_data_t *d);
const cc_ui_data_t *cc_storage_ui_provider(void);
void cc_storage_ui_bind(void);
// Forces a rebuild at the next tick (after editing something storage can't see change, e.g. the
// scan config from a File Browser screen).
void cc_storage_ui_invalidate(void);
// Rebuilds so far (tests).
uint32_t cc_storage_ui_refresh_count(void);
// A finished rip (CC_RIP_DONE, or a cancelled one that copied files) queues a rescan by itself so
// the new rip appears in the Crate Digger / Media Vault. Empty-state text: cc_browser_scanned_summary.

// Crate Digger "BROWSE GAMES" list: all titles (X360 / GOD / OG Xbox), sorted. The UI's games[]
// shows a window of CC_UI_MAX_GAMES of them starting at the scroll offset.
uint32_t cc_storage_game_total(void);
const cc_crate_item_t *cc_storage_game(uint32_t index);
void cc_storage_games_scroll(uint32_t first);
uint32_t cc_storage_games_first(void);
// Selecting a title (A on the left list, or Media Vault X "send audio to Crate Digger") browses
// its audio banks. index is absolute (window offset + row).
bool cc_storage_select_game(uint32_t index);
// By path (Media Vault X).
bool cc_storage_select_path(const char *path);
// "AUDIO BANKS / XWB CONTENTS" rows: the open bank's entries, else the title's files. The UI's
// files[] shows CC_UI_MAX_FILES of them from the scroll offset.
uint32_t cc_storage_file_total(void);
void cc_storage_files_scroll(uint32_t first);
uint32_t cc_storage_files_first(void);
// A on a row (absolute index): opens a bank, or decodes a wave / bank entry into the Chop Lab.
bool cc_storage_activate_file(uint32_t index);

#endif
