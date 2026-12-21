// ColdChromeBox360 - console-to-console LAN / Wi-Fi / bridged media streaming (io_net).
//
// Several Xbox 360s running ColdChromeBox360 on one network find each other and stream each
// other's ripped CDs, DVD/video rips, samples and .x360g projects without copying whole files.
//
//   Discovery   a 64-byte big-endian UDP beacon broadcast to 255.255.255.255:CC_PEER_PORT every
//               CC_PEER_BEACON_MS (console handle = signed-in gamertag, IP, HTTP port, library
//               counts per category). Peers unheard for CC_PEER_TIMEOUT_MS drop off the list.
//               Broadcasts don't cross routers, so a peer can also be added by IP (manual entry):
//               it is polled with GET /api/hello until it answers.
//   Server      HTTP/1.1 on TCP CC_PEER_PORT. GET /api/hello, /api/library (JSON catalogue of the
//               shared items), /stream/<id> (Range: bytes=a-b -> 206 Partial Content, 200 without
//               Range, 416 past the end), /cover/<id> (cover.jpg). Only catalogue ids are served,
//               never a path from the request, and only categories that are shared right now.
//               Keep-alive, up to CC_PEER_MAX_CONN connections, non-blocking sockets and poll().
//   Client      Range GETs over raw sockets (plain HTTP on the LAN needs no TLS, so curl-xenon and
//               mbedtls stay out of this path) into per-stream byte rings, fetched ahead of the
//               reader; blocking ranged reads for the worker (cc_peer_read_at, used by the vfs
//               "peerN:" drive, storage_crate); "Save to Local HDD/USB" copies to a .part file and
//               renames it into place.
//
// Threads (cc_thread.h has the whole map). Both run at CC_PRIORITY_WORKER, blocked in poll() when
// idle, and set the per-thread "may block" flag:
//   "peernet"    hw thread 5: beacon send/receive, the HTTP server, manual-peer polling, library
//                fetches, and bringing the network up (retried every retry_ms until it works)
//   "peerfetch"  hw thread 5, beside the "stream" decoder it feeds: stream read-ahead and
//                save-to-local copies
//
// Network start-up: cc_peer_init starts both threads even when the network isn't up yet (no cable,
// DHCP pending); peernet keeps trying to listen / open the beacon every retry_ms, so peers appear
// as soon as the network does. cc_peer_view().online says when it's reachable.
// Privacy: the "Share My Library" master switch defaults OFF, but the beacon is always sent (with a
// "sharing" flag), so other consoles list this one and can say it isn't sharing.
// Core 0 (UI) only calls the non-blocking functions marked "Core 0". Core 1 (audio) never calls into
// this module: remote audio reaches the engine as PCM that a worker decoded into sample RAM, exactly
// as local audio does. No function here allocates from the heap; all state is fixed arrays.
//
// Wire format: every multi-byte field in the beacon is big-endian (cc_endian.h), so a beacon from a
// little-endian host tool reads the same. HTTP bodies are text/JSON or the file's own bytes.
#ifndef CC_PEER_STREAM_H
#define CC_PEER_STREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	CC_PEER_PORT = 36036,            // UDP beacon and TCP HTTP server
	CC_PEER_BEACON_MS = 2000,
	CC_PEER_TIMEOUT_MS = 7000,
	CC_PEER_BEACON_BYTES = 64,
	CC_PEER_MAX = 8,                 // remote consoles tracked (discovered + manual)
	CC_PEER_MAX_MANUAL = 4,
	CC_PEER_HANDLE_MAX = 16,         // gamertag bytes incl. terminator
	CC_PEER_MAX_ITEMS = 256,         // catalogue entries per console (local and each remote)
	CC_PEER_TITLE_MAX = 64,
	CC_PEER_ARTIST_MAX = 48,
	CC_PEER_MAX_CONN = 6,            // concurrent server connections
	CC_PEER_MAX_STREAMS = 4,         // concurrent client streams
	CC_PEER_RING_BYTES = 1024 * 1024, // per client stream (~5.4 s of 48 kHz stereo 16-bit WAV)
	CC_PEER_CHUNK_BYTES = 64 * 1024, // one Range request
	CC_PEER_LIBRARY_JSON_MAX = 96 * 1024,
	CC_PEER_RETRY_MS = 3000,         // network bring-up retry while offline
};

// Beacon "CCBX", protocol version 1.
#define CC_PEER_MAGIC 0x43434258u
#define CC_PEER_VERSION 1u

typedef enum {
	CC_SHARE_MUSIC = 0,  // ripped CDs / albums, WAV songs, bounces
	CC_SHARE_VIDEO,      // DVD rips (VIDEO_TS / .VOB / .MPG)
	CC_SHARE_SAMPLES,    // .wav one-shots and sample folders, .xwb banks
	CC_SHARE_PROJECTS,   // .x360g projects
	CC_SHARE_COUNT,
} cc_share_cat_t;

