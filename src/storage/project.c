#include "project.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../audio/audio_thread.h"
#include "../core/cc_endian.h"
#include "../core/cc_log.h"
#include "../sequencer/theory.h"
#include "crc32.h"
#include "sample_mem.h"
#include "wav.h"
#include "worker.h"

#define FOURCC_SONG CC_FOURCC('S', 'O', 'N', 'G')
#define FOURCC_TRAK CC_FOURCC('T', 'R', 'A', 'K')
#define FOURCC_PATN CC_FOURCC('P', 'A', 'T', 'N')
#define FOURCC_CHAN CC_FOURCC('C', 'H', 'A', 'N')
#define FOURCC_SMPL CC_FOURCC('S', 'M', 'P', 'L')
#define FOURCC_SREF CC_FOURCC('S', 'R', 'E', 'F')

enum {
	SONG_BYTES = 80,
	TRACK_BYTES = 80,
	PATTERN_BYTES = 12 + CC_TRACKS * CC_STEPS_MAX * 4,
	BLOCK_BYTES = 20,
	SMPL_HEADER = 16,
	SREF_HEADER = 12,
	SREF_IO = 64 * 1024,
};

const char *cc_project_result_name(cc_project_result_t r)
{
	static const char *const names[] = { "ok", "I/O error", "not a project file", "newer version", "bad size",
		"checksum mismatch", "corrupt chunk", "invalid value", "missing song data", "out of sample memory" };
	return (unsigned)r < sizeof names / sizeof names[0] ? names[r] : "?";
}

static const cc_drive_t g_devices[] = { CC_DRIVE_HDD, CC_DRIVE_USB0, CC_DRIVE_USB1, CC_DRIVE_USB2, CC_DRIVE_GAME };

uint32_t cc_project_device_count(void)
{
	return (uint32_t)(sizeof g_devices / sizeof g_devices[0]);
}

cc_drive_t cc_project_device(uint32_t index)
{
	return index < cc_project_device_count() ? g_devices[index] : CC_DRIVE_GAME;
}

void cc_project_device_dir(uint32_t index, char *out, size_t out_size)
{
	snprintf(out, out_size, "%s\\Projects", cc_vfs_drive_prefix(cc_project_device(index)));
}

// --- Writer ------------------------------------------------------------------------------------------
// Streams to memory or to a file, accumulating the payload CRC as it goes.

typedef struct {
	uint8_t *mem;
	size_t cap;
	cc_file_t *file;
	size_t pos;      // bytes written so far (header included)
	uint32_t crc;    // running CRC state over the payload
	uint32_t chunks;
	bool ok;
	uint8_t stage[256];
} pw_t;

static void pw_bytes(pw_t *w, const void *p, size_t n)
{
	if (!w->ok)
		return;
	if (w->pos >= CC_X36G_HEADER)
		w->crc = cc_crc32_update(w->crc, p, n);
	if (w->mem) {
		if (w->pos + n > w->cap) {
			w->ok = false;
			return;
		}
		memcpy(w->mem + w->pos, p, n);
	} else if (!cc_file_write(w->file, p, n)) {
		w->ok = false;
		return;
	}
	w->pos += n;
}

static void pw_u8(pw_t *w, uint8_t v)
{
	pw_bytes(w, &v, 1);
}
static void pw_u16(pw_t *w, uint16_t v)
{
	uint8_t b[2];
	cc_wr_be16(b, v);
	pw_bytes(w, b, 2);
}
static void pw_u32(pw_t *w, uint32_t v)
{
	uint8_t b[4];
	cc_wr_be32(b, v);
	pw_bytes(w, b, 4);
}
static void pw_u64(pw_t *w, uint64_t v)
{
	uint8_t b[8];
	cc_wr_be64(b, v);
	pw_bytes(w, b, 8);
}
static void pw_f32(pw_t *w, float v)
{
	uint8_t b[4];
	cc_wr_be_f32(b, v);
	pw_bytes(w, b, 4);
}
static void pw_chunk(pw_t *w, uint32_t id, uint32_t len)
{
	pw_u32(w, id);
	pw_u32(w, len);
	w->chunks++;
}
static void pw_pad(pw_t *w, uint32_t len)
{
	static const uint8_t zero[4] = { 0 };
	if (len & 3u)
		pw_bytes(w, zero, 4u - (len & 3u));
}

static void write_song(pw_t *w, const cc_song_t *s)
{
	pw_chunk(w, FOURCC_SONG, SONG_BYTES);
	char name[32];
	memset(name, 0, sizeof name);
	cc_str_copy(name, sizeof name, s->name);
	pw_bytes(w, name, 32);
	pw_f32(w, s->bpm);
	pw_u8(w, s->swing_profile);
	pw_u8(w, s->genre);
	pw_u8(w, s->root_key);
	pw_u8(w, s->scale);
	pw_f32(w, s->swing_amount);
	pw_u64(w, s->seed);
	pw_f32(w, s->energy);
	pw_u8(w, s->seed_locked);
	pw_u8(w, s->master_vibe);
	pw_u8(w, s->current_pattern);
	pw_u8(w, 0);
	pw_f32(w, s->master_volume);
	pw_f32(w, s->master_filter);
	pw_f32(w, s->master_resonance);
	pw_f32(w, s->delay_mix);
	pw_f32(w, s->sidechain_pump);
}

static void write_tracks(pw_t *w, const cc_song_t *s)
{
	const uint32_t len = 4 + CC_TRACKS * TRACK_BYTES;
	pw_chunk(w, FOURCC_TRAK, len);
	pw_u8(w, CC_TRACKS);
	pw_u8(w, 0);
	pw_u8(w, 0);
	pw_u8(w, 0);
	for (uint32_t t = 0; t < CC_TRACKS; t++) {
		const cc_track_t *tr = &s->tracks[t];
		pw_u8(w, tr->kit);
		pw_u8(w, tr->mute);
		pw_u8(w, tr->solo);
		pw_u8(w, tr->sample_slot);
		pw_f32(w, tr->volume);
		pw_f32(w, tr->pan);
		for (uint32_t p = 0; p < CC_TRACK_PARAMS; p++)
			pw_f32(w, tr->params[p]);
		pw_u8(w, tr->insert_vibe);
		pw_u8(w, 0);
		pw_u8(w, 0);
		pw_u8(w, 0);
	}
}

