#include "movie_player.h"

#include <math.h>
#include <string.h>

#include "../core/cc_endian.h"
#include "sample_mem.h"
#include "vfs.h"
#include "worker.h"

// --- MPEG-PS packets ---------------------------------------------------------------------------

typedef struct {
	uint8_t id;
	size_t payload, payload_len; // PES payload (after the PES header)
	size_t next;
} pkt_t;

// Parses the packet at *pos (resynchronising on the next start code if needed). False at the end.
static bool next_packet(const uint8_t *b, size_t len, size_t *pos, pkt_t *p)
{
	size_t i = *pos;
	while (i + 4 <= len && !(b[i] == 0 && b[i + 1] == 0 && b[i + 2] == 1))
		i++;
	if (i + 4 > len)
		return false;
	p->id = b[i + 3];
	p->payload = p->payload_len = 0;
	if (p->id == 0xBA) {
		if (i + 14 <= len && (b[i + 4] & 0xC0) == 0x40)
			p->next = i + 14 + (b[i + 13] & 7u); // MPEG-2 pack header + stuffing
		else
			p->next = i + 12;                    // MPEG-1
	} else if (p->id == 0xB9) {
		p->next = i + 4;
	} else if (p->id >= 0xBB) {
		if (i + 6 > len)
			return false;
		const size_t plen = cc_rd_be16(b + i + 4);
		p->next = i + 6 + plen;
		if (p->next > len)
			return false; // truncated packet: the caller feeds whole packs
		if (p->id == 0xBD || (p->id >= 0xC0 && p->id <= 0xEF)) {
			size_t h = i + 6;
			if (h < p->next && (b[h] & 0xC0) == 0x80) {
				if (h + 3 > p->next)
					return false;
				h += 3 + b[h + 2]; // MPEG-2 PES header
			} else {
				// MPEG-1 PES header: stuffing, optional STD buffer, PTS/DTS.
				while (h < p->next && b[h] == 0xFF)
					h++;
				if (h < p->next && (b[h] & 0xC0) == 0x40)
					h += 2;
				if (h < p->next && (b[h] & 0xF0) == 0x20)
					h += 5;
				else if (h < p->next && (b[h] & 0xF0) == 0x30)
					h += 10;
				else if (h < p->next)
					h += 1;
			}
			if (h <= p->next) {
				p->payload = h;
				p->payload_len = p->next - h;
			}
		}
	} else {
		p->next = i + 4; // a stray start code (video slice etc.): step over it
	}
	*pos = p->next;
	return true;
}

static void lpcm_format(uint8_t b5, uint8_t *bits, uint32_t *rate, uint8_t *channels)
{
	static const uint8_t qbits[4] = { 16, 20, 24, 0 };
	static const uint32_t rates[4] = { 48000, 96000, 44100, 32000 };
	*bits = qbits[b5 >> 6];
	*rate = rates[(b5 >> 4) & 3u];
	*channels = (uint8_t)((b5 & 7u) + 1u);
}

bool cc_ps_probe(const uint8_t *buf, size_t len, cc_ps_info_t *info)
{
	memset(info, 0, sizeof *info);
	size_t pos = 0;
	pkt_t p;
	bool any = false;
	while (next_packet(buf, len, &pos, &p)) {
		any = true;
		if (p.id == 0xBA)
			info->packs++;
		else if (p.id >= 0xE0 && p.id <= 0xEF)
			info->video = true;
		else if (p.id >= 0xC0 && p.id <= 0xDF)
			info->mpeg_audio = true;
		else if (p.id == 0xBD && p.payload_len >= 1) {
			const uint8_t sub = buf[p.payload];
			if (sub >= 0x80 && sub <= 0x87)
				info->ac3 = true;
			else if (sub >= 0x88 && sub <= 0x8F)
				info->dts = true;
			else if (sub >= 0xA0 && sub <= 0xA7 && p.payload_len >= 7 && !info->lpcm) {
				lpcm_format(buf[p.payload + 5], &info->bits, &info->rate, &info->channels);
				info->lpcm_stream = sub;
				info->lpcm = info->bits == 16; // 20/24-bit packing isn't decoded
			}
		}
	}
	return any;
}

void cc_lpcm_begin(cc_lpcm_state_t *s, const cc_ps_info_t *info)
{
	memset(s, 0, sizeof *s);
	s->stream = info->lpcm_stream;
	s->channels = info->channels;
	s->out_channels = info->channels >= 2 ? 2 : 1;
	s->rate = info->rate;
}

