// ColdChromeBox360 - console-to-console LAN media streaming (io_net). See peer_stream.h.
//
// Layout of this file:
//   1. small string builder, IPv4 text, beacon codec, Range parser, JSON writer/reader (pure)
//   2. socket helpers (non-blocking sockets + poll everywhere, so every wait is bounded and stops
//      promptly at shutdown)
//   3. blocking HTTP/1.1 client used by "peerfetch" and by cc_peer_read_at (worker threads)
//   4. "peernet": beacon, HTTP server, manual-peer polling and library fetches (non-blocking state
//      machine, so a console can even stream from itself over loopback)
//   5. "peerfetch": stream read-ahead into the rings and Save to Local
//   6. Core 0 API (lock held only for copies)
//
// Nothing here touches the heap: every buffer is a fixed static array. No stdio FILE either; file
// I/O goes through storage's vfs.h (POSIX open/read/write).
#include "peer_stream.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../core/cc_endian.h"
#include "../core/cc_log.h"
#include "../core/cc_platform.h"
#include "../core/cc_thread.h"
#include "../storage/vfs.h"

#if CC_TARGET_XBOX360
#include "xsdk/net.h"
#include "xsdk/xam.h"

// XAM's defaults (32 TCP, 8 UDP, 16 KB buffers) hold one transfer to ~0.6 MB/s; a title asks for more
// by defining this (xsdk docs/GUIDE.md "Sockets"). Read by xsdk as the network starts, before main.
const XsdkNetworkLimits xsdk_network_limits = {
	.stream_sockets = 64,
	.datagram_sockets = 16,
	.receive_kb = 63,
	.send_kb = 63,
};
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0 // xsdk has no SIGPIPE
#endif

#define TAG "peer"

enum {
	POLL_IDLE_MS = 250,       // longest any thread sleeps in poll() before re-checking stop
	IO_TIMEOUT_MS = 5000,     // client: no progress for this long = failure
	CONNECT_TIMEOUT_MS = 2000,
	SERVER_IDLE_MS = 15000,   // kept-alive server connection with no request
	MANUAL_POLL_MS = 2000,    // GET /api/hello on manual peers
	CTL_TIMEOUT_MS = 4000,    // one hello / library fetch
	SRV_RX = 2048,
	SRV_TX = 16 * 1024,
	CLI_RX = 4096,
	FETCH_SOCKBUF = 255 * 1024,
	THREAD_STACK = 128 * 1024,
	READ_AT_CONNS = 4,
	READ_AT_MAX_REQ = 1024 * 1024,
	STREAM_MAX_RETRY = 3,
	SETTINGS_MAX = 2048,
};

// ================================================================================================
// 1. Pure helpers
// ================================================================================================

static uint32_t now_ms(void)
{
	return (uint32_t)(cc_time_us() / 1000u);
}

// --- String builder (never overflows; overflow flag instead) --------------------------------------
typedef struct {
	char *p;
	size_t cap, len;
	bool overflow;
} sb_t;

static void sb_init(sb_t *b, char *p, size_t cap)
{
	b->p = p;
	b->cap = cap;
	b->len = 0;
	b->overflow = cap == 0;
	if (cap)
		p[0] = 0;
}
static void sb_putc(sb_t *b, char c)
{
	if (b->len + 1 < b->cap) {
		b->p[b->len++] = c;
		b->p[b->len] = 0;
	} else {
		b->overflow = true;
	}
}
static void sb_str(sb_t *b, const char *s)
{
	while (*s)
		sb_putc(b, *s++);
}
static void sb_u64(sb_t *b, uint64_t v)
{
	char t[24];
	int n = 0;
	do {
		t[n++] = (char)('0' + v % 10u);
		v /= 10u;
	} while (v);
	while (n)
		sb_putc(b, t[--n]);
}
static void sb_hex8(sb_t *b, uint32_t v)
{
	static const char h[] = "0123456789ABCDEF";
	for (int i = 7; i >= 0; i--)
		sb_putc(b, h[(v >> (i * 4)) & 15u]);
}

static void str_copy(char *dst, size_t cap, const char *src)
{
	if (!cap)
		return;
	size_t i = 0;
	for (; src && src[i] && i + 1 < cap; i++)
		dst[i] = src[i];
	dst[i] = 0;
}

static char lc(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}
static bool str_iprefix(const char *s, const char *prefix)
{
	for (; *prefix; s++, prefix++)
		if (lc(*s) != lc(*prefix))
			return false;
	return true;
}

// --- IPv4 text ------------------------------------------------------------------------------------
// Parses "a.b.c.d" at text; sets *end past it. Strict: four 1-3 digit parts, each <= 255.
static bool ip_parse_prefix(const char *text, uint32_t *ip, const char **end)
{
	uint32_t v = 0;
	const char *p = text;
	for (int part = 0; part < 4; part++) {
		if (part) {
			if (*p != '.')
				return false;
			p++;
		}
		uint32_t n = 0;
		int digits = 0;
		while (*p >= '0' && *p <= '9' && digits < 4) {
			n = n * 10u + (uint32_t)(*p - '0');
			p++;
			digits++;
		}
		if (!digits || digits > 3 || n > 255)
			return false;
		v = (v << 8) | n;
	}
	*ip = v;
	*end = p;
	return true;
}

bool cc_peer_ip_parse(const char *text, uint32_t *ip)
{
	if (!text || !ip)
		return false;
	while (*text == ' ')
		text++;
	const char *end;
	uint32_t v;
	if (!ip_parse_prefix(text, &v, &end))
		return false;
	while (*end == ' ' || *end == '\r' || *end == '\n')
		end++;
	if (*end)
		return false;
	*ip = v;
	return true;
}

void cc_peer_ip_format(uint32_t ip, char *out, size_t cap)
{
	sb_t b;
	sb_init(&b, out, cap);
	for (int i = 3; i >= 0; i--) {
		sb_u64(&b, (ip >> (i * 8)) & 0xFFu);
		if (i)
			sb_putc(&b, '.');
	}
}

// "a.b.c.d" or "a.b.c.d:port".
static bool addr_parse(const char *text, uint32_t *ip, uint16_t *port)
{
	if (!text)
		return false;
	while (*text == ' ')
		text++;
	const char *p;
	if (!ip_parse_prefix(text, ip, &p))
		return false;
	uint32_t prt = CC_PEER_PORT;
	if (*p == ':') {
		p++;
		prt = 0;
		int digits = 0;
		while (*p >= '0' && *p <= '9' && digits < 6) {
			prt = prt * 10u + (uint32_t)(*p++ - '0');
			digits++;
		}
		if (!digits || prt == 0 || prt > 65535)
			return false;
	}
	while (*p == ' ' || *p == '\r' || *p == '\n')
		p++;
	if (*p)
		return false;
	*port = (uint16_t)prt;
	return true;
}

// --- Beacon ---------------------------------------------------------------------------------------
// Byte layout (all big-endian):
//   0  u32 magic "CCBX"      4  u8 version   5  u8 flags (bit 0: sharing on)   6  u16 http_port
//   8  u32 ip               12  u32 instance 16  u32 library_generation
//  20  u16 counts[4]        28  char handle[16] (zero padded, always terminated)   44..63 zero
void cc_peer_beacon_encode(const cc_peer_beacon_t *b, uint8_t out[CC_PEER_BEACON_BYTES])
{
	memset(out, 0, CC_PEER_BEACON_BYTES);
	cc_wr_be32(out + 0, CC_PEER_MAGIC);
	out[4] = (uint8_t)CC_PEER_VERSION;
	out[5] = b->sharing ? 1u : 0u;
	cc_wr_be16(out + 6, b->http_port);
	cc_wr_be32(out + 8, b->ip);
	cc_wr_be32(out + 12, b->instance);
	cc_wr_be32(out + 16, b->library_generation);
	for (int i = 0; i < CC_SHARE_COUNT; i++)
		cc_wr_be16(out + 20 + 2 * i, b->counts[i]);
	for (int i = 0; i < CC_PEER_HANDLE_MAX - 1 && b->handle[i]; i++)
		out[28 + i] = (uint8_t)b->handle[i];
}

bool cc_peer_beacon_decode(const uint8_t *in, size_t len, cc_peer_beacon_t *b)
{
	if (!in || !b || len < CC_PEER_BEACON_BYTES)
		return false;
	if (cc_rd_be32(in) != CC_PEER_MAGIC || in[4] != CC_PEER_VERSION)
		return false;
	memset(b, 0, sizeof *b);
	b->sharing = (in[5] & 1u) != 0;
	b->http_port = cc_rd_be16(in + 6);
	b->ip = cc_rd_be32(in + 8);
	b->instance = cc_rd_be32(in + 12);
	b->library_generation = cc_rd_be32(in + 16);
	for (int i = 0; i < CC_SHARE_COUNT; i++)
		b->counts[i] = cc_rd_be16(in + 20 + 2 * i);
	for (int i = 0; i < CC_PEER_HANDLE_MAX - 1; i++) {
		const uint8_t c = in[28 + i];
		if (!c)
			break;
		b->handle[i] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
	}
	return b->http_port != 0;
}

// --- HTTP Range -----------------------------------------------------------------------------------
typedef enum { RANGE_OK, RANGE_UNSAT, RANGE_INVALID } range_result_t;

static bool parse_u64(const char **pp, uint64_t *v)
{
	const char *p = *pp;
	uint64_t n = 0;
	int digits = 0;
	while (*p >= '0' && *p <= '9') {
		if (++digits > 19)
			return false;
		n = n * 10u + (uint64_t)(*p - '0');
		p++;
	}
	if (!digits)
		return false;
	*v = n;
	*pp = p;
	return true;
}

static range_result_t range_parse(const char *value, uint64_t size, uint64_t *first, uint64_t *last)
{
	if (!value)
		return RANGE_INVALID;
	const char *p = value;
	while (*p == ' ' || *p == '\t')
		p++;
	if (!str_iprefix(p, "bytes"))
		return RANGE_INVALID;
	p += 5;
	while (*p == ' ')
		p++;
	if (*p++ != '=')
		return RANGE_INVALID;
	while (*p == ' ')
		p++;
	uint64_t a = 0, b = 0;
	bool has_a = false, has_b = false;
	if (*p != '-') {
		if (!parse_u64(&p, &a))
			return RANGE_INVALID;
		has_a = true;
	}
	if (*p != '-')
		return RANGE_INVALID;
	p++;
	if (*p >= '0' && *p <= '9') {
		if (!parse_u64(&p, &b))
			return RANGE_INVALID;
		has_b = true;
	}
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
		p++;
	if (*p) // multiple ranges or junk: we don't do multipart/byteranges
		return RANGE_INVALID;
	if (!has_a && !has_b)
		return RANGE_INVALID;
	if (!has_a) { // suffix: the last b bytes
		if (b == 0 || size == 0)
			return RANGE_UNSAT;
		*first = b >= size ? 0 : size - b;
		*last = size - 1;
		return RANGE_OK;
	}
	if (has_b && b < a)
		return RANGE_INVALID;
	if (a >= size)
		return RANGE_UNSAT;
	*first = a;
	*last = (has_b && b < size - 1) ? b : size - 1;
	return RANGE_OK;
}

bool cc_http_parse_range(const char *value, uint64_t size, uint64_t *first, uint64_t *last)
{
	uint64_t f, l;
	if (range_parse(value, size, &f, &l) != RANGE_OK)
		return false;
	*first = f;
	*last = l;
	return true;
}

// --- JSON writer ----------------------------------------------------------------------------------
// Length of a valid UTF-8 sequence at s (n bytes available), 0 if invalid.
static size_t utf8_seq(const uint8_t *s, size_t n)
{
	const uint8_t c = s[0];
	size_t len;
	if (c < 0x80)
		return 1;
	if (c >= 0xC2 && c <= 0xDF)
		len = 2;
	else if (c >= 0xE0 && c <= 0xEF)
		len = 3;
	else if (c >= 0xF0 && c <= 0xF4)
		len = 4;
	else
		return 0;
	if (len > n)
		return 0;
	for (size_t i = 1; i < len; i++)
		if ((s[i] & 0xC0) != 0x80)
			return 0;
	return len;
}

static void sb_json_str(sb_t *b, const char *s)
{
	static const char h[] = "0123456789abcdef";
	sb_putc(b, '"');
	const uint8_t *p = (const uint8_t *)s;
	size_t n = strlen(s);
	while (n) {
		const uint8_t c = *p;
		if (c == '"' || c == '\\') {
			sb_putc(b, '\\');
			sb_putc(b, (char)c);
		} else if (c == '\n') {
			sb_str(b, "\\n");
		} else if (c == '\r') {
			sb_str(b, "\\r");
		} else if (c == '\t') {
			sb_str(b, "\\t");
		} else if (c < 0x20) {
			sb_str(b, "\\u00");
			sb_putc(b, h[c >> 4]);
			sb_putc(b, h[c & 15]);
		} else if (c >= 0x80) {
			const size_t len = utf8_seq(p, n);
			if (len) { // valid UTF-8 passes through as it is
				for (size_t i = 0; i < len; i++)
					sb_putc(b, (char)p[i]);
				p += len;
				n -= len;
				continue;
			}
			// A stray byte (Latin-1 CD-Text, say): as the code point of the same number.
			sb_str(b, "\\u00");
			sb_putc(b, h[c >> 4]);
			sb_putc(b, h[c & 15]);
		} else {
			sb_putc(b, (char)c);
		}
		p++;
		n--;
	}
	sb_putc(b, '"');
}

static void sb_key_u64(sb_t *b, const char *key, uint64_t v, bool comma)
{
	if (comma)
		sb_putc(b, ',');
	sb_putc(b, '"');
	sb_str(b, key);
	sb_str(b, "\":");
	sb_u64(b, v);
}
static void sb_key_str(sb_t *b, const char *key, const char *v)
{
	sb_str(b, ",\"");
	sb_str(b, key);
	sb_str(b, "\":");
	sb_json_str(b, v);
}

size_t cc_peer_library_json(const cc_peer_catalog_t *c, const bool shared[CC_SHARE_COUNT], char *out, size_t cap)
{
	sb_t b;
	sb_init(&b, out, cap);
	sb_str(&b, "{\"v\":1");
	sb_key_u64(&b, "generation", c ? c->generation : 0, true);
	sb_str(&b, ",\"items\":[");
	uint32_t written = 0;
	const uint32_t count = c ? (c->count < CC_PEER_MAX_ITEMS ? c->count : CC_PEER_MAX_ITEMS) : 0;
	for (uint32_t i = 0; i < count && !b.overflow; i++) {
		const cc_peer_item_t *it = &c->items[i];
		if (it->category >= CC_SHARE_COUNT || !shared || !shared[it->category])
			continue;
		if (written++)
			sb_putc(&b, ',');
		sb_putc(&b, '{');
		sb_key_u64(&b, "id", it->id, false);
		sb_key_u64(&b, "cat", it->category, true);
		sb_key_u64(&b, "cover", it->has_cover ? 1 : 0, true);
		sb_key_u64(&b, "tracks", it->track_count, true);
		sb_key_u64(&b, "seed", it->art_seed, true);
		sb_key_u64(&b, "color", it->art_color, true);
		sb_key_u64(&b, "size", it->size, true);
		sb_key_u64(&b, "rate", it->rate, true);
		sb_key_u64(&b, "dur", it->duration_ms, true);
		char t[CC_PEER_TITLE_MAX], a[CC_PEER_ARTIST_MAX], e[8];
		str_copy(t, sizeof t, it->title); // fields may not be terminated by a careless producer
		str_copy(a, sizeof a, it->artist);
		str_copy(e, sizeof e, it->ext);
		sb_key_str(&b, "title", t);
		sb_key_str(&b, "artist", a);
		sb_key_str(&b, "ext", e);
		sb_putc(&b, '}');
	}
	sb_str(&b, "]}");
	if (b.overflow) {
		if (cap)
			out[0] = 0;
		return 0;
	}
	return b.len;
}