static bool pattern_used(const cc_song_t *s, uint32_t slot)
{
	if (slot == s->current_pattern)
		return true;
	const uint32_t n = s->chain_length < CC_CHAIN_MAX ? s->chain_length : CC_CHAIN_MAX;
	for (uint32_t i = 0; i < n; i++)
		if (s->chain[i].pattern == slot)
			return true;
	const cc_pattern_t *p = &s->patterns[slot];
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		for (uint32_t k = 0; k < CC_STEPS_MAX; k++)
			if (p->steps[t][k].velocity)
				return true;
	return false;
}

static void write_patterns(pw_t *w, const cc_song_t *s)
{
	for (uint32_t slot = 0; slot < CC_PATTERN_SLOTS; slot++) {
		if (!pattern_used(s, slot))
			continue;
		const cc_pattern_t *p = &s->patterns[slot];
		pw_chunk(w, FOURCC_PATN, PATTERN_BYTES);
		pw_u8(w, (uint8_t)slot);
		pw_u8(w, p->length);
		char name[8];
		memset(name, 0, sizeof name);
		memcpy(name, p->name, strnlen(p->name, sizeof p->name));
		pw_bytes(w, name, 8);
		pw_u8(w, 0);
		pw_u8(w, 0);
		for (uint32_t t = 0; t < CC_TRACKS; t++) {
			// One track's 64 steps per staged write (256 bytes).
			for (uint32_t k = 0; k < CC_STEPS_MAX; k++) {
				const cc_step_t *st = &p->steps[t][k];
				w->stage[4 * k + 0] = st->velocity;
				w->stage[4 * k + 1] = (uint8_t)st->pitch;
				w->stage[4 * k + 2] = st->flags;
				w->stage[4 * k + 3] = st->chord;
			}
			pw_bytes(w, w->stage, 4 * CC_STEPS_MAX);
		}
	}
}

static void write_chain(pw_t *w, const cc_song_t *s)
{
	const uint32_t n = s->chain_length < CC_CHAIN_MAX ? s->chain_length : CC_CHAIN_MAX;
	pw_chunk(w, FOURCC_CHAN, 4 + n * BLOCK_BYTES);
	pw_u16(w, (uint16_t)n);
	pw_u16(w, 0);
	for (uint32_t i = 0; i < n; i++) {
		const cc_chain_block_t *b = &s->chain[i];
		pw_u8(w, b->pattern);
		pw_u8(w, b->bars);
		pw_u8(w, b->mute_mask);
		pw_u8(w, 0);
		pw_f32(w, b->energy_start);
		pw_f32(w, b->energy_end);
		pw_f32(w, b->filter_start);
		pw_f32(w, b->filter_end);
	}
}

static bool write_sample(pw_t *w, uint32_t slot, const cc_sample_t *smp)
{
	const uint64_t pcm = (uint64_t)smp->frames * smp->channels * 2u;
	if (pcm > 0x7FFFFFFFu)
		return false;
	const uint32_t wav = CC_WAV_HEADER_BYTES + (uint32_t)pcm;
	const uint32_t len = SMPL_HEADER + wav;
	pw_chunk(w, FOURCC_SMPL, len);
	pw_u8(w, (uint8_t)slot);
	pw_u8(w, smp->channels);
	pw_u8(w, smp->root_note);
	pw_u8(w, 0);
	pw_u32(w, smp->rate);
	pw_u32(w, smp->frames);
	pw_u32(w, wav);
	uint8_t hdr[CC_WAV_HEADER_BYTES];
	cc_wav_write_header(hdr, smp->rate, smp->channels, 16, (uint32_t)pcm);
	pw_bytes(w, hdr, sizeof hdr);
	// PCM as little-endian, 128 samples per staged write.
	const uint32_t total = smp->frames * smp->channels;
	for (uint32_t i = 0; i < total && w->ok; i += 128) {
		const uint32_t n = total - i < 128 ? total - i : 128;
		cc_pcm16_host_to_le(w->stage, smp->data + i, n);
		pw_bytes(w, w->stage, 2u * n);
	}
	pw_pad(w, len);
	return w->ok;
}

// A slot whose PCM also lives in a file (the clip cache): the path, so a plain .x360g re-opens with
// its samples (and without the peer they came from).
static void write_sample_ref(pw_t *w, uint32_t slot, const cc_sample_t *smp, const char *path)
{
	const uint32_t n = (uint32_t)strlen(path) + 1;
	const uint32_t len = SREF_HEADER + n;
	pw_chunk(w, FOURCC_SREF, len);
	pw_u8(w, (uint8_t)slot);
	pw_u8(w, smp->channels);
	pw_u8(w, smp->root_note);
	pw_u8(w, 0);
	pw_u32(w, smp->rate);
	pw_u32(w, smp->frames);
	pw_bytes(w, path, n);
	pw_pad(w, len);
}

static void write_header(uint8_t *h, uint32_t flags, uint32_t chunks, uint32_t payload, uint32_t crc)
{
	cc_wr_be32(h + 0x00, CC_X36G_MAGIC);
	cc_wr_be16(h + 0x04, CC_X36G_MAJOR);
	cc_wr_be16(h + 0x06, CC_X36G_MINOR);
	cc_wr_be32(h + 0x08, flags);
	cc_wr_be32(h + 0x0C, chunks);
	cc_wr_be32(h + 0x10, payload);
	cc_wr_be32(h + 0x14, crc);
}

