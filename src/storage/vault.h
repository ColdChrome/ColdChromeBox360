// ColdChromeBox360 - Media Vault catalogue and launcher (storage_crate).
// ui_concepts/12_MEDIA_VAULT_LAUNCHER_BLADE.png: Start -> four blades CDs, DVDs, GAMES, HOMEBREW.
//
// Built on Core 0 from the crawler's index whenever a new one is swapped in (no I/O: the crawler
// already read each folder's meta.json and noted cover.jpg):
//   CDs       ALBUM items (folders of ripped tracks; meta.json artist/year)
//   DVDs      DVD_VIDEO items (folders holding VIDEO_TS) -> Trigger-Reverse movie player
//   GAMES     X360_TITLE ("X360 Disc Rip"), X360_GOD ("X360 GOD"), XBOX_TITLE ("OG Xbox (.xbe)")
//   HOMEBREW  HOMEBREW items (non-retail default.xex and loose .xex)
// Entries are sorted by title. Manual override (the metadata editor, Y) writes the title folder's
// meta.json (atomic) and updates the entry at once; the scraper (io_net) writes the same file.
//
// Launch (A): xsdk_launch(<folder>\default.xex or the homebrew .xex) on the console - it ends this
// title and starts the other (xsdk docs/GUIDE.md "Launching"). xsdk_launch takes .xex files only:
// a GOD container needs XAM's package launch (XamLoaderLaunchTitleEx with the STFS path) and an OG
// Xbox .xbe needs the backward-compatibility loader, neither exposed by xsdk, so those report why.
#ifndef CC_VAULT_H
#define CC_VAULT_H

#include <stdbool.h>
#include <stdint.h>

#include "file_browser.h"
#include "meta_json.h"

enum {
	CC_VAULT_MAX = 512, // per category
};

typedef enum {
	CC_VAULT_CDS = 0,
	CC_VAULT_DVDS,
	CC_VAULT_GAMES,
	CC_VAULT_HOMEBREW,
	CC_VAULT_COUNT,
} cc_vault_cat_t;

typedef struct {
	char title[64];
	char artist[48];
	char kind[24];       // "X360 Disc Rip", "X360 GOD", "OG Xbox (.xbe)", "Homebrew", "Audio CD", "DVD Video"
	char badge[24];      // "RIPPED", "XBOX 1", "" ...
	char path[CC_PATH_MAX];
	char display_path[CC_PATH_MAX]; // "Hdd1:\Games\Halo3"
	uint32_t year;
	uint32_t title_id;
	uint8_t item_kind;   // cc_item_kind_t
	bool og;
	bool has_cover;
	uint32_t art_seed, art_color;
} cc_vault_entry_t;

void cc_vault_build(const cc_crate_index_t *index);
uint32_t cc_vault_count(cc_vault_cat_t cat);
uint32_t cc_vault_generation(void);
const cc_vault_entry_t *cc_vault_get(cc_vault_cat_t cat, uint32_t i);
const char *cc_vault_cat_name(cc_vault_cat_t cat);
// Folder that holds the entry's meta.json / cover.jpg (a GOD's TitleID folder).
void cc_vault_meta_folder(const cc_vault_entry_t *e, char *out, uint32_t out_size);
// Manual override: merges the set fields of m into the entry's meta.json and the entry.
bool cc_vault_override(cc_vault_cat_t cat, uint32_t i, const cc_meta_t *m);
// "<folder>\cover.jpg" if the crawler saw one (empty string otherwise).
void cc_vault_cover_path(const cc_vault_entry_t *e, char *out, uint32_t out_size);
// A: launches. Returns false with a reason in msg if this entry can't be launched (or on the host).
// On success on the console it doesn't return.
bool cc_vault_launch(cc_vault_cat_t cat, uint32_t i, char *msg, uint32_t msg_size);
// The executable xsdk_launch would get ("" if not launchable).
bool cc_vault_launch_path(const cc_vault_entry_t *e, char *out, uint32_t out_size);

#endif