uint32_t cc_lpcm_extract(cc_lpcm_state_t *s, const uint8_t *buf, size_t len, int16_t *dst, uint32_t max_frames)
{
	if (!s->channels || s->channels > 8)
		return 0;
	const uint32_t frame_bytes = 2u * s->channels;
	uint32_t n = 0;
	size_t pos = 0;
	pkt_t p;
	while (n < max_frames && next_packet(buf, len, &pos, &p)) {
		if (p.id != 0xBD || p.payload_len < 7 || buf[p.payload] != s->stream)
			continue;
		const uint8_t *d = buf + p.payload + 7;
		size_t left = p.payload_len - 7;
		// A frame split across packets: finish it first.
		while (left && n < max_frames) {
			if (s->carry_n || left < frame_bytes) {
				const size_t take = frame_bytes - s->carry_n < left ? frame_bytes - s->carry_n : left;
				memcpy(s->carry + s->carry_n, d, take);
				s->carry_n += (uint32_t)take;
				d += take;
				left -= take;
				if (s->carry_n == frame_bytes) {
					for (uint32_t c = 0; c < s->out_channels; c++)
						dst[n * s->out_channels + c] = (int16_t)cc_rd_be16(s->carry + 2 * c); // LPCM is big-endian
					n++;
					s->carry_n = 0;
				}
				continue;
			}
			for (uint32_t c = 0; c < s->out_channels; c++)
				dst[n * s->out_channels + c] = (int16_t)cc_rd_be16(d + 2 * c);
			n++;
			d += frame_bytes;
			left -= frame_bytes;
		}
	}
	return n;
}

// --- Scrub engine ------------------------------------------------------------------------------

void cc_movie_init(cc_movie_t *m, int16_t *buffer, uint32_t cap_samples)
{
	memset(m, 0, sizeof *m);
	m->pcm = buffer;
	m->cap_frames = cap_samples / 2;
	m->fps = 29.97f;
}

static void reset_play(cc_movie_t *m)
{
	m->pos = 0.0;
	m->speed = m->target = 0.0f;
	m->playing = false;
	m->in = m->out = 0;
	m->in_set = m->out_set = false;
}

bool cc_movie_set_pcm(cc_movie_t *m, const int16_t *pcm, uint32_t frames, uint32_t channels, uint32_t rate,
	const char *name)
{
	if (!m->pcm || !pcm || channels < 1 || channels > 2 || rate < 8000)
		return false;
	const uint32_t cap = m->cap_frames * 2 / channels;
	if (frames > cap)
		frames = cap;
	memmove(m->pcm, pcm, (size_t)frames * channels * sizeof(int16_t));
	m->frames = frames;
	m->channels = channels;
	m->rate = rate;
	cc_str_copy(m->name, sizeof m->name, name ? name : "");
	reset_play(m);
	return frames > 0;
}

static uint8_t g_vob_buf[CC_PS_PACK * 256]; // 512 KB of packs per read