static void write_body(pw_t *w, const cc_song_t *song)
{
	write_song(w, song);
	write_tracks(w, song);
	write_patterns(w, song);
	write_chain(w, song);
}

size_t cc_project_encode(const cc_song_t *song, uint8_t *buf, size_t cap)
{
	if (cap < CC_X36G_HEADER)
		return 0;
	pw_t w;
	memset(&w, 0, sizeof w);
	w.mem = buf;
	w.cap = cap;
	w.ok = true;
	w.pos = CC_X36G_HEADER;
	w.crc = cc_crc32_begin();
	write_body(&w, song);
	if (!w.ok)
		return 0;
	write_header(buf, 0, w.chunks, (uint32_t)(w.pos - CC_X36G_HEADER), cc_crc32_end(w.crc));
	return w.pos;
}

// --- Reader ------------------------------------------------------------------------------------------

typedef struct {
	const uint8_t *mem;
	cc_file_t *file;
	uint64_t len;
} pr_t;

static bool pr_read(const pr_t *r, uint64_t off, void *dst, size_t n)
{
	if (off > r->len || n > r->len - off)
		return false;
	if (r->mem) {
		memcpy(dst, r->mem + off, n);
		return true;
	}
	return cc_file_pread(r->file, dst, n, off) == n;
}

static bool finite_in(float v, float lo, float hi)
{
	return isfinite(v) && v >= lo && v <= hi;
}

static uint8_t g_chunk[4096]; // >= every fixed chunk we parse (longer ones: their known prefix)
CC_STATIC_ASSERT(sizeof(g_chunk) >= PATTERN_BYTES && sizeof(g_chunk) >= 4 + CC_CHAIN_MAX * BLOCK_BYTES, "chunk buffer");

static cc_project_result_t parse_song(const uint8_t *c, uint32_t len, cc_song_t *s)
{
	if (len < SONG_BYTES)
		return CC_PROJECT_ERR_CHUNK;
	memcpy(s->name, c, 32);
	s->name[31] = 0;
	for (char *p = s->name; *p; p++)
		if ((unsigned char)*p < 0x20)
			*p = '_';
	s->bpm = cc_rd_be_f32(c + 32);
	s->swing_profile = c[36];
	s->genre = c[37];
	s->root_key = c[38];
	s->scale = c[39];
	s->swing_amount = cc_rd_be_f32(c + 40);
	s->seed = cc_rd_be64(c + 44);
	s->energy = cc_rd_be_f32(c + 52);
	s->seed_locked = c[56];
	s->master_vibe = c[57];
	s->current_pattern = c[58];
	s->master_volume = cc_rd_be_f32(c + 60);
	s->master_filter = cc_rd_be_f32(c + 64);
	s->master_resonance = cc_rd_be_f32(c + 68);
	s->delay_mix = cc_rd_be_f32(c + 72);
	s->sidechain_pump = cc_rd_be_f32(c + 76);
	if (!finite_in(s->bpm, 40.0f, 300.0f) || s->swing_profile >= CC_SWING_COUNT || s->genre >= CC_GENRE_COUNT ||
		s->root_key > 11 || s->scale >= CC_SCALE_COUNT || !finite_in(s->swing_amount, 0.0f, 1.0f) ||
		!finite_in(s->energy, 0.0f, 1.0f) || s->seed_locked > 1 || s->master_vibe >= CC_VIBE_COUNT ||
		s->current_pattern >= CC_PATTERN_SLOTS || !finite_in(s->master_volume, 0.0f, 1.5f) ||
		!finite_in(s->master_filter, 0.0f, 1.0f) || !finite_in(s->master_resonance, 0.0f, 1.0f) ||
		!finite_in(s->delay_mix, 0.0f, 1.0f) || !finite_in(s->sidechain_pump, 0.0f, 1.0f))
		return CC_PROJECT_ERR_VALUE;
	return CC_PROJECT_OK;
}

static cc_project_result_t parse_tracks(const uint8_t *c, uint32_t len, cc_song_t *s)
{
	if (len < 4 || c[0] != CC_TRACKS || len < 4u + CC_TRACKS * TRACK_BYTES)
		return CC_PROJECT_ERR_CHUNK;
	for (uint32_t t = 0; t < CC_TRACKS; t++) {
		const uint8_t *p = c + 4 + t * TRACK_BYTES;
		cc_track_t *tr = &s->tracks[t];
		tr->kit = p[0];
		tr->mute = p[1];
		tr->solo = p[2];
		tr->sample_slot = p[3];
		tr->volume = cc_rd_be_f32(p + 4);
		tr->pan = cc_rd_be_f32(p + 8);
		for (uint32_t k = 0; k < CC_TRACK_PARAMS; k++) {
			tr->params[k] = cc_rd_be_f32(p + 12 + 4 * k);
			if (!finite_in(tr->params[k], 0.0f, 1.0f))
				return CC_PROJECT_ERR_VALUE;
		}
		tr->insert_vibe = p[76];
		if (tr->kit >= CC_KIT_COUNT || tr->mute > 1 || tr->solo > 1 || tr->sample_slot >= CC_SAMPLER_SLOTS ||
			!finite_in(tr->volume, 0.0f, 1.5f) || !finite_in(tr->pan, -1.0f, 1.0f) || tr->insert_vibe >= CC_VIBE_COUNT)
			return CC_PROJECT_ERR_VALUE;
	}
	return CC_PROJECT_OK;
}

