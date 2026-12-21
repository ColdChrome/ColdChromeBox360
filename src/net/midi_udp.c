// ColdChromeBox360 - PermaLAN MIDI-over-UDP (io_net). See midi_udp.h.
#include "midi_udp.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../core/cc_log.h"
#include "../core/cc_thread.h"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define TAG "midi_udp"

// --- Parser ----------------------------------------------------------------------------------------
// Data bytes a status takes (-1: not a message start we keep).
static int data_len(uint8_t status)
{
	switch (status & 0xF0) {
	case 0x80: case 0x90: case 0xA0: case 0xB0: case 0xE0: return 2;
	case 0xC0: case 0xD0: return 1;
	default: break;
	}
	switch (status) {
	case 0xF1: case 0xF3: return 1; // MTC quarter frame, song select
	case 0xF2: return 2;            // song position pointer
	case 0xF6: return 0;            // tune request
	case 0xF8: case 0xFA: case 0xFB: case 0xFC: case 0xFE: case 0xFF: return 0; // real-time
	default: return -1;             // 0xF0/0xF7 SysEx, undefined
	}
}

void cc_midi_parser_reset(cc_midi_parser_t *p)
{
	memset(p, 0, sizeof *p);
}

static void emit(cc_midi_msg_t *out, uint32_t max, uint32_t *n, uint8_t status, uint8_t d1, uint8_t d2, uint8_t len,
	uint32_t time_ms)
{
	if (*n >= max)
		return;
	cc_midi_msg_t *m = &out[(*n)++];
	m->status = status;
	m->data1 = d1;
	m->data2 = d2;
	m->length = len;
	m->time_ms = time_ms;
}

uint32_t cc_midi_parse(cc_midi_parser_t *p, const uint8_t *bytes, size_t n, uint32_t time_ms, cc_midi_msg_t *out,
	uint32_t max)
{
	uint32_t count = 0;
	for (size_t i = 0; i < n; i++) {
		const uint8_t b = bytes[i];
		if (b >= 0xF8) { // real-time: may sit anywhere, even inside another message
			if (data_len(b) == 0)
				emit(out, max, &count, b, 0, 0, 1, time_ms);
			continue;
		}
		if (b & 0x80) {
			p->in_sysex = b == 0xF0;
			const int need = data_len(b);
			p->have = 0;
			if (need < 0) { // SysEx start/end or undefined: drops running status
				p->running = 0;
				continue;
			}
			if (need == 0) { // tune request; system common clears running status
				p->running = 0;
				emit(out, max, &count, b, 0, 0, 1, time_ms);
				continue;
			}
			p->need = (uint8_t)need;
			p->running = b; // a system common status is kept only until its data completes (below)
			continue;
		}
		// Data byte.
		if (p->in_sysex || !p->running)
			continue;
		p->data[p->have++] = b;
		if (p->have < p->need)
			continue;
		const uint8_t status = p->running;
		emit(out, max, &count, status, p->data[0], p->need > 1 ? p->data[1] : 0, (uint8_t)(1 + p->need), time_ms);
		p->have = 0;
		if (status >= 0xF0)
			p->running = 0; // system common messages have no running status
	}
	return count;
}

size_t cc_midi_encode(const cc_midi_msg_t *m, uint8_t out[3])
{
	const int need = data_len(m->status);
	if (need < 0 || m->status < 0x80)
		return 0;
	out[0] = m->status;
	if (need >= 1)
		out[1] = m->data1 & 0x7F;
	if (need >= 2)
		out[2] = m->data2 & 0x7F;
	return (size_t)(1 + need);
}

// --- Clock follower --------------------------------------------------------------------------------
void cc_midi_clock_reset(cc_midi_clock_t *c)
{
	memset(c, 0, sizeof *c);
}

void cc_midi_clock_feed(cc_midi_clock_t *c, const cc_midi_msg_t *m)
{
	switch (m->status) {
	case 0xFA: // start
		c->running = true;
		c->ticks = 0;
		break;
	case 0xFB: // continue
		c->running = true;
		break;
	case 0xFC: // stop
		c->running = false;
		break;
	case 0xF2: // song position, in sixteenths: 6 ticks each
		c->ticks = (((uint32_t)m->data2 << 7) | m->data1) * 6u;
		break;
	case 0xF8: {
		if (c->running)
			c->ticks++;
		if (c->last_tick_ms) {
			const uint32_t dt = m->time_ms - c->last_tick_ms;
			// 20..300 BPM: 125 ms .. 8.3 ms per tick. Anything else is a gap, not a tempo.
			if (dt >= 8 && dt <= 125) {
				const float x = (float)dt;
				if (c->intervals < 24) // plain mean for the first beat, then exponential
					c->avg_interval_ms = (c->avg_interval_ms * (float)c->intervals + x) / (float)(c->intervals + 1);
				else
					c->avg_interval_ms += (x - c->avg_interval_ms) * 0.05f;
				c->intervals++;
				if (c->intervals >= 6)
					c->bpm = 60000.0f / (c->avg_interval_ms * 24.0f);
			} else {
				c->intervals = 0;
				c->avg_interval_ms = 0;
			}
		}
		c->last_tick_ms = m->time_ms ? m->time_ms : 1;
		break;
	}
	default:
		break;
	}
}

