// io_net host tests: the LAN peer-streaming module (src/net/peer_stream.c).
//
// Pure parts: beacon codec (byte-exact big-endian layout), Range parsing, /api/library JSON round
// trip (escaping, UTF-8, \u escapes), IPv4 text. Then an end-to-end run over loopback: one instance
// serves a catalogue and talks to itself as a manual peer (127.0.0.1:<port>), exactly as two
// consoles would: library fetch, blocking ranged reads from two threads, read-ahead streams with
// seeks, raw HTTP edge cases (HEAD, 416, keep-alive, ids that aren't in the catalogue), Save to
// Local, share off. The allocator trap must see no heap call while the service runs.
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ftw.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "core/cc_endian.h"
#include "core/cc_thread.h"
#include "input/kb_mouse.h"
#include "net/midi_udp.h"
#include "net/peer_stream.h"
#include "storage/vfs.h"
#include "test_harness.h"

static char g_root[256];

static int rm_cb(const char *path, const struct stat *sb, int flag, struct FTW *ftw)
{
	(void)sb;
	(void)flag;
	(void)ftw;
	return remove(path);
}

static uint32_t g_rng = 0xC0FFEE11u;
static uint32_t rnd(void)
{
	g_rng ^= g_rng << 13;
	g_rng ^= g_rng >> 17;
	g_rng ^= g_rng << 5;
	return g_rng;
}

// --- Beacon ------------------------------------------------------------------------------------
static void test_beacon(void)
{
	cc_peer_beacon_t b;
	memset(&b, 0, sizeof b);
	b.ip = (192u << 24) | (168u << 16) | (1u << 8) | 20u;
	b.http_port = 36036;
	b.library_generation = 0x01020304u;
	b.counts[0] = 12;
	b.counts[1] = 0x0203;
	b.counts[2] = 0;
	b.counts[3] = 65535;
	strcpy(b.handle, "ChromeKid 360");
	b.instance = 0xA1B2C3D4u;
	uint8_t pkt[CC_PEER_BEACON_BYTES];
	memset(pkt, 0xAA, sizeof pkt);
	cc_peer_beacon_encode(&b, pkt);
	static const uint8_t head[28] = {
		'C', 'C', 'B', 'X', 1, 0, 0x8C, 0xC4,           // magic, version, reserved, port 36036
		192, 168, 1, 20,                                // ip
		0xA1, 0xB2, 0xC3, 0xD4,                         // instance
		0x01, 0x02, 0x03, 0x04,                         // generation
		0x00, 0x0C, 0x02, 0x03, 0x00, 0x00, 0xFF, 0xFF, // counts
	};
	EXPECT(!memcmp(pkt, head, sizeof head));
	EXPECT(!memcmp(pkt + 28, "ChromeKid 360", 13) && pkt[41] == 0);
	bool tail_zero = true;
	for (int i = 41; i < CC_PEER_BEACON_BYTES; i++)
		tail_zero &= pkt[i] == 0;
	EXPECT(tail_zero);
	cc_peer_beacon_t d;
	EXPECT(cc_peer_beacon_decode(pkt, sizeof pkt, &d));
	EXPECT(d.ip == b.ip && d.http_port == 36036 && d.library_generation == b.library_generation);
	EXPECT(d.instance == b.instance && !strcmp(d.handle, "ChromeKid 360"));
	EXPECT(d.counts[0] == 12 && d.counts[1] == 0x0203 && d.counts[2] == 0 && d.counts[3] == 65535);
	// A 15-character gamertag fills the field and stays terminated.
	strcpy(b.handle, "ABCDEFGHIJKLMNO");
	cc_peer_beacon_encode(&b, pkt);
	EXPECT(cc_peer_beacon_decode(pkt, sizeof pkt, &d) && !strcmp(d.handle, "ABCDEFGHIJKLMNO"));
	EXPECT(!cc_peer_beacon_decode(pkt, 63, &d));
	pkt[0] = 'X';
	EXPECT(!cc_peer_beacon_decode(pkt, sizeof pkt, &d));
	pkt[0] = 'C';
	pkt[4] = 2; // a future protocol version is ignored
	EXPECT(!cc_peer_beacon_decode(pkt, sizeof pkt, &d));
	// Flags byte 5, bit 0: the sender's "Share My Library" switch (sent even when off).
	b.sharing = true;
	cc_peer_beacon_encode(&b, pkt);
	EXPECT(pkt[5] == 1 && cc_peer_beacon_decode(pkt, sizeof pkt, &d) && d.sharing);
	b.sharing = false;
	cc_peer_beacon_encode(&b, pkt);
	EXPECT(pkt[5] == 0 && cc_peer_beacon_decode(pkt, sizeof pkt, &d) && !d.sharing);
}

// --- Range ---------------------------------------------------------------------------------------
static void test_range(void)
{
	uint64_t f = 0, l = 0;
	EXPECT(cc_http_parse_range("bytes=0-99", 1000, &f, &l) && f == 0 && l == 99);
	EXPECT(cc_http_parse_range("bytes=100-", 1000, &f, &l) && f == 100 && l == 999);
	EXPECT(cc_http_parse_range("bytes=-100", 1000, &f, &l) && f == 900 && l == 999);
	EXPECT(cc_http_parse_range("bytes=-5000", 1000, &f, &l) && f == 0 && l == 999);
	EXPECT(cc_http_parse_range("bytes=990-5000", 1000, &f, &l) && f == 990 && l == 999);
	EXPECT(cc_http_parse_range("Bytes = 5-5 ", 1000, &f, &l) && f == 5 && l == 5);
	EXPECT(cc_http_parse_range("bytes=999-999", 1000, &f, &l) && f == 999 && l == 999);
	EXPECT(!cc_http_parse_range("bytes=1000-", 1000, &f, &l)); // past the end
	EXPECT(!cc_http_parse_range("bytes=1000-2000", 1000, &f, &l));
	EXPECT(!cc_http_parse_range("bytes=-0", 1000, &f, &l));
	EXPECT(!cc_http_parse_range("bytes=0-", 0, &f, &l)); // empty file
	EXPECT(!cc_http_parse_range("bytes=5-4", 1000, &f, &l)); // malformed
	EXPECT(!cc_http_parse_range("bytes=abc", 1000, &f, &l));
	EXPECT(!cc_http_parse_range("bytes=-", 1000, &f, &l));
	EXPECT(!cc_http_parse_range("items=0-5", 1000, &f, &l));
	EXPECT(!cc_http_parse_range("bytes=0-5,10-20", 1000, &f, &l));
	EXPECT(!cc_http_parse_range("bytes=99999999999999999999-", 1000, &f, &l));
	EXPECT(!cc_http_parse_range(NULL, 1000, &f, &l));
	EXPECT(cc_http_parse_range("bytes=4294967296-", 8589934592ull, &f, &l) && f == 4294967296ull &&
		l == 8589934591ull); // > 4 GB DVD rips
}

