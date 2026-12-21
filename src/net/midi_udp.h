// ColdChromeBox360 - midi_udp (io_net): PermaLAN MIDI-over-UDP note input and clock sync.
//
// Wire format: each UDP datagram carries plain MIDI bytes (running status allowed), the format
// ipMIDI / qmidinet-style bridges on a PC send, so a DAW's virtual MIDI port reaches the console with
// nothing in between. Default port CC_MIDI_UDP_PORT; outgoing messages go to one IP or the LAN
// broadcast address. MIDI's own byte order applies (7-bit data bytes; no multi-byte fields).
//
// Everything is non-blocking and fixed-size: cc_midi_udp_poll drains whatever datagrams arrived
// (bounded per call) into the caller's array, so Core 0 can call it once a frame. No heap.
//
// Clock sync: incoming 0xF8 ticks (24 per quarter note) are timed on arrival and smoothed into a
// tempo; Start / Continue / Stop and Song Position Pointer are reported as messages and tracked in
// cc_midi_clock_t.
#ifndef CC_MIDI_UDP_H
#define CC_MIDI_UDP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	CC_MIDI_UDP_PORT = 36037,
	CC_MIDI_UDP_MAX_DATAGRAM = 512,
};

// One complete MIDI message (channel voice, system common or real-time). SysEx is skipped.
typedef struct {
	uint8_t status; // 0x80..0xFF; channel messages keep their channel in the low nibble
	uint8_t data1, data2;
	uint8_t length; // 1..3 bytes on the wire
	uint32_t time_ms; // arrival (or the time passed to the parser)
} cc_midi_msg_t;

// --- Pure parser (unit tested) -------------------------------------------------------------------
typedef struct {
	uint8_t running;   // running status (0 = none)
	uint8_t data[2];
	uint8_t have, need;
	bool in_sysex;
} cc_midi_parser_t;

void cc_midi_parser_reset(cc_midi_parser_t *p);
// Feeds bytes; writes up to max messages. Returns the number written (extra messages are dropped).
uint32_t cc_midi_parse(cc_midi_parser_t *p, const uint8_t *bytes, size_t n, uint32_t time_ms, cc_midi_msg_t *out,
	uint32_t max);
// Encodes one message (status + its data bytes). Returns bytes written (0 if status is invalid).
size_t cc_midi_encode(const cc_midi_msg_t *m, uint8_t out[3]);

// --- Clock follower (pure; unit tested) ----------------------------------------------------------
typedef struct {
	bool running;           // between Start/Continue and Stop
	float bpm;              // smoothed from tick spacing (0 until a few ticks have arrived)
	uint32_t ticks;         // 24 PPQN ticks since Start (or since the Song Position)
	uint32_t last_tick_ms;
	uint32_t intervals;     // tick intervals averaged so far
	float avg_interval_ms;
} cc_midi_clock_t;

void cc_midi_clock_reset(cc_midi_clock_t *c);
void cc_midi_clock_feed(cc_midi_clock_t *c, const cc_midi_msg_t *m);

// --- Socket (non-blocking) -----------------------------------------------------------------------
// Starts on CC_MIDI_UDP_PORT, sending to the LAN broadcast address. False if the network won't start.
bool cc_midi_udp_init(void);
// port 0 = CC_MIDI_UDP_PORT; dest_ip (host order) 0 = 255.255.255.255.
bool cc_midi_udp_open(uint16_t port, uint32_t dest_ip);
void cc_midi_udp_close(void);
bool cc_midi_udp_is_open(void);
// Drains arrived datagrams (at most 32 per call): messages into out (up to max), and the clock
// follower updated. Never blocks.
uint32_t cc_midi_udp_poll(cc_midi_msg_t *out, uint32_t max);
const cc_midi_clock_t *cc_midi_udp_clock(void);
// Sends raw MIDI bytes as one datagram (<= CC_MIDI_UDP_MAX_DATAGRAM).
bool cc_midi_udp_send(const uint8_t *bytes, size_t n);
bool cc_midi_udp_note(uint8_t channel, uint8_t note, uint8_t velocity, bool on);
// Real-time: 0xF8 clock, 0xFA start, 0xFB continue, 0xFC stop.
bool cc_midi_udp_realtime(uint8_t status);

#endif