bool cc_movie_load_vob(cc_movie_t *m, const char *path, float start_seconds)
{
	m->frames = 0;
	reset_play(m);
	cc_file_t f;
	if (!cc_file_open_read(&f, path)) {
		cc_str_copy(m->message, sizeof m->message, "Cannot open the video file");
		return false;
	}
	const uint64_t size = cc_file_size(&f);
	// Probe the first ~4 MB for the stream layout.
	cc_ps_info_t info;
	memset(&info, 0, sizeof info);
	for (uint64_t off = 0; off < size && off < 8u * sizeof g_vob_buf && !info.lpcm; off += sizeof g_vob_buf) {
		const size_t n = cc_file_pread(&f, g_vob_buf, sizeof g_vob_buf, off);
		cc_ps_info_t part;
		if (!n || !cc_ps_probe(g_vob_buf, n - n % CC_PS_PACK ? n - n % CC_PS_PACK : n, &part))
			break;
		info.ac3 |= part.ac3;
		info.dts |= part.dts;
		info.mpeg_audio |= part.mpeg_audio;
		info.video |= part.video;
		if (part.lpcm) {
			info.lpcm = true;
			info.lpcm_stream = part.lpcm_stream;
			info.channels = part.channels;
			info.bits = part.bits;
			info.rate = part.rate;
		}
	}
	if (!info.lpcm) {
		cc_file_close(&f);
		CC_FMT(m->message, sizeof m->message, "No LPCM audio (%s%s%s) - decoder not bundled",
			info.ac3 ? "AC-3 " : "", info.dts ? "DTS " : "", info.mpeg_audio ? "MPEG " : "");
		return false;
	}
	cc_lpcm_state_t st;
	cc_lpcm_begin(&st, &info);
	m->channels = st.out_channels;
	m->rate = st.rate;
	const uint32_t cap = m->cap_frames * 2 / m->channels;
	// Approximate the start offset by byte position (VOBs are close to constant bit rate).
	uint64_t off = 0;
	if (start_seconds > 0.0f) {
		// Skip decoded frames until the start time (exact in audio time).
		const uint64_t skip = (uint64_t)(start_seconds * (float)m->rate);
		uint64_t skipped = 0;
		while (skipped < skip && off < size) {
			const size_t n = cc_file_pread(&f, g_vob_buf, sizeof g_vob_buf, off);
			if (!n)
				break;
			const size_t whole = n - n % CC_PS_PACK;
			uint32_t got = cc_lpcm_extract(&st, g_vob_buf, whole ? whole : n, m->pcm, cap);
			skipped += got;
			off += whole ? whole : n;
			if (skipped > skip) {
				// Keep the part of this read past the start.
				const uint32_t keep = (uint32_t)(skipped - skip);
				memmove(m->pcm, m->pcm + (size_t)(got - keep) * m->channels, (size_t)keep * m->channels * 2);
				m->frames = keep;
			}
		}
	}
	while (m->frames < cap && off < size) {
		const size_t n = cc_file_pread(&f, g_vob_buf, sizeof g_vob_buf, off);
		if (!n)
			break;
		const size_t whole = n - n % CC_PS_PACK;
		m->frames += cc_lpcm_extract(&st, g_vob_buf, whole ? whole : n, m->pcm + (size_t)m->frames * m->channels,
			cap - m->frames);
		off += whole ? whole : n;
	}
	cc_file_close(&f);
	cc_str_copy(m->name, sizeof m->name, cc_path_basename(path));
	CC_FMT(m->message, sizeof m->message, "LPCM %u ch %u Hz: %.1f s loaded", (unsigned)info.channels,
		(unsigned)m->rate, m->rate ? (double)m->frames / m->rate : 0.0);
	return m->frames > 0;
}

void cc_movie_triggers(cc_movie_t *m, float lt, float rt)
{
	const float dz = 0.05f;
	float x = (rt > dz ? (rt - dz) / (1.0f - dz) : 0.0f) - (lt > dz ? (lt - dz) / (1.0f - dz) : 0.0f);
	if (x > 1.0f)
		x = 1.0f;
	if (x < -1.0f)
		x = -1.0f;
	if (x != 0.0f)
		m->target = (x > 0 ? 1.0f : -1.0f) * x * x * CC_MOVIE_MAX_SPEED; // squared: fine control near zero
	else
		m->target = m->playing ? 1.0f : 0.0f;
}

void cc_movie_set_playing(cc_movie_t *m, bool playing)
{
	m->playing = playing;
	if (m->target == 0.0f || m->target == 1.0f)
		m->target = playing ? 1.0f : 0.0f;
}

void cc_movie_step(cc_movie_t *m, int32_t video_frames)
{
	const double step = m->fps > 1.0f ? (double)m->rate / m->fps : (double)m->rate / 30.0;
	double p = m->pos + step * video_frames;
	if (p < 0.0)
		p = 0.0;
	if (m->frames && p > m->frames - 1)
		p = m->frames - 1;
	m->pos = p;
}

void cc_movie_seek(cc_movie_t *m, float seconds)
{
	double p = (double)seconds * m->rate;
	if (p < 0.0)
		p = 0.0;
	if (m->frames && p > m->frames - 1)
		p = m->frames - 1;
	m->pos = p;
}

void cc_movie_mark_in(cc_movie_t *m)
{
	m->in = (uint32_t)m->pos;
	m->in_set = true;
}

void cc_movie_mark_out(cc_movie_t *m)
{
	m->out = (uint32_t)m->pos;
	m->out_set = true;
}

