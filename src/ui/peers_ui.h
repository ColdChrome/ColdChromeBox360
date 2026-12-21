// ColdChromeBox360 - NETWORK PEERS data source for the blades (ui_blades).
//
// The Media Vault, Song Player, Crate Digger and Quick Menu read the peer network (io_net,
// src/net/peer_stream.h) and remote media (storage_crate, src/storage/peer_media.h) only through
// this table, so the preview tool and the tests can stand in a fake network (consoles, libraries,
// share toggles) and record the calls the UI makes. The default is the live modules.
#ifndef CC_PEERS_UI_H
#define CC_PEERS_UI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../net/peer_stream.h"

typedef struct {
	void (*view)(cc_peer_view_t *out);
	const cc_peer_catalog_t *(*library)(uint32_t slot);
	uint32_t (*library_filter)(uint32_t slot, cc_share_cat_t cat, uint32_t *indices, uint32_t max);
	bool (*share_enabled)(void);
	void (*set_share_enabled)(bool on);
	bool (*share_category)(cc_share_cat_t cat);
	void (*set_share_category)(cc_share_cat_t cat, bool on);
	bool (*add_manual)(const char *ip_text);
	void (*refresh)(uint32_t slot);
	bool (*save_local)(uint32_t slot, uint32_t item_id, const char *dest_root);
	void (*save_status)(cc_peer_save_status_t *st);
	bool (*open_remote)(uint32_t slot, uint32_t item_id);
	bool (*preview_remote)(uint32_t slot, uint32_t item_id);
	bool (*play_remote)(uint32_t slot, uint32_t item_id);
	void (*stop_remote)(void);
	bool (*remote_playing)(void);
	void (*remote_status)(char *out, size_t cap);
} cc_ui_peer_source_t;

// The live modules (peer_stream.h / peer_media.h).
const cc_ui_peer_source_t *cc_ui_peer_live(void);
// Replaces the source (preview / tests); NULL restores the live one. Takes effect at once.
void cc_ui_peers_bind(const cc_ui_peer_source_t *src);
const cc_ui_peer_source_t *cc_ui_peers(void);

#endif