// --- JSON reader (just enough for our two documents; unknown keys are skipped) --------------------
typedef struct {
	const char *p, *end;
	bool err;
	int depth;
} jr_t;

static void jr_ws(jr_t *j)
{
	while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\r' || *j->p == '\n'))
		j->p++;
}
static bool jr_peek(jr_t *j, char c)
{
	jr_ws(j);
	return j->p < j->end && *j->p == c;
}
static bool jr_eat(jr_t *j, char c)
{
	if (jr_peek(j, c)) {
		j->p++;
		return true;
	}
	return false;
}
static void jr_expect(jr_t *j, char c)
{
	if (!jr_eat(j, c))
		j->err = true;
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static bool jr_hex4(jr_t *j, uint32_t *v)
{
	if (j->end - j->p < 4)
		return false;
	uint32_t n = 0;
	for (int i = 0; i < 4; i++) {
		const int h = hexval(j->p[i]);
		if (h < 0)
			return false;
		n = (n << 4) | (uint32_t)h;
	}
	j->p += 4;
	*v = n;
	return true;
}

// Appends a whole code point's bytes or nothing (so truncation never splits a character).
static void put_bytes(char *dst, size_t cap, size_t *len, bool *full, const uint8_t *s, size_t n)
{
	if (!dst || *full)
		return;
	if (*len + n + 1 > cap) {
		*full = true;
		return;
	}
	memcpy(dst + *len, s, n);
	*len += n;
	dst[*len] = 0;
}

// Reads a string into dst (truncated on a character boundary; dst may be NULL to skip).
static void jr_string(jr_t *j, char *dst, size_t cap)
{
	size_t len = 0;
	bool full = false;
	if (dst && cap)
		dst[0] = 0;
	if (!jr_eat(j, '"')) {
		j->err = true;
		return;
	}
	while (j->p < j->end) {
		const uint8_t c = (uint8_t)*j->p;
		if (c == '"') {
			j->p++;
			return;
		}
		if (c < 0x20) {
			j->err = true;
			return;
		}
		if (c == '\\') {
			j->p++;
			if (j->p >= j->end)
				break;
			const char e = *j->p++;
			uint8_t one;
			switch (e) {
			case '"': one = '"'; break;
			case '\\': one = '\\'; break;
			case '/': one = '/'; break;
			case 'b': one = '\b'; break;
			case 'f': one = '\f'; break;
			case 'n': one = '\n'; break;
			case 'r': one = '\r'; break;
			case 't': one = '\t'; break;
			case 'u': {
				uint32_t cp;
				if (!jr_hex4(j, &cp)) {
					j->err = true;
					return;
				}
				if (cp >= 0xD800 && cp <= 0xDBFF) { // surrogate pair
					uint32_t lo;
					if (j->end - j->p >= 6 && j->p[0] == '\\' && j->p[1] == 'u') {
						j->p += 2;
						if (!jr_hex4(j, &lo) || lo < 0xDC00 || lo > 0xDFFF) {
							j->err = true;
							return;
						}
						cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
					} else {
						cp = 0xFFFD;
					}
				} else if (cp >= 0xDC00 && cp <= 0xDFFF) {
					cp = 0xFFFD;
				}
				uint8_t u[4];
				size_t n;
				if (cp < 0x80) {
					u[0] = (uint8_t)cp;
					n = 1;
				} else if (cp < 0x800) {
					u[0] = (uint8_t)(0xC0 | (cp >> 6));
					u[1] = (uint8_t)(0x80 | (cp & 0x3F));
					n = 2;
				} else if (cp < 0x10000) {
					u[0] = (uint8_t)(0xE0 | (cp >> 12));
					u[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
					u[2] = (uint8_t)(0x80 | (cp & 0x3F));
					n = 3;
				} else {
					u[0] = (uint8_t)(0xF0 | (cp >> 18));
					u[1] = (uint8_t)(0x80 | ((cp >> 12) & 0x3F));
					u[2] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
					u[3] = (uint8_t)(0x80 | (cp & 0x3F));
					n = 4;
				}
				if (cp == 0) // no embedded terminators in C strings
					u[0] = '?';
				put_bytes(dst, cap, &len, &full, u, n);
				continue;
			}
			default:
				j->err = true;
				return;
			}
			put_bytes(dst, cap, &len, &full, &one, 1);
			continue;
		}
		size_t n = c < 0x80 ? 1 : utf8_seq((const uint8_t *)j->p, (size_t)(j->end - j->p));
		if (!n)
			n = 1; // stray byte: keep it as it came
		put_bytes(dst, cap, &len, &full, (const uint8_t *)j->p, n);
		j->p += n;
	}
	j->err = true; // unterminated
}

static uint64_t jr_u64(jr_t *j)
{
	jr_ws(j);
	bool neg = false;
	if (j->p < j->end && *j->p == '-') { // negative: clamped to 0
		neg = true;
		j->p++;
	}
	uint64_t v = 0;
	int digits = 0;
	while (j->p < j->end && *j->p >= '0' && *j->p <= '9') {
		if (digits < 20)
			v = v * 10u + (uint64_t)(*j->p - '0');
		digits++;
		j->p++;
	}
	if (!digits) {
		j->err = true;
		return 0;
	}
	// Fraction / exponent: skipped.
	while (j->p < j->end && (*j->p == '.' || *j->p == 'e' || *j->p == 'E' || *j->p == '+' || *j->p == '-' ||
				(*j->p >= '0' && *j->p <= '9')))
		j->p++;
	return neg ? 0 : v;
}

static bool jr_literal(jr_t *j, const char *lit)
{
	const size_t n = strlen(lit);
	if ((size_t)(j->end - j->p) >= n && !memcmp(j->p, lit, n)) {
		j->p += n;
		return true;
	}
	return false;
}

static bool jr_bool(jr_t *j)
{
	jr_ws(j);
	if (jr_literal(j, "true"))
		return true;
	if (jr_literal(j, "false"))
		return false;
	return jr_u64(j) != 0;
}

static void jr_skip(jr_t *j)
{
	if (j->err)
		return;
	if (++j->depth > 32) {
		j->err = true;
		return;
	}
	jr_ws(j);
	if (j->p >= j->end) {
		j->err = true;
	} else if (*j->p == '"') {
		jr_string(j, NULL, 0);
	} else if (*j->p == '{') {
		j->p++;
		if (!jr_eat(j, '}')) {
			do {
				jr_string(j, NULL, 0);
				jr_expect(j, ':');
				jr_skip(j);
			} while (!j->err && jr_eat(j, ','));
			jr_expect(j, '}');
		}
	} else if (*j->p == '[') {
		j->p++;
		if (!jr_eat(j, ']')) {
			do
				jr_skip(j);
			while (!j->err && jr_eat(j, ','));
			jr_expect(j, ']');
		}
	} else if (jr_literal(j, "true") || jr_literal(j, "false") || jr_literal(j, "null")) {
	} else {
		(void)jr_u64(j);
	}
	j->depth--;
}

// Iterates an object's members: call with key buffer; returns false at '}' or on error.
static bool jr_member(jr_t *j, bool *first, char *key, size_t cap)
{
	if (j->err)
		return false;
	if (*first) {
		*first = false;
		if (jr_eat(j, '}'))
			return false;
	} else {
		if (jr_eat(j, '}'))
			return false;
		jr_expect(j, ',');
	}
	jr_string(j, key, cap);
	jr_expect(j, ':');
	return !j->err;
}

static void jr_item(jr_t *j, cc_peer_item_t *it)
{
	jr_expect(j, '{');
	bool first = true;
	char key[16];
	while (jr_member(j, &first, key, sizeof key)) {
		if (!strcmp(key, "id"))
			it->id = (uint32_t)jr_u64(j);
		else if (!strcmp(key, "cat"))
			it->category = (uint8_t)jr_u64(j);
		else if (!strcmp(key, "cover"))
			it->has_cover = jr_bool(j) ? 1 : 0;
		else if (!strcmp(key, "tracks"))
			it->track_count = (uint16_t)jr_u64(j);
		else if (!strcmp(key, "seed"))
			it->art_seed = (uint32_t)jr_u64(j);
		else if (!strcmp(key, "color"))
			it->art_color = (uint32_t)jr_u64(j);
		else if (!strcmp(key, "size"))
			it->size = jr_u64(j);
		else if (!strcmp(key, "rate"))
			it->rate = (uint32_t)jr_u64(j);
		else if (!strcmp(key, "dur"))
			it->duration_ms = (uint32_t)jr_u64(j);
		else if (!strcmp(key, "title"))
			jr_string(j, it->title, sizeof it->title);
		else if (!strcmp(key, "artist"))
			jr_string(j, it->artist, sizeof it->artist);
		else if (!strcmp(key, "ext"))
			jr_string(j, it->ext, sizeof it->ext);
		else
			jr_skip(j);
	}
}

bool cc_peer_library_parse(const char *json, size_t len, cc_peer_catalog_t *out)
{
	if (!json || !out)
		return false;
	memset(out, 0, sizeof *out);
	jr_t j = { json, json + len, false, 0 };
	jr_expect(&j, '{');
	bool first = true;
	char key[16];
	while (jr_member(&j, &first, key, sizeof key)) {
		if (!strcmp(key, "generation")) {
			out->generation = (uint32_t)jr_u64(&j);
		} else if (!strcmp(key, "items")) {
			jr_expect(&j, '[');
			if (!jr_eat(&j, ']')) {
				do {
					if (out->count < CC_PEER_MAX_ITEMS) {
						cc_peer_item_t *it = &out->items[out->count];
						jr_item(&j, it);
						if (!j.err && it->category < CC_SHARE_COUNT)
							out->count++;
						else
							memset(it, 0, sizeof *it);
					} else {
						jr_skip(&j);
					}
				} while (!j.err && jr_eat(&j, ','));
				jr_expect(&j, ']');
			}
		} else {
			jr_skip(&j);
		}
	}
	if (j.err) {
		out->count = 0;
		return false;
	}
	return true;
}

const char *cc_share_cat_name(cc_share_cat_t cat)
{
	static const char *const n[CC_SHARE_COUNT] = { "MUSIC", "VIDEOS", "SAMPLES", "PROJECTS" };
	return (unsigned)cat < CC_SHARE_COUNT ? n[cat] : "";
}

// ================================================================================================
// 2. Sockets
// ================================================================================================

static bool g_stop_flag; // set at shutdown; every wait below checks it
#define g_stop __atomic_load_n(&g_stop_flag, __ATOMIC_ACQUIRE)

static void sock_close(int *fd)
{
	if (*fd >= 0) {
		(void)close(*fd);
		*fd = -1;
	}
}

static bool sock_nonblock(int fd)
{
	const int flags = fcntl(fd, F_GETFL, 0);
	return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

static void addr_make(struct sockaddr_in *a, uint32_t ip, uint16_t port)
{
	memset(a, 0, sizeof *a);
	a->sin_family = AF_INET;
	a->sin_port = htons(port);
	a->sin_addr.s_addr = htonl(ip);
}

// Waits for events on one socket. 1 ready, 0 timed out, -1 error or stopping.
static int io_wait(int fd, short events, uint32_t timeout_ms)
{
	const uint32_t start = now_ms();
	for (;;) {
		if (g_stop)
			return -1;
		const uint32_t waited = now_ms() - start;
		if (waited >= timeout_ms)
			return 0;
		const uint32_t slice = timeout_ms - waited < POLL_IDLE_MS ? timeout_ms - waited : POLL_IDLE_MS;
		struct pollfd p = { fd, events, 0 };
		const int r = poll(&p, 1, (int)slice);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r > 0) {
			if (p.revents & (events | POLLHUP))
				return 1; // a hang-up reads as EOF
			if (p.revents & (POLLERR | POLLNVAL))
				return -1;
		}
	}
}

static int udp_open(uint16_t port, bool broadcast)
{
	int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (fd < 0)
		return -1;
	const int one = 1;
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	if (broadcast)
		(void)setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
	struct sockaddr_in a;
	addr_make(&a, INADDR_ANY, port);
	if (bind(fd, (const struct sockaddr *)&a, sizeof a) != 0 || !sock_nonblock(fd)) {
		sock_close(&fd);
		return -1;
	}
	return fd;
}

static uint16_t sock_port(int fd)
{
	struct sockaddr_in a;
	socklen_t len = sizeof a;
	memset(&a, 0, sizeof a);
	if (getsockname(fd, (struct sockaddr *)&a, &len) != 0)
		return 0;
	return ntohs(a.sin_port);
}

// Non-blocking connect with a bounded wait. xsdk: XAM refuses SO_ERROR, so a failure shows as
// POLLERR / EIO and says nothing more.
static int tcp_connect(uint32_t ip, uint16_t port, bool big_rcvbuf)
{
	int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (fd < 0)
		return -1;
	const int one = 1;
	(void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
	if (big_rcvbuf) {
		const int rcv = FETCH_SOCKBUF; // xsdk docs/GUIDE.md "Downloading": up to 255 KB per socket
		(void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcv, sizeof rcv);
	}
	if (!sock_nonblock(fd)) {
		sock_close(&fd);
		return -1;
	}
	struct sockaddr_in a;
	addr_make(&a, ip, port);
	if (connect(fd, (const struct sockaddr *)&a, sizeof a) == 0)
		return fd;
	if (errno != EINPROGRESS && errno != EWOULDBLOCK && errno != EAGAIN && errno != EINTR) {
		sock_close(&fd);
		return -1;
	}
	if (io_wait(fd, POLLOUT, CONNECT_TIMEOUT_MS) != 1) {
		sock_close(&fd);
		return -1;
	}
	int err = 0;
	socklen_t len = sizeof err;
	if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err != 0) {
		sock_close(&fd);
		return -1;
	}
	return fd;
}

static bool send_all(int fd, const void *data, size_t n)
{
	const uint8_t *p = (const uint8_t *)data;
	while (n) {
		const ssize_t r = send(fd, p, n, MSG_NOSIGNAL);
		if (r > 0) {
			p += r;
			n -= (size_t)r;
			continue;
		}
		if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
			if (io_wait(fd, POLLOUT, IO_TIMEOUT_MS) != 1)
				return false;
			continue;
		}
		return false;
	}
	return true;
}

// recv with a bounded wait: >0 bytes, 0 EOF, -1 error/timeout/stop.
static ssize_t recv_some(int fd, void *buf, size_t n)
{
	for (;;) {
		const ssize_t r = recv(fd, buf, n, 0);
		if (r >= 0)
			return r;
		if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
			return -1;
		if (io_wait(fd, POLLIN, IO_TIMEOUT_MS) != 1)
			return -1;
	}
}

// ================================================================================================
// 3. Blocking HTTP client (peerfetch and worker threads)
// ================================================================================================

typedef struct {
	int fd;
	uint32_t ip;
	uint16_t port;
	uint32_t rx_off, rx_len;  // unread bytes in rx[rx_off .. rx_off + rx_len)
	uint8_t rx[CLI_RX];
} hconn_t;

typedef struct {
	int status;
	uint64_t content_length;
	bool has_length;
	uint64_t range_first, range_last, total;
	bool has_range, has_total;
	bool close;
} hresp_t;

static void hconn_reset(hconn_t *c)
{
	sock_close(&c->fd);
	c->rx_off = c->rx_len = 0;
}

static void hconn_init(hconn_t *c)
{
	c->fd = -1;
	c->ip = 0;
	c->port = 0;
	c->rx_off = c->rx_len = 0;
}

static const char *find_crlfcrlf(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i + 3 < n; i++)
		if (p[i] == '\r' && p[i + 1] == '\n' && p[i + 2] == '\r' && p[i + 3] == '\n')
			return (const char *)p + i;
	return NULL;
}