// --- Library JSON -----------------------------------------------------------------------------------
static cc_peer_catalog_t g_cat, g_cat2;

static void test_library_json(void)
{
	memset(&g_cat, 0, sizeof g_cat);
	g_cat.generation = 77;
	g_cat.count = 4;
	cc_peer_item_t *a = &g_cat.items[0];
	a->id = 0xDEADBEEFu;
	a->category = CC_SHARE_MUSIC;
	a->has_cover = 1;
	a->track_count = 14;
	a->art_seed = 4000000000u;
	a->art_color = 0xFF8800u;
	a->size = 5000000000ull;
	a->rate = 48000;
	a->duration_ms = 3723000;
	strcpy(a->title, "He said \"hi\" \\ back\\slash\ttab\nline");
	strcpy(a->artist, "Caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC \xF0\x9F\x8E\xB5");
	strcpy(a->ext, ".wav");
	strcpy(a->path, "hdd:\\Music\\secret.wav");
	cc_peer_item_t *b = &g_cat.items[1];
	b->id = 2;
	b->category = CC_SHARE_VIDEO;
	strcpy(b->title, "Latin-1 \xE9t\xE9"); // stray bytes, not UTF-8
	strcpy(b->ext, ".vob");
	cc_peer_item_t *c = &g_cat.items[2];
	c->id = 3;
	c->category = CC_SHARE_PROJECTS;
	strcpy(c->title, "Hidden project");
	cc_peer_item_t *d = &g_cat.items[3];
	d->id = 4;
	d->category = CC_SHARE_SAMPLES;
	strcpy(d->title, "Ctl\x01" "char");
	strcpy(d->ext, ".x360g");

	static char json[CC_PEER_LIBRARY_JSON_MAX];
	const bool shared[CC_SHARE_COUNT] = { true, true, true, false };
	const size_t n = cc_peer_library_json(&g_cat, shared, json, sizeof json);
	EXPECT(n > 0 && n == strlen(json));
	EXPECT(!strstr(json, "Hidden project") && !strstr(json, "secret") && !strstr(json, "hdd:"));
	bool no_ctl = true;
	for (size_t i = 0; i < n; i++)
		no_ctl &= (unsigned char)json[i] >= 0x20;
	EXPECT(no_ctl);
	EXPECT(strstr(json, "\\\"hi\\\"") && strstr(json, "\\\\ back\\\\slash\\ttab\\nline"));
	EXPECT(strstr(json, "\\u00e9t\\u00e9") && strstr(json, "\\u0001"));
	EXPECT(strstr(json, "Caf\xC3\xA9")); // valid UTF-8 passes through
	EXPECT(cc_peer_library_parse(json, n, &g_cat2));
	EXPECT(g_cat2.count == 3 && g_cat2.generation == 77);
	const cc_peer_item_t *p = &g_cat2.items[0];
	EXPECT(p->id == 0xDEADBEEFu && p->category == CC_SHARE_MUSIC && p->has_cover == 1 && p->track_count == 14);
	EXPECT(p->art_seed == 4000000000u && p->art_color == 0xFF8800u && p->size == 5000000000ull);
	EXPECT(p->rate == 48000 && p->duration_ms == 3723000);
	EXPECT(!strcmp(p->title, a->title) && !strcmp(p->artist, a->artist) && !strcmp(p->ext, ".wav"));
	EXPECT(p->path[0] == 0 && p->cover_path[0] == 0);
	EXPECT(!strcmp(g_cat2.items[1].title, "Latin-1 \xC3\xA9t\xC3\xA9")); // read back as U+00E9
	EXPECT(g_cat2.items[2].id == 4 && !strcmp(g_cat2.items[2].title, "Ctl\x01" "char"));
	EXPECT(!strcmp(g_cat2.items[2].ext, ".x360g"));

	// Hand-written JSON: whitespace, unknown keys, \u escapes with a surrogate pair, key order.
	const char *hand = " { \"items\" : [ { \"title\":\"\\u266B \\ud83c\\udfb5 \\/ok\", \"future\":{\"a\":[1,2,{}]},"
					   " \"cat\":2, \"id\":9, \"size\":12.0e0 } ], \"generation\": 5, \"x\": null } ";
	EXPECT(cc_peer_library_parse(hand, strlen(hand), &g_cat2));
	EXPECT(g_cat2.count == 1 && g_cat2.generation == 5 && g_cat2.items[0].id == 9 &&
		g_cat2.items[0].category == CC_SHARE_SAMPLES && g_cat2.items[0].size == 12);
	EXPECT(!strcmp(g_cat2.items[0].title, "\xE2\x99\xAB \xF0\x9F\x8E\xB5 /ok"));
	// Truncation keeps whole characters.
	char longt[200] = "";
	for (int i = 0; i < 40; i++)
		strcat(longt, "\xC3\xA9"); // 80 bytes of é
	char doc[400];
	snprintf(doc, sizeof doc, "{\"items\":[{\"id\":1,\"cat\":0,\"title\":\"%s\"}]}", longt);
	EXPECT(cc_peer_library_parse(doc, strlen(doc), &g_cat2) && strlen(g_cat2.items[0].title) == 62);
	// Malformed documents.
	EXPECT(!cc_peer_library_parse("{\"items\":[{\"id\":1", 17, &g_cat2) && g_cat2.count == 0);
	EXPECT(!cc_peer_library_parse("{\"items\":[{\"title\":\"x\\q\"}]}", 26, &g_cat2));
	EXPECT(!cc_peer_library_parse("[]", 2, &g_cat2));
	EXPECT(!cc_peer_library_parse("", 0, &g_cat2));
	// Doesn't fit: 0, never a cut document.
	EXPECT(cc_peer_library_json(&g_cat, shared, json, 100) == 0);
	// Nothing shared / no catalogue.
	const bool none[CC_SHARE_COUNT] = { false, false, false, false };
	EXPECT(cc_peer_library_json(&g_cat, none, json, sizeof json) > 0 && strstr(json, "\"items\":[]"));
	EXPECT(cc_peer_library_json(NULL, shared, json, sizeof json) > 0 && cc_peer_library_parse(json, strlen(json), &g_cat2) &&
		g_cat2.count == 0);
	// A full catalogue of long titles fits the document limit.
	memset(&g_cat2, 0, sizeof g_cat2);
	g_cat2.count = CC_PEER_MAX_ITEMS;
	for (uint32_t i = 0; i < CC_PEER_MAX_ITEMS; i++) {
		cc_peer_item_t *it = &g_cat2.items[i];
		it->id = 0xFFFFFFF0u + i;
		it->category = (uint8_t)(i % CC_SHARE_COUNT);
		it->size = 0xFFFFFFFFFFull;
		memset(it->title, 'T', CC_PEER_TITLE_MAX - 1);
		memset(it->artist, 'A', CC_PEER_ARTIST_MAX - 1);
		strcpy(it->ext, ".x360g");
	}
	const bool all[CC_SHARE_COUNT] = { true, true, true, true };
	EXPECT(cc_peer_library_json(&g_cat2, all, json, sizeof json) > 0);
}