// One shareable item. Local items are filled by storage_crate (cc_storage_peer_catalog); remote
// items by parsing a peer's /api/library (path is empty for those).
typedef struct {
	uint32_t id;             // stable for the life of a catalogue (crc32 of the path)
	uint8_t category;        // cc_share_cat_t
	uint8_t has_cover;
	uint16_t track_count;    // albums: tracks inside (0 otherwise)
	uint32_t art_seed, art_color;
	uint64_t size;           // bytes of the streamable file
	uint32_t rate;           // audio sample rate if known (0 = unknown)
	uint32_t duration_ms;    // if known
	char title[CC_PEER_TITLE_MAX];
	char artist[CC_PEER_ARTIST_MAX];
	char ext[8];             // ".wav", ".vob", ".x360g", ...
	char path[256];          // local only: the file /stream/<id> sends
	char cover_path[256];    // local only: the cover /cover/<id> sends
} cc_peer_item_t;

typedef struct {
	uint32_t count;
	uint32_t generation;     // bumps when contents change
	cc_peer_item_t items[CC_PEER_MAX_ITEMS];
} cc_peer_catalog_t;

// --- Beacon codec (pure; unit tested) ------------------------------------------------------------
typedef struct {
	uint32_t ip;             // host order, as a.b.c.d = (a<<24)|(b<<16)|(c<<8)|d
	uint16_t http_port;
	uint32_t library_generation;
	uint16_t counts[CC_SHARE_COUNT];  // shared items per category (0 when that share is off)
	char handle[CC_PEER_HANDLE_MAX];
	uint32_t instance;       // random per boot: tells two consoles with the same gamertag apart
	bool sharing;            // the sender's "Share My Library" master switch (flags bit 0)
} cc_peer_beacon_t;

void cc_peer_beacon_encode(const cc_peer_beacon_t *b, uint8_t out[CC_PEER_BEACON_BYTES]);
bool cc_peer_beacon_decode(const uint8_t *in, size_t len, cc_peer_beacon_t *b);

// --- HTTP helpers (pure; unit tested) ------------------------------------------------------------
// "bytes=a-b", "bytes=a-", "bytes=-n" against a file of size bytes. False if unsatisfiable (416).
bool cc_http_parse_range(const char *value, uint64_t size, uint64_t *first, uint64_t *last);
// Writes the /api/library JSON for the shared categories of a catalogue. Returns bytes written, 0 if
// it doesn't fit.
size_t cc_peer_library_json(const cc_peer_catalog_t *c, const bool shared[CC_SHARE_COUNT], char *out, size_t cap);
// Parses /api/library JSON into a catalogue (path fields left empty). Returns false on bad JSON.
bool cc_peer_library_parse(const char *json, size_t len, cc_peer_catalog_t *out);
bool cc_peer_ip_parse(const char *text, uint32_t *ip);
void cc_peer_ip_format(uint32_t ip, char *out, size_t cap);

// --- Service lifetime ------------------------------------------------------------------------------
typedef struct {
	uint16_t port;           // 0 = CC_PEER_PORT. Tests use another so two instances can talk.
	uint32_t bind_ip;        // 0 = any
	bool beacon;             // send and receive beacons (tests turn it off and use manual peers)
	const char *settings_path; // share toggles + manual IPs; NULL = "hdd:\ColdChromeBox360\peers.cfg"
	const char *save_root;     // NULL = "hdd:\ColdChromeBox360\Peers"
	uint32_t retry_ms;         // 0 = CC_PEER_RETRY_MS: how often to retry while the network is down
} cc_peer_config_t;

// Core 0, after cc_storage_init (needs the worker pools). Starts "peernet" and "peerfetch".
// Returns true if the network is up now. False with cc_peer_running() true: the network isn't up
// yet and peernet keeps retrying by itself (the UI shows "NETWORK OFFLINE" until
// cc_peer_view().online). False with cc_peer_running() false: a hard failure (port in use, no
// threads). Safe to call again: while still retrying it restarts with the new configuration.
bool cc_peer_init(const cc_peer_config_t *cfg);
// Test hook: while on, bringing the HTTP server up fails as if the network were down.
void cc_peer_simulate_offline(bool offline);
void cc_peer_shutdown(void);
bool cc_peer_running(void);
// Core 0, once per frame: picks up a new local catalogue from storage, drains completions. Cheap.
void cc_peer_tick(void);

// --- Local catalogue and sharing (Core 0) ------------------------------------------------------------
// storage_crate publishes the shareable local library whenever its index changes; the server swaps it
// in between requests. The pointer must stay valid until the next publish (storage keeps two).
void cc_peer_publish_catalog(const cc_peer_catalog_t *catalog);
// "Share My Library on LAN" master switch and per-category toggles. Default: master OFF (nothing is
// exposed until the user turns it on), every category ON. Saved to settings_path on change.
bool cc_peer_share_enabled(void);
void cc_peer_set_share_enabled(bool on);
bool cc_peer_share_category(cc_share_cat_t cat);
void cc_peer_set_share_category(cc_share_cat_t cat, bool on);
const char *cc_share_cat_name(cc_share_cat_t cat); // "MUSIC", "VIDEOS", "SAMPLES", "PROJECTS"

