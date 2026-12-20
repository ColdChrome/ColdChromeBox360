// ColdChromeBox360 - peer_stream (io_net). Link stub: the contract compiles before the module lands.
#include "peer_stream.h"

#include <string.h>

void cc_peer_beacon_encode(const cc_peer_beacon_t *b, uint8_t out[CC_PEER_BEACON_BYTES]) { (void)b; memset(out, 0, CC_PEER_BEACON_BYTES); }
bool cc_peer_beacon_decode(const uint8_t *in, size_t len, cc_peer_beacon_t *b) { (void)in; (void)len; (void)b; return false; }
bool cc_http_parse_range(const char *v, uint64_t size, uint64_t *f, uint64_t *l) { (void)v; (void)size; (void)f; (void)l; return false; }
size_t cc_peer_library_json(const cc_peer_catalog_t *c, const bool s[CC_SHARE_COUNT], char *o, size_t cap) { (void)c; (void)s; (void)o; (void)cap; return 0; }
bool cc_peer_library_parse(const char *j, size_t len, cc_peer_catalog_t *o) { (void)j; (void)len; (void)o; return false; }
bool cc_peer_ip_parse(const char *t, uint32_t *ip) { (void)t; (void)ip; return false; }
void cc_peer_ip_format(uint32_t ip, char *out, size_t cap) { (void)ip; if (cap) out[0] = 0; }
bool cc_peer_init(const cc_peer_config_t *cfg) { (void)cfg; return false; }
void cc_peer_shutdown(void) {}
bool cc_peer_running(void) { return false; }
void cc_peer_tick(void) {}
void cc_peer_publish_catalog(const cc_peer_catalog_t *c) { (void)c; }
bool cc_peer_share_enabled(void) { return false; }
void cc_peer_set_share_enabled(bool on) { (void)on; }
bool cc_peer_share_category(cc_share_cat_t c) { (void)c; return true; }
void cc_peer_set_share_category(cc_share_cat_t c, bool on) { (void)c; (void)on; }
const char *cc_share_cat_name(cc_share_cat_t c) { static const char *n[] = { "MUSIC", "VIDEOS", "SAMPLES", "PROJECTS" }; return (unsigned)c < CC_SHARE_COUNT ? n[c] : ""; }
void cc_peer_view(cc_peer_view_t *out) { memset(out, 0, sizeof *out); }
bool cc_peer_add_manual(const char *t) { (void)t; return false; }
void cc_peer_remove_manual(uint32_t s) { (void)s; }
void cc_peer_refresh(uint32_t s) { (void)s; }
const cc_peer_catalog_t *cc_peer_library(uint32_t s) { (void)s; return NULL; }
uint32_t cc_peer_library_filter(uint32_t s, cc_share_cat_t c, uint32_t *i, uint32_t m) { (void)s; (void)c; (void)i; (void)m; return 0; }
cc_peer_stream_id_t cc_peer_stream_open(uint32_t s, uint32_t id, uint64_t o) { (void)s; (void)id; (void)o; return -1; }
size_t cc_peer_stream_read(cc_peer_stream_id_t s, void *b, size_t n) { (void)s; (void)b; (void)n; return 0; }
void cc_peer_stream_seek(cc_peer_stream_id_t s, uint64_t o) { (void)s; (void)o; }
void cc_peer_stream_status(cc_peer_stream_id_t s, cc_peer_stream_status_t *st) { (void)s; memset(st, 0, sizeof *st); st->failed = true; }
void cc_peer_stream_close(cc_peer_stream_id_t s) { (void)s; }
int64_t cc_peer_read_at(uint32_t s, uint32_t id, uint64_t o, void *b, size_t n) { (void)s; (void)id; (void)o; (void)b; (void)n; return -1; }
bool cc_peer_item_size(uint32_t s, uint32_t id, uint64_t *size) { (void)s; (void)id; (void)size; return false; }
bool cc_peer_save_local(uint32_t s, uint32_t id, const char *d) { (void)s; (void)id; (void)d; return false; }
void cc_peer_save_status(cc_peer_save_status_t *st) { memset(st, 0, sizeof *st); }
void cc_peer_save_cancel(void) {}