static void test_ip(void)
{
	uint32_t ip = 0;
	EXPECT(cc_peer_ip_parse("192.168.1.20", &ip) && ip == 0xC0A80114u);
	EXPECT(cc_peer_ip_parse("0.0.0.0", &ip) && ip == 0);
	EXPECT(cc_peer_ip_parse("255.255.255.255", &ip) && ip == 0xFFFFFFFFu);
	EXPECT(cc_peer_ip_parse(" 10.0.0.1 ", &ip) && ip == 0x0A000001u);
	EXPECT(!cc_peer_ip_parse("256.1.1.1", &ip));
	EXPECT(!cc_peer_ip_parse("1.2.3", &ip));
	EXPECT(!cc_peer_ip_parse("1.2.3.4.5", &ip));
	EXPECT(!cc_peer_ip_parse("1.2.3.4:36036", &ip)); // ports belong to cc_peer_add_manual
	EXPECT(!cc_peer_ip_parse("a.b.c.d", &ip));
	EXPECT(!cc_peer_ip_parse("1..2.3", &ip));
	EXPECT(!cc_peer_ip_parse("0001.2.3.4", &ip));
	EXPECT(!cc_peer_ip_parse("", &ip));
	char t[16];
	cc_peer_ip_format(0xC0A80114u, t, sizeof t);
	EXPECT(!strcmp(t, "192.168.1.20"));
	cc_peer_ip_format(0xFFFFFFFFu, t, sizeof t);
	EXPECT(!strcmp(t, "255.255.255.255"));
	cc_peer_ip_format(0, t, sizeof t);
	EXPECT(!strcmp(t, "0.0.0.0"));
	cc_peer_ip_format(0xC0A80114u, t, 8);
	EXPECT(strlen(t) == 7);
	EXPECT(!strcmp(cc_share_cat_name(CC_SHARE_VIDEO), "VIDEOS") && !strcmp(cc_share_cat_name(CC_SHARE_COUNT), ""));
}

// --- End to end ----------------------------------------------------------------------------------
enum { SONG_BYTES = 300001, VIDEO_BYTES = 2u * 1024 * 1024 + 12345 };
static uint8_t g_song[SONG_BYTES], g_video[VIDEO_BYTES];
static uint8_t g_buf[VIDEO_BYTES];
static cc_peer_catalog_t g_local;
static uint16_t g_port;

static bool put_file(const char *path, const void *data, size_t n)
{
	char dir[CC_PATH_MAX];
	cc_path_parent(path, dir, sizeof dir);
	cc_vfs_mkdirs(dir);
	return cc_vfs_write_atomic(path, data, n);
}

// A raw HTTP exchange against the local server; reads until the server closes (or 2 s).
static size_t raw_http(const char *req, char *resp, size_t cap)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		return 0;
	struct sockaddr_in a;
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_port = htons(g_port);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	size_t n = 0;
	if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0 && send(fd, req, strlen(req), MSG_NOSIGNAL) > 0) {
		for (;;) {
			struct pollfd p = { fd, POLLIN, 0 };
			if (poll(&p, 1, 2000) <= 0 || n + 1 >= cap)
				break;
			const ssize_t r = recv(fd, resp + n, cap - 1 - n, 0);
			if (r <= 0)
				break;
			n += (size_t)r;
		}
	}
	resp[n] = 0;
	close(fd);
	return n;
}

static int count_of(const char *s, const char *needle)
{
	int c = 0;
	for (const char *p = strstr(s, needle); p; p = strstr(p + 1, needle))
		c++;
	return c;
}

typedef struct {
	uint32_t slot;
	int bad;
	uint32_t seed;
} reader_ctx_t;

static void *reader_thread(void *arg)
{
	reader_ctx_t *r = (reader_ctx_t *)arg;
	static uint8_t bufs[2][200000];
	uint8_t *buf = bufs[r->seed & 1];
	uint32_t s = r->seed;
	for (int i = 0; i < 25; i++) {
		s = s * 1664525u + 1013904223u;
		const uint64_t off = s % VIDEO_BYTES;
		s = s * 1664525u + 1013904223u;
		const size_t len = 1 + s % sizeof bufs[0];
		const int64_t got = cc_peer_read_at(r->slot, 0x0000B0B0u, off, buf, len);
		const uint64_t expect = off + len > VIDEO_BYTES ? VIDEO_BYTES - off : len;
		if (got != (int64_t)expect || memcmp(buf, g_video + off, (size_t)expect))
			r->bad++;
	}
	return NULL;
}