static cc_project_result_t parse_pattern(const uint8_t *c, uint32_t len, cc_song_t *s)
{
	if (len < PATTERN_BYTES)
		return CC_PROJECT_ERR_CHUNK;
	const uint32_t slot = c[0], length = c[1];
	if (slot >= CC_PATTERN_SLOTS || (length != 16 && length != 32 && length != 48 && length != 64))
		return CC_PROJECT_ERR_VALUE;
	cc_pattern_t *p = &s->patterns[slot];
	p->length = (uint8_t)length;
	memcpy(p->name, c + 2, 8);
	p->name[7] = 0;
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		for (uint32_t k = 0; k < CC_STEPS_MAX; k++) {
			const uint8_t *st = c + 12 + 4 * (t * CC_STEPS_MAX + k);
			if (st[0] > 127 || st[2] > 0x0F || st[3] >= (CC_CHORD_COUNT > 4 ? CC_CHORD_COUNT : 4))
				return CC_PROJECT_ERR_VALUE;
			p->steps[t][k].velocity = st[0];
			p->steps[t][k].pitch = (int8_t)st[1];
			p->steps[t][k].flags = st[2];
			p->steps[t][k].chord = st[3];
		}
	return CC_PROJECT_OK;
}

static cc_project_result_t parse_chain(const uint8_t *c, uint32_t len, cc_song_t *s)
{
	if (len < 4)
		return CC_PROJECT_ERR_CHUNK;
	const uint32_t n = cc_rd_be16(c);
	if (n > CC_CHAIN_MAX || len < 4 + n * BLOCK_BYTES)
		return n > CC_CHAIN_MAX ? CC_PROJECT_ERR_VALUE : CC_PROJECT_ERR_CHUNK;
	memset(s->chain, 0, sizeof s->chain);
	for (uint32_t i = 0; i < n; i++) {
		const uint8_t *p = c + 4 + i * BLOCK_BYTES;
		cc_chain_block_t *b = &s->chain[i];
		b->pattern = p[0];
		b->bars = p[1];
		b->mute_mask = p[2];
		b->energy_start = cc_rd_be_f32(p + 4);
		b->energy_end = cc_rd_be_f32(p + 8);
		b->filter_start = cc_rd_be_f32(p + 12);
		b->filter_end = cc_rd_be_f32(p + 16);
		if (b->pattern >= CC_PATTERN_SLOTS || b->bars < 1 || b->bars > 16 || !finite_in(b->energy_start, 0.0f, 1.0f) ||
			!finite_in(b->energy_end, 0.0f, 1.0f) || !finite_in(b->filter_start, 0.0f, 1.0f) ||
			!finite_in(b->filter_end, 0.0f, 1.0f))
			return CC_PROJECT_ERR_VALUE;
	}
	s->chain_length = (uint16_t)n;
	return CC_PROJECT_OK;
}

typedef struct {
	uint32_t ticket;
	uint32_t slot, frames, channels, rate;
	uint8_t root;
} pending_sample_t;

static uint8_t g_sref_io[SREF_IO];

// Loads a 16-bit (or any cc_wav_parse format) WAV the SREF chunk names into a reservation. False
// (nothing reserved) if the file is missing or unreadable: the slot then stays empty.
static bool load_sample_ref(const char *path, pending_sample_t *ps)
{
	cc_file_t f;
	if (!cc_file_open_read(&f, path))
		return false;
	const uint64_t size = cc_file_size(&f);
	size_t got = cc_file_read(&f, g_sref_io, 4096);
	cc_wav_info_t wi;
	if (!cc_wav_parse(g_sref_io, got, size, &wi) || !wi.frames) {
		cc_file_close(&f);
		return false;
	}
	const uint32_t ch = cc_wav_out_channels(&wi);
	int16_t *dst = cc_slot_reserve(wi.frames, ch, &ps->ticket);
	if (!dst) {
		cc_file_close(&f);
		return false;
	}
	const uint32_t unit = wi.block_align, fpu = cc_wav_frame_quantum(&wi);
	const uint32_t per = (uint32_t)(sizeof g_sref_io / unit);
	uint32_t done = 0;
	uint64_t off = wi.data_offset;
	while (done < wi.frames) {
		uint32_t units = (wi.frames - done + fpu - 1) / fpu;
		if (units > per)
			units = per;
		const size_t r = cc_file_pread(&f, g_sref_io, (size_t)units * unit, off);
		const uint32_t ok = (uint32_t)(r / unit);
		if (!ok)
			break;
		uint32_t frames = ok * fpu;
		if (frames > wi.frames - done)
			frames = wi.frames - done;
		done += cc_wav_convert(&wi, g_sref_io, frames, dst + (size_t)done * ch);
		off += (uint64_t)ok * unit;
	}
	cc_file_close(&f);
	if (done < 2) {
		cc_slot_abort(ps->ticket);
		return false;
	}
	cc_slot_set_source(ps->ticket, path);
	ps->frames = done;
	ps->channels = ch;
	ps->rate = wi.rate;
	return true;
}

static cc_song_t g_scratch; // decode target; copied out only when the whole file validated