// Header value of name in a header block (lines after the first), copied into out. False if absent.
static bool header_value(const char *hdr, size_t len, const char *name, char *out, size_t cap)
{
	const char *p = hdr, *end = hdr + len;
	// skip the first line
	while (p < end && *p != '\n')
		p++;
	const size_t nlen = strlen(name);
	while (p < end) {
		p++;
		const char *line = p;
		while (p < end && *p != '\n')
			p++;
		const char *lend = p;
		if (lend > line && lend[-1] == '\r')
			lend--;
		if ((size_t)(lend - line) > nlen && line[nlen] == ':') {
			bool match = true;
			for (size_t i = 0; i < nlen && match; i++)
				match = lc(line[i]) == lc(name[i]);
			if (match) {
				const char *v = line + nlen + 1;
				while (v < lend && (*v == ' ' || *v == '\t'))
					v++;
				size_t vl = (size_t)(lend - v);
				while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t'))
					vl--;
				if (vl + 1 > cap)
					vl = cap - 1;
				memcpy(out, v, vl);
				out[vl] = 0;
				return true;
			}
		}
	}
	return false;
}

static bool str_icontains(const char *s, const char *needle)
{
	for (; *s; s++)
		if (str_iprefix(s, needle))
			return true;
	return false;
}

// Parses status line + headers of a response.
static bool parse_response_head(const char *hdr, size_t len, hresp_t *r)
{
	memset(r, 0, sizeof *r);
	if (len < 12 || !str_iprefix(hdr, "HTTP/1."))
		return false;
	const char *p = hdr + 8;
	while (*p == ' ')
		p++;
	if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9' || p[2] < '0' || p[2] > '9')
		return false;
	r->status = (p[0] - '0') * 100 + (p[1] - '0') * 10 + (p[2] - '0');
	const bool http10 = hdr[7] == '0';
	char v[96];
	if (header_value(hdr, len, "Content-Length", v, sizeof v)) {
		const char *q = v;
		r->has_length = parse_u64(&q, &r->content_length);
	}
	if (header_value(hdr, len, "Content-Range", v, sizeof v) && str_iprefix(v, "bytes")) {
		const char *q = v + 5;
		while (*q == ' ')
			q++;
		if (*q == '*') {
			q++;
		} else if (parse_u64(&q, &r->range_first) && *q == '-') {
			q++;
			r->has_range = parse_u64(&q, &r->range_last);
		}
		if (*q == '/') {
			q++;
			r->has_total = parse_u64(&q, &r->total);
		}
	}
	r->close = http10;
	if (header_value(hdr, len, "Connection", v, sizeof v)) {
		if (str_icontains(v, "close"))
			r->close = true;
		else if (str_icontains(v, "keep-alive"))
			r->close = false;
	}
	return true;
}

static void request_line(sb_t *b, const char *method, uint32_t ip, uint16_t port, const char *path)
{
	char ipt[16];
	cc_peer_ip_format(ip, ipt, sizeof ipt);
	sb_str(b, method);
	sb_putc(b, ' ');
	sb_str(b, path);
	sb_str(b, " HTTP/1.1\r\nHost: ");
	sb_str(b, ipt);
	sb_putc(b, ':');
	sb_u64(b, port);
	sb_str(b, "\r\nUser-Agent: " CC_APP_NAME "/" CC_APP_VERSION "\r\n");
}

// Sends a request and reads the response head. Reuses a kept-alive connection; if that one went
// stale, reconnects once.
static bool http_exchange(hconn_t *c, uint32_t ip, uint16_t port, const char *req, size_t req_len, hresp_t *r)
{
	if (c->fd >= 0 && (c->ip != ip || c->port != port))
		hconn_reset(c);
	for (int attempt = 0; attempt < 2; attempt++) {
		const bool reused = c->fd >= 0;
		if (c->fd < 0) {
			c->fd = tcp_connect(ip, port, true);
			if (c->fd < 0)
				return false;
			c->ip = ip;
			c->port = port;
			c->rx_off = c->rx_len = 0;
		}
		if (!send_all(c->fd, req, req_len)) {
			hconn_reset(c);
			if (reused && !g_stop)
				continue;
			return false;
		}
		// Read until the end of the head.
		bool got_any = c->rx_len > 0;
		for (;;) {
			const char *e = find_crlfcrlf(c->rx + c->rx_off, c->rx_len);
			if (e) {
				const size_t head = (size_t)(e - (const char *)(c->rx + c->rx_off)) + 4;
				const bool ok = parse_response_head((const char *)c->rx + c->rx_off, head - 2, r);
				c->rx_off += (uint32_t)head;
				c->rx_len -= (uint32_t)head;
				if (!ok)
					hconn_reset(c);
				return ok;
			}
			if (c->rx_off && c->rx_len)
				memmove(c->rx, c->rx + c->rx_off, c->rx_len);
			c->rx_off = 0;
			if (c->rx_len >= sizeof c->rx) {
				hconn_reset(c);
				return false;
			}
			const ssize_t n = recv_some(c->fd, c->rx + c->rx_len, sizeof c->rx - c->rx_len);
			if (n <= 0) {
				hconn_reset(c);
				if (reused && !got_any && !g_stop)
					break; // stale keep-alive: retry on a new connection
				return false;
			}
			got_any = true;
			c->rx_len += (uint32_t)n;
		}
	}
	return false;
}

// Reads exactly n body bytes (dst NULL discards).
static bool http_body(hconn_t *c, void *dst, uint64_t n)
{
	uint8_t *d = (uint8_t *)dst;
	while (n) {
		if (c->rx_len) {
			const uint32_t take = (uint32_t)(n < c->rx_len ? n : c->rx_len);
			if (d) {
				memcpy(d, c->rx + c->rx_off, take);
				d += take;
			}
			c->rx_off += take;
			c->rx_len -= take;
			n -= take;
			continue;
		}
		c->rx_off = 0;
		ssize_t r;
		if (d && n >= 1024) {
			r = recv_some(c->fd, d, n > (64u << 20) ? (64u << 20) : (size_t)n);
			if (r > 0) {
				d += r;
				n -= (uint64_t)r;
				continue;
			}
		} else {
			r = recv_some(c->fd, c->rx, sizeof c->rx);
			if (r > 0) {
				c->rx_len = (uint32_t)r;
				continue;
			}
		}
		hconn_reset(c);
		return false;
	}
	return true;
}

typedef enum { RG_OK, RG_END, RG_FAIL } rg_result_t;

// GET /stream/<id> with Range: bytes=off-(off+len-1) into dst. *got = bytes stored; *total = the
// file's size when the response said. RG_END: offset at or past the end (416).
static rg_result_t range_get(hconn_t *c, uint32_t ip, uint16_t port, uint32_t id, uint64_t off, size_t len,
	void *dst, size_t *got, uint64_t *total, bool *has_total)
{
	*got = 0;
	char req[384];
	char path[32];
	sb_t pb;
	sb_init(&pb, path, sizeof path);
	sb_str(&pb, "/stream/");
	sb_hex8(&pb, id);
	sb_t b;
	sb_init(&b, req, sizeof req);
	request_line(&b, "GET", ip, port, path);
	sb_str(&b, "Range: bytes=");
	sb_u64(&b, off);
	sb_putc(&b, '-');
	sb_u64(&b, off + (len ? len : 1) - 1);
	sb_str(&b, "\r\n\r\n");
	hresp_t r;
	if (!http_exchange(c, ip, port, req, b.len, &r))
		return RG_FAIL;
	if (r.has_total && total) {
		*total = r.total;
		if (has_total)
			*has_total = true;
	}
	if (r.status == 416) {
		if (r.has_length && !http_body(c, NULL, r.content_length))
			return RG_FAIL;
		if (r.close || !r.has_length)
			hconn_reset(c);
		return RG_END;
	}
	if (r.status == 200 && r.has_length && off == 0) {
		// A server that ignored the Range: take the front, drop the connection.
		if (total) {
			*total = r.content_length;
			if (has_total)
				*has_total = true;
		}
		const uint64_t want = r.content_length < len ? r.content_length : len;
		const bool ok = http_body(c, dst, want);
		hconn_reset(c);
		*got = (size_t)want;
		return ok ? (want ? RG_OK : RG_END) : RG_FAIL;
	}
	if (r.status != 206 || !r.has_length || !r.has_range || r.range_first != off || r.content_length > len) {
		if (r.has_length && r.content_length < (1u << 20) && !r.close)
			(void)http_body(c, NULL, r.content_length);
		else
			hconn_reset(c);
		return RG_FAIL;
	}
	if (!http_body(c, dst, r.content_length))
		return RG_FAIL;
	if (r.close)
		hconn_reset(c);
	*got = (size_t)r.content_length;
	return RG_OK;
}

// ================================================================================================
// Shared state
// ================================================================================================

typedef struct {
	bool used, manual;
	uint8_t state;
	uint32_t ip;
	uint16_t port;
	uint32_t instance;
	uint32_t last_seen;     // ms timestamp of the last beacon / hello answer
	uint32_t last_poll;     // ms timestamp of the last hello / fetch attempt
	bool polled;
	uint32_t remote_gen;    // advertised
	uint32_t fetched_gen;
	bool fetched, want_fetch, have_info;
	bool sharing;           // its "Share My Library" master switch, as its beacon / hello said
	uint16_t counts[CC_SHARE_COUNT];
	char handle[CC_PEER_HANDLE_MAX];
	uint8_t active;         // visible buffer of g_peer_lib[slot]
} peer_t;

typedef struct {
	bool in_use, failed, size_known;
	uint32_t slot, item_id, ip;
	uint16_t port;
	uint32_t epoch;          // bumps on open/seek/close: in-flight fetches for an old epoch are dropped
	uint64_t size;
	uint64_t read_pos;       // absolute offset of the next byte the reader gets
	uint32_t head;           // ring index of read_pos
	uint32_t filled;         // bytes buffered
	uint32_t errors;
} stream_t;

typedef struct {
	bool active, done, failed, cancel, started;
	uint64_t copied, total;
	uint32_t ip, id;
	uint16_t port;
	char dest[CC_PATH_MAX], part[CC_PATH_MAX], dir[CC_PATH_MAX];
	char message[96];
} save_t;

typedef struct {
	bool used, busy;
	pthread_t owner;
	uint32_t last_use;
	hconn_t c;
} tconn_t;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;     // everything below except the catalogue
static pthread_mutex_t g_cat_lock = PTHREAD_MUTEX_INITIALIZER; // the published local catalogue

static struct {
	bool running, net_up;
	uint16_t port;
	uint32_t bind_ip;
	bool beacon;
	char settings_path[CC_PATH_MAX];
	char save_root[CC_PATH_MAX];
	uint32_t my_ip;
	char my_handle[CC_PEER_HANDLE_MAX];
	uint32_t instance;
	// sharing
	bool share;
	bool settings_dirty;
	// advertised local library
	uint32_t local_gen;
	uint16_t local_counts[CC_SHARE_COUNT];
	bool local_dirty;
	// peers
	peer_t peers[CC_PEER_MAX];
	// stats
	uint32_t serving;
	uint64_t bytes_served, bytes_fetched;
	// wake sockets (UDP to self over loopback)
	int wake_net, wake_fetch;
	uint16_t wake_net_port, wake_fetch_port;
	cc_thread_t th_net, th_fetch;
	stream_t streams[CC_PEER_MAX_STREAMS];
	save_t save;
} g; // zero-initialised (.bss); the fds are set up by cc_peer_init

// Per-category share switches (default ON; guarded by g_lock). Outside g so g stays in .bss.
static bool g_cats[CC_SHARE_COUNT] = { true, true, true, true };

static const cc_peer_catalog_t *g_local; // under g_cat_lock
static uint32_t g_local_seq;             // bumps on publish (under g_cat_lock)

static cc_peer_catalog_t g_peer_lib[CC_PEER_MAX][2];
static uint8_t g_ring[CC_PEER_MAX_STREAMS][CC_PEER_RING_BYTES];
static tconn_t g_tconn[READ_AT_CONNS];

static void lock(void)
{
	pthread_mutex_lock(&g_lock);
}
static void unlock(void)
{
	pthread_mutex_unlock(&g_lock);
}

// The wake sockets are opened by cc_peer_init or, when the network was down then, later by peernet
// while Core 0 may already be calling wake(): the fd is published before its port (release), and
// wake() reads the port first (acquire).
static void wake(int *fdp, uint16_t *portp)
{
	const uint16_t port = __atomic_load_n(portp, __ATOMIC_ACQUIRE);
	const int fd = __atomic_load_n(fdp, __ATOMIC_RELAXED);
	if (fd < 0 || !port)
		return;
	struct sockaddr_in a;
	addr_make(&a, INADDR_LOOPBACK, port);
	const uint8_t one = 1;
	(void)sendto(fd, &one, 1, MSG_NOSIGNAL, (const struct sockaddr *)&a, sizeof a);
}
static void wake_net(void)
{
	wake(&g.wake_net, &g.wake_net_port);
}
static void wake_fetch(void)
{
	wake(&g.wake_fetch, &g.wake_fetch_port);
}
static void drain_wake(int fd)
{
	uint8_t junk[64];
	while (recv(fd, junk, sizeof junk, 0) > 0) {
	}
}

// ================================================================================================
// Settings ("key=value" lines)
// ================================================================================================

static const char *const k_cat_keys[CC_SHARE_COUNT] = { "music", "videos", "samples", "projects" };