uint32_t cc_movie_render(cc_movie_t *m, int16_t *out, uint32_t frames, uint32_t out_rate)
{
	if (!m->frames || !out_rate) {
		memset(out, 0, (size_t)frames * 2 * sizeof(int16_t));
		return frames;
	}
	// Tape-like response: the speed slews to the target with a ~40 ms time constant.
	const float alpha = 1.0f / (0.040f * (float)out_rate);
	const double ratio = (double)m->rate / out_rate;
	const double last = (double)m->frames - 1.0;
	for (uint32_t i = 0; i < frames; i++) {
		m->speed += (m->target - m->speed) * alpha;
		const double p = m->pos;
		int16_t l = 0, r = 0;
		if (p >= 0.0 && p <= last) {
			const uint32_t i0 = (uint32_t)p;
			const uint32_t i1 = i0 + 1 <= last ? i0 + 1 : i0;
			const float t = (float)(p - i0);
			if (m->channels == 2) {
				l = (int16_t)lrintf(m->pcm[2 * i0] + (m->pcm[2 * i1] - m->pcm[2 * i0]) * t);
				r = (int16_t)lrintf(m->pcm[2 * i0 + 1] + (m->pcm[2 * i1 + 1] - m->pcm[2 * i0 + 1]) * t);
			} else {
				l = r = (int16_t)lrintf(m->pcm[i0] + (m->pcm[i1] - m->pcm[i0]) * t);
			}
		}
		out[2 * i] = l;
		out[2 * i + 1] = r;
		double np = p + m->speed * ratio;
		if (np < 0.0) {
			np = 0.0;
			m->speed = 0.0f; // hit the start: stop like a tape at its leader
		} else if (np > last) {
			np = last;
			m->speed = 0.0f;
			m->playing = false;
		}
		m->pos = np;
	}
	return frames;
}

bool cc_movie_bounce(cc_movie_t *m, uint32_t slot)
{
	if (!m->frames)
		return false;
	const uint32_t in = m->in_set ? m->in : 0;
	const uint32_t out = m->out_set ? m->out : m->frames;
	const bool reverse = out < in;
	uint32_t a = reverse ? out : in, b = reverse ? in : out;
	if (b > m->frames)
		b = m->frames;
	if (b <= a + 1)
		return false;
	const uint32_t n = b - a;
	uint32_t ticket;
	int16_t *dst = cc_slot_reserve(n, m->channels, &ticket);
	if (!dst)
		return false;
	if (!reverse) {
		memcpy(dst, m->pcm + (size_t)a * m->channels, (size_t)n * m->channels * sizeof(int16_t));
	} else {
		for (uint32_t i = 0; i < n; i++)
			for (uint32_t c = 0; c < m->channels; c++)
				dst[(size_t)i * m->channels + c] = m->pcm[(size_t)(b - 1 - i) * m->channels + c];
	}
	return cc_slot_commit(slot, ticket, n, m->channels, m->rate, 60) != NULL;
}

// --- Core 0 front end -------------------------------------------------------------------------------

static cc_movie_t g_movie;
static bool g_movie_init, g_movie_busy;
static uint32_t g_movie_done;
static char g_movie_path[CC_PATH_MAX];
static float g_movie_start;

cc_movie_t *cc_movie(void)
{
	if (!g_movie_init) {
		const cc_sample_regions_t *r = cc_sample_regions();
		cc_movie_init(&g_movie, r->movie_ring, r->movie_ring_samples);
		g_movie_init = r->movie_ring != NULL;
	}
	return &g_movie;
}

static void movie_job(void *context)
{
	(void)context;
	cc_movie_load_vob(&g_movie, g_movie_path, g_movie_start);
	__atomic_store_n(&g_movie_done, 1, __ATOMIC_RELEASE);
}

bool cc_movie_open(const char *path, float start_seconds)
{
	cc_movie();
	if (g_movie_busy || !g_movie_init)
		return false;
	cc_str_copy(g_movie_path, sizeof g_movie_path, path);
	g_movie_start = start_seconds;
	g_movie.frames = 0; // the UI shows "loading" and renders silence until done
	__atomic_store_n(&g_movie_done, 0, __ATOMIC_RELEASE);
	g_movie_busy = cc_worker_submit(cc_storage_worker(), movie_job, NULL);
	return g_movie_busy;
}

bool cc_movie_busy(void)
{
	return g_movie_busy;
}

bool cc_movie_poll(void)
{
	if (g_movie_busy && __atomic_load_n(&g_movie_done, __ATOMIC_ACQUIRE)) {
		g_movie_busy = false;
		return true;
	}
	return false;
}