static bool wait_for(bool (*cond)(void *), void *ctx, uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 5) {
		cc_peer_tick();
		if (cond(ctx))
			return true;
		cc_thread_sleep_ms(5);
	}
	return cond(ctx);
}

static bool peer_online(void *ctx)
{
	uint32_t *slot = (uint32_t *)ctx;
	static cc_peer_view_t v;
	cc_peer_view(&v);
	for (uint32_t i = 0; i < v.peer_count; i++)
		if (v.peers[i].manual && v.peers[i].state == CC_PEER_ST_ONLINE && v.peers[i].port == g_port) {
			*slot = v.peers[i].slot;
			const cc_peer_catalog_t *c = cc_peer_library(*slot);
			return c && c->count == 2;
		}
	return false;
}

static bool library_empty(void *ctx)
{
	const cc_peer_catalog_t *c = cc_peer_library(*(uint32_t *)ctx);
	return c && c->count == 0;
}

static bool save_done(void *ctx)
{
	(void)ctx;
	cc_peer_save_status_t st;
	cc_peer_save_status(&st);
	return st.done;
}

static void test_end_to_end(void)
{
	for (size_t i = 0; i < SONG_BYTES; i++)
		g_song[i] = (uint8_t)(rnd() >> 24);
	for (size_t i = 0; i < VIDEO_BYTES; i++)
		g_video[i] = (uint8_t)(rnd() >> 16);
	EXPECT(put_file("hdd:\\Music\\Album\\01 Track One.wav", g_song, SONG_BYTES));
	EXPECT(put_file("hdd:\\Video\\DVD\\VTS_01_1.VOB", g_video, VIDEO_BYTES));
	EXPECT(put_file("hdd:\\Music\\Album\\cover.jpg", "JPEGDATA", 8));
	EXPECT(put_file("hdd:\\Projects\\beat.x360g", "X36G", 4));

	memset(&g_local, 0, sizeof g_local);
	g_local.generation = 1;
	g_local.count = 3;
	cc_peer_item_t *song = &g_local.items[0];
	song->id = 0x00001234u;
	song->category = CC_SHARE_MUSIC;
	song->has_cover = 1;
	song->size = SONG_BYTES;
	song->rate = 48000;
	strcpy(song->title, "Track: One?");
	strcpy(song->artist, "Cold \"Chrome\"");
	strcpy(song->ext, ".wav");
	strcpy(song->path, "hdd:\\Music\\Album\\01 Track One.wav");
	strcpy(song->cover_path, "hdd:\\Music\\Album\\cover.jpg");
	cc_peer_item_t *vid = &g_local.items[1];
	vid->id = 0x0000B0B0u;
	vid->category = CC_SHARE_VIDEO;
	vid->size = 0; // unknown: the client learns it from Content-Range
	strcpy(vid->title, "My DVD");
	strcpy(vid->ext, ".vob");
	strcpy(vid->path, "hdd:\\Video\\DVD\\VTS_01_1.VOB");
	cc_peer_item_t *proj = &g_local.items[2];
	proj->id = 0x00000777u;
	proj->category = CC_SHARE_PROJECTS;
	proj->size = 4;
	strcpy(proj->title, "beat");
	strcpy(proj->ext, ".x360g");
	strcpy(proj->path, "hdd:\\Projects\\beat.x360g");

	const unsigned long heap_start = cc_test_heap_calls();
	cc_peer_config_t cfg = { 0 };
	cfg.beacon = false;
	cfg.settings_path = "hdd:\\ColdChromeBox360\\peers.cfg";
	cfg.save_root = "hdd:\\Saved";
	bool up = false;
	for (uint16_t p = 36136; p < 36150 && !up; p++) {
		cfg.port = p;
		g_port = p;
		up = cc_peer_init(&cfg);
	}
	EXPECT(up);
	if (!up)
		return;
	EXPECT(cc_peer_running());
	// cc_thread's host trampoline frees its start block inside the new thread: let both get going.
	cc_thread_sleep_ms(50);
	const unsigned long heap_running = cc_test_heap_calls();

	EXPECT(!cc_peer_share_enabled()); // default: nothing exposed
	EXPECT(cc_peer_share_category(CC_SHARE_MUSIC) && cc_peer_share_category(CC_SHARE_PROJECTS));
	cc_peer_publish_catalog(&g_local);
	cc_peer_set_share_category(CC_SHARE_PROJECTS, false);
	cc_peer_set_share_enabled(true);
	char addr[32];
	snprintf(addr, sizeof addr, "127.0.0.1:%u", (unsigned)g_port);
	EXPECT(!cc_peer_add_manual("not an ip"));
	EXPECT(cc_peer_add_manual(addr));
	EXPECT(cc_peer_add_manual(addr)); // already there: fine, no duplicate

	uint32_t slot = 0xFFFFFFFFu;
	EXPECT(wait_for(peer_online, &slot, 5000));
	static cc_peer_view_t v;
	cc_peer_view(&v);
	EXPECT(v.online && v.peer_count == 1 && !strncmp(v.my_handle, "HOST-", 5));
	EXPECT(v.peer_count == 1 && !strcmp(v.peers[0].ip_text, "127.0.0.1") && !strcmp(v.peers[0].handle, v.my_handle));
	EXPECT(v.peers[0].counts[CC_SHARE_MUSIC] == 1 && v.peers[0].counts[CC_SHARE_VIDEO] == 1 &&
		v.peers[0].counts[CC_SHARE_PROJECTS] == 0);
	const cc_peer_catalog_t *lib = cc_peer_library(slot);
	EXPECT(lib && lib->count == 2);
	if (!lib || lib->count != 2 || slot >= CC_PEER_MAX)
		goto done;
	EXPECT(lib->items[0].id == 0x1234u && !strcmp(lib->items[0].title, "Track: One?") &&
		!strcmp(lib->items[0].artist, "Cold \"Chrome\"") && lib->items[0].size == SONG_BYTES &&
		lib->items[0].has_cover && lib->items[0].path[0] == 0);
	EXPECT(lib->items[1].id == 0xB0B0u && lib->items[1].category == CC_SHARE_VIDEO);
	uint32_t idx[4];
	EXPECT(cc_peer_library_filter(slot, CC_SHARE_VIDEO, idx, 4) == 1 && idx[0] == 1);
	EXPECT(cc_peer_library_filter(slot, CC_SHARE_PROJECTS, idx, 4) == 0);

	// Blocking ranged reads: random ranges, the end, past the end.
	{
		int bad = 0;
		for (int i = 0; i < 40; i++) {
			const uint64_t off = rnd() % SONG_BYTES;
			const size_t len = 1 + rnd() % 150000;
			const int64_t got = cc_peer_read_at(slot, 0x1234u, off, g_buf, len);
			const uint64_t expect = off + len > SONG_BYTES ? SONG_BYTES - off : len;
			if (got != (int64_t)expect || memcmp(g_buf, g_song + off, (size_t)expect))
				bad++;
		}
		EXPECT(bad == 0);
		EXPECT(cc_peer_read_at(slot, 0x1234u, 0, g_buf, SONG_BYTES) == SONG_BYTES && !memcmp(g_buf, g_song, SONG_BYTES));
		EXPECT(cc_peer_read_at(slot, 0x1234u, SONG_BYTES - 1, g_buf, 10) == 1 && g_buf[0] == g_song[SONG_BYTES - 1]);
		EXPECT(cc_peer_read_at(slot, 0x1234u, SONG_BYTES, g_buf, 10) == 0);
		EXPECT(cc_peer_read_at(slot, 0x1234u, SONG_BYTES + 5000, g_buf, 10) == 0);
		EXPECT(cc_peer_read_at(slot, 0xBADu, 0, g_buf, 10) == -1); // not in the catalogue: 404
		EXPECT(cc_peer_read_at(slot, 0x777u, 0, g_buf, 4) == -1);  // category not shared: 403
		EXPECT(cc_peer_read_at(CC_PEER_MAX - 1, 0x1234u, 0, g_buf, 4) == -1); // no such peer
		uint64_t size = 0;
		EXPECT(cc_peer_item_size(slot, 0x1234u, &size) && size == SONG_BYTES);
		EXPECT(cc_peer_item_size(slot, 0xB0B0u, &size) && size == VIDEO_BYTES); // by a Range probe
		// The whole multi-MB file through one call (several Range GETs).
		EXPECT(cc_peer_read_at(slot, 0xB0B0u, 0, g_buf, VIDEO_BYTES) == VIDEO_BYTES && !memcmp(g_buf, g_video, VIDEO_BYTES));
	}
	// Two worker threads at once, each on its own kept-alive connection.
	{
		pthread_t t[2];
		reader_ctx_t r[2] = { { slot, 0, 1 }, { slot, 0, 2 } };
		for (int i = 0; i < 2; i++)
			pthread_create(&t[i], NULL, reader_thread, &r[i]);
		for (int i = 0; i < 2; i++)
			pthread_join(t[i], NULL);
		EXPECT(r[0].bad == 0 && r[1].bad == 0);
	}

	// Read-ahead streams: whole video (size learned from the server), then seeks.
	{
		cc_peer_stream_id_t s = cc_peer_stream_open(slot, 0xB0B0u, 0);
		EXPECT(s >= 0);
		size_t have = 0;
		for (int spins = 0; have < VIDEO_BYTES && spins < 20000; spins++) {
			const size_t want = 1 + rnd() % 70000;
			const size_t n = cc_peer_stream_read(s, g_buf + have, have + want > VIDEO_BYTES ? VIDEO_BYTES - have : want);
			have += n;
			cc_peer_stream_status_t st;
			cc_peer_stream_status(s, &st);
			if (st.failed)
				break;
			if (!n)
				cc_thread_sleep_ms(1);
		}
		EXPECT(have == VIDEO_BYTES && !memcmp(g_buf, g_video, VIDEO_BYTES));
		cc_peer_stream_status_t st;
		for (int i = 0; i < 200; i++) {
			cc_peer_stream_status(s, &st);
			if (st.eof)
				break;
			cc_thread_sleep_ms(1);
		}
		EXPECT(st.eof && !st.failed && st.size == VIDEO_BYTES && st.read_pos == VIDEO_BYTES && st.buffered == 0);
		EXPECT(cc_peer_stream_read(s, g_buf, 100) == 0);
		bool seeks_ok = true;
		for (int k = 0; k < 6; k++) {
			const uint64_t off = rnd() % VIDEO_BYTES;
			cc_peer_stream_seek(s, off);
			const size_t want = 1 + rnd() % 200000;
			const size_t expect = off + want > VIDEO_BYTES ? VIDEO_BYTES - (size_t)off : want;
			size_t got = 0;
			for (int spins = 0; got < expect && spins < 5000; spins++) {
				const size_t n = cc_peer_stream_read(s, g_buf + got, expect - got);
				got += n;
				if (!n)
					cc_thread_sleep_ms(1);
			}
			cc_peer_stream_status(s, &st);
			seeks_ok &= got == expect && !memcmp(g_buf, g_video + off, expect) && st.read_pos == off + expect;
		}
		EXPECT(seeks_ok);
		cc_peer_stream_close(s);
		cc_peer_stream_status(s, &st);
		EXPECT(st.failed); // closed
		// A song stream opened mid-file, plus an item that doesn't exist (fails, never hangs).
		s = cc_peer_stream_open(slot, 0x1234u, 1000);
		cc_peer_stream_id_t bad = cc_peer_stream_open(slot, 0xBADu, 0);
		EXPECT(s >= 0 && bad >= 0 && bad != s);
		size_t got = 0;
		for (int spins = 0; got < SONG_BYTES - 1000 && spins < 5000; spins++) {
			const size_t n = cc_peer_stream_read(s, g_buf + got, SONG_BYTES - 1000 - got);
			got += n;
			if (!n)
				cc_thread_sleep_ms(1);
		}
		EXPECT(got == SONG_BYTES - 1000 && !memcmp(g_buf, g_song + 1000, got));
		for (int i = 0; i < 2000; i++) {
			cc_peer_stream_status(bad, &st);
			if (st.failed)
				break;
			cc_thread_sleep_ms(1);
		}
		EXPECT(st.failed);
		cc_peer_stream_close(s);
		cc_peer_stream_close(bad);
		EXPECT(cc_peer_stream_open(CC_PEER_MAX - 1, 0x1234u, 0) == -1);
	}

	// The server, raw.
	{
		static char resp[8192];
		char req[256];
		snprintf(req, sizeof req, "HEAD /stream/00001234 HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
		raw_http(req, resp, sizeof resp);
		EXPECT(!strncmp(resp, "HTTP/1.1 200 OK", 15) && strstr(resp, "Content-Length: 300001\r\n") &&
			strstr(resp, "Accept-Ranges: bytes") && strstr(resp, "Content-Type: audio/wav") &&
			strstr(resp, "\r\n\r\n")[4] == 0);
		snprintf(req, sizeof req, "GET /stream/00001234 HTTP/1.1\r\nRange: bytes=300001-\r\nConnection: close\r\n\r\n");
		raw_http(req, resp, sizeof resp);
		EXPECT(!strncmp(resp, "HTTP/1.1 416", 12) && strstr(resp, "Content-Range: bytes */300001"));
		snprintf(req, sizeof req, "GET /stream/1234 HTTP/1.1\r\nRange: bytes=-3\r\nConnection: close\r\n\r\n");
		size_t n = raw_http(req, resp, sizeof resp);
		EXPECT(!strncmp(resp, "HTTP/1.1 206", 12) && strstr(resp, "Content-Range: bytes 299998-300000/300001") &&
			n >= 3 && !memcmp(resp + n - 3, g_song + SONG_BYTES - 3, 3));
		snprintf(req, sizeof req, "GET /stream/1234 HTTP/1.1\r\nRange: bytes=9-2\r\nConnection: close\r\n\r\n");
		raw_http(req, resp, sizeof resp);
		EXPECT(!strncmp(resp, "HTTP/1.1 200", 12)); // malformed Range is ignored
		// Keep-alive: three requests on one connection, the last closing it.
		snprintf(req, sizeof req,
			"GET /api/hello HTTP/1.1\r\n\r\nHEAD /cover/00001234 HTTP/1.1\r\n\r\n"
			"GET /cover/00001234 HTTP/1.1\r\nConnection: close\r\n\r\n");
		n = raw_http(req, resp, sizeof resp);
		EXPECT(count_of(resp, "HTTP/1.1 200 OK") == 3 && strstr(resp, "\"app\":\"ColdChromeBox360\"") &&
			strstr(resp, "image/jpeg") && n > 8 && !memcmp(resp + n - 8, "JPEGDATA", 8));
		// Nothing but catalogue ids, ever.
		const char *bad[] = { "/stream/../../etc/passwd", "/stream/hdd:%5CMusic", "/stream/", "/stream/123456789",
			"/stream/0000BEEF", "/cover/0000B0B0", "/etc/passwd", "/" };
		int not_found = 0;
		for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
			snprintf(req, sizeof req, "GET %s HTTP/1.1\r\nConnection: close\r\n\r\n", bad[i]);
			raw_http(req, resp, sizeof resp);
			not_found += !strncmp(resp, "HTTP/1.1 404", 12);
		}
		EXPECT(not_found == (int)(sizeof bad / sizeof bad[0]));
		snprintf(req, sizeof req, "GET /stream/00000777 HTTP/1.1\r\nConnection: close\r\n\r\n");
		raw_http(req, resp, sizeof resp);
		EXPECT(!strncmp(resp, "HTTP/1.1 403", 12));
		snprintf(req, sizeof req, "DELETE /stream/00001234 HTTP/1.1\r\nConnection: close\r\n\r\n");
		raw_http(req, resp, sizeof resp);
		EXPECT(!strncmp(resp, "HTTP/1.1 405", 12));
		snprintf(req, sizeof req, "garbage\r\n\r\n");
		raw_http(req, resp, sizeof resp);
		EXPECT(!strncmp(resp, "HTTP/1.1 400", 12));
		snprintf(req, sizeof req, "GET /api/library HTTP/1.0\r\n\r\n");
		raw_http(req, resp, sizeof resp);
		EXPECT(!strncmp(resp, "HTTP/1.1 200", 12) && strstr(resp, "Connection: close") && strstr(resp, "My DVD") &&
			!strstr(resp, "beat") && !strstr(resp, "hdd:"));
	}

	// Save to Local HDD.
	{
		EXPECT(!cc_peer_save_local(slot, 0xBADu, NULL));
		EXPECT(cc_peer_save_local(slot, 0x1234u, NULL));
		EXPECT(!cc_peer_save_local(slot, 0x1234u, NULL) || save_done(NULL)); // one at a time
		EXPECT(wait_for(save_done, NULL, 5000));
		cc_peer_save_status_t st;
		cc_peer_save_status(&st);
		EXPECT(st.done && !st.failed && st.copied == SONG_BYTES && st.total == SONG_BYTES);
		char want[CC_PATH_MAX];
		snprintf(want, sizeof want, "hdd:\\Saved\\%s\\Track_ One_.wav", v.my_handle);
		EXPECT(!strcmp(st.dest, want));
		size_t len = 0;
		EXPECT(cc_vfs_read_all(st.dest, g_buf, sizeof g_buf, &len) && len == SONG_BYTES && !memcmp(g_buf, g_song, len));
		char part[CC_PATH_MAX + 8];
		snprintf(part, sizeof part, "%s.part", st.dest);
		EXPECT(!cc_vfs_exists(part));
		EXPECT(strlen(cc_path_basename(st.dest)) <= 37);
		// The video, to another root, cancelled straight away: no file, no .part.
		EXPECT(cc_peer_save_local(slot, 0xB0B0u, "hdd:\\Other"));
		cc_peer_save_cancel();
		EXPECT(wait_for(save_done, NULL, 5000));
		cc_peer_save_status(&st);
		snprintf(part, sizeof part, "%s.part", st.dest);
		EXPECT(st.done && ((st.failed && !cc_vfs_exists(st.dest)) || (!st.failed && st.copied == VIDEO_BYTES)));
		EXPECT(!cc_vfs_exists(part));
	}

	// Share off: nothing is served, and the remote library empties.
	{
		cc_peer_set_share_enabled(false);
		static char resp[4096];
		bool forbidden = false;
		for (int i = 0; i < 200 && !forbidden; i++) {
			raw_http("GET /stream/00001234 HTTP/1.1\r\nConnection: close\r\n\r\n", resp, sizeof resp);
			forbidden = !strncmp(resp, "HTTP/1.1 403", 12);
			if (!forbidden)
				cc_thread_sleep_ms(5);
		}
		EXPECT(forbidden);
		EXPECT(cc_peer_read_at(slot, 0x1234u, 0, g_buf, 16) == -1);
		cc_peer_refresh(slot);
		EXPECT(wait_for(library_empty, &slot, 5000));
		cc_peer_view(&v);
		EXPECT(v.peer_count == 1 && v.peers[0].counts[0] == 0 && v.bytes_served > 0 && v.bytes_fetched > 0);
	}

done:
	// No heap while the service ran (cc_thread's own host bookkeeping happens at start and join).
	EXPECT(cc_test_heap_calls() == heap_running);
	if (cc_test_heap_calls() != heap_running)
		fprintf(stderr, "  peer_stream made %lu heap calls\n", cc_test_heap_calls() - heap_running);
	cc_peer_shutdown();
	EXPECT(!cc_peer_running());
	EXPECT(cc_test_heap_calls() - heap_start <= 8); // 2 threads x (malloc+free) x 2 in cc_thread.c (host)
	// Settings persisted: share off (the last change), projects off, the manual peer.
	static char cfgtxt[2048];
	size_t len = 0;
	EXPECT(cc_vfs_read_all("hdd:\\ColdChromeBox360\\peers.cfg", cfgtxt, sizeof cfgtxt - 1, &len));
	cfgtxt[len] = 0;
	EXPECT(strstr(cfgtxt, "share=0") && strstr(cfgtxt, "projects=0") && strstr(cfgtxt, "music=1") &&
		strstr(cfgtxt, addr));
	// Restart: the settings come back, and the service stops/starts cleanly.
	EXPECT(cc_peer_init(&cfg));
	EXPECT(!cc_peer_share_enabled() && !cc_peer_share_category(CC_SHARE_PROJECTS));
	cc_peer_view(&v);
	EXPECT(v.peer_count == 1 && v.peers[0].manual);
	cc_peer_remove_manual(v.peers[0].slot);
	cc_peer_view(&v);
	EXPECT(v.peer_count == 0);
	cc_peer_publish_catalog(NULL);
	cc_peer_shutdown();
	EXPECT(!cc_peer_running());
}