// The shared decoder: memory (r->mem) or file. samples may be NULL (bundle samples skipped).
static cc_project_result_t decode(const pr_t *r, cc_song_t *song, pending_sample_t *samples, uint32_t *sample_count)
{
	uint8_t h[CC_X36G_HEADER];
	if (sample_count)
		*sample_count = 0;
	if (!pr_read(r, 0, h, sizeof h))
		return r->len < CC_X36G_HEADER ? CC_PROJECT_ERR_SIZE : CC_PROJECT_ERR_IO;
	if (cc_rd_be32(h) != CC_X36G_MAGIC)
		return CC_PROJECT_ERR_MAGIC;
	if (cc_rd_be16(h + 4) != CC_X36G_MAJOR)
		return CC_PROJECT_ERR_VERSION;
	const uint32_t chunks = cc_rd_be32(h + 0x0C);
	const uint32_t payload = cc_rd_be32(h + 0x10);
	if ((uint64_t)payload + CC_X36G_HEADER != r->len)
		return CC_PROJECT_ERR_SIZE;
	// Integrity first: CRC over the whole payload in pieces.
	uint32_t crc = cc_crc32_begin();
	for (uint64_t off = CC_X36G_HEADER; off < r->len;) {
		const size_t n = r->len - off < sizeof g_chunk ? (size_t)(r->len - off) : sizeof g_chunk;
		if (!pr_read(r, off, g_chunk, n))
			return CC_PROJECT_ERR_IO;
		crc = cc_crc32_update(crc, g_chunk, n);
		off += n;
	}
	if (cc_crc32_end(crc) != cc_rd_be32(h + 0x14))
		return CC_PROJECT_ERR_CRC;

	cc_song_t *s = &g_scratch;
	cc_song_init_default(s);
	// Patterns not in the file are empty, not the demo groove.
	for (uint32_t i = 0; i < CC_PATTERN_SLOTS; i++) {
		char name[4];
		cc_song_slot_name(i, name);
		cc_pattern_clear(&s->patterns[i], name);
	}
	s->chain_length = 0;
	bool have_song = false;
	uint32_t seen = 0;
	uint64_t off = CC_X36G_HEADER;
	while (off < r->len) {
		uint8_t ch[8];
		if (r->len - off < 8 || !pr_read(r, off, ch, 8))
			return CC_PROJECT_ERR_CHUNK;
		const uint32_t id = cc_rd_be32(ch), len = cc_rd_be32(ch + 4);
		const uint64_t body = off + 8;
		const uint64_t padded = (uint64_t)len + ((4u - (len & 3u)) & 3u);
		if (padded > r->len - body)
			return CC_PROJECT_ERR_CHUNK;
		cc_project_result_t res = CC_PROJECT_OK;
		if (id == FOURCC_SONG || id == FOURCC_TRAK || id == FOURCC_PATN || id == FOURCC_CHAN) {
			// Known fixed chunks: their known prefix fits g_chunk (newer minors may append fields).
			const uint32_t take = len < sizeof g_chunk ? len : (uint32_t)sizeof g_chunk;
			if (!pr_read(r, body, g_chunk, take))
				return CC_PROJECT_ERR_IO;
			if (id == FOURCC_SONG) {
				res = parse_song(g_chunk, take, s);
				have_song = res == CC_PROJECT_OK;
			} else if (id == FOURCC_TRAK) {
				res = parse_tracks(g_chunk, take, s);
			} else if (id == FOURCC_PATN) {
				res = parse_pattern(g_chunk, take, s);
			} else {
				res = parse_chain(g_chunk, take, s);
			}
		} else if (id == FOURCC_SMPL) {
			uint8_t sh[SMPL_HEADER + CC_WAV_HEADER_BYTES];
			if (len < sizeof sh || !pr_read(r, body, sh, sizeof sh))
				return CC_PROJECT_ERR_CHUNK;
			const uint32_t slot = sh[0], channels = sh[1], rate = cc_rd_be32(sh + 4), frames = cc_rd_be32(sh + 8);
			const uint32_t wav_bytes = cc_rd_be32(sh + 12);
			cc_wav_info_t wi;
			if (slot >= CC_SAMPLER_SLOTS || channels < 1 || channels > 2 || wav_bytes != len - SMPL_HEADER ||
				!cc_wav_parse(sh + SMPL_HEADER, CC_WAV_HEADER_BYTES, wav_bytes, &wi) || wi.format != CC_WAVE_PCM ||
				wi.bits != 16 || wi.channels != channels || wi.rate != rate || wi.frames != frames ||
				wi.data_offset != CC_WAV_HEADER_BYTES || rate < 1000 || rate > 192000)
				return CC_PROJECT_ERR_VALUE;
			if (samples && sample_count) {
				pending_sample_t *ps = &samples[*sample_count];
				int16_t *dst = cc_slot_reserve(frames, channels, &ps->ticket);
				if (!dst)
					return CC_PROJECT_ERR_MEMORY;
				const size_t bytes = (size_t)frames * channels * 2u;
				if (!pr_read(r, body + SMPL_HEADER + CC_WAV_HEADER_BYTES, dst, bytes)) {
					cc_slot_abort(ps->ticket);
					return CC_PROJECT_ERR_IO;
				}
				cc_pcm16_le_to_host(dst, dst, frames * channels); // in place: each read precedes its write
				ps->slot = slot;
				ps->frames = frames;
				ps->channels = channels;
				ps->rate = rate;
				ps->root = sh[2];
				(*sample_count)++;
			}
		} else if (id == FOURCC_SREF) {
			uint8_t sh[SREF_HEADER];
			char path[CC_PATH_MAX];
			const uint32_t plen = len > SREF_HEADER ? len - SREF_HEADER : 0;
			if (len <= SREF_HEADER || plen > sizeof path || !pr_read(r, body, sh, sizeof sh) ||
				!pr_read(r, body + SREF_HEADER, path, plen) || path[plen - 1] != 0 || sh[0] >= CC_SAMPLER_SLOTS)
				return CC_PROJECT_ERR_CHUNK;
			if (samples && sample_count) {
				pending_sample_t *ps = &samples[*sample_count];
				ps->slot = sh[0];
				ps->root = sh[2];
				if (load_sample_ref(path, ps))
					(*sample_count)++;
				else
					CC_LOGW("project", "sample for slot %u not found: %s", (unsigned)sh[0], path);
			}
		}
		// Unknown chunk ids: skipped (forward compatibility).
		if (res != CC_PROJECT_OK)
			return res;
		seen++;
		off = body + padded;
	}
	if (seen != chunks)
		return CC_PROJECT_ERR_CHUNK;
	if (!have_song)
		return CC_PROJECT_ERR_MISSING;
	s->version = song->version + 1; // a load is a change the audio thread must pick up
	memcpy(song, s, sizeof *song);
	return CC_PROJECT_OK;
}