static void settings_load(void)
{
	static char buf[SETTINGS_MAX + 1];
	size_t len = 0;
	if (!cc_vfs_read_all(g.settings_path, buf, SETTINGS_MAX, &len))
		return;
	buf[len] = 0;
	char *p = buf;
	while (*p) {
		char *line = p;
		while (*p && *p != '\n')
			p++;
		if (*p)
			*p++ = 0;
		char *eq = strchr(line, '=');
		if (!eq)
			continue;
		*eq = 0;
		const char *key = line, *val = eq + 1;
		const bool on = val[0] == '1';
		if (!strcmp(key, "share")) {
			g.share = on;
		} else if (!strcmp(key, "peer")) {
			uint32_t ip;
			uint16_t port;
			if (!addr_parse(val, &ip, &port))
				continue;
			for (uint32_t i = 0; i < CC_PEER_MAX; i++) {
				peer_t *pe = &g.peers[i];
				if (!pe->used) {
					memset(pe, 0, sizeof *pe);
					pe->used = pe->manual = true;
					pe->ip = ip;
					pe->port = port;
					pe->state = CC_PEER_ST_SEEN;
					break;
				}
			}
		} else {
			for (int c = 0; c < CC_SHARE_COUNT; c++)
				if (!strcmp(key, k_cat_keys[c]))
					g_cats[c] = on;
		}
	}
}

// peernet only.
static void settings_save(void)
{
	static char buf[SETTINGS_MAX];
	sb_t b;
	sb_init(&b, buf, sizeof buf);
	lock();
	g.settings_dirty = false;
	sb_str(&b, "# ColdChromeBox360 LAN sharing\nshare=");
	sb_putc(&b, g.share ? '1' : '0');
	sb_putc(&b, '\n');
	for (int c = 0; c < CC_SHARE_COUNT; c++) {
		sb_str(&b, k_cat_keys[c]);
		sb_putc(&b, '=');
		sb_putc(&b, g_cats[c] ? '1' : '0');
		sb_putc(&b, '\n');
	}
	for (uint32_t i = 0; i < CC_PEER_MAX; i++) {
		const peer_t *pe = &g.peers[i];
		if (pe->used && pe->manual) {
			char ipt[16];
			cc_peer_ip_format(pe->ip, ipt, sizeof ipt);
			sb_str(&b, "peer=");
			sb_str(&b, ipt);
			sb_putc(&b, ':');
			sb_u64(&b, pe->port);
			sb_putc(&b, '\n');
		}
	}
	unlock();
	char dir[CC_PATH_MAX];
	cc_path_parent(g.settings_path, dir, sizeof dir);
	(void)cc_vfs_mkdirs(dir);
	if (!cc_vfs_write_atomic(g.settings_path, buf, b.len))
		CC_LOGW(TAG, "couldn't save %s", g.settings_path);
}

// ================================================================================================
// 4. peernet: beacon, server, control client
// ================================================================================================

// --- server ---------------------------------------------------------------------------------------
enum { BODY_NONE = 0, BODY_FILE, BODY_JSON };

typedef struct {
	int fd;
	uint32_t last_ms;
	uint32_t rx_len;
	uint32_t tx_off, tx_len;
	int body;
	cc_file_t file;
	uint64_t file_pos, file_left;
	uint32_t json_off, json_left;
	bool close_after, responding;
	uint8_t rx[SRV_RX];
	uint8_t tx[SRV_TX];
} sconn_t;

static sconn_t g_srv[CC_PEER_MAX_CONN];
static int g_listen = -1, g_beacon_fd = -1;

// One shared /api/library snapshot. Regenerated only while no connection is sending it.
static char g_json[CC_PEER_LIBRARY_JSON_MAX];
static uint32_t g_json_len, g_json_users;
static uint32_t g_json_key_seq, g_json_key_share, g_json_gen;
static bool g_json_valid;

// peernet's copy of the share switches (taken each loop under g_lock).
static bool s_share, s_cats[CC_SHARE_COUNT];

static uint32_t share_mask(void)
{
	uint32_t m = s_share ? 0x10u : 0;
	for (int c = 0; c < CC_SHARE_COUNT; c++)
		if (s_cats[c])
			m |= 1u << c;
	return m;
}

static const char *content_type(const char *ext)
{
	static const struct {
		const char *ext, *type;
	} k[] = {
		{ ".wav", "audio/wav" }, { ".mp3", "audio/mpeg" }, { ".ogg", "audio/ogg" }, { ".flac", "audio/flac" },
		{ ".wma", "audio/x-ms-wma" }, { ".vob", "video/mpeg" }, { ".mpg", "video/mpeg" },
		{ ".mpeg", "video/mpeg" }, { ".mp4", "video/mp4" }, { ".avi", "video/x-msvideo" },
		{ ".wmv", "video/x-ms-wmv" }, { ".jpg", "image/jpeg" }, { ".jpeg", "image/jpeg" },
		{ ".png", "image/png" }, { ".json", "application/json" },
	};
	for (size_t i = 0; i < CC_ARRAY_COUNT(k); i++) {
		size_t n = 0;
		while (ext[n] && k[i].ext[n] && lc(ext[n]) == k[i].ext[n])
			n++;
		if (!ext[n] && !k[i].ext[n])
			return k[i].type;
	}
	return "application/octet-stream";
}

static const char *status_text(int s)
{
	switch (s) {
	case 200: return "OK";
	case 206: return "Partial Content";
	case 400: return "Bad Request";
	case 403: return "Forbidden";
	case 404: return "Not Found";
	case 405: return "Method Not Allowed";
	case 416: return "Range Not Satisfiable";
	case 503: return "Service Unavailable";
	default: return "Error";
	}
}

static void head_begin(sb_t *b, sconn_t *c, int status, const char *type, uint64_t length)
{
	sb_init(b, (char *)c->tx, sizeof c->tx);
	sb_str(b, "HTTP/1.1 ");
	sb_u64(b, (uint64_t)status);
	sb_putc(b, ' ');
	sb_str(b, status_text(status));
	sb_str(b, "\r\nServer: " CC_APP_NAME "/" CC_APP_VERSION "\r\nContent-Type: ");
	sb_str(b, type);
	sb_str(b, "\r\nContent-Length: ");
	sb_u64(b, length);
	sb_str(b, c->close_after ? "\r\nConnection: close\r\n" : "\r\nConnection: keep-alive\r\n");
}

static void respond_small(sconn_t *c, int status, const char *type, const char *body, bool head_only,
	const char *extra)
{
	sb_t b;
	const size_t blen = strlen(body);
	head_begin(&b, c, status, type, blen);
	if (extra)
		sb_str(&b, extra);
	sb_str(&b, "\r\n");
	if (!head_only)
		sb_str(&b, body);
	c->tx_off = 0;
	c->tx_len = (uint32_t)b.len;
	c->body = BODY_NONE;
	c->responding = true;
}

static void respond_error(sconn_t *c, int status, bool head_only)
{
	char body[64];
	sb_t b;
	sb_init(&b, body, sizeof body);
	sb_u64(&b, (uint64_t)status);
	sb_putc(&b, ' ');
	sb_str(&b, status_text(status));
	sb_putc(&b, '\n');
	respond_small(c, status, "text/plain", body, head_only, status == 405 ? "Allow: GET, HEAD\r\n" : NULL);
}

// Counts of shared items per category, and the hello document.
static void hello_json(char *out, size_t cap)
{
	sb_t b;
	sb_init(&b, out, cap);
	lock();
	sb_str(&b, "{\"app\":\"" CC_APP_NAME "\",\"v\":1");
	sb_key_str(&b, "handle", g.my_handle);
	sb_key_u64(&b, "instance", g.instance, true);
	sb_key_u64(&b, "port", g.port, true);
	sb_key_u64(&b, "generation", g.local_gen, true);
	sb_str(&b, ",\"share\":");
	sb_str(&b, g.share ? "true" : "false");
	sb_str(&b, ",\"counts\":[");
	for (int c = 0; c < CC_SHARE_COUNT; c++) {
		if (c)
			sb_putc(&b, ',');
		sb_u64(&b, g.local_counts[c]);
	}
	sb_str(&b, "]}");
	unlock();
}

// Brings the /api/library snapshot up to date if nobody is sending it.
static void json_refresh(void)
{
	pthread_mutex_lock(&g_cat_lock);
	const uint32_t seq = g_local_seq, mask = share_mask();
	if (!g_json_valid || ((seq != g_json_key_seq || mask != g_json_key_share) && g_json_users == 0)) {
		bool shared[CC_SHARE_COUNT];
		for (int c = 0; c < CC_SHARE_COUNT; c++)
			shared[c] = s_share && s_cats[c];
		size_t n = cc_peer_library_json(g_local, shared, g_json, sizeof g_json);
		if (!n) {
			// Too big for the document: send what fits by dropping items from the end.
			CC_LOGW(TAG, "library JSON over %u bytes; truncated", (unsigned)sizeof g_json);
			static cc_peer_catalog_t s_trim;
			if (g_local) {
				s_trim = *g_local;
				while (!n && s_trim.count) {
					s_trim.count = s_trim.count > 16 ? s_trim.count - 16 : 0;
					n = cc_peer_library_json(&s_trim, shared, g_json, sizeof g_json);
				}
			}
			if (!n)
				n = cc_peer_library_json(NULL, shared, g_json, sizeof g_json);
		}
		g_json_len = (uint32_t)n;
		lock();
		g_json_gen = g.local_gen;
		unlock();
		g_json_key_seq = seq;
		g_json_key_share = mask;
		g_json_valid = true;
	}
	pthread_mutex_unlock(&g_cat_lock);
}

static bool parse_hex_id(const char *s, uint32_t *id)
{
	uint32_t v = 0;
	int n = 0;
	for (; s[n] && s[n] != '.'; n++) {
		const int h = hexval(s[n]);
		if (h < 0 || n >= 8)
			return false;
		v = (v << 4) | (uint32_t)h;
	}
	if (!n)
		return false;
	if (s[n] == '.') { // optional extension, ignored ("/stream/1A2B3C4D.wav")
		for (const char *e = s + n + 1; *e; e++)
			if (!((*e >= 'a' && *e <= 'z') || (*e >= 'A' && *e <= 'Z') || (*e >= '0' && *e <= '9')))
				return false;
	}
	*id = v;
	return true;
}

// /stream/<id> and /cover/<id>: the id is looked up in the catalogue; nothing from the request is
// ever used as a path.
static void serve_item(sconn_t *c, uint32_t id, bool cover, const char *range, bool head_only)
{
	char path[CC_PATH_MAX];
	char ext[8];
	int cat = -1;
	bool has_cover = false;
	pthread_mutex_lock(&g_cat_lock);
	if (g_local) {
		const uint32_t n = g_local->count < CC_PEER_MAX_ITEMS ? g_local->count : CC_PEER_MAX_ITEMS;
		for (uint32_t i = 0; i < n; i++) {
			const cc_peer_item_t *it = &g_local->items[i];
			if (it->id == id) {
				cat = it->category;
				has_cover = it->has_cover;
				str_copy(path, sizeof path, cover ? it->cover_path : it->path);
				str_copy(ext, sizeof ext, cover ? ".jpg" : it->ext);
				break;
			}
		}
	}
	pthread_mutex_unlock(&g_cat_lock);
	if (cat < 0 || cat >= CC_SHARE_COUNT || (cover && !has_cover) || !path[0]) {
		respond_error(c, 404, head_only);
		return;
	}
	if (!s_share || !s_cats[cat]) {
		respond_error(c, 403, head_only);
		return;
	}
	// Local drives only: never re-serve another console's "peerN:" item (or loop to ourselves).
	if (str_iprefix(path, "peer")) {
		respond_error(c, 404, head_only);
		return;
	}
	cc_file_t f;
	if (!cc_file_open_read(&f, path)) {
		respond_error(c, 404, head_only);
		return;
	}
	const uint64_t size = cc_file_size(&f);
	uint64_t first = 0, last = size ? size - 1 : 0;
	int status = 200;
	if (range) {
		const range_result_t rr = range_parse(range, size, &first, &last);
		if (rr == RANGE_UNSAT) {
			cc_file_close(&f);
			char extra[64];
			sb_t eb;
			sb_init(&eb, extra, sizeof extra);
			sb_str(&eb, "Content-Range: bytes */");
			sb_u64(&eb, size);
			sb_str(&eb, "\r\n");
			respond_small(c, 416, "text/plain", "416 Range Not Satisfiable\n", head_only, extra);
			return;
		}
		if (rr == RANGE_OK)
			status = 206;
		else
			first = 0, last = size ? size - 1 : 0; // malformed Range is ignored (RFC 9110 14.2)
	}
	const uint64_t length = size ? last - first + 1 : 0;
	sb_t b;
	head_begin(&b, c, status, content_type(ext), length);
	sb_str(&b, "Accept-Ranges: bytes\r\n");
	if (status == 206) {
		sb_str(&b, "Content-Range: bytes ");
		sb_u64(&b, first);
		sb_putc(&b, '-');
		sb_u64(&b, last);
		sb_putc(&b, '/');
		sb_u64(&b, size);
		sb_str(&b, "\r\n");
	}
	sb_str(&b, "\r\n");
	c->tx_off = 0;
	c->tx_len = (uint32_t)b.len;
	c->responding = true;
	if (head_only || !length) {
		cc_file_close(&f);
		c->body = BODY_NONE;
		return;
	}
	c->file = f;
	c->file_pos = first;
	c->file_left = length;
	c->body = BODY_FILE;
}

static void srv_close(sconn_t *c)
{
	if (c->body == BODY_FILE)
		cc_file_close(&c->file);
	if (c->body == BODY_JSON && g_json_users)
		g_json_users--;
	c->body = BODY_NONE;
	sock_close(&c->fd);
	c->responding = false;
	c->rx_len = 0;
}