// Network not up at boot: cc_peer_init starts the threads anyway, reports "retrying", and the
// service comes up by itself once the network does; calling init again while retrying is safe.
static bool peer_view_online(void)
{
	static cc_peer_view_t v;
	cc_peer_view(&v);
	return v.online;
}

static void test_peer_retry(void)
{
	cc_peer_config_t cfg = { 0 };
	cfg.beacon = false;
	cfg.settings_path = "hdd:\\ColdChromeBox360\\peers_retry.cfg";
	cfg.save_root = "hdd:\\Saved";
	cfg.retry_ms = 50;
	cfg.port = 36161;
	cc_peer_simulate_offline(true);
	EXPECT(!cc_peer_init(&cfg));
	EXPECT(cc_peer_running()); // threads up, retrying
	static cc_peer_view_t v;
	cc_peer_view(&v);
	EXPECT(!v.online && v.retrying && !v.sharing);
	cc_thread_sleep_ms(120); // a few failed retries
	EXPECT(!peer_view_online());
	// Init again while retrying: restarts cleanly with the new configuration, still retrying.
	cfg.port = 36162;
	EXPECT(!cc_peer_init(&cfg) && cc_peer_running());
	// The network comes up: within a few retry periods the service is reachable.
	cc_peer_simulate_offline(false);
	bool up = false;
	for (int i = 0; i < 100 && !up; i++) {
		cc_thread_sleep_ms(20);
		up = peer_view_online();
	}
	EXPECT(up);
	cc_peer_view(&v);
	EXPECT(v.online && !v.retrying && !v.sharing); // master share stays OFF by default
	EXPECT(cc_peer_init(&cfg)); // already up: a no-op that says so
	// The server really listens: a manual peer pointed at ourselves gets online.
	char addr[32];
	snprintf(addr, sizeof addr, "127.0.0.1:%u", (unsigned)cfg.port);
	EXPECT(cc_peer_add_manual(addr));
	bool seen = false;
	for (int i = 0; i < 250 && !seen; i++) {
		cc_thread_sleep_ms(20);
		cc_peer_tick();
		cc_peer_view(&v);
		seen = v.peer_count == 1 && v.peers[0].state == CC_PEER_ST_ONLINE;
	}
	EXPECT(seen);
	EXPECT(seen && !v.peers[0].sharing); // it advertises itself with sharing off
	cc_peer_remove_manual(v.peers[0].slot);
	cc_peer_shutdown();
	EXPECT(!cc_peer_running());
	cc_vfs_remove("hdd:\\ColdChromeBox360\\peers_retry.cfg");
}