cc_project_result_t cc_project_decode(const uint8_t *buf, size_t len, cc_song_t *song)
{
	if (!buf)
		return CC_PROJECT_ERR_IO;
	const pr_t r = { buf, NULL, len };
	return decode(&r, song, NULL, NULL);
}

// --- Files -------------------------------------------------------------------------------------------

static void file_name(const char *name, const char *ext, char *out, size_t out_size)
{
	char clean[CC_FATX_NAME_MAX + 1];
	cc_fatx_name(name && name[0] ? name : "Untitled", clean, sizeof clean, CC_FATX_NAME_MAX - strlen(ext));
	CC_FMT(out, out_size, "%s%s", clean, ext);
}

cc_project_result_t cc_project_save(const cc_song_t *song, const char *dir, const char *name, bool bundle,
	const cc_sample_t *const *slots, char *out_path, size_t out_size)
{
	char fname[CC_FATX_NAME_MAX + 1], path[CC_PATH_MAX], part[CC_PATH_MAX];
	file_name(name ? name : song->name, bundle ? ".x360gb" : ".x360g", fname, sizeof fname);
	if (!cc_vfs_mkdirs(dir) || !cc_path_join(path, sizeof path, dir, fname) ||
		snprintf(part, sizeof part, "%s.part", path) >= (int)sizeof part)
		return CC_PROJECT_ERR_IO;
	cc_file_t f;
	if (!cc_file_create(&f, part))
		return CC_PROJECT_ERR_IO;
	static pw_t w; // 300 bytes of staging; static keeps Core 0's stack small
	memset(&w, 0, sizeof w);
	w.file = &f;
	w.ok = true;
	w.crc = cc_crc32_begin();
	uint8_t header[CC_X36G_HEADER];
	memset(header, 0, sizeof header);
	pw_bytes(&w, header, sizeof header); // placeholder, rewritten below
	write_body(&w, song);
	if (bundle && slots) {
		// Every slot a USER WAV track plays, once.
		uint64_t written = 0;
		for (uint32_t t = 0; t < CC_TRACKS; t++) {
			const cc_track_t *tr = &song->tracks[t];
			if (tr->kit != CC_KIT_USER_WAV || tr->sample_slot >= CC_SAMPLER_SLOTS || !slots[tr->sample_slot] ||
				(written >> tr->sample_slot) & 1u)
				continue;
			written |= 1ull << tr->sample_slot;
			write_sample(&w, tr->sample_slot, slots[tr->sample_slot]);
		}
	}
	if (!bundle && slots) {
		// Samples with a file behind them (cached clips): referenced by path.
		uint64_t written = 0;
		for (uint32_t t = 0; t < CC_TRACKS; t++) {
			const cc_track_t *tr = &song->tracks[t];
			char src[CC_PATH_MAX];
			if (tr->kit != CC_KIT_USER_WAV || tr->sample_slot >= CC_SAMPLER_SLOTS || !slots[tr->sample_slot] ||
				(written >> tr->sample_slot) & 1u || !cc_slot_source(tr->sample_slot, src, sizeof src))
				continue;
			written |= 1ull << tr->sample_slot;
			write_sample_ref(&w, tr->sample_slot, slots[tr->sample_slot], src);
		}
	}
	const uint32_t payload = (uint32_t)(w.pos - CC_X36G_HEADER);
	write_header(header, bundle ? CC_X36G_FLAG_BUNDLE : 0, w.chunks, payload, cc_crc32_end(w.crc));
	bool ok = w.ok && cc_file_pwrite(&f, header, sizeof header, 0);
	cc_file_close(&f); // closed before the rename (FATX)
	if (!ok || !cc_vfs_rename_replace(part, path)) {
		cc_vfs_remove(part);
		return CC_PROJECT_ERR_IO;
	}
	if (out_path)
		cc_str_copy(out_path, out_size, path);
	CC_LOGI("project", "saved %s (%u bytes)", path, (unsigned)w.pos);
	return CC_PROJECT_OK;
}

cc_project_result_t cc_project_load(const char *path, cc_song_t *song, bool install_samples)
{
	return cc_project_load_ex(path, song, install_samples, false);
}

cc_project_result_t cc_project_load_ex(const char *path, cc_song_t *song, bool install_samples, bool from_worker)
{
	cc_file_t f;
	if (!cc_file_open_read(&f, path))
		return CC_PROJECT_ERR_IO;
	const pr_t r = { NULL, &f, cc_file_size(&f) };
	static pending_sample_t pending[CC_SAMPLER_SLOTS * 2];
	uint32_t n = 0;
	cc_project_result_t res = decode(&r, song, install_samples ? pending : NULL, &n);
	cc_file_close(&f);
	for (uint32_t i = 0; i < n; i++) {
		if (res == CC_PROJECT_OK && from_worker)
			cc_slot_commit_deferred(pending[i].slot, pending[i].ticket, pending[i].frames, pending[i].channels,
				pending[i].rate, pending[i].root);
		else if (res == CC_PROJECT_OK)
			cc_slot_commit(pending[i].slot, pending[i].ticket, pending[i].frames, pending[i].channels, pending[i].rate,
				pending[i].root);
		else
			cc_slot_abort(pending[i].ticket);
	}
	if (res != CC_PROJECT_OK)
		CC_LOGW("project", "%s: %s", path, cc_project_result_name(res));
	return res;
}

bool cc_project_quick_save(const cc_song_t *song, char *out_path, size_t n)
{
	return cc_project_save(song, CC_PROJECT_DIR, song->name, false, NULL, out_path, n) == CC_PROJECT_OK;
}

// --- Offline bounce ------------------------------------------------------------------------------------

enum { BOUNCE_BLOCK = 1024 };

static const char *const g_stem_names[CC_TRACKS] = { "KICK", "SNARE", "CLAP", "CHAT", "OHAT", "BASS", "CHORD", "LEAD" };