// --- Peers (Core 0 snapshot) ---------------------------------------------------------------------------
typedef enum {
	CC_PEER_ST_SEEN = 0,     // beacon heard / manual entry, library not fetched yet
	CC_PEER_ST_FETCHING,
	CC_PEER_ST_ONLINE,       // library fetched
	CC_PEER_ST_UNREACHABLE,  // manual peer not answering, or fetch failed
} cc_peer_state_t;

typedef struct {
	uint32_t slot;           // index for the calls below (0..CC_PEER_MAX-1)
	uint32_t ip;
	uint16_t port;
	uint8_t state;           // cc_peer_state_t
	bool manual;
	bool sharing;            // its master share switch: false = "<handle> isn't sharing anything"
	uint32_t last_seen_ms;   // age
	uint16_t counts[CC_SHARE_COUNT];
	uint32_t library_generation;
	char handle[CC_PEER_HANDLE_MAX];
	char ip_text[16];
} cc_peer_info_t;

typedef struct {
	bool online;             // network up and reachable
	bool retrying;           // service running but the network isn't up yet (retried by itself)
	bool sharing;            // this console's master share switch (= cc_peer_share_enabled())
	uint32_t my_ip;
	char my_ip_text[16];
	char my_handle[CC_PEER_HANDLE_MAX];
	uint32_t peer_count;
	cc_peer_info_t peers[CC_PEER_MAX];
	uint32_t serving;        // open server connections
	uint64_t bytes_served, bytes_fetched;
} cc_peer_view_t;

// Copies the current state (lock held for the copy only).
void cc_peer_view(cc_peer_view_t *out);
// Manual IP entry ("192.168.1.20" or "192.168.1.20:36036"). Persisted.
bool cc_peer_add_manual(const char *ip_text);
void cc_peer_remove_manual(uint32_t slot);
// Asks peernet to (re)fetch a peer's /api/library.
void cc_peer_refresh(uint32_t slot);
// A fetched remote catalogue, read-only, valid until the peer's generation changes (check with
// cc_peer_view). NULL if none yet. Core 0.
const cc_peer_catalog_t *cc_peer_library(uint32_t slot);
// Items of one category of a remote library, in catalogue order: fills up to max indices.
uint32_t cc_peer_library_filter(uint32_t slot, cc_share_cat_t cat, uint32_t *indices, uint32_t max);

// --- Client streams (consumer: Core 0 or a worker; producer: peerfetch) ------------------------------
// A stream fills a ring ahead of the reader with Range requests; reads never block.
typedef int32_t cc_peer_stream_id_t; // -1 = none

cc_peer_stream_id_t cc_peer_stream_open(uint32_t slot, uint32_t item_id, uint64_t offset);
// Bytes copied (0 when the ring is empty and the fetch hasn't caught up, or at the end).
size_t cc_peer_stream_read(cc_peer_stream_id_t s, void *buf, size_t n);
// Drops buffered data and restarts the fetch at offset (scrub / seek).
void cc_peer_stream_seek(cc_peer_stream_id_t s, uint64_t offset);
typedef struct {
	uint64_t size;           // total, once the first response said
	uint64_t read_pos;
	uint32_t buffered;       // bytes ready
	bool eof, failed;
} cc_peer_stream_status_t;
void cc_peer_stream_status(cc_peer_stream_id_t s, cc_peer_stream_status_t *st);
void cc_peer_stream_close(cc_peer_stream_id_t s);

// Blocking ranged read for worker threads only (never Core 0, never Core 1): one or more Range GETs
// on a kept-alive connection per calling thread. Returns bytes read (short only at the end), or -1.
int64_t cc_peer_read_at(uint32_t slot, uint32_t item_id, uint64_t offset, void *buf, size_t n);
// Size of a remote item (from its catalogue, else a 0-byte Range probe). Worker only.
bool cc_peer_item_size(uint32_t slot, uint32_t item_id, uint64_t *size);

// --- Save to Local HDD/USB (Core 0 starts it; peerfetch copies) ------------------------------------
// Copies a remote item to "<dest_root>\<handle>\<title><ext>" (FATX-safe name, .part then rename).
// dest_root NULL = save_root. Progress through cc_peer_save_status. One copy at a time.
bool cc_peer_save_local(uint32_t slot, uint32_t item_id, const char *dest_root);
typedef struct {
	bool active, done, failed;
	uint64_t copied, total;
	char dest[256];
	char message[96];
} cc_peer_save_status_t;
void cc_peer_save_status(cc_peer_save_status_t *st);
void cc_peer_save_cancel(void);

#endif