// --- Socket ----------------------------------------------------------------------------------------
static int g_fd = -1;
static uint16_t g_port;
static uint32_t g_dest;
static cc_midi_parser_t g_parser;
static cc_midi_clock_t g_clock;

bool cc_midi_udp_open(uint16_t port, uint32_t dest_ip)
{
	cc_midi_udp_close();
	g_port = port ? port : (uint16_t)CC_MIDI_UDP_PORT;
	g_dest = dest_ip ? dest_ip : 0xFFFFFFFFu;
	g_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (g_fd < 0) {
		CC_LOGW(TAG, "no UDP socket (errno %d)", errno);
		return false;
	}
	const int one = 1;
	(void)setsockopt(g_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	(void)setsockopt(g_fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
	struct sockaddr_in a;
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_port = htons(g_port);
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	const int flags = fcntl(g_fd, F_GETFL, 0);
	if (bind(g_fd, (const struct sockaddr *)&a, sizeof a) != 0 || flags < 0 ||
		fcntl(g_fd, F_SETFL, flags | O_NONBLOCK) != 0) {
		CC_LOGW(TAG, "can't bind UDP %u (errno %d)", (unsigned)g_port, errno);
		close(g_fd);
		g_fd = -1;
		return false;
	}
	cc_midi_parser_reset(&g_parser);
	cc_midi_clock_reset(&g_clock);
	CC_LOGI(TAG, "MIDI over UDP on port %u", (unsigned)g_port);
	return true;
}

bool cc_midi_udp_init(void)
{
	return cc_midi_udp_open(CC_MIDI_UDP_PORT, 0);
}

void cc_midi_udp_close(void)
{
	if (g_fd >= 0) {
		close(g_fd);
		g_fd = -1;
	}
}

bool cc_midi_udp_is_open(void)
{
	return g_fd >= 0;
}

uint32_t cc_midi_udp_poll(cc_midi_msg_t *out, uint32_t max)
{
	if (g_fd < 0)
		return 0;
	uint32_t count = 0;
	const uint32_t now = (uint32_t)(cc_time_us() / 1000u);
	for (int k = 0; k < 32; k++) {
		uint8_t pkt[CC_MIDI_UDP_MAX_DATAGRAM];
		const ssize_t n = recv(g_fd, pkt, sizeof pkt, 0);
		if (n <= 0)
			break;
		// Each datagram stands alone: a message never spans two.
		cc_midi_parser_reset(&g_parser);
		static cc_midi_msg_t msgs[CC_MIDI_UDP_MAX_DATAGRAM];
		const uint32_t got = cc_midi_parse(&g_parser, pkt, (size_t)n, now, msgs, CC_MIDI_UDP_MAX_DATAGRAM);
		for (uint32_t i = 0; i < got; i++) {
			cc_midi_clock_feed(&g_clock, &msgs[i]);
			if (msgs[i].status != 0xF8 && msgs[i].status != 0xFE && count < max)
				out[count++] = msgs[i]; // clock ticks and active sensing only feed the follower
		}
	}
	return count;
}

const cc_midi_clock_t *cc_midi_udp_clock(void)
{
	return &g_clock;
}

bool cc_midi_udp_send(const uint8_t *bytes, size_t n)
{
	if (g_fd < 0 || !n || n > CC_MIDI_UDP_MAX_DATAGRAM)
		return false;
	struct sockaddr_in a;
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_port = htons(g_port);
	a.sin_addr.s_addr = htonl(g_dest);
	return sendto(g_fd, bytes, n, MSG_NOSIGNAL, (const struct sockaddr *)&a, sizeof a) == (ssize_t)n;
}

bool cc_midi_udp_note(uint8_t channel, uint8_t note, uint8_t velocity, bool on)
{
	const uint8_t b[3] = { (uint8_t)((on ? 0x90 : 0x80) | (channel & 0x0F)), (uint8_t)(note & 0x7F),
		(uint8_t)(velocity & 0x7F) };
	return cc_midi_udp_send(b, sizeof b);
}

bool cc_midi_udp_realtime(uint8_t status)
{
	if (status < 0xF8)
		return false;
	return cc_midi_udp_send(&status, 1);
}