static cc_engine_t g_bounce_engine; // ~2.3 MB: static, never on a stack
static int16_t g_master[BOUNCE_BLOCK * 2];
static float g_stem_buf[CC_TRACKS][BOUNCE_BLOCK * 2];
static uint8_t g_out_bytes[BOUNCE_BLOCK * 2 * 3];

void cc_bounce_default_opts(cc_bounce_opts_t *opts, const cc_song_t *song)
{
	memset(opts, 0, sizeof *opts);
	cc_str_copy(opts->dir, sizeof opts->dir, "hdd:\\Bounces");
	cc_fatx_name(song && song->name[0] ? song->name : "Untitled", opts->name, sizeof opts->name, 28);
	opts->bits = 16;
	opts->stems = true;
	opts->tail_seconds = 2.0f;
}

uint64_t cc_bounce_chain_frames(const cc_song_t *song)
{
	uint32_t bars = cc_song_chain_bars(song);
	if (song->chain_length == 0) {
		const uint32_t steps = cc_pattern_length(&song->patterns[song->current_pattern % CC_PATTERN_SLOTS]);
		bars = steps / CC_STEPS_PER_PAGE;
	}
	// The sequencer advances round(bpm * 1000) * 960 tick-numerator units per sample over
	// rate * 60000: one bar (3840 ticks) is 4 * rate * 60000 / round(bpm * 1000) samples.
	const uint64_t milli_bpm = (uint64_t)llroundf(song->bpm * 1000.0f);
	if (!milli_bpm)
		return 0;
	const uint64_t num = (uint64_t)bars * 4u * CC_AUDIO_RATE * 60000u;
	return (num + milli_bpm - 1) / milli_bpm;
}

uint64_t cc_bounce_total_frames(const cc_song_t *song, float tail_seconds)
{
	if (!(tail_seconds >= 0.0f))
		tail_seconds = 0.0f;
	if (tail_seconds > 30.0f)
		tail_seconds = 30.0f;
	return cc_bounce_chain_frames(song) + (uint64_t)(tail_seconds * CC_AUDIO_RATE);
}

static int32_t quant(float v, uint32_t bits)
{
	const float full = bits == 24 ? 8388607.0f : 32767.0f;
	float x = v * full;
	if (!(x == x))
		x = 0.0f;
	if (x > full)
		x = full;
	if (x < -full - 1.0f)
		x = -full - 1.0f;
	return (int32_t)lrintf(x);
}

static bool open_wav(cc_file_t *f, const char *path, uint32_t bits)
{
	char part[CC_PATH_MAX];
	CC_FMT(part, sizeof part, "%s.part", path);
	if (!cc_file_create(f, part))
		return false;
	uint8_t hdr[CC_WAV_HEADER_BYTES];
	cc_wav_write_header(hdr, CC_AUDIO_RATE, 2, (uint16_t)bits, 0);
	return cc_file_write(f, hdr, sizeof hdr);
}

static bool close_wav(cc_file_t *f, const char *path, uint32_t bits, uint64_t frames, bool keep)
{
	char part[CC_PATH_MAX];
	CC_FMT(part, sizeof part, "%s.part", path);
	bool ok = true;
	if (keep) {
		const uint64_t data = frames * 2u * (bits / 8u);
		uint8_t hdr[CC_WAV_HEADER_BYTES];
		ok = data <= 0xFFFFFFF0u;
		cc_wav_write_header(hdr, CC_AUDIO_RATE, 2, (uint16_t)bits, (uint32_t)data);
		ok = ok && cc_file_pwrite(f, hdr, sizeof hdr, 0);
	}
	cc_file_close(f);
	if (keep && ok)
		return cc_vfs_rename_replace(part, path);
	cc_vfs_remove(part);
	return !keep;
}