// Handles one complete request head at rx[0 .. head_len).
static void srv_request(sconn_t *c, const char *req, size_t head_len)
{
	char method[8], target[160];
	size_t i = 0, k = 0;
	while (i < head_len && req[i] != ' ' && k + 1 < sizeof method)
		method[k++] = req[i++];
	method[k] = 0;
	if (i >= head_len || req[i] != ' ') {
		c->close_after = true;
		respond_error(c, 400, false);
		return;
	}
	i++;
	k = 0;
	while (i < head_len && req[i] != ' ' && req[i] != '\r' && k + 1 < sizeof target)
		target[k++] = req[i++];
	target[k] = 0;
	const bool too_long = i < head_len && req[i] != ' ' && req[i] != '\r';
	const bool http10 = i + 9 <= head_len && !memcmp(req + i, " HTTP/1.0", 9);
	char conn[48];
	c->close_after = http10;
	if (header_value(req, head_len, "Connection", conn, sizeof conn)) {
		if (str_icontains(conn, "close"))
			c->close_after = true;
		else if (str_icontains(conn, "keep-alive"))
			c->close_after = false;
	}
	if (too_long || target[0] != '/') {
		c->close_after = true;
		respond_error(c, 400, false);
		return;
	}
	const bool head_only = !strcmp(method, "HEAD");
	if (!head_only && strcmp(method, "GET")) {
		respond_error(c, 405, false);
		return;
	}
	char *q = strchr(target, '?'); // query strings are ignored
	if (q)
		*q = 0;
	if (!strcmp(target, "/api/hello")) {
		char body[512];
		hello_json(body, sizeof body);
		respond_small(c, 200, "application/json", body, head_only, "Cache-Control: no-cache\r\n");
		return;
	}
	if (!strcmp(target, "/api/library")) {
		json_refresh();
		sb_t b;
		head_begin(&b, c, 200, "application/json", g_json_len);
		sb_str(&b, "Cache-Control: no-cache\r\nX-CCB-Generation: ");
		sb_u64(&b, g_json_gen);
		sb_str(&b, "\r\n\r\n");
		c->tx_off = 0;
		c->tx_len = (uint32_t)b.len;
		c->responding = true;
		c->body = BODY_NONE;
		if (!head_only && g_json_len) {
			c->body = BODY_JSON;
			c->json_off = 0;
			c->json_left = g_json_len;
			g_json_users++;
		}
		return;
	}
	char range[96];
	const bool has_range = header_value(req, head_len, "Range", range, sizeof range);
	uint32_t id;
	if (!strncmp(target, "/stream/", 8) && parse_hex_id(target + 8, &id)) {
		serve_item(c, id, false, has_range ? range : NULL, head_only);
		return;
	}
	if (!strncmp(target, "/cover/", 7) && parse_hex_id(target + 7, &id)) {
		serve_item(c, id, true, has_range ? range : NULL, head_only);
		return;
	}
	respond_error(c, 404, head_only);
}

// Looks for a complete request in rx and starts answering it.
static void srv_try_request(sconn_t *c)
{
	const char *e = find_crlfcrlf(c->rx, c->rx_len);
	if (!e) {
		if (c->rx_len >= sizeof c->rx) { // head too big
			c->close_after = true;
			respond_error(c, 400, false);
			c->rx_len = 0;
		}
		return;
	}
	const size_t head = (size_t)(e - (const char *)c->rx) + 4;
	static char req[SRV_RX + 1];
	memcpy(req, c->rx, head - 2);
	req[head - 2] = 0;
	memmove(c->rx, c->rx + head, c->rx_len - head); // keep a pipelined next request
	c->rx_len -= (uint32_t)head;
	srv_request(c, req, head - 2);
}

// Refills tx from the body. False on a file error.
static bool srv_refill(sconn_t *c)
{
	c->tx_off = c->tx_len = 0;
	if (c->body == BODY_FILE) {
		const size_t want = c->file_left < sizeof c->tx ? (size_t)c->file_left : sizeof c->tx;
		const size_t got = cc_file_pread(&c->file, c->tx, want, c->file_pos);
		if (got != want)
			return false;
		c->file_pos += got;
		c->file_left -= got;
		c->tx_len = (uint32_t)got;
		if (!c->file_left) {
			cc_file_close(&c->file);
			c->body = BODY_NONE;
		}
	} else if (c->body == BODY_JSON) {
		const uint32_t take = c->json_left < sizeof c->tx ? c->json_left : (uint32_t)sizeof c->tx;
		memcpy(c->tx, g_json + c->json_off, take);
		c->json_off += take;
		c->json_left -= take;
		c->tx_len = take;
		if (!c->json_left) {
			c->body = BODY_NONE;
			if (g_json_users)
				g_json_users--;
		}
	}
	return true;
}

static void srv_on_writable(sconn_t *c)
{
	for (int rounds = 0; rounds < 8; rounds++) {
		if (c->tx_off == c->tx_len) {
			if (c->body == BODY_NONE) {
				c->responding = false;
				if (c->close_after) {
					srv_close(c);
					return;
				}
				srv_try_request(c); // pipelined
				return;
			}
			if (!srv_refill(c)) {
				srv_close(c);
				return;
			}
		}
		const ssize_t n = send(c->fd, c->tx + c->tx_off, c->tx_len - c->tx_off, MSG_NOSIGNAL);
		if (n > 0) {
			c->tx_off += (uint32_t)n;
			c->last_ms = now_ms();
			lock();
			g.bytes_served += (uint64_t)n;
			unlock();
			continue;
		}
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
			return;
		srv_close(c);
		return;
	}
}

static void srv_on_readable(sconn_t *c)
{
	if (c->rx_len >= sizeof c->rx) {
		srv_try_request(c);
		return;
	}
	const ssize_t n = recv(c->fd, c->rx + c->rx_len, sizeof c->rx - c->rx_len, 0);
	if (n == 0) {
		srv_close(c);
		return;
	}
	if (n < 0) {
		if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
			srv_close(c);
		return;
	}
	c->rx_len += (uint32_t)n;
	c->last_ms = now_ms();
	srv_try_request(c);
}