// --- MIDI over UDP -------------------------------------------------------------------------------
static void test_midi_parser(void)
{
	cc_midi_parser_t p;
	cc_midi_parser_reset(&p);
	cc_midi_msg_t m[16];
	// Note on, running status (two more notes), a clock tick in the middle of a message, CC, program.
	const uint8_t a[] = { 0x93, 60, 100, 62, 90, 0x40, 0xF8, 0, 0xB3, 7, 127, 0xC1, 5 };
	uint32_t n = cc_midi_parse(&p, a, sizeof a, 1234, m, 16);
	EXPECT(n == 6);
	EXPECT(m[0].status == 0x93 && m[0].data1 == 60 && m[0].data2 == 100 && m[0].length == 3 && m[0].time_ms == 1234);
	EXPECT(m[1].status == 0x93 && m[1].data1 == 62 && m[1].data2 == 90);
	EXPECT(m[2].status == 0xF8 && m[2].length == 1);
	EXPECT(m[3].status == 0x93 && m[3].data1 == 0x40 && m[3].data2 == 0);
	EXPECT(m[4].status == 0xB3 && m[4].data1 == 7 && m[4].data2 == 127);
	EXPECT(m[5].status == 0xC1 && m[5].data1 == 5 && m[5].length == 2);
	// SysEx skipped; stray data without status ignored; song position; a split message completes.
	cc_midi_parser_reset(&p);
	const uint8_t b[] = { 0x10, 0xF0, 0x7E, 0x01, 0x02, 0xF7, 0x22, 0xF2, 0x10, 0x01, 0x30, 0x90, 64 };
	n = cc_midi_parse(&p, b, sizeof b, 0, m, 16);
	EXPECT(n == 1 && m[0].status == 0xF2 && m[0].data1 == 0x10 && m[0].data2 == 0x01);
	const uint8_t c[] = { 127 };
	n = cc_midi_parse(&p, c, 1, 0, m, 16);
	EXPECT(n == 1 && m[0].status == 0x90 && m[0].data1 == 64 && m[0].data2 == 127);
	// Output bound.
	cc_midi_parser_reset(&p);
	const uint8_t d[] = { 0xF8, 0xF8, 0xF8, 0xF8 };
	EXPECT(cc_midi_parse(&p, d, sizeof d, 0, m, 2) == 2);
	// Encode.
	uint8_t e[3];
	cc_midi_msg_t on = { 0x91, 61, 200, 3, 0 };
	EXPECT(cc_midi_encode(&on, e) == 3 && e[0] == 0x91 && e[1] == 61 && e[2] == (200 & 0x7F));
	cc_midi_msg_t rt = { 0xFA, 0, 0, 1, 0 };
	EXPECT(cc_midi_encode(&rt, e) == 1 && e[0] == 0xFA);
	cc_midi_msg_t sx = { 0xF0, 0, 0, 1, 0 };
	EXPECT(cc_midi_encode(&sx, e) == 0);
}