bool cc_bounce_run(const cc_song_t *song, const cc_bounce_opts_t *opts, const cc_sample_t *const *slots,
	const bool *cancel, cc_bounce_status_t *st)
{
	const uint32_t bits = opts->bits == 24 ? 24u : 16u;
	const uint64_t chain = cc_bounce_chain_frames(song);
	const uint64_t total = cc_bounce_total_frames(song, opts->tail_seconds);
	st->frames_total = total;
	__atomic_store_n(&st->frames_done, 0, __ATOMIC_RELAXED);
	__atomic_store_n(&st->state, CC_BOUNCE_RUNNING, __ATOMIC_RELEASE);
	char name[32];
	cc_fatx_name(opts->name[0] ? opts->name : song->name, name, sizeof name, 28);
	char paths[CC_TRACKS + 1][CC_PATH_MAX];
	cc_file_t files[CC_TRACKS + 1];
	const uint32_t nfiles = opts->stems ? CC_TRACKS + 1 : 1;
	for (uint32_t i = 0; i < CC_TRACKS + 1; i++)
		files[i].fd = -1;
	bool ok = total > 0 && cc_vfs_mkdirs(opts->dir);
	for (uint32_t i = 0; ok && i < nfiles; i++) {
		char fn[CC_FATX_NAME_MAX + 1];
		if (i == 0)
			snprintf(fn, sizeof fn, "%s_MASTER.wav", name);
		else
			snprintf(fn, sizeof fn, "%s_%02u_%s.wav", name, (unsigned)i, g_stem_names[i - 1]);
		ok = cc_path_join(paths[i], sizeof paths[i], opts->dir, fn) && open_wav(&files[i], paths[i], bits);
	}
	if (ok) {
		cc_str_copy(st->master_path, sizeof st->master_path, paths[0]);
		cc_engine_init(&g_bounce_engine);
		for (uint32_t s = 0; slots && s < CC_SAMPLER_SLOTS; s++)
			if (slots[s])
				cc_engine_set_sample(&g_bounce_engine, s, slots[s]);
		cc_engine_play(&g_bounce_engine, song->chain_length ? CC_PLAY_SONG : CC_PLAY_PATTERN,
			song->chain_length ? 0 : song->current_pattern);
	}
	float *stems[CC_TRACKS];
	for (uint32_t t = 0; t < CC_TRACKS; t++)
		stems[t] = opts->stems ? g_stem_buf[t] : NULL;
	uint64_t done = 0;
	bool stopped = false, was_cancelled = false;
	while (ok && done < total) {
		if (cancel && __atomic_load_n(cancel, __ATOMIC_ACQUIRE)) {
			was_cancelled = true;
			break;
		}
		if (!stopped && done >= chain) {
			// The chain loops in the sequencer; stop it so the tail is the release, not bar 1 again.
			cc_engine_stop(&g_bounce_engine);
			stopped = true;
		}
		uint64_t n = total - done < BOUNCE_BLOCK ? total - done : BOUNCE_BLOCK;
		if (!stopped && done + n > chain)
			n = chain - done; // the stop lands exactly on the chain's end
		cc_engine_render(&g_bounce_engine, song, (uint32_t)n, g_master, stems);
		// Master: the engine's 16-bit mix (24-bit files carry it in the top bytes).
		for (uint32_t i = 0; i < 2 * n; i++) {
			if (bits == 16)
				cc_wr_le16(g_out_bytes + 2 * i, (uint16_t)g_master[i]);
			else {
				const int32_t v = (int32_t)g_master[i] * 256;
				g_out_bytes[3 * i] = (uint8_t)v;
				g_out_bytes[3 * i + 1] = (uint8_t)(v >> 8);
				g_out_bytes[3 * i + 2] = (uint8_t)(v >> 16);
			}
		}
		ok = cc_file_write(&files[0], g_out_bytes, 2 * n * (bits / 8u));
		for (uint32_t t = 0; ok && opts->stems && t < CC_TRACKS; t++) {
			for (uint32_t i = 0; i < 2 * n; i++) {
				const int32_t v = quant(g_stem_buf[t][i], bits);
				if (bits == 16) {
					cc_wr_le16(g_out_bytes + 2 * i, (uint16_t)(int16_t)v);
				} else {
					g_out_bytes[3 * i] = (uint8_t)v;
					g_out_bytes[3 * i + 1] = (uint8_t)(v >> 8);
					g_out_bytes[3 * i + 2] = (uint8_t)(v >> 16);
				}
			}
			ok = cc_file_write(&files[t + 1], g_out_bytes, 2 * n * (bits / 8u));
		}
		done += n;
		__atomic_store_n(&st->frames_done, done, __ATOMIC_RELAXED);
	}
	const bool keep = ok && !was_cancelled && done == total;
	for (uint32_t i = 0; i < nfiles; i++)
		if (files[i].fd >= 0 && !close_wav(&files[i], paths[i], bits, done, keep) && keep)
			ok = false;
	const cc_bounce_state_t end = was_cancelled ? CC_BOUNCE_CANCELLED : (keep && ok ? CC_BOUNCE_DONE : CC_BOUNCE_FAILED);
	if (end == CC_BOUNCE_DONE)
		CC_FMT(st->message, sizeof st->message, "Bounced %.1f s to %s", (double)done / CC_AUDIO_RATE, opts->dir);
	else
		snprintf(st->message, sizeof st->message, end == CC_BOUNCE_CANCELLED ? "Bounce cancelled" : "Bounce failed (disk?)");
	__atomic_store_n(&st->state, end, __ATOMIC_RELEASE);
	return end == CC_BOUNCE_DONE;
}

// Core 0 front end: the job works on snapshots so the UI can keep editing.
static cc_song_t g_bounce_song;
static const cc_sample_t *g_bounce_slots[CC_SAMPLER_SLOTS];
static cc_bounce_opts_t g_bounce_opts;
static cc_bounce_status_t g_bounce_status;
static bool g_bounce_cancel;

static void bounce_job(void *context)
{
	(void)context;
	cc_bounce_run(&g_bounce_song, &g_bounce_opts, g_bounce_slots, &g_bounce_cancel, &g_bounce_status);
	CC_LOGI("bounce", "%s", g_bounce_status.message);
}

bool cc_bounce_start(const cc_song_t *song, const cc_bounce_opts_t *opts)
{
	if (__atomic_load_n(&g_bounce_status.state, __ATOMIC_ACQUIRE) == CC_BOUNCE_RUNNING)
		return false;
	memcpy(&g_bounce_song, song, sizeof g_bounce_song);
	memcpy(g_bounce_slots, cc_slot_table(), sizeof g_bounce_slots);
	if (opts)
		g_bounce_opts = *opts;
	else
		cc_bounce_default_opts(&g_bounce_opts, song);
	__atomic_store_n(&g_bounce_cancel, false, __ATOMIC_RELEASE);
	g_bounce_status.frames_total = cc_bounce_total_frames(song, g_bounce_opts.tail_seconds);
	__atomic_store_n(&g_bounce_status.frames_done, 0, __ATOMIC_RELAXED);
	__atomic_store_n(&g_bounce_status.state, CC_BOUNCE_RUNNING, __ATOMIC_RELEASE);
	cc_str_copy(g_bounce_status.message, sizeof g_bounce_status.message, "Bouncing...");
	if (!cc_worker_submit(cc_storage_worker(), bounce_job, NULL)) {
		__atomic_store_n(&g_bounce_status.state, CC_BOUNCE_FAILED, __ATOMIC_RELEASE);
		return false;
	}
	return true;
}

void cc_bounce_cancel(void)
{
	__atomic_store_n(&g_bounce_cancel, true, __ATOMIC_RELEASE);
}

const cc_bounce_status_t *cc_bounce_status(void)
{
	return &g_bounce_status;
}

float cc_bounce_progress(void)
{
	const uint64_t total = g_bounce_status.frames_total;
	return total ? (float)__atomic_load_n(&g_bounce_status.frames_done, __ATOMIC_RELAXED) / (float)total : 0.0f;
}