static void srv_accept(void)
{
	for (;;) {
		sconn_t *c = NULL;
		for (int i = 0; i < CC_PEER_MAX_CONN; i++)
			if (g_srv[i].fd < 0) {
				c = &g_srv[i];
				break;
			}
		if (!c)
			return;
		struct sockaddr_in from;
		socklen_t len = sizeof from;
		int fd = accept(g_listen, (struct sockaddr *)&from, &len);
		if (fd < 0)
			return;
		if (!sock_nonblock(fd)) {
			sock_close(&fd);
			continue;
		}
		const int one = 1;
		(void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
		memset(c, 0, offsetof(sconn_t, rx));
		c->fd = fd;
		c->last_ms = now_ms();
		c->body = BODY_NONE;
	}
}

// --- control client (hello and library fetches; non-blocking so the server keeps serving) ---------
enum { CTL_IDLE = 0, CTL_CONNECTING, CTL_SENDING, CTL_RECEIVING };
enum { CTL_HELLO = 1, CTL_LIBRARY = 2 };

static struct {
	int fd, state, kind;
	uint32_t slot, ip, started, target_gen;
	uint16_t port;
	char req[320];
	uint32_t req_len, req_off;
	uint32_t len;
	char buf[CC_PEER_LIBRARY_JSON_MAX + 2048];
} g_ctl; // .fd set to -1 by cc_peer_init

static cc_peer_catalog_t g_parse_tmp; // hello/library parse scratch (peernet only)

static void ctl_finish(bool ok);

// Called without g_lock (ctl_finish takes it).
static void ctl_start(uint32_t slot, int kind, uint32_t ip, uint16_t port, uint32_t target_gen)
{
	g_ctl.slot = slot;
	g_ctl.kind = kind;
	g_ctl.ip = ip;
	g_ctl.port = port;
	g_ctl.target_gen = target_gen;
	g_ctl.started = now_ms();
	g_ctl.len = 0;
	sb_t b;
	sb_init(&b, g_ctl.req, sizeof g_ctl.req);
	request_line(&b, "GET", ip, port, kind == CTL_HELLO ? "/api/hello" : "/api/library");
	sb_str(&b, "Connection: close\r\n\r\n");
	g_ctl.req_len = (uint32_t)b.len;
	g_ctl.req_off = 0;
	g_ctl.fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (g_ctl.fd < 0 || !sock_nonblock(g_ctl.fd)) {
		g_ctl.state = CTL_CONNECTING;
		ctl_finish(false);
		return;
	}
	struct sockaddr_in a;
	addr_make(&a, ip, port);
	g_ctl.state = CTL_CONNECTING;
	if (connect(g_ctl.fd, (const struct sockaddr *)&a, sizeof a) == 0) {
		g_ctl.state = CTL_SENDING;
	} else if (errno != EINPROGRESS && errno != EWOULDBLOCK && errno != EAGAIN && errno != EINTR) {
		ctl_finish(false);
	}
}

// Parses the hello answer into the peer (lock held by caller).
static bool hello_apply(peer_t *pe, const char *json, size_t len)
{
	jr_t j = { json, json + len, false, 0 };
	jr_expect(&j, '{');
	bool first = true, is_ccb = false;
	char key[16];
	char handle[CC_PEER_HANDLE_MAX] = "";
	uint32_t gen = 0, instance = 0;
	bool sharing = false;
	uint16_t counts[CC_SHARE_COUNT] = { 0 };
	while (jr_member(&j, &first, key, sizeof key)) {
		if (!strcmp(key, "app")) {
			char app[32];
			jr_string(&j, app, sizeof app);
			is_ccb = !strcmp(app, CC_APP_NAME);
		} else if (!strcmp(key, "handle")) {
			jr_string(&j, handle, sizeof handle);
		} else if (!strcmp(key, "generation")) {
			gen = (uint32_t)jr_u64(&j);
		} else if (!strcmp(key, "instance")) {
			instance = (uint32_t)jr_u64(&j);
		} else if (!strcmp(key, "share")) {
			sharing = jr_bool(&j);
		} else if (!strcmp(key, "counts")) {
			jr_expect(&j, '[');
			int n = 0;
			if (!jr_eat(&j, ']')) {
				do {
					const uint64_t v = jr_u64(&j);
					if (n < CC_SHARE_COUNT)
						counts[n] = (uint16_t)(v > 0xFFFF ? 0xFFFF : v);
					n++;
				} while (!j.err && jr_eat(&j, ','));
				jr_expect(&j, ']');
			}
		} else {
			jr_skip(&j);
		}
	}
	if (j.err || !is_ccb)
		return false;
	str_copy(pe->handle, sizeof pe->handle, handle);
	pe->instance = instance;
	pe->remote_gen = gen;
	pe->sharing = sharing;
	memcpy(pe->counts, counts, sizeof counts);
	pe->have_info = true;
	return true;
}

static void ctl_finish(bool ok)
{
	sock_close(&g_ctl.fd);
	const int kind = g_ctl.kind;
	const uint32_t slot = g_ctl.slot;
	g_ctl.state = CTL_IDLE;
	const char *body = NULL;
	size_t body_len = 0;
	uint32_t lib_gen = g_ctl.target_gen;
	if (ok) {
		hresp_t r;
		const char *e = find_crlfcrlf((const uint8_t *)g_ctl.buf, g_ctl.len);
		ok = e && parse_response_head(g_ctl.buf, (size_t)(e - g_ctl.buf) + 2, &r) && r.status == 200;
		char gv[24];
		if (ok && header_value(g_ctl.buf, (size_t)(e - g_ctl.buf) + 2, "X-CCB-Generation", gv, sizeof gv)) {
			const char *q = gv;
			uint64_t v;
			if (parse_u64(&q, &v))
				lib_gen = (uint32_t)v;
		}
		if (ok) {
			body = e + 4;
			body_len = g_ctl.len - (size_t)(body - g_ctl.buf);
			if (r.has_length && r.content_length < body_len)
				body_len = (size_t)r.content_length;
			ok = !r.has_length || r.content_length == body_len;
		}
	}
	bool parsed = false;
	if (ok && kind == CTL_LIBRARY) {
		parsed = cc_peer_library_parse(body, body_len, &g_parse_tmp);
		g_parse_tmp.generation = lib_gen; // the server's advertised generation, as hello/beacons say it
	}
	lock();
	peer_t *pe = &g.peers[slot];
	if (!pe->used || pe->ip != g_ctl.ip || pe->port != g_ctl.port) {
		unlock();
		return; // removed meanwhile
	}
	const uint32_t now = now_ms();
	if (kind == CTL_HELLO) {
		if (ok && hello_apply(pe, body, body_len)) {
			pe->last_seen = now;
			if (!pe->fetched || pe->remote_gen != pe->fetched_gen)
				pe->want_fetch = true;
			if (pe->state != CC_PEER_ST_FETCHING)
				pe->state = pe->fetched ? CC_PEER_ST_ONLINE : CC_PEER_ST_SEEN;
		} else {
			pe->state = CC_PEER_ST_UNREACHABLE;
		}
	} else {
		if (parsed) {
			const uint8_t next = (uint8_t)(pe->active ^ 1u);
			unlock();
			// The hidden buffer: Core 0 only reads the visible one.
			g_peer_lib[slot][next] = g_parse_tmp;
			lock();
			if (pe->used && pe->ip == g_ctl.ip && pe->port == g_ctl.port) {
				pe->active = next;
				pe->fetched = true;
				pe->fetched_gen = g_parse_tmp.generation;
				memset(pe->counts, 0, sizeof pe->counts); // what was actually shared, per category
				for (uint32_t i = 0; i < g_parse_tmp.count; i++)
					if (pe->counts[g_parse_tmp.items[i].category] < 0xFFFF)
						pe->counts[g_parse_tmp.items[i].category]++;
				pe->want_fetch = false;
				pe->state = CC_PEER_ST_ONLINE;
				pe->last_seen = now;
				CC_LOGI(TAG, "library from %s: %u items (generation %u)", pe->handle,
					(unsigned)g_parse_tmp.count, (unsigned)g_parse_tmp.generation);
			}
		} else {
			pe->state = CC_PEER_ST_UNREACHABLE;
			pe->want_fetch = true; // retried after MANUAL_POLL_MS
		}
	}
	unlock();
}

static void ctl_on_event(short revents)
{
	if (g_ctl.state == CTL_CONNECTING) {
		if (revents & (POLLERR | POLLNVAL)) {
			ctl_finish(false);
			return;
		}
		if (revents & (POLLOUT | POLLHUP)) {
			int err = 0;
			socklen_t len = sizeof err;
			if (getsockopt(g_ctl.fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0 || err) {
				ctl_finish(false);
				return;
			}
			g_ctl.state = CTL_SENDING;
		}
	}
	if (g_ctl.state == CTL_SENDING) {
		const ssize_t n =
			send(g_ctl.fd, g_ctl.req + g_ctl.req_off, g_ctl.req_len - g_ctl.req_off, MSG_NOSIGNAL);
		if (n > 0) {
			g_ctl.req_off += (uint32_t)n;
			if (g_ctl.req_off == g_ctl.req_len)
				g_ctl.state = CTL_RECEIVING;
		} else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
			ctl_finish(false);
		}
		return;
	}
	if (g_ctl.state == CTL_RECEIVING && (revents & (POLLIN | POLLHUP | POLLERR))) {
		for (;;) {
			if (g_ctl.len >= sizeof g_ctl.buf) {
				ctl_finish(false);
				return;
			}
			const ssize_t n = recv(g_ctl.fd, g_ctl.buf + g_ctl.len, sizeof g_ctl.buf - g_ctl.len, 0);
			if (n > 0) {
				g_ctl.len += (uint32_t)n;
				continue;
			}
			if (n == 0) {
				ctl_finish(true);
				return;
			}
			if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
				ctl_finish(false);
			return;
		}
	}
}

// Picks the next hello / library fetch (round robin).
static void ctl_schedule(void)
{
	static uint32_t rr;
	const uint32_t now = now_ms();
	lock();
	for (uint32_t k = 0; k < CC_PEER_MAX; k++) {
		const uint32_t s = (rr + k) % CC_PEER_MAX;
		peer_t *pe = &g.peers[s];
		if (!pe->used)
			continue;
		const bool due = !pe->polled || now - pe->last_poll >= MANUAL_POLL_MS;
		int kind = 0;
		if (pe->want_fetch && (pe->state != CC_PEER_ST_UNREACHABLE || due))
			kind = CTL_LIBRARY;
		else if (pe->manual && due)
			kind = CTL_HELLO;
		if (kind) {
			rr = s + 1;
			pe->last_poll = now;
			pe->polled = true;
			if (kind == CTL_LIBRARY)
				pe->state = CC_PEER_ST_FETCHING;
			const uint32_t ip = pe->ip, gen = pe->remote_gen;
			const uint16_t port = pe->port;
			unlock();
			ctl_start(s, kind, ip, port, gen);
			return;
		}
	}
	unlock();
}

// --- local identity, advertised library ----------------------------------------------------------
static void refresh_identity(void)
{
	uint32_t ip = 0;
#if CC_TARGET_XBOX360
	struct in_addr a;
	if (xsdk_net_address(&a) == 0)
		ip = ntohl(a.s_addr);
	char tag[XSDK_XAM_GAMERTAG_BYTES];
	uint32_t user = 0;
	memset(tag, 0, sizeof tag);
	const bool signed_in = xsdk_xam_signed_in_user(&user, tag) == 0 && tag[0];
#else
	// The address a datagram to the LAN would leave from (connect on UDP sends nothing).
	int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (fd >= 0) {
		struct sockaddr_in a;
		addr_make(&a, 0x0A000001u, 9); // 10.0.0.1:discard; only routes, never sent
		if (connect(fd, (const struct sockaddr *)&a, sizeof a) == 0) {
			socklen_t len = sizeof a;
			if (getsockname(fd, (struct sockaddr *)&a, &len) == 0)
				ip = ntohl(a.sin_addr.s_addr);
		}
		sock_close(&fd);
	}
	const bool signed_in = false;
	const char *tag = "";
#endif
	char handle[CC_PEER_HANDLE_MAX];
	sb_t b;
	sb_init(&b, handle, sizeof handle);
	if (signed_in) {
		sb_str(&b, tag);
	} else {
#if CC_TARGET_XBOX360
		sb_str(&b, "CCB-");
		sb_u64(&b, ip & 0xFFu);
#else
		sb_str(&b, "HOST-");
		sb_u64(&b, (uint64_t)getpid() % 100000u);
#endif
	}
	lock();
	if (ip)
		g.my_ip = ip;
	str_copy(g.my_handle, sizeof g.my_handle, handle);
	unlock();
}

// Recomputes the advertised generation and per-category counts when the catalogue or the share
// switches changed.
static void refresh_local(void)
{
	static uint32_t last_seq = 0xFFFFFFFFu, last_mask = 0xFFFFFFFFu;
	const uint32_t mask = share_mask();
	pthread_mutex_lock(&g_cat_lock);
	const uint32_t seq = g_local_seq;
	if (seq == last_seq && mask == last_mask) {
		pthread_mutex_unlock(&g_cat_lock);
		return;
	}
	uint16_t counts[CC_SHARE_COUNT] = { 0 };
	if (g_local && s_share) {
		const uint32_t n = g_local->count < CC_PEER_MAX_ITEMS ? g_local->count : CC_PEER_MAX_ITEMS;
		for (uint32_t i = 0; i < n; i++) {
			const uint8_t c = g_local->items[i].category;
			if (c < CC_SHARE_COUNT && s_cats[c] && counts[c] < 0xFFFF)
				counts[c]++;
		}
	}
	pthread_mutex_unlock(&g_cat_lock);
	last_seq = seq;
	last_mask = mask;
	lock();
	g.local_gen++;
	memcpy(g.local_counts, counts, sizeof counts);
	unlock();
}

// --- beacon ---------------------------------------------------------------------------------------
static void beacon_send(void)
{
	cc_peer_beacon_t b;
	memset(&b, 0, sizeof b);
	lock();
	b.ip = g.my_ip;
	b.http_port = g.port;
	b.library_generation = g.local_gen;
	memcpy(b.counts, g.local_counts, sizeof b.counts);
	str_copy(b.handle, sizeof b.handle, g.my_handle);
	b.instance = g.instance;
	b.sharing = g.share; // advertised even when off, so peers list us and can say "not sharing"
	unlock();
	uint8_t pkt[CC_PEER_BEACON_BYTES];
	cc_peer_beacon_encode(&b, pkt);
	struct sockaddr_in a;
	addr_make(&a, INADDR_BROADCAST, g.port);
	(void)sendto(g_beacon_fd, pkt, sizeof pkt, MSG_NOSIGNAL, (const struct sockaddr *)&a, sizeof a);
}

static void beacon_receive(void)
{
	for (int k = 0; k < 16; k++) {
		uint8_t pkt[128];
		struct sockaddr_in from;
		socklen_t flen = sizeof from;
		const ssize_t n = recvfrom(g_beacon_fd, pkt, sizeof pkt, 0, (struct sockaddr *)&from, &flen);
		if (n <= 0)
			return;
		cc_peer_beacon_t b;
		if (!cc_peer_beacon_decode(pkt, (size_t)n, &b))
			continue;
		const uint32_t src = ntohl(from.sin_addr.s_addr);
		const uint32_t ip = src ? src : b.ip;
		lock();
		if (b.instance == g.instance) {
			unlock();
			continue; // our own broadcast
		}
		peer_t *pe = NULL;
		for (uint32_t i = 0; i < CC_PEER_MAX && !pe; i++)
			if (g.peers[i].used && g.peers[i].ip == ip && g.peers[i].port == b.http_port)
				pe = &g.peers[i];
		for (uint32_t i = 0; i < CC_PEER_MAX && !pe; i++)
			if (!g.peers[i].used) {
				pe = &g.peers[i];
				memset(pe, 0, sizeof *pe);
				pe->used = true;
				pe->ip = ip;
				pe->port = b.http_port;
				pe->state = CC_PEER_ST_SEEN;
				CC_LOGI(TAG, "found %s at %u.%u.%u.%u:%u", b.handle, (unsigned)(ip >> 24),
					(unsigned)(ip >> 16) & 255u, (unsigned)(ip >> 8) & 255u, (unsigned)ip & 255u,
					(unsigned)b.http_port);
			}
		if (pe) {
			str_copy(pe->handle, sizeof pe->handle, b.handle);
			pe->instance = b.instance;
			pe->sharing = b.sharing;
			pe->remote_gen = b.library_generation;
			memcpy(pe->counts, b.counts, sizeof pe->counts);
			pe->last_seen = now_ms();
			pe->have_info = true;
			if (pe->state == CC_PEER_ST_UNREACHABLE && !pe->want_fetch)
				pe->state = pe->fetched ? CC_PEER_ST_ONLINE : CC_PEER_ST_SEEN;
			if (!pe->fetched || pe->remote_gen != pe->fetched_gen)
				pe->want_fetch = true;
		}
		unlock();
	}
}

static void expire_peers(void)
{
	const uint32_t now = now_ms();
	lock();
	for (uint32_t i = 0; i < CC_PEER_MAX; i++) {
		peer_t *pe = &g.peers[i];
		if (pe->used && !pe->manual && now - pe->last_seen > CC_PEER_TIMEOUT_MS &&
			!(g_ctl.state != CTL_IDLE && g_ctl.slot == i)) {
			CC_LOGI(TAG, "%s went away", pe->handle);
			pe->used = false;
			pe->state = CC_PEER_ST_SEEN;
		}
	}
	unlock();
}

// --- network bring-up (cc_peer_init, then peernet until it succeeds) ------------------------------

static uint32_t g_retry_ms = CC_PEER_RETRY_MS;
static int g_listen_errno;
static bool g_sim_offline; // cc_peer_simulate_offline

void cc_peer_simulate_offline(bool offline)
{
	__atomic_store_n(&g_sim_offline, offline, __ATOMIC_RELEASE);
}

static void wake_open(int *fdp, uint16_t *portp)
{
	if (__atomic_load_n(fdp, __ATOMIC_RELAXED) >= 0)
		return;
	const int fd = udp_open(0, false);
	if (fd < 0)
		return;
	const uint16_t port = sock_port(fd);
	__atomic_store_n(fdp, fd, __ATOMIC_RELAXED);
	__atomic_store_n(portp, port, __ATOMIC_RELEASE);
}

static void beacon_open(void)
{
	if (!g.beacon || g_beacon_fd >= 0)
		return;
	static bool warned; // once per failure streak: peernet retries every retry_ms
	g_beacon_fd = udp_open(g.port, true);
	if (g_beacon_fd < 0 && !warned)
		CC_LOGW(TAG, "beacon UDP %u unavailable; manual IPs only (retrying)", (unsigned)g.port);
	warned = g_beacon_fd < 0;
}

// Opens whatever is missing: the wake sockets, the HTTP server and the beacon. True once the server
// listens (the service is reachable). Called by cc_peer_init, then by peernet only.
static bool net_bring_up(void)
{
	wake_open(&g.wake_net, &g.wake_net_port);
	wake_open(&g.wake_fetch, &g.wake_fetch_port);
	if (g_listen < 0 && !__atomic_load_n(&g_sim_offline, __ATOMIC_ACQUIRE)) {
		// The HTTP server. 0.0.0.0 also takes loopback connections (xsdk can't bind 127.0.0.1).
		int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (fd >= 0) {
			const int one = 1;
			(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
			struct sockaddr_in a;
			addr_make(&a, g.bind_ip, g.port);
			if (bind(fd, (const struct sockaddr *)&a, sizeof a) != 0 || listen(fd, 8) != 0 || !sock_nonblock(fd)) {
				g_listen_errno = errno;
				sock_close(&fd);
			}
		} else {
			g_listen_errno = errno;
		}
		g_listen = fd;
	}
	if (g_listen >= 0)
		beacon_open();
	const bool up = g_listen >= 0 && g.wake_net >= 0 && g.wake_fetch >= 0;
	lock();
	const bool was_up = g.net_up;
	g.net_up = up;
	unlock();
	if (up && !was_up) {
		refresh_identity();
		char ipt[16];
		lock();
		cc_peer_ip_format(g.my_ip, ipt, sizeof ipt);
		unlock();
		CC_LOGI(TAG, "LAN sharing up: %s as %s, port %u%s, sharing %s", ipt, g.my_handle, (unsigned)g.port,
			g_beacon_fd >= 0 ? ", beacon on" : "", g.share ? "ON" : "OFF (beacon still advertises)");
	} else if (!up && g_listen < 0) {
		CC_LOGD(TAG, "TCP %u not listening yet (errno %d)", (unsigned)g.port, g_listen_errno);
	}
	return up;
}

static void net_close_all(void)
{
	sock_close(&g_listen);
	sock_close(&g_beacon_fd);
	__atomic_store_n(&g.wake_net_port, 0, __ATOMIC_RELEASE);
	__atomic_store_n(&g.wake_fetch_port, 0, __ATOMIC_RELEASE);
	sock_close(&g.wake_net);
	sock_close(&g.wake_fetch);
	lock();
	g.net_up = false;
	unlock();
}

static uint32_t peernet_main(void *ctx)
{
	(void)ctx;
	cc_thread_set_may_block(true);
	uint32_t last_beacon = now_ms() - CC_PEER_BEACON_MS, last_identity = now_ms(), last_try = now_ms();
	uint32_t beacon_ip = 0;
	while (!g_stop) {
		const uint32_t now = now_ms();
		// Not up yet (or the beacon socket missing): try again every retry_ms.
		if ((g_listen < 0 || g.wake_net < 0 || g.wake_fetch < 0 || (g.beacon && g_beacon_fd < 0)) &&
			now - last_try >= g_retry_ms) {
			last_try = now;
			if (net_bring_up())
				last_beacon = now - CC_PEER_BEACON_MS; // announce at once
		}
		lock();
		s_share = g.share;
		memcpy(s_cats, g_cats, sizeof s_cats);
		const bool dirty = g.settings_dirty;
		unlock();
		if (dirty)
			settings_save();
		refresh_local();
		if (now - last_identity >= 5000) {
			last_identity = now;
			refresh_identity();
			// A new address (DHCP finished, cable moved): reopen the beacon socket so broadcasts
			// leave from it, and announce at once.
			lock();
			const uint32_t ip = g.my_ip;
			unlock();
			if (ip != beacon_ip) {
				if (beacon_ip && g_beacon_fd >= 0) {
					sock_close(&g_beacon_fd);
					beacon_open();
				}
				beacon_ip = ip;
				last_beacon = now - CC_PEER_BEACON_MS;
			}
		}
		if (g_beacon_fd >= 0 && now - last_beacon >= CC_PEER_BEACON_MS) {
			last_beacon = now;
			beacon_send();
		}
		expire_peers();
		if (g_ctl.state != CTL_IDLE && now - g_ctl.started > CTL_TIMEOUT_MS)
			ctl_finish(false);
		if (g_ctl.state == CTL_IDLE)
			ctl_schedule();

		// Server housekeeping: idle keep-alive connections.
		for (int i = 0; i < CC_PEER_MAX_CONN; i++)
			if (g_srv[i].fd >= 0 && !g_srv[i].responding && now - g_srv[i].last_ms > SERVER_IDLE_MS)
				srv_close(&g_srv[i]);

		struct pollfd pf[4 + CC_PEER_MAX_CONN];
		int map[4 + CC_PEER_MAX_CONN];
		nfds_t n = 0;
		uint32_t open_conns = 0;
		for (int i = 0; i < CC_PEER_MAX_CONN; i++)
			if (g_srv[i].fd >= 0)
				open_conns++;
		lock();
		g.serving = open_conns;
		unlock();
		if (g_listen >= 0 && open_conns < CC_PEER_MAX_CONN) { // full: new connections wait in the backlog
			pf[n] = (struct pollfd){ g_listen, POLLIN, 0 };
			map[n++] = -1;
		}
		if (g_beacon_fd >= 0) {
			pf[n] = (struct pollfd){ g_beacon_fd, POLLIN, 0 };
			map[n++] = -2;
		}
		if (g.wake_net >= 0) {
			pf[n] = (struct pollfd){ g.wake_net, POLLIN, 0 };
			map[n++] = -3;
		}
		if (g_ctl.state != CTL_IDLE && g_ctl.fd >= 0) {
			pf[n] = (struct pollfd){ g_ctl.fd,
				(short)(g_ctl.state == CTL_RECEIVING ? POLLIN : POLLOUT), 0 };
			map[n++] = -4;
		}
		for (int i = 0; i < CC_PEER_MAX_CONN; i++)
			if (g_srv[i].fd >= 0) {
				pf[n] = (struct pollfd){ g_srv[i].fd, (short)(g_srv[i].responding ? POLLOUT : POLLIN), 0 };
				map[n++] = i;
			}
		if (n == 0) { // nothing open yet: the network is down
			cc_thread_sleep_ms(POLL_IDLE_MS);
			continue;
		}
		const int r = poll(pf, n, POLL_IDLE_MS);
		if (r <= 0)
			continue;
		for (nfds_t k = 0; k < n; k++) {
			const short ev = pf[k].revents;
			if (!ev)
				continue;
			switch (map[k]) {
			case -1: srv_accept(); break;
			case -2: beacon_receive(); break;
			case -3: drain_wake(g.wake_net); break;
			case -4: ctl_on_event(ev); break;
			default: {
				sconn_t *c = &g_srv[map[k]];
				if (c->fd < 0)
					break;
				if (ev & (POLLERR | POLLNVAL)) {
					srv_close(c);
				} else if (c->responding) {
					srv_on_writable(c);
				} else {
					srv_on_readable(c);
				}
				break;
			}
			}
		}
	}
	return 0;
}

// ================================================================================================
// 5. peerfetch: stream read-ahead and Save to Local
// ================================================================================================

static hconn_t g_fconn[CC_PEER_MAX_STREAMS];
static hconn_t g_save_conn;
static uint8_t g_fetch_buf[CC_PEER_CHUNK_BYTES];
static cc_file_t g_save_file;
static bool g_save_file_open;

static uint32_t ring_free(const stream_t *s)
{
	return CC_PEER_RING_BYTES - s->filled;
}

// One Range GET for stream i if its ring has room. True if it did something.
static bool fetch_stream(uint32_t i)
{
	lock();
	stream_t *s = &g.streams[i];
	if (!s->in_use || s->failed) {
		unlock();
		return false;
	}
	const uint64_t fetch_pos = s->read_pos + s->filled;
	uint64_t want = CC_PEER_CHUNK_BYTES;
	if (s->size_known) {
		if (fetch_pos >= s->size) {
			unlock();
			return false;
		}
		if (s->size - fetch_pos < want)
			want = s->size - fetch_pos;
	}
	if (ring_free(s) < want) {
		unlock();
		return false;
	}
	const uint32_t epoch = s->epoch, ip = s->ip, id = s->item_id;
	const uint16_t port = s->port;
	unlock();

	size_t got = 0;
	uint64_t total = 0;
	bool has_total = false;
	const rg_result_t rr =
		range_get(&g_fconn[i], ip, port, id, fetch_pos, (size_t)want, g_fetch_buf, &got, &total, &has_total);

	lock();
	s = &g.streams[i];
	if (s->in_use && s->epoch == epoch && s->read_pos + s->filled == fetch_pos) {
		if (has_total) {
			s->size = total;
			s->size_known = true;
		}
		if (rr == RG_FAIL) {
			if (++s->errors >= STREAM_MAX_RETRY) {
				s->failed = true;
				CC_LOGW(TAG, "stream %u: item %08X failed", (unsigned)i, (unsigned)id);
			}
		} else if (rr == RG_END) {
			s->size = fetch_pos;
			s->size_known = true;
		} else {
			s->errors = 0;
			uint32_t tail = (s->head + s->filled) % CC_PEER_RING_BYTES;
			const uint32_t first = (uint32_t)(got < CC_PEER_RING_BYTES - tail ? got : CC_PEER_RING_BYTES - tail);
			memcpy(g_ring[i] + tail, g_fetch_buf, first);
			if (got > first)
				memcpy(g_ring[i], g_fetch_buf + first, got - first);
			s->filled += (uint32_t)got;
			g.bytes_fetched += got;
			if (got < want && !s->size_known) {
				s->size = fetch_pos + got;
				s->size_known = true;
			}
		}
	}
	unlock();
	return rr != RG_FAIL;
}

static void save_fail(const char *msg)
{
	if (g_save_file_open) {
		cc_file_close(&g_save_file);
		g_save_file_open = false;
	}
	hconn_reset(&g_save_conn);
	char dest[CC_PATH_MAX];
	str_copy(dest, sizeof dest, g.save.dest);
	(void)cc_vfs_remove(g.save.part);
	lock();
	g.save.active = false;
	g.save.done = true;
	g.save.failed = true;
	str_copy(g.save.message, sizeof g.save.message, msg);
	unlock();
	CC_LOGW(TAG, "save to %s: %s", dest, msg);
}

// One step of the Save to Local copy. True if it did something.
static bool fetch_save(void)
{
	lock();
	if (!g.save.active) {
		unlock();
		return false;
	}
	const bool cancel = g.save.cancel, started = g.save.started;
	const uint32_t ip = g.save.ip, id = g.save.id;
	const uint16_t port = g.save.port;
	const uint64_t pos = g.save.copied, total = g.save.total;
	unlock();
	if (cancel) {
		save_fail("CANCELLED");
		return true;
	}
	if (!started) {
		(void)cc_vfs_mkdirs(g.save.dir);
		if (!cc_file_create(&g_save_file, g.save.part)) {
			save_fail("CAN'T WRITE THE FILE");
			return true;
		}
		g_save_file_open = true;
		lock();
		g.save.started = true;
		unlock();
	}
	size_t got = 0;
	uint64_t t = 0;
	bool has_total = false;
	size_t want = CC_PEER_CHUNK_BYTES;
	if (total && total - pos < want)
		want = (size_t)(total - pos);
	rg_result_t rr = RG_END;
	if (!total || pos < total)
		rr = range_get(&g_save_conn, ip, port, id, pos, want, g_fetch_buf, &got, &t, &has_total);
	if (rr == RG_FAIL) {
		save_fail("NETWORK ERROR");
		return true;
	}
	if (rr == RG_OK && !cc_file_write(&g_save_file, g_fetch_buf, got)) {
		save_fail("DISK FULL OR WRITE ERROR");
		return true;
	}
	lock();
	g.save.copied += got;
	if (has_total)
		g.save.total = t;
	g.bytes_fetched += got;
	const bool finished = rr == RG_END || (g.save.total && g.save.copied >= g.save.total);
	const uint64_t copied = g.save.copied, want_total = g.save.total;
	unlock();
	if (!finished)
		return true;
	cc_file_close(&g_save_file);
	g_save_file_open = false;
	if (want_total && copied != want_total) {
		save_fail("SHORT COPY");
		return true;
	}
	if (!cc_vfs_rename_replace(g.save.part, g.save.dest)) {
		save_fail("RENAME FAILED");
		return true;
	}
	lock();
	g.save.active = false;
	g.save.done = true;
	g.save.failed = false;
	str_copy(g.save.message, sizeof g.save.message, "SAVED");
	unlock();
	CC_LOGI(TAG, "saved %s (%llu bytes)", g.save.dest, (unsigned long long)copied);
	return true;
}

static uint32_t peerfetch_main(void *ctx)
{
	(void)ctx;
	cc_thread_set_may_block(true);
	uint32_t rr = 0;
	while (!g_stop) {
		bool did = false;
		// Connections of closed streams go.
		for (uint32_t i = 0; i < CC_PEER_MAX_STREAMS; i++) {
			lock();
			const bool in_use = g.streams[i].in_use;
			unlock();
			if (!in_use && g_fconn[i].fd >= 0)
				hconn_reset(&g_fconn[i]);
		}
		for (uint32_t k = 0; k < CC_PEER_MAX_STREAMS && !g_stop; k++) {
			const uint32_t i = (rr + k) % CC_PEER_MAX_STREAMS;
			if (fetch_stream(i))
				did = true;
		}
		rr++;
		if (!g_stop && fetch_save())
			did = true;
		if (!did) {
			const int wfd = __atomic_load_n(&g.wake_fetch, __ATOMIC_ACQUIRE);
			if (wfd < 0) {
				cc_thread_sleep_ms(POLL_IDLE_MS); // network not up yet
			} else {
				struct pollfd p = { wfd, POLLIN, 0 };
				if (poll(&p, 1, POLL_IDLE_MS) > 0)
					drain_wake(wfd);
			}
		}
	}
	return 0;
}

// ================================================================================================
// 6. Lifetime and the Core 0 API
// ================================================================================================

bool cc_peer_init(const cc_peer_config_t *cfg)
{
	if (g.running) {
		lock();
		const bool up = g.net_up;
		unlock();
		if (up)
			return true;
		// Still retrying from an earlier call: start over with this configuration (safe to call
		// again at any time, e.g. from a "Retry network" action).
		cc_peer_shutdown();
	}
	__atomic_store_n(&g_stop_flag, false, __ATOMIC_RELEASE);
	lock();
	g.port = cfg && cfg->port ? cfg->port : (uint16_t)CC_PEER_PORT;
	g.bind_ip = cfg ? cfg->bind_ip : 0;
	g.beacon = cfg ? cfg->beacon : true;
	g_retry_ms = cfg && cfg->retry_ms ? cfg->retry_ms : (uint32_t)CC_PEER_RETRY_MS;
	str_copy(g.settings_path, sizeof g.settings_path,
		cfg && cfg->settings_path ? cfg->settings_path : "hdd:\\ColdChromeBox360\\peers.cfg");
	str_copy(g.save_root, sizeof g.save_root, cfg && cfg->save_root ? cfg->save_root : "hdd:\\ColdChromeBox360\\Peers");
	g.share = false; // nothing is exposed until the user turns it on
	for (int c = 0; c < CC_SHARE_COUNT; c++)
		g_cats[c] = true;
	memset(g.peers, 0, sizeof g.peers);
	memset(g.streams, 0, sizeof g.streams);
	memset(&g.save, 0, sizeof g.save);
	g.serving = 0;
	g.bytes_served = g.bytes_fetched = 0;
	g.settings_dirty = false;
	g.local_gen = 1;
	uint32_t seed = 0;
	if (getentropy(&seed, sizeof seed) != 0)
		seed = 0;
	g.instance = seed ^ (uint32_t)cc_time_us() ^ ((uint32_t)g.port << 16);
	if (!g.instance)
		g.instance = 1;
	unlock();
	settings_load();

	for (int i = 0; i < CC_PEER_MAX_CONN; i++) {
		g_srv[i].fd = -1;
		g_srv[i].body = BODY_NONE;
	}
	for (int i = 0; i < CC_PEER_MAX_STREAMS; i++)
		hconn_init(&g_fconn[i]);
	hconn_init(&g_save_conn);
	for (int i = 0; i < READ_AT_CONNS; i++) {
		g_tconn[i].used = g_tconn[i].busy = false;
		hconn_init(&g_tconn[i].c);
	}
	g_ctl.fd = -1;
	g_ctl.state = CTL_IDLE;
	g_json_valid = false;
	g_json_users = 0;

	g.wake_net = g.wake_fetch = -1;
	g.wake_net_port = g.wake_fetch_port = 0;
	g_listen = g_beacon_fd = -1;
	g.net_up = false;
	g_listen_errno = 0;

	// First try now; if the network isn't up yet (no cable, DHCP pending, XNet still starting),
	// peernet keeps trying every retry_ms and the console shows up on the LAN once it is.
	const bool up = net_bring_up();
	if (!up && g_listen_errno == EADDRINUSE) {
		// Another instance holds the port: retrying won't help, and a test picks another port.
		CC_LOGE(TAG, "TCP %u is in use: NETWORK OFFLINE", (unsigned)g.port);
		net_close_all();
		return false;
	}
	lock();
	g.running = true;
	unlock();
	if (!cc_thread_start(&g.th_net, "peernet", peernet_main, NULL, CC_HW_THREAD_NET, CC_PRIORITY_WORKER,
			THREAD_STACK) ||
		!cc_thread_start(&g.th_fetch, "peerfetch", peerfetch_main, NULL, CC_HW_THREAD_STREAM,
			CC_PRIORITY_WORKER, THREAD_STACK)) {
		cc_peer_shutdown();
		return false;
	}
	if (!up)
		CC_LOGW(TAG, "network not up yet: NETWORK OFFLINE, retrying every %u ms", (unsigned)g_retry_ms);
	return up;
}

void cc_peer_shutdown(void)
{
	if (!g.running && g_listen < 0)
		return;
	__atomic_store_n(&g_stop_flag, true, __ATOMIC_RELEASE);
	wake_net();
	wake_fetch();
	(void)cc_thread_join(&g.th_net, 5000);
	(void)cc_thread_join(&g.th_fetch, 5000);
	for (int i = 0; i < CC_PEER_MAX_CONN; i++)
		if (g_srv[i].fd >= 0)
			srv_close(&g_srv[i]);
	sock_close(&g_ctl.fd);
	g_ctl.state = CTL_IDLE;
	for (int i = 0; i < CC_PEER_MAX_STREAMS; i++)
		hconn_reset(&g_fconn[i]);
	hconn_reset(&g_save_conn);
	if (g_save_file_open) {
		cc_file_close(&g_save_file);
		g_save_file_open = false;
		(void)cc_vfs_remove(g.save.part);
	}
	lock();
	for (int i = 0; i < READ_AT_CONNS; i++) {
		if (!g_tconn[i].busy)
			hconn_reset(&g_tconn[i].c);
		g_tconn[i].used = false;
	}
	const bool dirty = g.settings_dirty;
	unlock();
	if (dirty)
		settings_save();
	net_close_all();
	lock();
	g.running = false;
	g.net_up = false;
	memset(g.streams, 0, sizeof g.streams);
	g.save.active = false;
	unlock();
	CC_LOGI(TAG, "LAN sharing stopped");
}

bool cc_peer_running(void)
{
	lock();
	const bool r = g.running;
	unlock();
	return r;
}

void cc_peer_tick(void)
{
	// Everything with a socket runs on peernet/peerfetch; Core 0 only nudges peernet when a setting
	// changed so the file is written promptly.
	lock();
	const bool dirty = g.settings_dirty && g.running;
	unlock();
	if (dirty)
		wake_net();
}

void cc_peer_publish_catalog(const cc_peer_catalog_t *catalog)
{
	pthread_mutex_lock(&g_cat_lock);
	g_local = catalog;
	g_local_seq++;
	pthread_mutex_unlock(&g_cat_lock);
	wake_net();
}

bool cc_peer_share_enabled(void)
{
	lock();
	const bool on = g.share;
	unlock();
	return on;
}

void cc_peer_set_share_enabled(bool on)
{
	lock();
	if (g.share != on) {
		g.share = on;
		g.settings_dirty = true;
	}
	unlock();
	CC_LOGI(TAG, "share my library on LAN: %s", on ? "ON" : "OFF");
	wake_net();
}

bool cc_peer_share_category(cc_share_cat_t cat)
{
	if ((unsigned)cat >= CC_SHARE_COUNT)
		return false;
	lock();
	const bool on = g_cats[cat];
	unlock();
	return on;
}

void cc_peer_set_share_category(cc_share_cat_t cat, bool on)
{
	if ((unsigned)cat >= CC_SHARE_COUNT)
		return;
	lock();
	if (g_cats[cat] != on) {
		g_cats[cat] = on;
		g.settings_dirty = true;
	}
	unlock();
	wake_net();
}

void cc_peer_view(cc_peer_view_t *out)
{
	memset(out, 0, sizeof *out);
	const uint32_t now = now_ms();
	lock();
#if CC_TARGET_XBOX360
	// Listening is not enough on the console: without an address (no cable, DHCP pending) nobody
	// can reach us. Peernet keeps retrying and the flag turns on by itself.
	out->online = g.net_up && g.my_ip != 0;
#else
	out->online = g.net_up;
#endif
	out->sharing = g.share;
	out->retrying = g.running && !out->online;
	out->my_ip = g.my_ip;
	str_copy(out->my_handle, sizeof out->my_handle, g.my_handle);
	for (uint32_t i = 0; i < CC_PEER_MAX; i++) {
		const peer_t *pe = &g.peers[i];
		if (!pe->used)
			continue;
		cc_peer_info_t *o = &out->peers[out->peer_count++];
		o->slot = i;
		o->ip = pe->ip;
		o->port = pe->port;
		o->state = pe->state;
		o->manual = pe->manual;
		o->sharing = pe->sharing;
		o->last_seen_ms = pe->last_seen ? now - pe->last_seen : 0xFFFFFFFFu;
		memcpy(o->counts, pe->counts, sizeof o->counts);
		o->library_generation = pe->fetched ? pe->fetched_gen : 0;
		if (pe->handle[0]) {
			str_copy(o->handle, sizeof o->handle, pe->handle);
		}
	}
	out->serving = g.serving;
	out->bytes_served = g.bytes_served;
	out->bytes_fetched = g.bytes_fetched;
	unlock();
	cc_peer_ip_format(out->my_ip, out->my_ip_text, sizeof out->my_ip_text);
	for (uint32_t i = 0; i < out->peer_count; i++) {
		cc_peer_info_t *o = &out->peers[i];
		cc_peer_ip_format(o->ip, o->ip_text, sizeof o->ip_text);
		if (!o->handle[0])
			str_copy(o->handle, sizeof o->handle, o->ip_text);
	}
}

bool cc_peer_add_manual(const char *ip_text)
{
	uint32_t ip;
	uint16_t port;
	if (!addr_parse(ip_text, &ip, &port) || ip == 0 || ip == 0xFFFFFFFFu)
		return false;
	lock();
	uint32_t manual = 0;
	peer_t *free_slot = NULL;
	for (uint32_t i = 0; i < CC_PEER_MAX; i++) {
		peer_t *pe = &g.peers[i];
		if (pe->used && pe->ip == ip && pe->port == port) {
			if (!pe->manual) {
				pe->manual = true; // a discovered console pinned by the user
				g.settings_dirty = true;
			}
			unlock();
			wake_net();
			return true;
		}
		if (pe->used && pe->manual)
			manual++;
		if (!pe->used && !free_slot)
			free_slot = pe;
	}
	if (manual >= CC_PEER_MAX_MANUAL || !free_slot) {
		unlock();
		return false;
	}
	memset(free_slot, 0, sizeof *free_slot);
	free_slot->used = free_slot->manual = true;
	free_slot->ip = ip;
	free_slot->port = port;
	free_slot->state = CC_PEER_ST_SEEN;
	g.settings_dirty = true;
	unlock();
	wake_net();
	return true;
}

void cc_peer_remove_manual(uint32_t slot)
{
	if (slot >= CC_PEER_MAX)
		return;
	lock();
	peer_t *pe = &g.peers[slot];
	if (pe->used && pe->manual) {
		pe->used = false;
		pe->manual = false;
		g.settings_dirty = true;
	}
	unlock();
	wake_net();
}

void cc_peer_refresh(uint32_t slot)
{
	if (slot >= CC_PEER_MAX)
		return;
	lock();
	peer_t *pe = &g.peers[slot];
	if (pe->used) {
		pe->want_fetch = true;
		pe->polled = false; // due now even if the last attempt failed
	}
	unlock();
	wake_net();
}

const cc_peer_catalog_t *cc_peer_library(uint32_t slot)
{
	if (slot >= CC_PEER_MAX)
		return NULL;
	lock();
	const peer_t *pe = &g.peers[slot];
	const cc_peer_catalog_t *c = pe->used && pe->fetched ? &g_peer_lib[slot][pe->active] : NULL;
	unlock();
	return c;
}

uint32_t cc_peer_library_filter(uint32_t slot, cc_share_cat_t cat, uint32_t *indices, uint32_t max)
{
	const cc_peer_catalog_t *c = cc_peer_library(slot);
	if (!c)
		return 0;
	uint32_t n = 0;
	for (uint32_t i = 0; i < c->count && n < max; i++)
		if (c->items[i].category == (uint8_t)cat)
			indices[n++] = i;
	return n;
}

// Looks up a remote item (lock held).
static const cc_peer_item_t *find_remote_item(uint32_t slot, uint32_t item_id)
{
	const peer_t *pe = &g.peers[slot];
	if (!pe->used || !pe->fetched)
		return NULL;
	const cc_peer_catalog_t *c = &g_peer_lib[slot][pe->active];
	for (uint32_t i = 0; i < c->count; i++)
		if (c->items[i].id == item_id)
			return &c->items[i];
	return NULL;
}

cc_peer_stream_id_t cc_peer_stream_open(uint32_t slot, uint32_t item_id, uint64_t offset)
{
	if (slot >= CC_PEER_MAX)
		return -1;
	lock();
	const peer_t *pe = &g.peers[slot];
	if (!g.running || !pe->used) {
		unlock();
		return -1;
	}
	cc_peer_stream_id_t id = -1;
	for (int i = 0; i < CC_PEER_MAX_STREAMS; i++)
		if (!g.streams[i].in_use) {
			id = i;
			break;
		}
	if (id >= 0) {
		stream_t *s = &g.streams[id];
		const uint32_t epoch = s->epoch + 1;
		memset(s, 0, sizeof *s);
		s->epoch = epoch;
		s->in_use = true;
		s->slot = slot;
		s->item_id = item_id;
		s->ip = pe->ip;
		s->port = pe->port;
		s->read_pos = offset;
		const cc_peer_item_t *it = find_remote_item(slot, item_id);
		if (it && it->size) {
			s->size = it->size;
			s->size_known = true;
		}
	}
	unlock();
	if (id >= 0)
		wake_fetch();
	return id;
}

size_t cc_peer_stream_read(cc_peer_stream_id_t sid, void *buf, size_t n)
{
	if (sid < 0 || sid >= CC_PEER_MAX_STREAMS || !n)
		return 0;
	lock();
	stream_t *s = &g.streams[sid];
	if (!s->in_use) {
		unlock();
		return 0;
	}
	const bool was_starved = ring_free(s) < CC_PEER_CHUNK_BYTES;
	const uint32_t take = (uint32_t)(n < s->filled ? n : s->filled);
	const uint32_t first = take < CC_PEER_RING_BYTES - s->head ? take : CC_PEER_RING_BYTES - s->head;
	memcpy(buf, g_ring[sid] + s->head, first);
	if (take > first)
		memcpy((uint8_t *)buf + first, g_ring[sid], take - first);
	s->head = (s->head + take) % CC_PEER_RING_BYTES;
	s->filled -= take;
	s->read_pos += take;
	const bool wake_it = was_starved && ring_free(s) >= CC_PEER_CHUNK_BYTES;
	unlock();
	if (wake_it)
		wake_fetch();
	return take;
}

void cc_peer_stream_seek(cc_peer_stream_id_t sid, uint64_t offset)
{
	if (sid < 0 || sid >= CC_PEER_MAX_STREAMS)
		return;
	lock();
	stream_t *s = &g.streams[sid];
	if (s->in_use) {
		s->epoch++;
		s->read_pos = offset;
		s->head = 0;
		s->filled = 0;
		s->failed = false;
		s->errors = 0;
	}
	unlock();
	wake_fetch();
}

void cc_peer_stream_status(cc_peer_stream_id_t sid, cc_peer_stream_status_t *st)
{
	memset(st, 0, sizeof *st);
	if (sid < 0 || sid >= CC_PEER_MAX_STREAMS) {
		st->failed = true;
		return;
	}
	lock();
	const stream_t *s = &g.streams[sid];
	if (!s->in_use) {
		st->failed = true;
	} else {
		st->size = s->size_known ? s->size : 0;
		st->read_pos = s->read_pos;
		st->buffered = s->filled;
		st->eof = s->size_known && s->read_pos >= s->size;
		st->failed = s->failed;
	}
	unlock();
}

void cc_peer_stream_close(cc_peer_stream_id_t sid)
{
	if (sid < 0 || sid >= CC_PEER_MAX_STREAMS)
		return;
	lock();
	stream_t *s = &g.streams[sid];
	s->in_use = false;
	s->epoch++;
	s->filled = 0;
	unlock();
	wake_fetch();
}

// --- worker-thread blocking reads -----------------------------------------------------------------
static bool peer_addr(uint32_t slot, uint32_t *ip, uint16_t *port)
{
	if (slot >= CC_PEER_MAX)
		return false;
	lock();
	const peer_t *pe = &g.peers[slot];
	const bool ok = g.running && pe->used;
	*ip = pe->ip;
	*port = pe->port;
	unlock();
	return ok;
}

// The calling thread's kept-alive connection (a fixed table keyed by thread; LRU reuse).
static tconn_t *tconn_acquire(void)
{
	const pthread_t self = pthread_self();
	tconn_t *mine = NULL, *victim = NULL;
	lock();
	for (int i = 0; i < READ_AT_CONNS && !mine; i++)
		if (g_tconn[i].used && pthread_equal(g_tconn[i].owner, self))
			mine = &g_tconn[i];
	if (!mine) {
		for (int i = 0; i < READ_AT_CONNS; i++) {
			tconn_t *t = &g_tconn[i];
			if (t->busy)
				continue;
			if (!t->used) {
				victim = t;
				break;
			}
			if (!victim || (int32_t)(t->last_use - victim->last_use) < 0)
				victim = t;
		}
		if (victim) {
			hconn_reset(&victim->c); // the evicted thread reconnects next time
			victim->used = true;
			victim->owner = self;
			mine = victim;
		}
	}
	if (mine) {
		mine->busy = true;
		mine->last_use = now_ms();
	}
	unlock();
	return mine;
}

static void tconn_release(tconn_t *t)
{
	lock();
	t->busy = false;
	unlock();
}

int64_t cc_peer_read_at(uint32_t slot, uint32_t item_id, uint64_t offset, void *buf, size_t n)
{
	uint32_t ip;
	uint16_t port;
	if (!peer_addr(slot, &ip, &port))
		return -1;
	if (!n)
		return 0;
	tconn_t *t = tconn_acquire();
	hconn_t *c;
	hconn_t *spare = NULL;
	// Every slot busy (more than READ_AT_CONNS workers at once): a one-off connection on the stack.
	hconn_t local;
	if (t) {
		c = &t->c;
	} else {
		hconn_init(&local);
		c = spare = &local;
	}
	int64_t done = 0;
	bool failed = false;
	while ((size_t)done < n) {
		const size_t want = n - (size_t)done < READ_AT_MAX_REQ ? n - (size_t)done : READ_AT_MAX_REQ;
		size_t got = 0;
		const rg_result_t rr =
			range_get(c, ip, port, item_id, offset + (uint64_t)done, want, (uint8_t *)buf + done, &got, NULL, NULL);
		if (rr == RG_FAIL) {
			failed = true;
			break;
		}
		done += (int64_t)got;
		if (rr == RG_END || got < want)
			break;
	}
	if (spare)
		hconn_reset(spare);
	if (t)
		tconn_release(t);
	lock();
	g.bytes_fetched += (uint64_t)done;
	unlock();
	return failed ? -1 : done;
}

bool cc_peer_item_size(uint32_t slot, uint32_t item_id, uint64_t *size)
{
	if (slot >= CC_PEER_MAX)
		return false;
	lock();
	const cc_peer_item_t *it = find_remote_item(slot, item_id);
	const uint64_t known = it ? it->size : 0;
	unlock();
	if (known) {
		*size = known;
		return true;
	}
	uint32_t ip;
	uint16_t port;
	if (!peer_addr(slot, &ip, &port))
		return false;
	tconn_t *t = tconn_acquire();
	if (!t)
		return false;
	uint8_t one;
	size_t got = 0;
	uint64_t total = 0;
	bool has_total = false;
	const rg_result_t rr = range_get(&t->c, ip, port, item_id, 0, 1, &one, &got, &total, &has_total);
	tconn_release(t);
	if (rr == RG_FAIL || !has_total)
		return false;
	*size = total;
	return true;
}

// --- Save to Local --------------------------------------------------------------------------------
bool cc_peer_save_local(uint32_t slot, uint32_t item_id, const char *dest_root)
{
	if (slot >= CC_PEER_MAX)
		return false;
	lock();
	const peer_t *pe = &g.peers[slot];
	const cc_peer_item_t *it = find_remote_item(slot, item_id);
	if (!g.running || g.save.active || !it) {
		unlock();
		return false;
	}
	save_t *sv = &g.save;
	memset(sv, 0, sizeof *sv);
	sv->ip = pe->ip;
	sv->port = pe->port;
	sv->id = item_id;
	sv->total = it->size;
	// "<root>\<handle>\<title><ext>": FATX names, the final one <= 37 so "<name>.part" fits in 42.
	char ext[8];
	size_t e = 0;
	for (size_t i = 0; it->ext[i] && i < sizeof it->ext && e + 1 < sizeof ext; i++) {
		const char ch = it->ext[i];
		if (ch == '.' || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9'))
			ext[e++] = ch;
	}
	ext[e] = 0;
	char title[CC_PEER_TITLE_MAX], name[CC_FATX_NAME_MAX + 1], who[CC_FATX_NAME_MAX + 1];
	str_copy(title, sizeof title, it->title[0] ? it->title : "item");
	cc_fatx_name(title, name, sizeof name, (size_t)(CC_FATX_NAME_MAX - 5) - e);
	cc_fatx_name(pe->handle[0] ? pe->handle : "peer", who, sizeof who, CC_FATX_NAME_MAX);
	const char *root = dest_root && dest_root[0] ? dest_root : g.save_root;
	bool ok = cc_path_join(sv->dir, sizeof sv->dir, root, who);
	char file[CC_FATX_NAME_MAX + 8];
	sb_t fb;
	sb_init(&fb, file, sizeof file);
	sb_str(&fb, name);
	sb_str(&fb, ext);
	ok = ok && !fb.overflow && cc_path_join(sv->dest, sizeof sv->dest, sv->dir, file);
	sb_t pb;
	sb_init(&pb, sv->part, sizeof sv->part);
	sb_str(&pb, sv->dest);
	sb_str(&pb, ".part");
	ok = ok && !pb.overflow;
	if (ok) {
		sv->active = true;
		str_copy(sv->message, sizeof sv->message, "COPYING");
	} else {
		memset(sv, 0, sizeof *sv);
	}
	unlock();
	if (ok)
		wake_fetch();
	return ok;
}

void cc_peer_save_status(cc_peer_save_status_t *st)
{
	memset(st, 0, sizeof *st);
	lock();
	st->active = g.save.active;
	st->done = g.save.done;
	st->failed = g.save.failed;
	st->copied = g.save.copied;
	st->total = g.save.total;
	str_copy(st->dest, sizeof st->dest, g.save.dest);
	str_copy(st->message, sizeof st->message, g.save.message);
	unlock();
}

void cc_peer_save_cancel(void)
{
	lock();
	if (g.save.active)
		g.save.cancel = true;
	unlock();
	wake_fetch();
}
