// ColdChromeBox360 - peer_media (storage_crate). Link stub: the contract compiles before the module lands.
#include "peer_media.h"

#include <stdio.h>
#include <string.h>

void cc_peer_media_path(uint32_t slot, uint32_t id, const char *ext, char *out, size_t cap) { snprintf(out, cap, "peer%u:\\%08X%s", (unsigned)slot, (unsigned)id, ext ? ext : ""); }
bool cc_peer_media_parse(const char *p, uint32_t *s, uint32_t *id) { (void)p; (void)s; (void)id; return false; }
const cc_peer_catalog_t *cc_storage_peer_catalog(void) { return NULL; }
bool cc_storage_open_remote(uint32_t s, uint32_t id) { (void)s; (void)id; return false; }
bool cc_storage_preview_remote(uint32_t s, uint32_t id) { (void)s; (void)id; return false; }
bool cc_storage_play_remote(uint32_t s, uint32_t id) { (void)s; (void)id; return false; }
void cc_storage_stop_remote(void) {}
bool cc_storage_remote_playing(void) { return false; }
void cc_storage_remote_status(char *out, size_t cap) { if (cap) out[0] = 0; }
bool cc_storage_last_cache(char *out, size_t cap) { if (cap) out[0] = 0; return false; }