static void test_midi_clock(void)
{
	cc_midi_clock_t c;
	cc_midi_clock_reset(&c);
	cc_midi_msg_t m = { 0xFA, 0, 0, 1, 1000 };
	cc_midi_clock_feed(&c, &m);
	EXPECT(c.running && c.ticks == 0);
	// 125 BPM: 20 ms per tick, with +-1 ms jitter.
	for (int i = 0; i < 96; i++) {
		m.status = 0xF8;
		m.time_ms = 1000 + (uint32_t)i * 20 + (i & 1);
		cc_midi_clock_feed(&c, &m);
	}
	EXPECT(c.ticks == 96 && c.bpm > 122.0f && c.bpm < 128.0f);
	m.status = 0xFC;
	cc_midi_clock_feed(&c, &m);
	EXPECT(!c.running);
	m.status = 0xF2; // song position 16 sixteenths
	m.data1 = 16;
	m.data2 = 0;
	cc_midi_clock_feed(&c, &m);
	EXPECT(c.ticks == 96);
	// A long gap restarts the averaging instead of dragging the tempo.
	m.status = 0xF8;
	m.time_ms += 5000;
	cc_midi_clock_feed(&c, &m);
	EXPECT(c.intervals == 0 && c.bpm > 122.0f);
}

static void test_midi_udp_loopback(void)
{
	bool open = false;
	for (uint16_t port = 36237; port < 36247 && !open; port++)
		open = cc_midi_udp_open(port, 0x7F000001u); // to ourselves
	EXPECT(open);
	if (!open)
		return;
	const unsigned long heap0 = cc_test_heap_calls();
	EXPECT(cc_midi_udp_realtime(0xFA));
	EXPECT(cc_midi_udp_note(2, 60, 99, true));
	EXPECT(cc_midi_udp_realtime(0xF8));
	EXPECT(cc_midi_udp_note(2, 60, 0, false));
	EXPECT(!cc_midi_udp_realtime(0x90));
	cc_midi_msg_t m[8];
	uint32_t n = 0;
	for (int i = 0; i < 200 && n < 3; i++) {
		n += cc_midi_udp_poll(m + n, 8 - n);
		if (n < 3)
			cc_thread_sleep_ms(1);
	}
	EXPECT(n == 3 && m[0].status == 0xFA && m[1].status == 0x92 && m[1].data1 == 60 && m[1].data2 == 99 &&
		m[2].status == 0x82);
	EXPECT(cc_midi_udp_clock()->running && cc_midi_udp_clock()->ticks == 1);
	EXPECT(cc_test_heap_calls() == heap0);
	cc_midi_udp_close();
	EXPECT(!cc_midi_udp_is_open() && cc_midi_udp_poll(m, 8) == 0 && !cc_midi_udp_note(0, 1, 1, true));
	// No keyboard/mouse path on this toolchain: a clean "no device".
	EXPECT(!cc_kb_mouse_init() && !cc_kb_available() && !cc_mouse_available());
	cc_kb_event_t ev[4];
	EXPECT(cc_kb_poll(ev, 4) == 0);
}

void test_suite_io_net(void)
{
	const int passed0 = g_passed, failed0 = g_failed;
	snprintf(g_root, sizeof g_root, "/tmp/ccionetXXXXXX");
	if (!mkdtemp(g_root)) {
		EXPECT(!"mkdtemp");
		return;
	}
	cc_vfs_set_host_root(g_root);
	RUN(test_beacon);
	RUN(test_range);
	RUN(test_library_json);
	RUN(test_ip);
	RUN(test_end_to_end);
	RUN(test_peer_retry);
	RUN(test_midi_parser);
	RUN(test_midi_clock);
	RUN(test_midi_udp_loopback);
	if (!getenv("CC_KEEP_TMP"))
		nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
	else
		fprintf(stderr, "kept %s\n", g_root);
	cc_vfs_set_host_root(NULL);
	fprintf(stderr, "  io_net: %d checks passed, %d failed\n", g_passed - passed0, g_failed - failed0);
}
