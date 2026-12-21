// storage_crate host tests: CRC32, paths, WAV/ADPCM/XWB/XBE/XEX/STFS readers, meta.json, the drive
// crawler on a temp tree, the Chop Lab DSP, projects (round trip + corrupt-file fuzzing), the
// offline bounce against cc_engine_render, the ripper (copy, pause/cancel, simulated CD drive),
// the movie sampler's LPCM demux and scrub, the Media Vault and the UI provider.
//
// Every file is synthesised here; the host stands in for the console's drives through
// cc_vfs_set_host_root (a fresh mkdtemp tree, removed at the end).
#define _GNU_SOURCE
#include <ftw.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "audio/audio_thread.h"
#include "audio/dsp_drum.h"
#include "core/cc_endian.h"
#include "core/cc_log.h"
#include "core/cc_pool.h"
#include "core/cc_thread.h"
#include "storage/adpcm.h"
#include "storage/chop.h"
#include "storage/crate_digger.h"
#include "storage/crc32.h"
#include "storage/disc_ripper.h"
#include "storage/file_browser.h"
#include "storage/meta_json.h"
#include "storage/movie_player.h"
#include "storage/peer_media.h"
#include "storage/project.h"
#include "storage/sample_mem.h"
#include "storage/storage.h"
#include "storage/title_hdr.h"
#include "storage/vault.h"
#include "storage/vfs.h"
#include "storage/wav.h"
#include "storage/worker.h"
#include "storage/xwb.h"
#include "test_harness.h"
#include "ui/ui_data.h"

static char g_root[256];

// --- helpers ------------------------------------------------------------------------------------

static bool put_file(const char *path, const void *data, size_t n)
{
	char dir[CC_PATH_MAX];
	cc_path_parent(path, dir, sizeof dir);
	cc_vfs_mkdirs(dir);
	return cc_vfs_write_atomic(path, data, n);
}

static uint32_t g_rng = 0x12345678u;
static uint32_t rnd(void)
{
	g_rng ^= g_rng << 13;
	g_rng ^= g_rng >> 17;
	g_rng ^= g_rng << 5;
	return g_rng;
}

static int rm_cb(const char *path, const struct stat *sb, int flag, struct FTW *ftw)
{
	(void)sb;
	(void)flag;
	(void)ftw;
	return remove(path);
}

// Installed instead of cc_audio_set_sample: the tests have no live audio thread.
static uint32_t g_installs;
static const cc_sample_t *g_installed[CC_SAMPLER_SLOTS];
static bool test_installer(uint32_t slot, const cc_sample_t *s)
{
	g_installs++;
	if (slot < CC_SAMPLER_SLOTS)
		g_installed[slot] = s;
	return true;
}

static cc_arena_t g_arena;
static void setup_sample_mem(void)
{
	static uint8_t *mem;
	const size_t bytes = 48u << 20;
	if (!mem)
		mem = malloc(bytes); // once for the suite: the code under test never allocates
	cc_arena_init(&g_arena, "test-sample", mem, bytes);
	cc_slot_set_installer(test_installer);
	EXPECT(cc_sample_mem_init(&g_arena));
}

// --- CRC32 ----------------------------------------------------------------------------------------
static void test_crc32(void)
{
	EXPECT(cc_crc32("123456789", 9) == 0xCBF43926u);
	EXPECT(cc_crc32("", 0) == 0x00000000u);
	EXPECT(cc_crc32("a", 1) == 0xE8B7BE43u);
	EXPECT(cc_crc32("The quick brown fox jumps over the lazy dog", 43) == 0x414FA339u);
	uint32_t st = cc_crc32_begin();
	st = cc_crc32_update(st, "1234", 4);
	st = cc_crc32_update(st, "56789", 5);
	EXPECT(cc_crc32_end(st) == 0xCBF43926u);
}

// --- Paths ----------------------------------------------------------------------------------------
static void test_vfs_paths(void)
{
	char out[CC_PATH_MAX];
	EXPECT(cc_vfs_normalize("Hdd1:/Games//Halo3/", out, sizeof out) && !strcmp(out, "hdd:\\Games\\Halo3"));
	EXPECT(cc_vfs_normalize("USB:\\", out, sizeof out) && !strcmp(out, "usb0:\\"));
	EXPECT(cc_vfs_normalize("dvd:", out, sizeof out) && !strcmp(out, "dvd:\\"));
	EXPECT(cc_vfs_drive_of("Usb2:\\x") == CC_DRIVE_USB2);
	EXPECT(cc_vfs_drive_of("relative\\x") == CC_DRIVE_NONE);
	cc_vfs_display("hdd:\\Games\\Halo3", out, sizeof out);
	EXPECT(!strcmp(out, "HDD1:\\Games\\Halo3"));
	EXPECT(cc_path_join(out, sizeof out, "hdd:\\", "Games") && !strcmp(out, "hdd:\\Games"));
	EXPECT(cc_path_join(out, sizeof out, "hdd:", "Games") && !strcmp(out, "hdd:\\Games"));
	EXPECT(cc_path_join(out, sizeof out, "hdd:\\Games", "\\Halo3") && !strcmp(out, "hdd:\\Games\\Halo3"));
	cc_path_parent("hdd:\\Games\\Halo3", out, sizeof out);
	EXPECT(!strcmp(out, "hdd:\\Games"));
	cc_path_parent("hdd:\\Games", out, sizeof out);
	EXPECT(!strcmp(out, "hdd:\\"));
	EXPECT(!strcmp(cc_path_basename("hdd:\\Games\\Halo3"), "Halo3"));
	EXPECT(cc_path_has_ext("a\\B.XWB", ".xwb") && !cc_path_has_ext("xwb", ".xwb"));
	char fat[64];
	cc_fatx_name("My <Song>: \"Remix\"?/*|\\ with a really long name that never ends", fat, sizeof fat, 42);
	EXPECT(strlen(fat) <= 42 && !strpbrk(fat, "<>:\"/\\|*?"));
	cc_fatx_name("", fat, sizeof fat, 42);
	EXPECT(!strcmp(fat, "_"));
	cc_fatx_name("trailing. ", fat, sizeof fat, 42);
	EXPECT(!strcmp(fat, "trailing"));
	EXPECT(cc_vfs_native("hdd:\\Games\\Halo3", out, sizeof out) && strstr(out, "/hdd/Games/Halo3"));
	EXPECT(cc_vfs_native("game:\\crate_index.bin", out, sizeof out) && strstr(out, "/game/crate_index.bin"));
	EXPECT(cc_str_ieq("$SystemUpdate", "$systemupdate") && !cc_str_ieq("Cache", "Cache2"));
}

// --- WAV ----------------------------------------------------------------------------------------------
typedef struct {
	uint8_t b[1 << 16];
	size_t n;
} buf_t;

static void b_bytes(buf_t *b, const void *p, size_t n)
{
	memcpy(b->b + b->n, p, n);
	b->n += n;
}
static void b_u16le(buf_t *b, uint16_t v)
{
	cc_wr_le16(b->b + b->n, v);
	b->n += 2;
}
static void b_u32le(buf_t *b, uint32_t v)
{
	cc_wr_le32(b->b + b->n, v);
	b->n += 4;
}
static __attribute__((unused)) void b_u32be(buf_t *b, uint32_t v)
{
	cc_wr_be32(b->b + b->n, v);
	b->n += 4;
}
static __attribute__((unused)) void b_u16be(buf_t *b, uint16_t v)
{
	cc_wr_be16(b->b + b->n, v);
	b->n += 2;
}

// RIFF WAVE with an odd-sized junk chunk and a LIST chunk before fmt/data (exercises pad bytes).
static void make_wav(buf_t *b, uint16_t tag, uint16_t ch, uint32_t rate, uint16_t bits, bool extensible,
	const uint8_t *data, uint32_t data_bytes, uint32_t declared_data)
{
	b->n = 0;
	b_bytes(b, "RIFF", 4);
	b_u32le(b, 0); // patched below
	b_bytes(b, "WAVE", 4);
	b_bytes(b, "junk", 4);
	b_u32le(b, 3);
	b_bytes(b, "abc", 3);
	b_bytes(b, "\0", 1); // pad
	b_bytes(b, "fmt ", 4);
	b_u32le(b, extensible ? 40 : 16);
	b_u16le(b, extensible ? CC_WAVE_EXTENSIBLE : tag);
	b_u16le(b, ch);
	b_u32le(b, rate);
	b_u32le(b, rate * ch * (bits / 8));
	b_u16le(b, (uint16_t)(ch * (bits / 8)));
	b_u16le(b, bits);
	if (extensible) {
		b_u16le(b, 22);
		b_u16le(b, bits);
		b_u32le(b, ch == 2 ? 3 : 4);
		b_u16le(b, tag);
		static const uint8_t guid_tail[14] = { 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 };
		b_bytes(b, guid_tail, 14);
	}
	b_bytes(b, "LIST", 4);
	b_u32le(b, 5);
	b_bytes(b, "INFOx", 5);
	b_bytes(b, "\0", 1);
	b_bytes(b, "data", 4);
	b_u32le(b, declared_data);
	b_bytes(b, data, data_bytes);
	cc_wr_le32(b->b + 4, (uint32_t)b->n - 8);
}

static void test_wav_reader(void)
{
	static buf_t b;
	static uint8_t raw[8192];
	int16_t out[4096];
	cc_wav_info_t wi;
	// 16-bit stereo.
	for (int i = 0; i < 100; i++) {
		cc_wr_le16(raw + 4 * i, (uint16_t)(int16_t)(i * 300 - 15000));
		cc_wr_le16(raw + 4 * i + 2, (uint16_t)(int16_t)(-i * 7));
	}
	make_wav(&b, CC_WAVE_PCM, 2, 44100, 16, false, raw, 400, 400);
	EXPECT(cc_wav_parse(b.b, b.n, b.n, &wi) && wi.channels == 2 && wi.rate == 44100 && wi.frames == 100);
	EXPECT(cc_wav_decode(b.b, b.n, &wi, out, 4096) == 100 && out[0] == -15000 && out[2 * 99] == 99 * 300 - 15000 &&
		out[2 * 99 + 1] == -693);
	// 8-bit mono (unsigned).
	for (int i = 0; i < 64; i++)
		raw[i] = (uint8_t)(i * 4);
	make_wav(&b, CC_WAVE_PCM, 1, 22050, 8, false, raw, 64, 64);
	EXPECT(cc_wav_parse(b.b, b.n, b.n, &wi) && cc_wav_out_channels(&wi) == 1 && wi.frames == 64);
	EXPECT(cc_wav_decode(b.b, b.n, &wi, out, 4096) == 64 && out[0] == -32768 && out[32] == 0 && out[63] == (252 - 128) * 256);
	// 24-bit stereo via WAVE_FORMAT_EXTENSIBLE.
	const int32_t v24[4] = { 0x7FFFFF, -0x800000, 0x123456, -0x000180 };
	for (int i = 0; i < 4; i++) {
		raw[3 * i] = (uint8_t)v24[i];
		raw[3 * i + 1] = (uint8_t)(v24[i] >> 8);
		raw[3 * i + 2] = (uint8_t)(v24[i] >> 16);
	}
	make_wav(&b, CC_WAVE_PCM, 2, 96000, 24, true, raw, 12, 12);
	EXPECT(cc_wav_parse(b.b, b.n, b.n, &wi) && wi.format == CC_WAVE_PCM && wi.bits == 24 && wi.frames == 2);
	EXPECT(cc_wav_decode(b.b, b.n, &wi, out, 4096) == 2 && out[0] == 32767 && out[1] == -32768 && out[2] == 0x1234 &&
		out[3] == -1);
	// Float32 mono, clipped and NaN-safe.
	const float fv[4] = { 0.5f, -1.5f, 1.0f, NAN };
	for (int i = 0; i < 4; i++)
		cc_wr_le_f32(raw + 4 * i, fv[i]);
	make_wav(&b, CC_WAVE_FLOAT, 1, 48000, 32, false, raw, 16, 16);
	EXPECT(cc_wav_parse(b.b, b.n, b.n, &wi) && wi.format == CC_WAVE_FLOAT && wi.frames == 4);
	EXPECT(cc_wav_decode(b.b, b.n, &wi, out, 4096) == 4 && out[0] == 16384 && out[1] == -32768 && out[2] == 32767 &&
		out[3] == 0);
	// Truncated file: the data chunk claims more than exists.
	make_wav(&b, CC_WAVE_PCM, 2, 48000, 16, false, raw, 40, 4000);
	EXPECT(cc_wav_parse(b.b, b.n, b.n, &wi) && wi.frames == 10);
	// Header read from a partial buffer of a larger file (streaming parse).
	make_wav(&b, CC_WAVE_PCM, 2, 48000, 16, false, raw, 400, 400);
	EXPECT(cc_wav_parse(b.b, 80, b.n, &wi) && wi.frames == 100);
	// Rejects.
	make_wav(&b, CC_WAVE_PCM, 2, 48000, 12, false, raw, 40, 40);
	EXPECT(!cc_wav_parse(b.b, b.n, b.n, &wi));
	make_wav(&b, 0x0055 /* MP3 */, 2, 48000, 16, false, raw, 40, 40);
	EXPECT(!cc_wav_parse(b.b, b.n, b.n, &wi));
	EXPECT(!cc_wav_parse((const uint8_t *)"RIFX\0\0\0\0WAVE", 12, 12, &wi));
	// Writer: canonical 44-byte header.
	uint8_t h[44];
	cc_wav_write_header(h, 48000, 2, 24, 600);
	EXPECT(!memcmp(h, "RIFF", 4) && cc_rd_le32(h + 4) == 636 && !memcmp(h + 8, "WAVEfmt ", 8) && cc_rd_le16(h + 20) == 1 &&
		cc_rd_le16(h + 22) == 2 && cc_rd_le32(h + 24) == 48000 && cc_rd_le32(h + 28) == 288000 && cc_rd_le16(h + 32) == 6 &&
		cc_rd_le16(h + 34) == 24 && !memcmp(h + 36, "data", 4) && cc_rd_le32(h + 40) == 600);
}

// --- Xbox ADPCM ------------------------------------------------------------------------------------
// Independent reference: the IMA ADPCM algorithm written out again (own tables), plus an encoder
// that lays blocks out as the Xbox SDK documents them.
static const int ref_steps[89] = { 7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60,
	66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598,
	658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026,
	4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
	22385, 24623, 27086, 29794, 32767 };
static const int ref_idx[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

static int ref_decode_step(int *pred, int *idx, int code)
{
	const int step = ref_steps[*idx];
	int diff = step >> 3;
	if (code & 4)
		diff += step;
	if (code & 2)
		diff += step >> 1;
	if (code & 1)
		diff += step >> 2;
	*pred += (code & 8) ? -diff : diff;
	*pred = *pred > 32767 ? 32767 : (*pred < -32768 ? -32768 : *pred);
	*idx += ref_idx[code & 7];
	*idx = *idx < 0 ? 0 : (*idx > 88 ? 88 : *idx);
	return *pred;
}

static int ref_encode_step(int *pred, int *idx, int sample)
{
	const int step = ref_steps[*idx];
	int diff = sample - *pred, code = 0;
	if (diff < 0) {
		code = 8;
		diff = -diff;
	}
	if (diff >= step) {
		code |= 4;
		diff -= step;
	}
	if (diff >= step >> 1) {
		code |= 2;
		diff -= step >> 1;
	}
	if (diff >= step >> 2)
		code |= 1;
	ref_decode_step(pred, idx, code); // track the decoder's state
	return code;
}

// Encodes `blocks` blocks of 64 frames; writes the reference decode into ref_out.
static void ref_encode_xbox(const int16_t *pcm, uint32_t blocks, uint32_t ch, uint8_t *out, int16_t *ref_out)
{
	int pred[2] = { 0, 0 }, idx[2] = { 0, 0 };
	for (uint32_t b = 0; b < blocks; b++) {
		uint8_t *blk = out + b * 36 * ch;
		memset(blk, 0, 36 * ch);
		const int16_t *in = pcm + b * 64 * ch;
		for (uint32_t c = 0; c < ch; c++) {
			pred[c] = in[c];
			cc_wr_le16(blk + 4 * c, (uint16_t)in[c]);
			blk[4 * c + 2] = (uint8_t)idx[c];
			int dp = pred[c], di = idx[c];
			ref_out[b * 64 * ch + c] = (int16_t)dp;
			for (uint32_t s = 1; s < 64; s++) {
				const int code = ref_encode_step(&pred[c], &idx[c], in[s * ch + c]);
				const uint32_t n = s - 1;
				uint8_t *byte = blk + 4 * ch + (n / 8) * 4 * ch + 4 * c + (n % 8) / 2;
				*byte |= (uint8_t)((n & 1) ? code << 4 : code);
				ref_out[(b * 64 + s) * ch + c] = (int16_t)ref_decode_step(&dp, &di, code);
			}
			// The 64th code is padding; the encoder state carries into the next block's header.
		}
	}
}

static void test_xbox_adpcm(void)
{
	enum { BLOCKS = 20 };
	static int16_t pcm[BLOCKS * 64 * 2], ref[BLOCKS * 64 * 2], dec[BLOCKS * 64 * 2];
	static uint8_t enc[BLOCKS * 72];
	for (uint32_t i = 0; i < BLOCKS * 64; i++) {
		pcm[2 * i] = (int16_t)(12000.0 * sin(i * 0.05));
		pcm[2 * i + 1] = (int16_t)(8000.0 * sin(i * 0.013 + 1.0));
	}
	ref_encode_xbox(pcm, BLOCKS, 2, enc, ref);
	const unsigned long heap0 = cc_test_heap_calls();
	EXPECT(cc_xadpcm_decode(enc, BLOCKS, 2, dec) == BLOCKS * 64);
	EXPECT(cc_test_heap_calls() == heap0);
	EXPECT(!memcmp(dec, ref, sizeof dec)); // bit-exact with the independent reference
	double err = 0, sig = 0;
	for (uint32_t i = 0; i < BLOCKS * 64 * 2; i++) {
		err += (double)(dec[i] - pcm[i]) * (dec[i] - pcm[i]);
		sig += (double)pcm[i] * pcm[i];
	}
	EXPECT(10.0 * log10(sig / (err + 1)) > 20.0); // the layout is right: it sounds like the input
	EXPECT(cc_xadpcm_frames(72 * 3 + 10, 2) == 192);
	// Mono, and a corrupt step index can't index past the table.
	static uint8_t m[36];
	memset(m, 0x77, sizeof m);
	m[2] = 200;
	EXPECT(cc_xadpcm_decode(m, 1, 1, dec) == 64);
	// In a WAV container.
	static buf_t b;
	ref_encode_xbox(pcm, 4, 2, enc, ref);
	make_wav(&b, CC_WAVE_XBOX_ADPCM, 2, 44100, 4, false, enc, 4 * 72, 4 * 72);
	cc_wav_info_t wi;
	EXPECT(cc_wav_parse(b.b, b.n, b.n, &wi) && wi.format == CC_WAVE_XBOX_ADPCM && wi.frames == 256);
	EXPECT(cc_wav_decode(b.b, b.n, &wi, dec, 4096) == 256 && !memcmp(dec, ref, 256 * 4));
}

// --- XWB --------------------------------------------------------------------------------------------
static uint32_t fmt_old(uint32_t tag, uint32_t ch, uint32_t rate, uint32_t bits16)
{
	return tag | ch << 2 | rate << 5 | bits16 << 31;
}
static uint32_t fmt_new(uint32_t tag, uint32_t ch, uint32_t rate, uint32_t align, uint32_t bits16)
{
	return tag | ch << 2 | rate << 5 | align << 23 | bits16 << 31;
}

// OG Xbox XACT1.1 (v3, little-endian) bank: a PCM16 mono entry and an Xbox ADPCM stereo entry,
// with a names segment.
static size_t make_xwb_og(uint8_t *out, const int16_t *pcm_mono, uint32_t mono_frames, const uint8_t *adpcm,
	uint32_t adpcm_bytes)
{
	memset(out, 0, 0x200);
	const uint32_t bank = 0x28, meta = 0x60, names = 0x90, data = 0x200;
	const uint32_t e0 = mono_frames * 2, e1 = adpcm_bytes;
	memcpy(out, "WBND", 4);
	cc_wr_le32(out + 4, 3);
	const uint32_t seg[4][2] = { { bank, 0x38 }, { meta, 2 * 0x18 }, { names, 2 * 64 }, { data, e0 + e1 } };
	for (int i = 0; i < 4; i++) {
		cc_wr_le32(out + 8 + 8 * i, seg[i][0]);
		cc_wr_le32(out + 12 + 8 * i, seg[i][1]);
	}
	cc_wr_le32(out + bank, CC_XWB_FLAG_ENTRYNAMES);
	cc_wr_le32(out + bank + 4, 2);
	memcpy(out + bank + 8, "OGBANK", 6);
	cc_wr_le32(out + bank + 24, 0x18);
	cc_wr_le32(out + bank + 28, 64);
	cc_wr_le32(out + bank + 32, 4);
	cc_wr_le32(out + meta + 0, mono_frames << 4);
	cc_wr_le32(out + meta + 4, fmt_old(0, 1, 22050, 1));
	cc_wr_le32(out + meta + 8, 0);
	cc_wr_le32(out + meta + 12, e0);
	cc_wr_le32(out + meta + 24 + 4, fmt_old(1, 2, 44100, 0));
	cc_wr_le32(out + meta + 24 + 8, e0);
	cc_wr_le32(out + meta + 24 + 12, e1);
	memcpy(out + names, "kick_01", 7);
	memcpy(out + names + 64, "music_loop", 10);
	cc_pcm16_host_to_le(out + data, pcm_mono, mono_frames);
	memcpy(out + data + e0, adpcm, e1);
	return data + e0 + e1;
}

// Xbox 360 XACT3 (v45, big-endian) bank: PCM16 stereo (big-endian samples) and an XMA entry.
static size_t make_xwb_x360(uint8_t *out, const int16_t *pcm_st, uint32_t frames, bool compact)
{
	memset(out, 0, 0x400);
	const uint32_t bank = 0x34, meta = 0xA0, names = 0x100, data = 0x400;
	const uint32_t e0 = frames * 4, e1 = 0x800;
	memcpy(out, "DNBW", 4);
	cc_wr_be32(out + 4, 45);
	cc_wr_be32(out + 8, 44);
	const uint32_t seg[5][2] = { { bank, 0x60 }, { meta, compact ? 8u : 2u * 0x18u }, { 0, 0 }, { names, 2 * 64 },
		{ data, e0 + e1 } };
	for (int i = 0; i < 5; i++) {
		cc_wr_be32(out + 0x0C + 8 * i, seg[i][0]);
		cc_wr_be32(out + 0x10 + 8 * i, seg[i][1]);
	}
	cc_wr_be32(out + bank, compact ? CC_XWB_FLAG_COMPACT : CC_XWB_FLAG_ENTRYNAMES);
	cc_wr_be32(out + bank + 4, 2);
	memcpy(out + bank + 8, "X360BANK", 8);
	cc_wr_be32(out + bank + 72, compact ? 4 : 0x18);
	cc_wr_be32(out + bank + 76, 64);
	cc_wr_be32(out + bank + 80, 0x800);
	cc_wr_be32(out + bank + 84, fmt_new(0, 2, 48000, 4, 1));
	if (compact) {
		cc_wr_be32(out + meta, 0);                          // entry 0 at 0
		cc_wr_be32(out + meta + 4, ((e0 + 0x7FF) / 0x800)); // entry 1 at the next aligned block
	} else {
		cc_wr_be32(out + meta + 0, frames << 4);
		cc_wr_be32(out + meta + 4, fmt_new(0, 2, 48000, 4, 1));
		cc_wr_be32(out + meta + 8, 0);
		cc_wr_be32(out + meta + 12, e0);
		cc_wr_be32(out + meta + 24, 123456u << 4);
		cc_wr_be32(out + meta + 24 + 4, fmt_new(1, 2, 44100, 0, 1));
		cc_wr_be32(out + meta + 24 + 8, e0);
		cc_wr_be32(out + meta + 24 + 12, e1);
		memcpy(out + names, "bgm_ambient_01", 14);
		memcpy(out + names + 64, "bgm_battle_xma", 14);
	}
	for (uint32_t i = 0; i < frames * 2; i++)
		cc_wr_be16(out + data + 2 * i, (uint16_t)pcm_st[i]);
	return data + e0 + e1;
}

static void test_xwb(void)
{
	static int16_t mono[300], st[400 * 2], ref[4 * 64 * 2], dec[8192];
	static uint8_t adpcm[4 * 72], bankbuf[1 << 15];
	static int16_t src[4 * 64 * 2];
	for (int i = 0; i < 300; i++)
		mono[i] = (int16_t)(i * 100 - 15000);
	for (int i = 0; i < 400 * 2; i++)
		st[i] = (int16_t)(i * 37 - 14000);
	for (int i = 0; i < 4 * 64 * 2; i++)
		src[i] = (int16_t)(9000.0 * sin(i * 0.03));
	ref_encode_xbox(src, 4, 2, adpcm, ref);

	size_t n = make_xwb_og(bankbuf, mono, 300, adpcm, sizeof adpcm);
	cc_xwb_bank_t bank;
	cc_xwb_entry_t e[4];
	EXPECT(cc_xwb_parse(bankbuf, n, n, &bank, e, 4));
	EXPECT(!bank.big_endian && bank.version == 3 && bank.entry_count == 2 && bank.decodable == 2 &&
		!strcmp(bank.name, "OGBANK"));
	EXPECT(!strcmp(e[0].name, "kick_01") && e[0].codec == CC_XWB_PCM && e[0].channels == 1 && e[0].rate == 22050 &&
		e[0].bits == 16 && e[0].frames == 300);
	EXPECT(!strcmp(e[1].name, "music_loop") && e[1].codec == CC_XWB_XBOX_ADPCM && e[1].channels == 2 &&
		e[1].rate == 44100 && e[1].frames == 256);
	EXPECT(cc_xwb_decode(&e[0], bankbuf + e[0].offset, e[0].bytes, dec, 8192) == 300 && !memcmp(dec, mono, 600));
	EXPECT(cc_xwb_decode(&e[1], bankbuf + e[1].offset, e[1].bytes, dec, 8192) == 256 && !memcmp(dec, ref, 256 * 4));

	n = make_xwb_x360(bankbuf, st, 400, false);
	EXPECT(cc_xwb_parse(bankbuf, n, n, &bank, e, 4));
	EXPECT(bank.big_endian && bank.version == 45 && bank.header_version == 44 && bank.entry_count == 2 &&
		bank.decodable == 1);
	EXPECT(!strcmp(e[0].name, "bgm_ambient_01") && e[0].codec == CC_XWB_PCM && e[0].big_endian && e[0].channels == 2 &&
		e[0].rate == 48000 && e[0].frames == 400);
	EXPECT(e[1].codec == CC_XWB_XMA && !e[1].decodable && e[1].frames == 123456);
	EXPECT(cc_xwb_decode(&e[0], bankbuf + e[0].offset, e[0].bytes, dec, 8192) == 400 && !memcmp(dec, st, 1600));
	EXPECT(cc_xwb_decode(&e[1], bankbuf + e[1].offset, e[1].bytes, dec, 8192) == 0);

	// Compact entries (offset in alignment units, length to the next entry).
	n = make_xwb_x360(bankbuf, st, 400, true);
	EXPECT(cc_xwb_parse(bankbuf, n, n, &bank, e, 4) && bank.entry_count == 2);
	EXPECT(e[0].offset == 0x400 && e[0].bytes == 0x800 && e[0].codec == CC_XWB_PCM && !strcmp(e[0].name, "entry_000"));
	EXPECT(e[1].offset == 0x400 + 0x800 && e[1].bytes == 1600 + 0x800 - 0x800);

	// Corruption never reads out of range.
	n = make_xwb_og(bankbuf, mono, 300, adpcm, sizeof adpcm);
	for (int iter = 0; iter < 2000; iter++) {
		static uint8_t fuzz[1 << 15];
		memcpy(fuzz, bankbuf, n);
		for (int k = 0; k < 4; k++)
			fuzz[rnd() % 0x200] = (uint8_t)rnd();
		size_t len = n - (rnd() % 64);
		if (cc_xwb_parse(fuzz, len, len, &bank, e, 4))
			for (uint32_t i = 0; i < bank.entries_read; i++) {
				EXPECT(e[i].offset + (uint64_t)e[i].bytes <= len);
				if (e[i].offset + (uint64_t)e[i].bytes <= len)
					cc_xwb_decode(&e[i], fuzz + e[i].offset, e[i].bytes, dec, 8192);
			}
	}
	EXPECT(!cc_xwb_parse((const uint8_t *)"RIFF0000WAVEfmt ", 16, 16, &bank, e, 4));
}

// --- Title headers ---------------------------------------------------------------------------------
static size_t make_xbe(uint8_t *out, uint32_t title_id, const char *name)
{
	memset(out, 0, 0x400);
	memcpy(out, "XBEH", 4);
	cc_wr_le32(out + 0x104, 0x10000);
	cc_wr_le32(out + 0x118, 0x10000 + 0x200);
	cc_wr_le32(out + 0x200, 0x1D0);
	cc_wr_le32(out + 0x208, title_id);
	for (size_t i = 0; name[i] && i < 40; i++)
		cc_wr_le16(out + 0x20C + 2 * i, (uint16_t)name[i]);
	return 0x400;
}

static size_t make_xex(uint8_t *out, uint32_t title_id)
{
	memset(out, 0, 0x200);
	memcpy(out, "XEX2", 4);
	cc_wr_be32(out + 0x14, 2);
	cc_wr_be32(out + 0x18, 0x00040006);
	cc_wr_be32(out + 0x1C, 0x40);
	cc_wr_be32(out + 0x20, 0x000183FF);
	cc_wr_be32(out + 0x24, 0x60);
	cc_wr_be32(out + 0x40 + 0x0C, title_id);
	cc_wr_be32(out + 0x60, 16);
	memcpy(out + 0x64, "default.exe", 12);
	return 0x200;
}

static size_t make_stfs(uint8_t *out, uint32_t title_id, const char *name)
{
	const size_t n = 0x1800;
	memset(out, 0, n);
	memcpy(out, "LIVE", 4);
	cc_wr_be32(out + 0x344, CC_STFS_CONTENT_GOD);
	cc_wr_be32(out + 0x360, title_id);
	cc_wr_be32(out + 0x3A9, 1);
	for (size_t i = 0; name[i]; i++) {
		cc_wr_be16(out + 0x411 + 2 * i, (uint16_t)name[i]);
		cc_wr_be16(out + 0x1691 + 2 * i, (uint16_t)name[i]);
	}
	return n;
}

static void test_title_headers(void)
{
	static uint8_t b[0x2000];
	cc_title_info_t ti;
	size_t n = make_xbe(b, 0x4D530004, "Halo: Combat Evolved");
	EXPECT(cc_xbe_parse(b, n, &ti) && ti.title_id == 0x4D530004 && !strcmp(ti.name, "Halo: Combat Evolved"));
	EXPECT(!cc_xbe_parse(b, 0x100, &ti));
	n = make_xex(b, 0x4D5307E6);
	EXPECT(cc_xex_parse(b, n, &ti) && ti.title_id == 0x4D5307E6 && !strcmp(ti.name, "default.exe"));
	cc_wr_be32(b + 0x14, 1000); // absurd header count
	EXPECT(!cc_xex_parse(b, n, &ti));
	n = make_stfs(b, 0x4D5307E6, "Halo 3");
	EXPECT(cc_stfs_parse(b, n, &ti) && ti.title_id == 0x4D5307E6 && ti.content_type == CC_STFS_CONTENT_GOD &&
		ti.descriptor == 1 && !strcmp(ti.name, "Halo 3") && !strcmp(ti.magic, "LIVE"));
	EXPECT(cc_title_id_is_retail(0x4D5307E6) && !cc_title_id_is_retail(0xFFFF0055) && !cc_title_id_is_retail(0));
}

// --- meta.json ---------------------------------------------------------------------------------------
static void test_meta_json(void)
{
	const char *j = "\xEF\xBB\xBF{ \"title\": \"Halo \\\"3\\\"\", \"year\": 2007, \"extra\": {\"a\": [1, 2, {\"b\": null}], "
					"\"c\": true}, \"artist\": \"Bungie\\u00e9\", \"title_id\": \"4D5307E6\", \"cover\": \"cover.jpg\", "
					"\"notes\": \"line\\nbreak\" }";
	cc_meta_t m;
	EXPECT(cc_meta_parse(j, strlen(j), &m));
	EXPECT(m.has_title && !strcmp(m.title, "Halo \"3\"") && m.has_year && m.year == 2007 && !strcmp(m.artist, "Bungie?") &&
		m.has_title_id && m.title_id == 0x4D5307E6 && !strcmp(m.cover, "cover.jpg") && !strcmp(m.notes, "line\nbreak"));
	char out[1024];
	const size_t n = cc_meta_write(&m, out, sizeof out);
	cc_meta_t m2;
	EXPECT(n > 0 && cc_meta_parse(out, n, &m2) && !strcmp(m2.title, m.title) && m2.year == 2007 &&
		!strcmp(m2.notes, m.notes) && m2.title_id == m.title_id);
	EXPECT(!cc_meta_write(&m, out, 16));
	const char *bad[] = { "", "[]", "{", "{\"title\" \"x\"}", "{\"title\": \"x\",}", "{\"a\": [1,]}", "{\"t\": tru}",
		"{\"title\": \"unterminated}", "{\"a\": {\"b\": 1}", "{\"x\": \"\\q\"}" };
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
		EXPECT(!cc_meta_parse(bad[i], strlen(bad[i]), &m));
	// Depth bomb: refused, not recursed into.
	static char deep[200];
	memset(deep, '[', sizeof deep);
	memcpy(deep, "{\"a\": ", 6);
	EXPECT(!cc_meta_parse(deep, sizeof deep, &m));
	EXPECT(cc_meta_parse("{}", 2, &m) && !m.has_title);
	// Fuzz: random mutations never crash.
	for (int i = 0; i < 3000; i++) {
		char f[512];
		const size_t len = strlen(j) < sizeof f ? strlen(j) : sizeof f;
		memcpy(f, j, len);
		for (int k = 0; k < 3; k++)
			f[rnd() % len] = (char)rnd();
		cc_meta_parse(f, rnd() % (len + 1), &m);
	}
}

// --- Scanner -------------------------------------------------------------------------------------
static void wav16(buf_t *b, uint32_t frames, uint32_t ch, uint32_t rate)
{
	static int16_t pcm[4096];
	for (uint32_t i = 0; i < frames * ch && i < 4096; i++)
		pcm[i] = (int16_t)(sin(i * 0.1) * 8000.0);
	b->n = cc_wav_build16(b->b, sizeof b->b, pcm, frames, (uint16_t)ch, rate);
}

static void build_tree(void)
{
	static buf_t b;
	static uint8_t x[0x2000];
	put_file("hdd:\\Games\\Halo3\\default.xex", x, make_xex(x, 0x4D5307E6));
	const char *meta = "{\"title\": \"Halo 3\", \"year\": 2007}";
	put_file("hdd:\\Games\\Halo3\\meta.json", meta, strlen(meta));
	put_file("hdd:\\Games\\Halo3\\cover.jpg", "JPG", 3);
	{
		static int16_t mono[300], st[800];
		static uint8_t adpcm[4 * 72], bank[1 << 15];
		static int16_t src[512], ref[512];
		for (int i = 0; i < 300; i++)
			mono[i] = (int16_t)(i * 50);
		for (int i = 0; i < 512; i++)
			src[i] = (int16_t)(5000.0 * sin(i * 0.05));
		ref_encode_xbox(src, 4, 2, adpcm, ref);
		put_file("hdd:\\Games\\Halo3\\Media\\Audio\\bgm.xwb", bank, make_xwb_og(bank, mono, 300, adpcm, sizeof adpcm));
		put_file("hdd:\\Games\\Halo3\\Media\\Audio\\music360.xwb", bank, make_xwb_x360(bank, st, 400, false));
	}
	wav16(&b, 2000, 2, 44100);
	put_file("hdd:\\Games\\Halo3\\Media\\ui_click.wav", b.b, b.n);
	put_file("hdd:\\Games\\OG\\HaloCE\\default.xbe", x, make_xbe(x, 0x4D530004, "Halo: Combat Evolved"));
	put_file("hdd:\\Content\\0000000000000000\\4D5307E6\\00007000\\ABCDEF0123", x, make_stfs(x, 0x4D5307E6, "Halo 3 GOD Edition"));
	put_file("hdd:\\Content\\0000000000000000\\4D5307E6\\00007000\\ABCDEF0123.data\\Data0000", "svod", 4);
	wav16(&b, 100, 1, 22050);
	put_file("hdd:\\Cache\\skip.wav", b.b, b.n);
	put_file("hdd:\\$SystemUpdate\\su.xex", x, make_xex(x, 0x4D5307E6));
	put_file("hdd:\\SYSTEMAUX\\aux.wav", b.b, b.n);
	put_file("hdd:\\Music\\Album1\\01.wav", b.b, b.n);
	put_file("hdd:\\Music\\Album1\\02.wav", b.b, b.n);
	const char *album = "{\"title\": \"Lofi Album\", \"artist\": \"DJ\", \"year\": 1999}";
	put_file("hdd:\\Music\\Album1\\meta.json", album, strlen(album));
	put_file("hdd:\\Samples\\one_shot.wav", b.b, b.n);
	put_file("hdd:\\Samples\\bank.xwb", x, 16); // not a valid bank: still indexed as a file
	put_file("hdd:\\Misc\\song.mp3", "ID3", 3);
	put_file("hdd:\\a\\b\\c\\d\\e\\deep5.wav", b.b, b.n);
	put_file("hdd:\\a\\b\\c\\d\\e\\f\\deep6.wav", b.b, b.n);
	put_file("usb0:\\Apps\\Aurora\\default.xex", x, make_xex(x, 0xFFFF0055));
	put_file("usb0:\\Apps\\tool.xex", x, make_xex(x, 0xFFFF0056));
	put_file("dvd:\\Movies\\Concert\\VIDEO_TS\\VIDEO_TS.IFO", "IFO", 3);
	put_file("game:\\Pinned\\pinned.wav", b.b, b.n);
}

static uint32_t count_kind(const cc_crate_index_t *ix, cc_item_kind_t k)
{
	uint32_t n = 0;
	for (uint32_t i = 0; i < ix->count; i++)
		n += ix->items[i].kind == k;
	return n;
}

static const cc_crate_item_t *find_item(const cc_crate_index_t *ix, const char *name)
{
	for (uint32_t i = 0; i < ix->count; i++)
		if (!strcmp(ix->items[i].name, name))
			return &ix->items[i];
	return NULL;
}

static cc_crate_index_t g_ix, g_ix2;

static void test_scanner(void)
{
	cc_scan_config_t cfg;
	cc_scan_config_default(&cfg);
	EXPECT(cfg.max_depth == 5 && cfg.mode == CC_SCAN_AUTO_ALL);
	EXPECT(cc_scan_run(&cfg, &g_ix, NULL, NULL));
	EXPECT(count_kind(&g_ix, CC_ITEM_X360_TITLE) == 1);
	EXPECT(count_kind(&g_ix, CC_ITEM_X360_GOD) == 1);
	EXPECT(count_kind(&g_ix, CC_ITEM_XBOX_TITLE) == 1);
	EXPECT(count_kind(&g_ix, CC_ITEM_HOMEBREW) == 2);
	EXPECT(count_kind(&g_ix, CC_ITEM_ALBUM) == 1);
	EXPECT(count_kind(&g_ix, CC_ITEM_DVD_VIDEO) == 1);
	EXPECT(count_kind(&g_ix, CC_ITEM_MP3) == 1);
	EXPECT(count_kind(&g_ix, CC_ITEM_XWB) == 1);        // the title's own banks are not crawled
	EXPECT(count_kind(&g_ix, CC_ITEM_WAV) == 4);        // 01, 02, one_shot, deep5
	EXPECT(!find_item(&g_ix, "skip.wav") && !find_item(&g_ix, "aux.wav") && !find_item(&g_ix, "su.xex"));
	EXPECT(find_item(&g_ix, "deep5.wav") && !find_item(&g_ix, "deep6.wav")); // depth limit
	EXPECT(!find_item(&g_ix, "pinned.wav"));          // game: isn't auto-scanned
	const cc_crate_item_t *h3 = find_item(&g_ix, "Halo 3");
	EXPECT(h3 && h3->kind == CC_ITEM_X360_TITLE && h3->title_id == 0x4D5307E6 && h3->year == 2007 &&
		(h3->flags & CC_ITEM_HAS_COVER) && (h3->flags & CC_ITEM_HAS_META) && !strcmp(h3->path, "hdd:\\Games\\Halo3"));
	const cc_crate_item_t *og = find_item(&g_ix, "Halo: Combat Evolved");
	EXPECT(og && og->kind == CC_ITEM_XBOX_TITLE && og->title_id == 0x4D530004);
	const cc_crate_item_t *god = find_item(&g_ix, "Halo 3 GOD Edition");
	EXPECT(god && god->kind == CC_ITEM_X360_GOD && god->title_id == 0x4D5307E6 &&
		!strcmp(god->path, "hdd:\\Content\\0000000000000000\\4D5307E6\\00007000\\ABCDEF0123"));
	const cc_crate_item_t *al = find_item(&g_ix, "Lofi Album");
	EXPECT(al && !strcmp(al->artist, "DJ") && al->year == 1999);
	const cc_crate_item_t *one = find_item(&g_ix, "one_shot.wav");
	EXPECT(one && one->bytes > 44);

	// Shallower depth drops the deep file.
	cfg.max_depth = 4;
	EXPECT(cc_scan_run(&cfg, &g_ix2, NULL, NULL) && !find_item(&g_ix2, "deep5.wav"));
	// Pinned only, with progress through a ring.
	cc_scan_config_default(&cfg);
	cfg.mode = CC_SCAN_PINNED_ONLY;
	cfg.pinned_count = 2;
	cc_str_copy(cfg.pinned[0], CC_PATH_MAX, "game:\\Pinned");
	cc_str_copy(cfg.pinned[1], CC_PATH_MAX, "hdd:\\Music");
	static cc_scan_progress_t ring_mem[64];
	cc_spsc_t ring;
	cc_spsc_init(&ring, ring_mem, 64, sizeof(cc_scan_progress_t));
	EXPECT(cc_scan_run(&cfg, &g_ix2, NULL, &ring));
	EXPECT(g_ix2.count == 4 && find_item(&g_ix2, "pinned.wav") && find_item(&g_ix2, "Lofi Album") &&
		(find_item(&g_ix2, "pinned.wav")->flags & CC_ITEM_PINNED));
	cc_scan_progress_t p, last = { 0 };
	while (cc_spsc_pop(&ring, &p))
		last = p;
	EXPECT(last.done && last.ok && last.items == 4);
	// Auto + a pinned folder inside a scanned drive: no duplicates.
	cfg.mode = CC_SCAN_AUTO_ALL;
	EXPECT(cc_scan_run(&cfg, &g_ix2, NULL, NULL) && g_ix2.count == g_ix.count + 1);
	// Cancel stops early.
	bool cancel = true;
	EXPECT(!cc_scan_run(&cfg, &g_ix2, &cancel, NULL));

	// Index cache round trip and corruption.
	cc_scan_config_t c2;
	EXPECT(cc_index_save("game:\\test_index.bin", &g_ix, &cfg));
	EXPECT(cc_index_load("game:\\test_index.bin", &g_ix2, &c2));
	EXPECT(g_ix2.count == g_ix.count && c2.pinned_count == 2 && !strcmp(c2.pinned[1], "hdd:\\Music"));
	bool same = true;
	for (uint32_t i = 0; i < g_ix.count; i++)
		same = same && !memcmp(&g_ix.items[i], &g_ix2.items[i], sizeof g_ix.items[i]);
	EXPECT(same);
	static uint8_t enc[1 << 20];
	const uint32_t n = cc_index_encode(&g_ix, &cfg, enc, sizeof enc);
	EXPECT(n > 24 && cc_rd_be32(enc) == CC_INDEX_MAGIC && cc_rd_be32(enc + 4) == CC_INDEX_VERSION);
	EXPECT(cc_index_decode(enc, n, &g_ix2, &c2));
	enc[n / 2] ^= 0x40;
	EXPECT(!cc_index_decode(enc, n, &g_ix2, &c2)); // CRC catches it
	enc[n / 2] ^= 0x40;
	for (int iter = 0; iter < 500; iter++) {
		static uint8_t f[1 << 20];
		memcpy(f, enc, n);
		for (int k = 0; k < 3; k++)
			f[24 + rnd() % (n - 24)] = (uint8_t)rnd();
		cc_wr_be32(f + 0x14, cc_crc32(f + 24, n - 24)); // valid CRC: exercise the field checks
		cc_index_decode(f, n - (rnd() % 2 ? rnd() % 16 : 0), &g_ix2, &c2);
	}
	EXPECT(cc_index_decode(enc, n, &g_ix2, &c2) && g_ix2.count == g_ix.count);
}

// --- Crate Digger synchronous pieces -------------------------------------------------------------------
static cc_crate_listing_t g_listing;
static cc_crate_bank_view_t g_bankview;

static void test_crate_digger_sync(void)
{
	EXPECT(cc_crate_list_folder("hdd:\\Games\\Halo3", &g_listing));
	EXPECT(g_listing.count == 3);
	const cc_crate_file_t *bgm = NULL, *m360 = NULL, *click = NULL;
	for (uint32_t i = 0; i < g_listing.count; i++) {
		if (!strcmp(g_listing.files[i].name, "bgm.xwb"))
			bgm = &g_listing.files[i];
		if (!strcmp(g_listing.files[i].name, "music360.xwb"))
			m360 = &g_listing.files[i];
		if (!strcmp(g_listing.files[i].name, "ui_click.wav"))
			click = &g_listing.files[i];
	}
	EXPECT(bgm && bgm->kind == CC_CFILE_XWB && bgm->entries == 2 && bgm->decodable_entries == 2);
	EXPECT(m360 && m360->entries == 2 && m360->decodable_entries == 1);
	EXPECT(click && click->decodable && click->frames == 2000 && click->rate == 44100);
	EXPECT(bgm && cc_crate_read_bank(bgm->path, &g_bankview) && g_bankview.count == 2 &&
		!strcmp(g_bankview.entries[1].name, "music_loop"));
	static int16_t dst[1 << 16];
	uint32_t ch = 0, rate = 0;
	char msg[96];
	EXPECT(cc_crate_decode_file("hdd:\\Games\\Halo3\\Media\\Audio\\bgm.xwb", 0, dst, 1 << 16, &ch, &rate, msg, sizeof msg) ==
			300 && ch == 1 && rate == 22050 && dst[299] == 299 * 50);
	EXPECT(cc_crate_decode_file("hdd:\\Games\\Halo3\\Media\\Audio\\bgm.xwb", 1, dst, 1 << 16, &ch, &rate, msg, sizeof msg) ==
			256 && ch == 2);
	EXPECT(cc_crate_decode_file("hdd:\\Games\\Halo3\\Media\\Audio\\music360.xwb", 1, dst, 1 << 16, &ch, &rate, msg,
			   sizeof msg) == 0 && strstr(msg, "XMA"));
	EXPECT(cc_crate_decode_file("hdd:\\Games\\Halo3\\Media\\ui_click.wav", 0, dst, 1 << 16, &ch, &rate, msg, sizeof msg) ==
			2000 && ch == 2);
	// Capacity-limited decode truncates cleanly.
	EXPECT(cc_crate_decode_file("hdd:\\Games\\Halo3\\Media\\ui_click.wav", 0, dst, 1001, &ch, &rate, msg, sizeof msg) == 500);
	EXPECT(cc_crate_decode_file("hdd:\\Misc\\song.mp3", 0, dst, 1 << 16, &ch, &rate, msg, sizeof msg) == 0 &&
		strstr(msg, "MP3"));
	// A single file browses as itself.
	EXPECT(cc_crate_list_folder("hdd:\\Samples\\one_shot.wav", &g_listing) && g_listing.count == 1);
	EXPECT(!cc_crate_list_folder("hdd:\\Nope", &g_listing));
}

// --- Chop Lab DSP -----------------------------------------------------------------------------------
static int16_t g_click[2 * 96000];

static void make_clicks(uint32_t ch, uint32_t offset)
{
	memset(g_click, 0, sizeof g_click);
	for (uint32_t i = 0; i < 96000; i++)
		for (uint32_t c = 0; c < ch; c++)
			g_click[i * ch + c] = (int16_t)((int32_t)(rnd() % 61) - 30); // low noise floor
	for (uint32_t k = 0; k < 8; k++)
		for (uint32_t j = 0; j < 200; j++) {
			const uint32_t i = offset + k * 12000 + j;
			const int16_t v = (int16_t)(20000.0 * exp(-(double)j / 40.0) * ((j & 1) ? 1 : -1));
			for (uint32_t c = 0; c < ch; c++)
				g_click[i * ch + c] = v;
		}
}

static double zc_freq(const int16_t *pcm, uint32_t frames, uint32_t ch, uint32_t rate)
{
	const uint32_t a = frames / 10, b = frames * 9 / 10;
	uint32_t first = 0, last = 0, n = 0;
	for (uint32_t i = a + 1; i < b; i++)
		if (pcm[(i - 1) * ch] < 0 && pcm[i * ch] >= 0) {
			if (!n)
				first = i;
			last = i;
			n++;
		}
	return n > 1 ? (double)(n - 1) * rate / (last - first) : 0.0;
}

static double rms(const int16_t *pcm, uint32_t a, uint32_t b, uint32_t ch)
{
	double s = 0;
	for (uint32_t i = a; i < b; i++)
		s += (double)pcm[i * ch] * pcm[i * ch];
	return sqrt(s / (b - a));
}

static void test_chop_dsp(void)
{
	uint32_t t[64];
	make_clicks(1, 1000);
	uint32_t n = cc_chop_transients(g_click, 96000, 1, 48000, 0.5f, t, 64);
	EXPECT(n == 8);
	bool close = n == 8;
	for (uint32_t k = 0; k < n && k < 8; k++)
		close = close && t[k] >= 1000 + k * 12000 && t[k] <= 1000 + k * 12000 + 2;
	EXPECT(close);
	make_clicks(2, 500);
	n = cc_chop_transients(g_click, 96000, 2, 48000, 0.5f, t, 64);
	EXPECT(n == 8 && t[0] >= 500 && t[0] <= 502 && t[7] >= 500 + 7 * 12000 && t[7] <= 502 + 7 * 12000);
	EXPECT(cc_chop_transients(g_click, 96000, 2, 48000, 0.5f, t, 3) == 3);
	// Silence and noise: nothing.
	static int16_t quiet[48000];
	for (int i = 0; i < 48000; i++)
		quiet[i] = (int16_t)((int32_t)(rnd() % 41) - 20);
	EXPECT(cc_chop_transients(quiet, 48000, 1, 48000, 1.0f, t, 64) == 0);

	// Grid: 16ths at 120 BPM over 2 s = 16 slices of 6000 frames; snapping onto transients.
	n = cc_chop_grid(0, 96000, 48000, 120.0f, 16, NULL, 0, 0, t, 64);
	EXPECT(n == 16 && t[1] == 6000 && t[15] == 90000);
	const uint32_t tr[3] = { 6050, 30000 - 40, 70000 };
	n = cc_chop_grid(0, 96000, 48000, 120.0f, 16, tr, 3, 1500, t, 64);
	EXPECT(n == 16 && t[1] == 6050 && t[5] == 29960 && t[6] == 36000);
	EXPECT(cc_chop_grid(0, 96000, 48000, 0.0f, 16, NULL, 0, 0, t, 64) == 0);
	EXPECT(fabsf(cc_chop_loop_bpm(96000, 48000) - 120.0f) < 0.01f);
	EXPECT(fabsf(cc_chop_loop_bpm(4 * 44100 * 60 / 90, 44100) - 90.0f) < 0.1f);

	// WSOLA: duration changes, pitch doesn't.
	static int16_t sine[48000 * 2], out[48000 * 4 * 2];
	for (int i = 0; i < 48000; i++) {
		sine[2 * i] = (int16_t)(10000.0 * sin(2 * M_PI * 440.0 * i / 48000.0));
		sine[2 * i + 1] = (int16_t)(6000.0 * sin(2 * M_PI * 440.0 * i / 48000.0 + 0.5));
	}
	const unsigned long heap0 = cc_test_heap_calls();
	n = cc_stretch_wsola(sine, 48000, 2, 48000, 1.5f, out, 48000 * 4);
	EXPECT(n == 72000);
	const double f15 = zc_freq(out, n, 2, 48000);
	EXPECT(fabs(f15 - 440.0) < 4.0);
	EXPECT(fabs(rms(out, 7200, 64800, 2) - 10000.0 / sqrt(2.0)) < 0.12 * 10000.0 / sqrt(2.0));
	n = cc_stretch_wsola(sine, 48000, 2, 48000, 0.75f, out, 48000 * 4);
	EXPECT(n == 36000 && fabs(zc_freq(out, n, 2, 48000) - 440.0) < 4.0);
	n = cc_stretch_wsola(sine, 48000, 2, 48000, 2.0f, out, 50000); // capped by the output buffer
	EXPECT(n == 50000);
	EXPECT(cc_stretch_wsola(sine, 48000, 2, 48000, 9.0f, out, 48000 * 4) == 0);
	// Resampled transposition: +12 halves the length and doubles the pitch.
	n = cc_resample_pitch(sine, 48000, 2, 12.0f, out, 48000 * 2);
	EXPECT(n == 24000 && fabs(zc_freq(out, n, 2, 48000) - 880.0) < 6.0);
	n = cc_resample_pitch(sine, 48000, 2, -7.0f, out, 48000 * 4);
	EXPECT(n == cc_pitch_out_frames(48000, -7.0f) && fabs(zc_freq(out, n, 2, 48000) - 440.0 * pow(2.0, -7.0 / 12.0)) < 4.0);
	EXPECT(cc_test_heap_calls() == heap0); // the DSP never touches the heap
}

static void test_chop_lab(void)
{
	setup_sample_mem();
	const cc_sample_regions_t *r = cc_sample_regions();
	EXPECT(r->lab_source && r->lab_work && r->movie_ring && r->heap_bytes > (4u << 20));
	cc_chop_lab_t lab;
	cc_lab_init(&lab, r->lab_work, r->lab_work_samples);
	make_clicks(1, 0);
	memcpy(r->lab_source, g_click, 96000 * 2);
	cc_lab_set_source(&lab, r->lab_source, 96000, 1, 48000, "clicks.wav");
	EXPECT(lab.start == 0 && lab.end == 96000 && fabsf(lab.source_bpm - 120.0f) < 0.01f);
	EXPECT(cc_lab_chop_transients(&lab, 0.5f) == 8 && lab.slices[0] == 0);
	EXPECT(cc_lab_select_slice(&lab, 2) && lab.start >= 24000 && lab.start <= 24002 && lab.end >= 36000 && lab.end <= 36002);
	const unsigned long heap0 = cc_test_heap_calls();
	g_installs = 0;
	EXPECT(cc_lab_export(&lab, 5, false));
	EXPECT(g_installs == 1 && g_installed[5] && g_installed[5]->frames == lab.end - lab.start && g_installed[5]->rate == 48000 &&
		g_installed[5]->channels == 1 && cc_slot_get(5) == g_installed[5]);
	EXPECT(!memcmp(g_installed[5]->data, r->lab_source + lab.start, (lab.end - lab.start) * 2));
	cc_lab_set_pitch(&lab, -12);
	EXPECT(cc_lab_export(&lab, 6, false) && cc_slot_get(6)->frames == cc_pitch_out_frames(lab.end - lab.start, -12.0f));
	cc_lab_set_pitch(&lab, 99);
	EXPECT(lab.pitch == 24);
	cc_lab_set_pitch(&lab, 0);
	// Grid chop + stretch from 120 to 60 BPM: twice as long.
	cc_lab_set_region(&lab, 0, 96000);
	EXPECT(cc_lab_chop_grid(&lab, 0.0f, 16, true) == 16);
	EXPECT(cc_lab_stretch(&lab, 60.0f) && lab.work_frames == 192000);
	uint32_t frames = 0;
	EXPECT(cc_lab_region(&lab, &frames) == lab.work && frames == 192000);
	EXPECT(cc_lab_export(&lab, 7, true)); // worker-style: queued
	EXPECT(cc_slot_get(7) == NULL && cc_slot_flush() == 1 && cc_slot_get(7) && cc_slot_get(7)->frames == 192000);
	EXPECT(cc_test_heap_calls() == heap0);
	// Nudge markers.
	cc_lab_set_region(&lab, 1000, 2000);
	EXPECT(!lab.work_valid);
	cc_lab_nudge(&lab, false, -1.0f);
	EXPECT(lab.start == 0);
	cc_lab_nudge(&lab, true, 0.5f);
	EXPECT(lab.end == 26000);
	cc_lab_nudge(&lab, true, -10.0f);
	EXPECT(lab.end == 480 && lab.start == 0);
	float mn[64], mx[64];

	EXPECT(cc_lab_waveform(&lab, true, mn, mx, 64) == 64 && mx[0] > 0.3f && mn[0] < -0.3f && mx[8] - mn[8] > 0.5f && mx[1] - mn[1] < 0.01f);
	// Assignment to tracks.
	static cc_song_t song;
	cc_song_init_default(&song);
	EXPECT(cc_lab_assign(&song, 0, 5, true) && song.tracks[0].kit == CC_KIT_USER_WAV && song.tracks[0].sample_slot == 5 &&
		song.tracks[0].params[CC_DP_HYBRID] > 0.75f && song.tracks[0].params[CC_DP_VARIANT] >= 0.5f);
	EXPECT(!cc_lab_assign(&song, 6, 5, false) && !cc_lab_assign(&song, 0, 64, false));
	// Slot heap: replacing a slot retires the old block and it comes back after the delay.
	const size_t free0 = cc_slot_heap_free();
	static int16_t blob[100000];
	EXPECT(cc_slot_install(9, blob, 100000, 1, 48000, 60));
	EXPECT(cc_slot_heap_free() < free0);
	EXPECT(cc_slot_install(9, blob, 100000, 1, 48000, 60));
	cc_thread_sleep_ms(CC_SLOT_RETIRE_US / 1000 + 20);
	EXPECT(cc_slot_heap_free() + 200064 >= free0);
	cc_slot_clear(9);
	EXPECT(cc_slot_get(9) == NULL && g_installed[9] == NULL);
	EXPECT(cc_slot_find_free(5) == 8);
	EXPECT(!cc_slot_reserve(0x7FFFFFFF, 2, &(uint32_t){ 0 })); // larger than the heap
}

// --- Projects (.x360g / .x360gb) ------------------------------------------------------------------
static uint8_t g_big[8u << 20]; // file images and read-backs (static: the suite never mallocs per test)
static uint8_t g_proj[CC_X36G_MAX_BYTES], g_proj2[CC_X36G_MAX_BYTES + 64];
static cc_song_t g_song, g_song2, g_song_sentinel;

static void x36g_fix_crc(uint8_t *b, size_t len)
{
	cc_wr_be32(b + 0x14, cc_crc32(b + CC_X36G_HEADER, len - CC_X36G_HEADER));
}

static bool songs_equal(const cc_song_t *a, cc_song_t *b)
{
	b->version = a->version; // decode bumps the version so consumers see a change
	const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
	for (size_t i = 0; i < sizeof *a; i++)
		if (x[i] != y[i]) {
			fprintf(stderr, "  song differs at byte %zu of %zu (%02X vs %02X)\n", i, sizeof *a, x[i], y[i]);
			return false;
		}
	return true;
}

static void make_test_song(cc_song_t *s)
{
	cc_song_init_default(s);
	memset(s->name, 0, sizeof s->name); // the file stores the name zero-padded
	cc_str_copy(s->name, sizeof s->name, "TEST SONG");
	s->bpm = 133.5f;
	s->tracks[0].kit = CC_KIT_USER_WAV;
	s->tracks[0].sample_slot = 3;
	s->tracks[0].params[CC_DP_DECAY] = 1.0f;
	s->tracks[2].mute = true;
}

static void test_project_codec(void)
{
	make_test_song(&g_song);
	const size_t n = cc_project_encode(&g_song, g_proj, sizeof g_proj);
	EXPECT(n > CC_X36G_HEADER && n < sizeof g_proj && cc_rd_be32(g_proj) == CC_X36G_MAGIC);
	EXPECT(cc_rd_be16(g_proj + 4) == CC_X36G_MAJOR && cc_rd_be32(g_proj + 0x10) == n - CC_X36G_HEADER);
	EXPECT(cc_project_encode(&g_song, g_proj2, 100) == 0);
	memset(&g_song2, 0xAB, sizeof g_song2);
	g_song2.version = 41;
	EXPECT(cc_project_decode(g_proj, n, &g_song2) == CC_PROJECT_OK);
	EXPECT(g_song2.version == 42);
	EXPECT(songs_equal(&g_song, &g_song2));
	// Unknown chunk (a later minor version's): skipped.
	memcpy(g_proj2, g_proj, CC_X36G_HEADER);
	memcpy(g_proj2 + CC_X36G_HEADER, "ZZZZ\0\0\0\5hello\0\0\0", 16);
	memcpy(g_proj2 + CC_X36G_HEADER + 16, g_proj + CC_X36G_HEADER, n - CC_X36G_HEADER);
	cc_wr_be32(g_proj2 + 0x0C, cc_rd_be32(g_proj + 0x0C) + 1);
	cc_wr_be32(g_proj2 + 0x10, (uint32_t)(n + 16 - CC_X36G_HEADER));
	x36g_fix_crc(g_proj2, n + 16);
	EXPECT(cc_project_decode(g_proj2, n + 16, &g_song2) == CC_PROJECT_OK && songs_equal(&g_song, &g_song2));
	// Specific failures leave the song untouched.
	memcpy(&g_song_sentinel, &g_song2, sizeof g_song2);
	memcpy(g_proj2, g_proj, n);
	g_proj2[n - 3] ^= 0x40;
	EXPECT(cc_project_decode(g_proj2, n, &g_song2) == CC_PROJECT_ERR_CRC);
	memcpy(g_proj2, g_proj, n);
	cc_wr_be16(g_proj2 + 4, 2);
	x36g_fix_crc(g_proj2, n);
	EXPECT(cc_project_decode(g_proj2, n, &g_song2) == CC_PROJECT_ERR_VERSION);
	memcpy(g_proj2, g_proj, n);
	g_proj2[0] = 'Y';
	EXPECT(cc_project_decode(g_proj2, n, &g_song2) == CC_PROJECT_ERR_MAGIC);
	EXPECT(cc_project_decode(g_proj, n - 1, &g_song2) != CC_PROJECT_OK);
	EXPECT(cc_project_decode(g_proj, 10, &g_song2) != CC_PROJECT_OK);
	// BPM out of range (CRC fixed so the value check is what fails). SONG is the first chunk.
	memcpy(g_proj2, g_proj, n);
	EXPECT(cc_rd_be32(g_proj2 + CC_X36G_HEADER) == CC_FOURCC('S', 'O', 'N', 'G'));
	cc_wr_be32(g_proj2 + CC_X36G_HEADER + 8 + 32, 0x7FC00000u); // NaN
	x36g_fix_crc(g_proj2, n);
	EXPECT(cc_project_decode(g_proj2, n, &g_song2) == CC_PROJECT_ERR_VALUE);
	EXPECT(!memcmp(&g_song_sentinel, &g_song2, sizeof g_song2));
	// Fuzz: random byte damage with a valid CRC, and random truncation. Never crashes, never
	// half-writes the song, and never accepts a song that fails validation.
	uint32_t accepted = 0;
	const unsigned long heap0 = cc_test_heap_calls();
	for (uint32_t it = 0; it < 3000; it++) {
		memcpy(g_proj2, g_proj, n);
		size_t len = n;
		const uint32_t flips = 1 + rnd() % 6;
		for (uint32_t k = 0; k < flips; k++)
			g_proj2[CC_X36G_HEADER + rnd() % (n - CC_X36G_HEADER)] ^= (uint8_t)(1u << (rnd() % 8));
		if (it % 5 == 0) {
			len = CC_X36G_HEADER + rnd() % (n - CC_X36G_HEADER);
			cc_wr_be32(g_proj2 + 0x10, (uint32_t)(len - CC_X36G_HEADER));
		}
		x36g_fix_crc(g_proj2, len);
		memcpy(&g_song_sentinel, &g_song2, sizeof g_song2);
		const cc_project_result_t r = cc_project_decode(g_proj2, len, &g_song2);
		if (r == CC_PROJECT_OK) {
			accepted++;
			EXPECT(g_song2.bpm >= 40.0f && g_song2.bpm <= 300.0f && g_song2.chain_length <= CC_CHAIN_MAX &&
				g_song2.current_pattern < CC_PATTERN_SLOTS);
		} else if (memcmp(&g_song_sentinel, &g_song2, sizeof g_song2)) {
			EXPECT(!"failed decode modified the song");
			break;
		}
	}
	EXPECT(cc_test_heap_calls() == heap0);
	fprintf(stderr, "  project fuzz: %u of 3000 damaged files still valid (in-range edits)\n", (unsigned)accepted);
	EXPECT(cc_project_result_name(CC_PROJECT_ERR_CRC)[0] != 0);
	EXPECT(cc_project_device_count() == 5);
	char dir[CC_PATH_MAX];
	cc_project_device_dir(0, dir, sizeof dir);
	EXPECT(!strcmp(dir, "hdd:\\Projects"));
}

static void test_project_files(void)
{
	make_test_song(&g_song);
	char path[CC_PATH_MAX];
	EXPECT(cc_project_save(&g_song, "usb0:\\Projects", "My: Song?", false, NULL, path, sizeof path) == CC_PROJECT_OK);
	EXPECT(cc_str_iprefix(path, "usb0:\\Projects\\") && cc_path_has_ext(path, ".x360g") && !strchr(path + 6, ':') &&
		!strchr(path, '?'));
	EXPECT(cc_vfs_exists(path));
	char part[CC_PATH_MAX];
	CC_FMT(part, sizeof part, "%s.part", path);
	EXPECT(!cc_vfs_exists(part));
	EXPECT(cc_project_load(path, &g_song2, false) == CC_PROJECT_OK && songs_equal(&g_song, &g_song2));
	EXPECT(cc_project_load("usb0:\\Projects\\missing.x360g", &g_song2, false) == CC_PROJECT_ERR_IO);
	// Bundle: the slot-3 sample travels inside the file.
	static int16_t pcm[2 * 3000];
	for (int i = 0; i < 6000; i++)
		pcm[i] = (int16_t)(i * 7 - 20000);
	EXPECT(cc_slot_install(3, pcm, 3000, 2, 44100, 60) != NULL);
	EXPECT(cc_project_save(&g_song, "hdd:\\Projects", "bundle", true, cc_slot_table(), path, sizeof path) == CC_PROJECT_OK);
	EXPECT(cc_path_has_ext(path, ".x360gb"));
	size_t blen = 0;
	EXPECT(cc_vfs_read_all(path, g_big, sizeof g_big, &blen) && blen > 12000);
	EXPECT(cc_rd_be32(g_big + 8) & CC_X36G_FLAG_BUNDLE);
	cc_slot_clear(3);
	EXPECT(cc_slot_get(3) == NULL);
	EXPECT(cc_project_load(path, &g_song2, true) == CC_PROJECT_OK && songs_equal(&g_song, &g_song2));
	const cc_sample_t *s = cc_slot_get(3);
	EXPECT(s && s->frames == 3000 && s->channels == 2 && s->rate == 44100 && !memcmp(s->data, pcm, sizeof pcm));
	// A damaged bundle installs nothing.
	cc_slot_clear(3);
	g_big[blen - 5] ^= 1;
	EXPECT(cc_vfs_write_atomic("hdd:\\Projects\\bad.x360gb", g_big, blen));
	EXPECT(cc_project_load("hdd:\\Projects\\bad.x360gb", &g_song2, true) == CC_PROJECT_ERR_CRC && cc_slot_get(3) == NULL);
	// Quick save (Quick Menu).
	char q[CC_PATH_MAX];
	EXPECT(cc_project_quick_save(&g_song, q, sizeof q) && cc_str_iprefix(q, "game:\\Projects\\") && cc_vfs_exists(q));
	EXPECT(cc_project_load(q, &g_song2, false) == CC_PROJECT_OK && songs_equal(&g_song, &g_song2));
}

// --- Offline bounce ----------------------------------------------------------------------------------
static cc_engine_t g_ref_engine;
static int16_t g_ref_master[2 * 1024];
static float g_ref_stem[2 * 1024];

static void test_bounce(void)
{
	cc_song_init_default(&g_song);
	cc_str_copy(g_song.name, sizeof g_song.name, "Bounce Test");
	g_song.chain_length = 2;
	g_song.chain[0].bars = 1;
	g_song.chain[1].bars = 1;
	const uint64_t chain = cc_bounce_chain_frames(&g_song);
	const uint32_t milli = (uint32_t)lrintf(g_song.bpm * 1000.0f);
	EXPECT(chain == (2ull * 4 * 48000 * 60000 + milli - 1) / milli);
	const uint64_t total = cc_bounce_total_frames(&g_song, 0.5f);
	EXPECT(total == chain + 24000);
	cc_bounce_opts_t o;
	cc_bounce_default_opts(&o, &g_song);
	EXPECT(o.bits == 16 && o.stems && !strcmp(o.dir, "hdd:\\Bounces"));
	o.tail_seconds = 0.5f;
	static cc_bounce_status_t st;
	const unsigned long heap0 = cc_test_heap_calls();
	EXPECT(cc_bounce_run(&g_song, &o, NULL, NULL, &st));
	EXPECT(cc_test_heap_calls() == heap0);
	EXPECT(st.state == CC_BOUNCE_DONE && st.frames_done == total && strstr(st.master_path, "Bounce Test_MASTER.wav"));
	size_t len = 0;
	EXPECT(cc_vfs_read_all(st.master_path, g_big, sizeof g_big, &len) && len == 44 + total * 4);
	cc_wav_info_t wi;
	EXPECT(cc_wav_parse(g_big, len, len, &wi) && wi.rate == 48000 && wi.channels == 2 && wi.bits == 16 && wi.frames == total);
	// Reference: the same engine, the same block split (stop exactly at the chain's end).
	cc_engine_init(&g_ref_engine);
	cc_engine_play(&g_ref_engine, CC_PLAY_SONG, 0);
	uint64_t done = 0, mism = 0, nonzero = 0;
	bool stopped = false;
	while (done < total) {
		if (!stopped && done >= chain) {
			cc_engine_stop(&g_ref_engine);
			stopped = true;
		}
		uint64_t n = total - done < 1024 ? total - done : 1024;
		if (!stopped && done + n > chain)
			n = chain - done;
		cc_engine_render(&g_ref_engine, &g_song, (uint32_t)n, g_ref_master, NULL);
		for (uint32_t i = 0; i < 2 * n; i++) {
			const int16_t v = (int16_t)cc_rd_le16(g_big + 44 + 2 * (2 * done + i));
			mism += v != g_ref_master[i];
			nonzero += v != 0;
		}
		done += n;
	}
	EXPECT(mism == 0 && nonzero > total / 4);
	// Stems: eight files, same length; the kick stem carries signal.
	static const char *const names[8] = { "KICK", "SNARE", "CLAP", "CHAT", "OHAT", "BASS", "CHORD", "LEAD" };
	for (uint32_t t = 0; t < 8; t++) {
		char p[CC_PATH_MAX];
		CC_FMT(p, sizeof p, "hdd:\\Bounces\\Bounce Test_%02u_%s.wav", (unsigned)(t + 1), names[t]);
		uint64_t bytes = 0;
		EXPECT(cc_vfs_stat(p, &bytes, NULL) && bytes == 44 + total * 4);
	}
	EXPECT(cc_vfs_read_all("hdd:\\Bounces\\Bounce Test_01_KICK.wav", g_big, sizeof g_big, &len));
	uint64_t kick = 0;
	for (uint64_t i = 0; i < total * 2; i++)
		kick += cc_rd_le16(g_big + 44 + 2 * i) != 0;
	EXPECT(kick > 1000);
	(void)g_ref_stem;
	// 24-bit master only.
	o.bits = 24;
	o.stems = false;
	cc_str_copy(o.name, sizeof o.name, "b24");
	EXPECT(cc_bounce_run(&g_song, &o, NULL, NULL, &st));
	EXPECT(cc_vfs_read_all("hdd:\\Bounces\\b24_MASTER.wav", g_big, sizeof g_big, &len) && len == 44 + total * 6);
	EXPECT(cc_wav_parse(g_big, len, len, &wi) && wi.bits == 24 && wi.frames == total);
	EXPECT(!cc_vfs_exists("hdd:\\Bounces\\b24_01_KICK.wav"));
	// Cancelled: nothing left behind.
	bool cancel = true;
	cc_str_copy(o.name, sizeof o.name, "gone");
	EXPECT(!cc_bounce_run(&g_song, &o, NULL, &cancel, &st) && st.state == CC_BOUNCE_CANCELLED);
	EXPECT(!cc_vfs_exists("hdd:\\Bounces\\gone_MASTER.wav") && !cc_vfs_exists("hdd:\\Bounces\\gone_MASTER.wav.part"));
}

// --- Ripper -----------------------------------------------------------------------------------------
typedef struct {
	cc_cd_toc_t toc;
	uint32_t reads;
} sim_cd_t;

static bool sim_available(const cc_optical_backend_t *self, char *reason, size_t n)
{
	(void)self;
	cc_str_copy(reason, n, "");
	return true;
}

static bool sim_toc(const cc_optical_backend_t *self, cc_cd_toc_t *toc)
{
	*toc = ((const sim_cd_t *)self->context)->toc;
	return true;
}

static bool sim_read(const cc_optical_backend_t *self, uint32_t lba, uint32_t sectors, uint8_t *buf)
{
	((sim_cd_t *)self->context)->reads++;
	for (uint32_t s = 0; s < sectors; s++)
		for (uint32_t i = 0; i < CC_CD_SECTOR; i++)
			buf[(size_t)s * CC_CD_SECTOR + i] = (uint8_t)(lba + s + i);
	return true;
}

static cc_rip_request_t g_req;
static cc_rip_control_t g_ctl;
static cc_rip_status_t g_rst;
static void rip_job(void *ctx)
{
	(void)ctx;
	cc_rip_copy_run(&g_req, &g_ctl, &g_rst);
}

static void test_ripper(void)
{
	// MMC command blocks.
	uint8_t cdb[12];
	cc_mmc_cdb_read_toc(cdb, 804);
	EXPECT(cdb[0] == 0x43 && cdb[7] == 0x03 && cdb[8] == 0x24);
	cc_mmc_cdb_read_cd(cdb, 0x01020304, 0x050607);
	EXPECT(cdb[0] == 0xBE && cdb[1] == 0x04 && cdb[2] == 1 && cdb[3] == 2 && cdb[4] == 3 && cdb[5] == 4 && cdb[6] == 5 &&
		cdb[7] == 6 && cdb[8] == 7 && cdb[9] == 0x10);
	static const uint8_t toc_resp[4 + 3 * 8] = {
		0, 26, 1, 2,
		0, 0x10, 1, 0, 0, 0, 0, 0,
		0, 0x14, 2, 0, 0, 0, 0x03, 0xE8,
		0, 0x10, 0xAA, 0, 0, 0, 0x13, 0x88,
	};
	static cc_cd_toc_t toc;
	EXPECT(cc_mmc_parse_toc(toc_resp, sizeof toc_resp, &toc) && toc.count == 2 && toc.leadout_lba == 5000);
	EXPECT(toc.tracks[0].audio && toc.tracks[0].sectors == 1000 && !toc.tracks[1].audio && toc.tracks[1].sectors == 4000);
	EXPECT(!cc_mmc_parse_toc(toc_resp, 6, &toc));
	char t[16];
	const cc_cd_track_t tr = { 1, true, 0, 75 * 134 };
	cc_cd_track_time(&tr, t, sizeof t);
	EXPECT(!strcmp(t, "2:14"));
	// The console's drive through xsdk: honest refusal.
	char reason[160];
	const cc_optical_backend_t *in = cc_optical_internal();
	EXPECT(!in->available(in, reason, sizeof reason) && strstr(reason, "unsupported by xsdk"));
	// Disc probes.
	static cc_disc_info_t di;
	EXPECT(cc_disc_probe("hdd:\\Games\\Halo3", &di) && di.kind == CC_DISC_X360 && di.title_id == 0x4D5307E6);
	EXPECT(cc_disc_probe("hdd:\\Games\\OG\\HaloCE", &di) && di.kind == CC_DISC_XBOX && !strcmp(di.label, "Halo: Combat Evolved"));
	EXPECT(cc_disc_probe("dvd:\\Movies\\Concert", &di) && di.kind == CC_DISC_DVD_VIDEO && di.entry_count == 1);
	EXPECT(!cc_disc_probe("usb2:", &di) && di.kind == CC_DISC_NONE && strstr(di.reason, "CD-DA"));
	// File-level copy of a title folder.
	memset(&g_req, 0, sizeof g_req);
	cc_str_copy(g_req.source, sizeof g_req.source, "hdd:\\Games\\Halo3");
	cc_str_copy(g_req.dest_root, sizeof g_req.dest_root, CC_RIP_DEFAULT_DEST);
	cc_str_copy(g_req.title, sizeof g_req.title, "Halo 3");
	cc_str_copy(g_req.kind_name, sizeof g_req.kind_name, "Xbox 360 Disc");
	memset(&g_ctl, 0, sizeof g_ctl);
	const unsigned long heap0 = cc_test_heap_calls();
	EXPECT(cc_rip_copy_run(&g_req, &g_ctl, &g_rst));
	EXPECT(cc_test_heap_calls() == heap0);
	EXPECT(g_rst.state == CC_RIP_DONE && g_rst.files_done == g_rst.files_total && g_rst.files_total == 6 &&
		g_rst.bytes_done == g_rst.bytes_total && !strcmp(g_rst.title, "Halo 3 [Xbox 360 Disc]") && (g_rst.seq & 1) == 0);
	size_t a = 0, b = 0;
	EXPECT(cc_vfs_read_all("hdd:\\Games\\Halo3\\Media\\Audio\\bgm.xwb", g_big, 1 << 20, &a));
	EXPECT(cc_vfs_read_all("hdd:\\Samples\\Ripped\\Halo 3\\Media\\Audio\\bgm.xwb", g_big + (1 << 20), 1 << 20, &b));
	EXPECT(a == b && a > 0 && !memcmp(g_big, g_big + (1 << 20), a));
	// Pause / resume / cancel on a worker thread, throttled so the test can watch it.
	for (uint32_t i = 0; i < (4u << 20); i++)
		g_big[i] = (uint8_t)(i * 31u);
	EXPECT(put_file("hdd:\\BigSrc\\big.bin", g_big, 4u << 20));
	cc_str_copy(g_req.source, sizeof g_req.source, "hdd:\\BigSrc");
	cc_str_copy(g_req.title, sizeof g_req.title, "Big");
	g_req.kind_name[0] = 0;
	g_req.chunk_bytes = 64 * 1024;
	g_req.throttle_ms = 4;
	memset(&g_ctl, 0, sizeof g_ctl);
	static cc_worker_t w;
	EXPECT(cc_worker_start(&w, "rip-test"));
	EXPECT(cc_worker_submit(&w, rip_job, NULL));
	cc_thread_sleep_ms(40);
	__atomic_store_n(&g_ctl.pause, true, __ATOMIC_RELEASE);
	cc_thread_sleep_ms(40);
	const uint64_t p1 = __atomic_load_n(&g_rst.bytes_done, __ATOMIC_ACQUIRE);
	cc_thread_sleep_ms(80);
	const uint64_t p2 = __atomic_load_n(&g_rst.bytes_done, __ATOMIC_ACQUIRE);
	EXPECT(p1 > 0 && p1 == p2 && p1 < (4u << 20) && __atomic_load_n(&g_rst.state, __ATOMIC_ACQUIRE) == CC_RIP_PAUSED);
	__atomic_store_n(&g_ctl.pause, false, __ATOMIC_RELEASE);
	cc_thread_sleep_ms(40);
	EXPECT(__atomic_load_n(&g_rst.bytes_done, __ATOMIC_ACQUIRE) > p2);
	__atomic_store_n(&g_ctl.cancel, true, __ATOMIC_RELEASE);
	EXPECT(cc_worker_wait_idle(&w, 2000));
	EXPECT(g_rst.state == CC_RIP_CANCELLED && g_rst.bytes_done < (4u << 20));
	EXPECT(!cc_vfs_exists("hdd:\\Samples\\Ripped\\Big\\big.bin") && !cc_vfs_exists("hdd:\\Samples\\Ripped\\Big\\big.bin.part"));
	// Full speed this time: completes with the speed and ETA fields sane.
	g_req.throttle_ms = 0;
	memset(&g_ctl, 0, sizeof g_ctl);
	EXPECT(cc_worker_submit(&w, rip_job, NULL) && cc_worker_wait_idle(&w, 5000));
	EXPECT(g_rst.state == CC_RIP_DONE && g_rst.bytes_done == (4u << 20) && g_rst.eta_s == 0);
	EXPECT(cc_vfs_read_all("hdd:\\Samples\\Ripped\\Big\\big.bin", g_big + (4u << 20), 4u << 20, &a) && a == (4u << 20) &&
		!memcmp(g_big, g_big + (4u << 20), a));
	cc_worker_stop(&w);
	// Audio CD through a simulated optical backend (what a working transport plugs into).
	static sim_cd_t sim;
	memset(&sim, 0, sizeof sim);
	sim.toc.first = 1;
	sim.toc.last = 3;
	sim.toc.count = 3;
	sim.toc.tracks[0] = (cc_cd_track_t){ 1, true, 0, 75 };
	sim.toc.tracks[1] = (cc_cd_track_t){ 2, false, 75, 10 };
	sim.toc.tracks[2] = (cc_cd_track_t){ 3, true, 85, 30 };
	sim.toc.leadout_lba = 115;
	const cc_optical_backend_t ob = { "sim", sim_available, sim_toc, sim_read, &sim };
	memset(&g_req, 0, sizeof g_req);
	cc_str_copy(g_req.dest_root, sizeof g_req.dest_root, CC_RIP_DEFAULT_DEST);
	cc_str_copy(g_req.title, sizeof g_req.title, "Test CD");
	g_req.optical = &ob;
	memset(&g_ctl, 0, sizeof g_ctl);
	EXPECT(cc_rip_cd_run(&g_req, &g_ctl, &g_rst) && g_rst.state == CC_RIP_DONE && g_rst.files_total == 2);
	EXPECT(cc_vfs_read_all("hdd:\\Samples\\Ripped\\Test CD\\Track 01.wav", g_big, sizeof g_big, &a) && a == 44 + 75 * 2352);
	cc_wav_info_t wi;
	EXPECT(cc_wav_parse(g_big, a, a, &wi) && wi.rate == 44100 && wi.channels == 2 && wi.frames == 75 * 588);
	EXPECT(g_big[44] == 0 && g_big[45] == 1 && g_big[44 + 2352] == 1);
	EXPECT(!cc_vfs_exists("hdd:\\Samples\\Ripped\\Test CD\\Track 02.wav"));
	uint64_t sz = 0;
	EXPECT(cc_vfs_stat("hdd:\\Samples\\Ripped\\Test CD\\Track 03.wav", &sz, NULL) && sz == 44 + 30 * 2352);
	// Track mask: only the third track.
	cc_vfs_remove("hdd:\\Samples\\Ripped\\Test CD\\Track 01.wav");
	g_req.cd_track_mask = 1u << 2;
	EXPECT(cc_rip_cd_run(&g_req, &g_ctl, &g_rst) && g_rst.files_total == 1);
	EXPECT(!cc_vfs_exists("hdd:\\Samples\\Ripped\\Test CD\\Track 01.wav"));
	// The internal backend refuses with its reason.
	g_req.optical = in;
	EXPECT(!cc_rip_cd_run(&g_req, &g_ctl, &g_rst) && g_rst.state == CC_RIP_FAILED && strstr(g_rst.message, "xsdk"));
}

// --- Movie sampler ------------------------------------------------------------------------------------
static size_t vob_pack_header(uint8_t *p)
{
	static const uint8_t ph[14] = { 0, 0, 1, 0xBA, 0x44, 0, 4, 0, 4, 1, 1, 0x89, 0xC3, 0xF8 };
	memcpy(p, ph, 14);
	return 14;
}

// One 2048-byte pack: LPCM (substream 0xA0, 48 kHz stereo 16-bit) or AC-3 (0x80) or video.
static size_t vob_pack(uint8_t *p, int kind, const uint8_t *data, size_t *data_left)
{
	size_t n = vob_pack_header(p);
	const uint16_t pes_len = 2048 - 14 - 6;
	p[n++] = 0;
	p[n++] = 0;
	p[n++] = 1;
	p[n++] = kind == 2 ? 0xE0 : 0xBD;
	cc_wr_be16(p + n, pes_len);
	n += 2;
	p[n++] = 0x81;
	p[n++] = 0x80;
	p[n++] = 5;
	static const uint8_t pts[5] = { 0x21, 0, 1, 0, 1 };
	memcpy(p + n, pts, 5);
	n += 5;
	if (kind == 2) {
		memset(p + n, 0x55, 2048 - n);
		return 2048;
	}
	p[n++] = kind == 0 ? 0xA0 : 0x80;
	p[n++] = 1;    // frames
	p[n++] = 0;    // first access unit
	p[n++] = 4;
	if (kind == 0) {
		p[n++] = 0;    // emphasis/mute/frame
		p[n++] = 0x01; // 16-bit, 48 kHz, 2 channels
		p[n++] = 0x80; // dynamic range
	}
	const size_t room = 2048 - n;
	const size_t take = data && *data_left < room ? *data_left : room;
	if (data) {
		memcpy(p + n, data, take);
		*data_left -= take;
	}
	if (take < room)
		memset(p + n + take, 0, room - take);
	return 2048;
}

static int16_t g_movie_pcm[2 * 48000 * 2];

static void test_movie(void)
{
	// 40 packs of LPCM (2013 data bytes each: frames straddle packets) with video packs between.
	enum { PACKS = 40 };
	static uint8_t lp[PACKS * 2013];
	const uint32_t frames = sizeof lp / 4;
	for (uint32_t i = 0; i < frames; i++) {
		cc_wr_be16(lp + 4 * i, (uint16_t)(int16_t)(i * 3));
		cc_wr_be16(lp + 4 * i + 2, (uint16_t)(int16_t)(-(int32_t)i));
	}
	size_t left = sizeof lp, len = 0;
	for (uint32_t k = 0; k < PACKS; k++) {
		len += vob_pack(g_big + len, 0, lp + (sizeof lp - left), &left);
		if (k % 3 == 0)
			len += vob_pack(g_big + len, 2, NULL, NULL);
	}
	EXPECT(left == 0);
	cc_ps_info_t pi;
	EXPECT(cc_ps_probe(g_big, len, &pi) && pi.lpcm && pi.channels == 2 && pi.rate == 48000 && pi.bits == 16 && pi.video &&
		!pi.ac3 && pi.packs == PACKS + (PACKS + 2) / 3);
	EXPECT(put_file("dvd:\\Movies\\Concert\\VIDEO_TS\\VTS_01_1.VOB", g_big, len));
	static cc_movie_t m;
	cc_movie_init(&m, g_movie_pcm, sizeof g_movie_pcm / 2);
	EXPECT(cc_movie_load_vob(&m, "dvd:\\Movies\\Concert\\VIDEO_TS\\VTS_01_1.VOB", 0.0f));
	EXPECT(m.frames == frames && m.channels == 2 && m.rate == 48000 && !strcmp(m.name, "VTS_01_1.VOB"));
	uint32_t bad = 0;
	for (uint32_t i = 0; i < m.frames; i++)
		bad += m.pcm[2 * i] != (int16_t)(i * 3) || m.pcm[2 * i + 1] != (int16_t)(-(int32_t)i);
	EXPECT(bad == 0);
	EXPECT(cc_movie_load_vob(&m, "dvd:\\Movies\\Concert\\VIDEO_TS\\VTS_01_1.VOB", 0.1f));
	EXPECT(m.frames == frames - 4800 && m.pcm[0] == (int16_t)(4800 * 3));
	// AC-3 only: an honest message.
	len = 0;
	for (uint32_t k = 0; k < 4; k++)
		len += vob_pack(g_big + len, 1, NULL, NULL);
	EXPECT(put_file("dvd:\\Movies\\ac3.vob", g_big, len));
	EXPECT(!cc_movie_load_vob(&m, "dvd:\\Movies\\ac3.vob", 0.0f) && strstr(m.message, "AC-3") && m.frames == 0);
	EXPECT(!cc_movie_load_vob(&m, "dvd:\\Movies\\none.vob", 0.0f));
	// Scrub engine on a mono ramp.
	static int16_t ramp[96000];
	for (uint32_t i = 0; i < 96000; i++)
		ramp[i] = (int16_t)(i / 4);
	EXPECT(cc_movie_set_pcm(&m, ramp, 96000, 1, 48000, "ramp"));
	static int16_t out[2 * 4800];
	const unsigned long heap0 = cc_test_heap_calls();
	cc_movie_render(&m, out, 4800, 48000);
	EXPECT(m.pos == 0.0 && out[0] == 0); // stopped
	cc_movie_set_playing(&m, true);
	for (int k = 0; k < 4; k++)
		cc_movie_render(&m, out, 4800, 48000);
	EXPECT(fabsf(m.speed - 1.0f) < 0.01f && m.pos > 15000 && m.pos < 19200 && out[0] == out[1]);
	cc_movie_triggers(&m, 0.0f, 1.0f);
	EXPECT(m.target == CC_MOVIE_MAX_SPEED);
	cc_movie_triggers(&m, 1.0f, 0.0f);
	EXPECT(m.target == -CC_MOVIE_MAX_SPEED);
	cc_movie_triggers(&m, 0.5f, 0.5f);
	EXPECT(m.target == 1.0f);
	cc_movie_triggers(&m, 0.0f, 0.04f);
	EXPECT(m.target == 1.0f); // dead zone
	cc_movie_triggers(&m, 0.0f, 0.525f);
	EXPECT(fabsf(m.target - 0.25f * CC_MOVIE_MAX_SPEED) < 0.01f);
	cc_movie_triggers(&m, 1.0f, 0.0f); // full reverse until it hits the start
	for (int k = 0; k < 20; k++)
		cc_movie_render(&m, out, 4800, 48000);
	EXPECT(m.pos == 0.0 && m.speed == 0.0f);
	EXPECT(cc_test_heap_calls() == heap0);
	cc_movie_seek(&m, 1.0f);
	EXPECT(m.pos == 48000.0);
	cc_movie_step(&m, 1);
	EXPECT(fabs(m.pos - (48000.0 + 48000.0 / 29.97)) < 0.01);
	cc_movie_step(&m, -100000);
	EXPECT(m.pos == 0.0);
	cc_movie_seek(&m, 99.0f);
	EXPECT(m.pos == 95999.0);
	// IN / OUT and bounce (forward and reversed).
	cc_movie_seek(&m, 0.5f);
	cc_movie_mark_in(&m);
	cc_movie_seek(&m, 0.75f);
	cc_movie_mark_out(&m);
	EXPECT(m.in == 24000 && m.out == 36000);
	EXPECT(cc_movie_bounce(&m, 20));
	const cc_sample_t *s = cc_slot_get(20);
	EXPECT(s && s->frames == 12000 && s->channels == 1 && s->data[0] == 6000 && s->data[11999] == (int16_t)(35999 / 4));
	m.in = 36000;
	m.out = 24000;
	EXPECT(cc_movie_bounce(&m, 21));
	s = cc_slot_get(21);
	EXPECT(s && s->frames == 12000 && s->data[0] == (int16_t)(35999 / 4) && s->data[11999] == 6000);
	m.out = 36000;
	EXPECT(!cc_movie_bounce(&m, 22)); // empty slice
	cc_slot_clear(20);
	cc_slot_clear(21);
}

// --- Media Vault --------------------------------------------------------------------------------------
static int32_t vault_find(cc_vault_cat_t cat, const char *title)
{
	for (uint32_t i = 0; i < cc_vault_count(cat); i++)
		if (!strcmp(cc_vault_get(cat, i)->title, title))
			return (int32_t)i;
	return -1;
}

static int32_t vault_find_path(cc_vault_cat_t cat, const char *path)
{
	for (uint32_t i = 0; i < cc_vault_count(cat); i++)
		if (!strcmp(cc_vault_get(cat, i)->path, path))
			return (int32_t)i;
	return -1;
}

static void test_vault(void)
{
	cc_scan_config_t cfg;
	cc_scan_config_default(&cfg);
	EXPECT(cc_scan_run(&cfg, &g_ix, NULL, NULL));
	cc_vault_build(&g_ix);
	// By now the tree also holds the ripper's copy of Halo 3 (badged RIPPED) and the bounce folder
	// (two or more WAVs: an album in CDS).
	EXPECT(cc_vault_count(CC_VAULT_GAMES) == 4 && cc_vault_count(CC_VAULT_HOMEBREW) == 2 && cc_vault_count(CC_VAULT_CDS) == 2 &&
		cc_vault_count(CC_VAULT_DVDS) == 1);
	EXPECT(!strcmp(cc_vault_cat_name(CC_VAULT_GAMES), "GAMES"));
	for (uint32_t i = 1; i < cc_vault_count(CC_VAULT_GAMES); i++)
		EXPECT(strcasecmp(cc_vault_get(CC_VAULT_GAMES, i - 1)->title, cc_vault_get(CC_VAULT_GAMES, i)->title) <= 0);
	const int32_t rip = vault_find_path(CC_VAULT_GAMES, "hdd:\\Samples\\Ripped\\Halo 3");
	EXPECT(rip >= 0 && !strcmp(cc_vault_get(CC_VAULT_GAMES, (uint32_t)rip)->badge, "RIPPED"));
	const int32_t h3 = vault_find_path(CC_VAULT_GAMES, "hdd:\\Games\\Halo3"), ce = vault_find(CC_VAULT_GAMES, "Halo: Combat Evolved");
	const int32_t god = vault_find(CC_VAULT_GAMES, "Halo 3 GOD Edition");
	EXPECT(h3 >= 0 && ce >= 0 && god >= 0);
	if (h3 < 0 || ce < 0 || god < 0)
		return;
	const cc_vault_entry_t *e = cc_vault_get(CC_VAULT_GAMES, (uint32_t)h3);
	EXPECT(e->year == 2007 && e->has_cover && !e->og && !strcmp(e->kind, "X360 Disc Rip") && e->art_color != 0);
	const cc_vault_entry_t *og = cc_vault_get(CC_VAULT_GAMES, (uint32_t)ce);
	EXPECT(og->og && !strcmp(og->badge, "XBOX 1") && !strcmp(og->kind, "OG Xbox (.xbe)"));
	const cc_vault_entry_t *g = cc_vault_get(CC_VAULT_GAMES, (uint32_t)god);
	EXPECT(!strcmp(g->kind, "X360 GOD"));
	char p[CC_PATH_MAX], msg[128];
	cc_vault_meta_folder(g, p, sizeof p);
	EXPECT(!strcmp(p, "hdd:\\Content\\0000000000000000\\4D5307E6"));
	cc_vault_cover_path(e, p, sizeof p);
	EXPECT(!strcmp(p, "hdd:\\Games\\Halo3\\cover.jpg"));
	const int32_t ali = vault_find(CC_VAULT_CDS, "Lofi Album");
	const cc_vault_entry_t *al = ali >= 0 ? cc_vault_get(CC_VAULT_CDS, (uint32_t)ali) : NULL;
	EXPECT(al && !strcmp(al->title, "Lofi Album") && !strcmp(al->artist, "DJ") && al->year == 1999);
	// Launch: xex titles and homebrew resolve a path; GOD / OG Xbox explain why not.
	EXPECT(cc_vault_launch_path(e, p, sizeof p) && !strcmp(p, "hdd:\\Games\\Halo3\\default.xex"));
	EXPECT(!cc_vault_launch(CC_VAULT_GAMES, (uint32_t)h3, msg, sizeof msg) && strstr(msg, "Would launch") &&
		strstr(msg, "default.xex"));
	EXPECT(!cc_vault_launch(CC_VAULT_GAMES, (uint32_t)god, msg, sizeof msg) && strstr(msg, "GOD"));
	EXPECT(!cc_vault_launch(CC_VAULT_GAMES, (uint32_t)ce, msg, sizeof msg) && strstr(msg, "OG Xbox"));
	EXPECT(!cc_vault_launch(CC_VAULT_GAMES, 999, msg, sizeof msg));
	bool tool = false;
	for (uint32_t i = 0; i < cc_vault_count(CC_VAULT_HOMEBREW); i++) {
		cc_vault_launch_path(cc_vault_get(CC_VAULT_HOMEBREW, i), p, sizeof p);
		tool |= !strcmp(p, "usb0:\\Apps\\tool.xex");
	}
	EXPECT(tool);
	// Override: merged into meta.json (the other fields survive) and the entry refreshes.
	const uint32_t gen = cc_vault_generation();
	cc_meta_t mo;
	memset(&mo, 0, sizeof mo);
	cc_str_copy(mo.notes, sizeof mo.notes, "Ripped for the arrangement");
	mo.has_notes = true;
	mo.year = 2010;
	mo.has_year = true;
	EXPECT(cc_vault_override(CC_VAULT_GAMES, (uint32_t)h3, &mo));
	EXPECT(cc_vault_generation() != gen && cc_vault_get(CC_VAULT_GAMES, (uint32_t)h3)->year == 2010);
	size_t n = 0;
	EXPECT(cc_vfs_read_all("hdd:\\Games\\Halo3\\meta.json", g_big, 8192, &n));
	cc_meta_t back;
	EXPECT(cc_meta_parse((const char *)g_big, n, &back) && back.year == 2010 && !strcmp(back.title, "Halo 3") &&
		!strcmp(back.notes, "Ripped for the arrangement"));
	EXPECT(!cc_vault_override(CC_VAULT_GAMES, 999, &mo));
	// GOD override writes into the TitleID folder.
	memset(&mo, 0, sizeof mo);
	cc_str_copy(mo.title, sizeof mo.title, "Halo 3 (GOD)");
	mo.has_title = true;
	EXPECT(cc_vault_override(CC_VAULT_GAMES, (uint32_t)god, &mo));
	EXPECT(cc_vfs_exists("hdd:\\Content\\0000000000000000\\4D5307E6\\meta.json"));
}

// --- UI provider (storage.c) ---------------------------------------------------------------------------
static bool tick_until(bool (*done)(void), uint32_t timeout_ms)
{
	for (uint32_t t = 0; t < timeout_ms; t += 5) {
		cc_storage_tick();
		if (done())
			return true;
		cc_thread_sleep_ms(5);
	}
	cc_storage_tick();
	return done();
}

static bool scan_done(void)
{
	return !cc_browser_busy() && cc_browser_index()->count > 0 && cc_storage_game_total() > 0;
}

static bool crate_idle(void)
{
	return !cc_crate_busy();
}

static bool disc_done(void)
{
	return cc_ripper_disc_ready();
}


// --- Non-blocking log ring (core/cc_log.c) ----------------------------------------------------------
static volatile uint32_t g_log_lines, g_log_drop_lines, g_log_bad;

static void log_count_sink(const char *line)
{
	if (strstr(line, "dropped (log ring full)"))
		__atomic_fetch_add(&g_log_drop_lines, 1u, __ATOMIC_RELAXED);
	else if (!strncmp(line, "[INF] logtest: line ", 20))
		__atomic_fetch_add(&g_log_lines, 1u, __ATOMIC_RELAXED);
	else if (strstr(line, "logtest"))
		__atomic_fetch_add(&g_log_bad, 1u, __ATOMIC_RELAXED);
}

static uint32_t log_spam_thread(void *ctx)
{
	const uint32_t id = (uint32_t)(uintptr_t)ctx;
	for (uint32_t i = 0; i < 300; i++) {
		CC_LOGI("logtest", "line %u from %u", (unsigned)i, (unsigned)id);
		if ((i & 31) == 0)
			cc_thread_sleep_ms(1);
	}
	return 0;
}

static void test_log_ring(void)
{
	const bool was_async = cc_log_async();
	cc_log_set_sink(log_count_sink);
	EXPECT(cc_log_start() && cc_log_async());
	const uint32_t dropped0 = cc_log_dropped();
	g_log_lines = g_log_drop_lines = g_log_bad = 0;
	cc_thread_sleep_ms(50); // the host trampoline frees its start block inside the new thread
	// Producers never touch the heap or block on the sink.
	const unsigned long heap0 = cc_test_heap_calls();
	uint64_t worst = 0;
	for (uint32_t i = 0; i < 100; i++) {
		const uint64_t t0 = cc_time_us();
		CC_LOGI("logtest", "line %u from main", (unsigned)i);
		const uint64_t dt = cc_time_us() - t0;
		worst = dt > worst ? dt : worst;
	}
	EXPECT(cc_test_heap_calls() == heap0);
	EXPECT(worst < 2000); // formatting only (generous for a loaded CI box)
	static cc_thread_t th[3];
	for (uint32_t i = 0; i < 3; i++)
		EXPECT(cc_thread_start(&th[i], "logspam", log_spam_thread, (void *)(uintptr_t)i, CC_HW_THREAD_WORKER,
			CC_PRIORITY_WORKER, 64 * 1024));
	for (uint32_t i = 0; i < 3; i++)
		cc_thread_join(&th[i], 5000);
	cc_log_flush();
	cc_thread_sleep_ms(60);
	cc_log_flush();
	const uint32_t dropped = cc_log_dropped() - dropped0;
	// Every line is written once or counted as dropped; none is garbled or lost silently.
	EXPECT(g_log_lines + dropped == 100 + 3 * 300);
	EXPECT(g_log_bad == 0);
	EXPECT(dropped == 0 || g_log_drop_lines > 0);
	// Stop flushes and switches back to synchronous writes.
	cc_log_stop();
	EXPECT(!cc_log_async());
	const uint32_t before = g_log_lines;
	CC_LOGI("logtest", "line sync");
	EXPECT(g_log_lines == before + 1);
	cc_log_set_sink(NULL);
	if (was_async)
		(void)cc_log_start();
}

static void test_storage_provider(void)
{
	cc_vfs_remove("game:\\crate_index.bin");
	cc_arena_init(&g_arena, "test-sample", g_arena.base, g_arena.size);
	cc_slot_set_installer(test_installer);
	EXPECT(cc_storage_init_with(&g_arena));
	EXPECT(tick_until(scan_done, 5000));
	EXPECT(tick_until(disc_done, 2000));
	EXPECT(cc_storage_game_total() == 4); // + the ripped copy of Halo 3
	EXPECT(cc_vfs_exists("game:\\crate_index.bin")); // the scan result is cached for the next boot
	cc_storage_ui_bind();
	const cc_ui_data_t *d = cc_ui_data();
	EXPECT(d->storage && !strcmp(d->storage, "ALL DRIVES"));
	EXPECT(d->game_count == 4);
	int32_t h3 = -1;
	for (uint32_t i = 0; i < d->game_count; i++) {
		if (!strcmp(d->games[i].title, "Halo 3") && strstr(d->games[i].path, "Games\\Halo3]"))
			h3 = (int32_t)i;
		if (!strcmp(d->games[i].title, "Halo 3 GOD Edition"))
			EXPECT(strstr(d->games[i].path, "(GOD)") != NULL);
		if (!strcmp(d->games[i].title, "Halo: Combat Evolved"))
			EXPECT(strstr(d->games[i].path, "(OG)") != NULL);
	}
	EXPECT(h3 >= 0);
	EXPECT(d->drive && strstr(d->drive, "Dvd") != NULL);
	EXPECT(d->vault_source && d->vault_total >= 3 && d->vault_count >= 3);
	// Crate Digger flow: pick Halo 3, open its .xwb, load the ADPCM entry, assign to the kick.
	EXPECT(h3 >= 0 && cc_storage_select_game((uint32_t)h3));
	EXPECT(tick_until(crate_idle, 3000));
	d = cc_ui_data();
	EXPECT(cc_storage_file_total() == 3 && d->file_count == 3);
	int32_t bgm = -1;
	for (uint32_t i = 0; i < cc_crate_listing()->count; i++)
		if (!strcmp(cc_crate_listing()->files[i].name, "bgm.xwb"))
			bgm = (int32_t)i;
	EXPECT(bgm >= 0 && strstr(d->files[bgm].name, "bgm.xwb [2 tracks]") && d->files[bgm].is_bank);
	EXPECT(cc_storage_activate_file((uint32_t)bgm));
	EXPECT(tick_until(crate_idle, 3000));
	EXPECT(cc_crate_bank()->open && cc_storage_file_total() == 2);
	d = cc_ui_data();
	EXPECT(d->file_count == 2 && strstr(d->files[1].name, "music_loop"));
	EXPECT(cc_storage_activate_file(1));
	EXPECT(tick_until(crate_idle, 3000));
	EXPECT(cc_crate_lab_ready());
	d = cc_ui_data();
	EXPECT(d->sample_rate_khz > 1.0f && d->slice_len_s > 0.0f && d->current && d->current[0]);
	EXPECT(cc_crate_preview());
	EXPECT(tick_until(crate_idle, 3000));
	EXPECT(cc_slot_get(CC_CRATE_PREVIEW_SLOT) != NULL);
	static cc_song_t song;
	cc_song_init_default(&song);
	const int32_t slot = cc_crate_assign(&song, 0);
	EXPECT(tick_until(crate_idle, 3000));
	EXPECT(slot >= 0 && slot < CC_CRATE_PREVIEW_SLOT && song.tracks[0].kit == CC_KIT_USER_WAV &&
		song.tracks[0].sample_slot == (uint8_t)slot && cc_slot_get((uint32_t)slot) != NULL);
	EXPECT(cc_crate_assign(&song, 7) < 0); // melodic tracks don't take samples
	d = cc_ui_data();
	EXPECT(d->samples_loaded >= 2);
	// A path from the vault opens straight in the crate.
	EXPECT(cc_storage_select_path("hdd:\\Music\\Album1"));
	EXPECT(tick_until(crate_idle, 3000) && cc_storage_file_total() == 2);
	// Ripper front end: a folder rip, then cancel-free completion shows up in the extraction card.
	EXPECT(cc_ripper_start_folder("hdd:\\Music\\Album1", "hdd:\\Samples\\Ripped", "Lofi Album", "Audio Folder"));
	cc_rip_status_t rs;
	for (int i = 0; i < 400 && cc_ripper_active(); i++) {
		cc_storage_tick();
		cc_thread_sleep_ms(5);
	}
	cc_ripper_snapshot(&rs);
	EXPECT(rs.state == CC_RIP_DONE && cc_vfs_exists("hdd:\\Samples\\Ripped\\Lofi Album\\01.wav"));
	// The finished rip queues a rescan by itself: the new album shows up without the user asking.
	{
		const uint32_t gen0 = cc_browser_index()->generation;
		bool found = false;
		for (int i = 0; i < 1000 && !found; i++) {
			cc_storage_tick();
			const cc_crate_index_t *ix = cc_browser_index();
			if (ix->generation != gen0 && !cc_browser_busy())
				for (uint32_t k = 0; k < ix->count; k++)
					if (strstr(ix->items[k].path, "Ripped\\Lofi Album"))
						found = true;
			if (!found)
				cc_thread_sleep_ms(5);
		}
		EXPECT(found);
		char what[64];
		cc_browser_scanned_summary(what, sizeof what);
		EXPECT(strstr(what, "HDD1") != NULL && strstr(what, ":") == NULL);
	}
	// The UI strings are rebuilt only when something they show changes, not every frame.
	{
		for (int i = 0; i < 20; i++)
			cc_storage_tick();
		const uint32_t r0 = cc_storage_ui_refresh_count();
		for (int i = 0; i < 50; i++)
			cc_storage_tick();
		EXPECT(cc_storage_ui_refresh_count() == r0);
		cc_storage_games_scroll(1);
		cc_storage_tick();
		EXPECT(cc_storage_ui_refresh_count() == r0 + 1);
		EXPECT(cc_ui_data()->games[0].title && cc_storage_game(1) &&
			!strcmp(cc_ui_data()->games[0].title, cc_storage_game(1)->name));
		cc_storage_games_scroll(0);
		cc_storage_ui_invalidate();
		cc_storage_tick();
		EXPECT(cc_storage_ui_refresh_count() == r0 + 2);
		// The provider never ticks by itself.
		const uint32_t r1 = cc_storage_ui_refresh_count();
		cc_thread_sleep_ms(20);
		(void)cc_storage_ui_provider();
		EXPECT(cc_storage_ui_refresh_count() == r1);
	}
	cc_ui_data_bind(NULL);
	cc_storage_shutdown();
}

// --- Peer media: fake peer backend --------------------------------------------------------------------
// peer_stream.c (io_net) may be a stub here: the vfs peer drive is pointed at an in-memory "remote
// console" instead (cc_vfs_set_peer_backend), with its library supplied through cc_peer_media_set_hooks.
typedef struct {
	uint32_t slot, id;
	const uint8_t *data;
	size_t size;
} fake_item_t;

static fake_item_t g_fake[8];
static uint32_t g_fake_count, g_fake_reads;
static bool g_fake_down; // the peer went away

static const fake_item_t *fake_find(uint32_t slot, uint32_t id)
{
	for (uint32_t i = 0; i < g_fake_count && !g_fake_down; i++)
		if (g_fake[i].slot == slot && g_fake[i].id == id)
			return &g_fake[i];
	return NULL;
}

static int64_t fake_read_at(uint32_t slot, uint32_t id, uint64_t off, void *buf, size_t n)
{
	const fake_item_t *it = fake_find(slot, id);
	__atomic_add_fetch(&g_fake_reads, 1, __ATOMIC_RELAXED);
	if (!it || off > it->size)
		return -1;
	const size_t take = it->size - off < n ? (size_t)(it->size - off) : n;
	memcpy(buf, it->data + off, take);
	return (int64_t)take;
}

static bool fake_size(uint32_t slot, uint32_t id, uint64_t *size)
{
	const fake_item_t *it = fake_find(slot, id);
	if (it)
		*size = it->size;
	return it != NULL;
}

static void fake_add(uint32_t slot, uint32_t id, const void *data, size_t size)
{
	for (uint32_t i = 0; i < g_fake_count; i++)
		if (g_fake[i].slot == slot && g_fake[i].id == id) {
			g_fake[i].data = data;
			g_fake[i].size = size;
			return;
		}
	g_fake[g_fake_count++] = (fake_item_t){ slot, id, (const uint8_t *)data, size };
}

static cc_peer_catalog_t g_fake_lib;

static const cc_peer_catalog_t *fake_library(uint32_t slot)
{
	return slot == 1 ? &g_fake_lib : NULL;
}

static bool fake_handle(uint32_t slot, char *out, size_t cap)
{
	if (slot != 1)
		return false;
	cc_str_copy(out, cap, "CHROMEKID");
	return true;
}

static void lib_add(uint32_t id, cc_share_cat_t cat, const char *title, const char *ext, size_t size)
{
	cc_peer_item_t *it = &g_fake_lib.items[g_fake_lib.count++];
	memset(it, 0, sizeof *it);
	it->id = id;
	it->category = (uint8_t)cat;
	it->size = size;
	cc_str_copy(it->title, sizeof it->title, title);
	cc_str_copy(it->ext, sizeof it->ext, ext);
}

static uint8_t g_peer_blob[600 * 1024];

static volatile int g_worker_may_block;

static void probe_may_block_job(void *ctx)
{
	(void)ctx;
	g_worker_may_block = cc_vfs_peer_io_allowed() && cc_thread_may_block() ? 1 : 2;
}

static void test_peer_vfs(void)
{
	char p[CC_PATH_MAX];
	uint32_t slot = 9, id = 0;
	cc_peer_media_path(2, 0x1A2B3C4Du, ".vob", p, sizeof p);
	EXPECT(!strcmp(p, "peer2:\\1A2B3C4D.vob"));
	EXPECT(cc_peer_media_parse(p, &slot, &id) && slot == 2 && id == 0x1A2B3C4Du);
	EXPECT(cc_peer_media_parse("PEER7:/deadbeef.wav", &slot, &id) && slot == 7 && id == 0xDEADBEEFu);
	EXPECT(!cc_peer_media_parse("peer8:\\1A2B3C4D.vob", &slot, &id));
	EXPECT(!cc_peer_media_parse("hdd:\\1A2B3C4D.vob", &slot, &id));
	EXPECT(!cc_peer_media_parse("peer1:\\XYZ", &slot, &id));
	EXPECT(!cc_peer_media_parse("peer1:\\1A2B3C4D\\x.wav", &slot, &id));
	EXPECT(cc_vfs_drive_of("Peer3:\\00000001.wav") == CC_DRIVE_PEER);
	EXPECT(cc_vfs_drive_of("hdd:\\x") == CC_DRIVE_HDD); // the local drives are unchanged
	EXPECT(cc_vfs_normalize("PEER2:/1a2b3c4d.vob", p, sizeof p) && !strcmp(p, "peer2:\\1a2b3c4d.vob"));
	cc_vfs_display("peer2:\\1A2B3C4D.vob", p, sizeof p);
	EXPECT(!strcmp(p, "PEER2:\\1A2B3C4D.vob"));
	EXPECT(!cc_vfs_native("peer2:\\1A2B3C4D.vob", p, sizeof p));

	// A 600 KB remote item read back through random preads, sequential reads and seeks.
	for (size_t i = 0; i < sizeof g_peer_blob; i++)
		g_peer_blob[i] = (uint8_t)(i * 131u + (i >> 9));
	g_fake_count = 0;
	g_fake_down = false;
	fake_add(1, 0xAB, g_peer_blob, sizeof g_peer_blob);
	cc_vfs_set_peer_backend(fake_read_at, fake_size);
	cc_file_t f;
	EXPECT(cc_file_open_read(&f, "peer1:\\000000AB.bin"));
	EXPECT(cc_file_size(&f) == sizeof g_peer_blob);
	static uint8_t got[200 * 1024];
	uint32_t bad = 0;
	const uint32_t reads0 = g_fake_reads;
	for (uint32_t k = 0; k < 2000; k++) {
		// Mostly small reads clustered like a demuxer's, some large, some past the end.
		const uint64_t off = (k % 7 == 0) ? rnd() % (sizeof g_peer_blob + 1000) : (k * 1237u) % sizeof g_peer_blob;
		const size_t n = (k % 13 == 0) ? 1 + rnd() % sizeof got : 1 + rnd() % 3000;
		const size_t r = cc_file_pread(&f, got, n, off);
		const size_t expect = off >= sizeof g_peer_blob ? 0 : (sizeof g_peer_blob - off < n ? sizeof g_peer_blob - off : n);
		bad += r != expect || (r && memcmp(got, g_peer_blob + off, r) != 0);
	}
	EXPECT(bad == 0);
	EXPECT(g_fake_reads - reads0 < 1000); // the read-ahead window serves most small reads
	EXPECT(cc_file_seek(&f, 100));
	size_t seq = 0;
	bool same = true;
	for (;;) {
		const size_t r = cc_file_read(&f, got, 777);
		if (!r)
			break;
		same = same && !memcmp(got, g_peer_blob + 100 + seq, r);
		seq += r;
	}
	EXPECT(same && seq == sizeof g_peer_blob - 100);
	cc_file_close(&f);
	EXPECT(f.fd == -1);

	// Read-only drive: every write path fails, a peer item is never a directory.
	uint64_t size = 0;
	bool is_dir = true;
	EXPECT(cc_vfs_stat("peer1:\\000000AB.bin", &size, &is_dir) && size == sizeof g_peer_blob && !is_dir);
	EXPECT(!cc_vfs_stat("peer1:\\000000AC.bin", &size, &is_dir)); // not in the library
	EXPECT(!cc_file_open_read(&f, "peer1:\\000000AC.bin"));
	EXPECT(!cc_file_create(&f, "peer1:\\000000AB.bin"));
	EXPECT(!cc_vfs_write_atomic("peer1:\\000000AB.bin", "x", 1));
	EXPECT(!cc_vfs_mkdirs("peer1:\\folder"));
	EXPECT(!cc_vfs_remove("peer1:\\000000AB.bin"));
	EXPECT(!cc_vfs_rename_replace("peer1:\\000000AB.bin", "hdd:\\x.bin"));
	cc_dir_t d;
	EXPECT(!cc_dir_open(&d, "peer1:\\"));

	// A thread that never said it may block (the UI, the DSP) is refused; a worker is fine.
	cc_vfs_peer_enforce(true);
	cc_thread_set_may_block(false);
	EXPECT(!cc_vfs_peer_io_allowed() && !cc_file_open_read(&f, "peer1:\\000000AB.bin") &&
		!cc_vfs_stat("peer1:\\000000AB.bin", NULL, NULL));
	cc_thread_set_may_block(true);
	EXPECT(cc_file_open_read(&f, "peer1:\\000000AB.bin"));
	cc_file_close(&f);
	cc_thread_set_may_block(false);
	EXPECT(!cc_file_open_read(&f, "peer1:\\000000AB.bin"));
	// Worker threads set the flag themselves.
	{
		static cc_worker_t mbw;
		g_worker_may_block = 0;
		EXPECT(cc_worker_start(&mbw, "mayblock-test"));
		EXPECT(cc_worker_submit(&mbw, probe_may_block_job, NULL));
		EXPECT(cc_worker_wait_idle(&mbw, 2000) && g_worker_may_block == 1);
		cc_worker_stop(&mbw);
	}
	cc_vfs_peer_enforce(false);

	// The fixed table: CC_VFS_PEER_FILES at once, then a close frees one.
	cc_file_t fs[CC_VFS_PEER_FILES + 1];
	uint32_t opened = 0;
	for (uint32_t i = 0; i < CC_VFS_PEER_FILES + 1; i++)
		opened += cc_file_open_read(&fs[i], "peer1:\\000000AB.bin");
	EXPECT(opened == CC_VFS_PEER_FILES);
	cc_file_close(&fs[0]);
	EXPECT(cc_file_open_read(&fs[0], "peer1:\\000000AB.bin"));
	for (uint32_t i = 0; i < CC_VFS_PEER_FILES; i++)
		cc_file_close(&fs[i]);
	// The peer drops off: reads fail cleanly.
	EXPECT(cc_file_open_read(&f, "peer1:\\000000AB.bin"));
	g_fake_down = true;
	EXPECT(cc_file_pread(&f, got, 100, 300000) == 0);
	g_fake_down = false;
	cc_file_close(&f);
}

// Remote copies of local files decode exactly like the local ones (the loaders run unchanged).
static uint8_t g_rwav[400 * 1024], g_rwav24[200 * 1024], g_rvob[64 * 2048], g_rx36g[CC_X36G_MAX_BYTES], g_rxwb[1 << 15];
static size_t g_rwav_n, g_rwav24_n, g_rvob_n, g_rx36g_n, g_rxwb_n;
static int16_t g_dec_local[2 * 100000], g_dec_remote[2 * 100000];

static size_t build_wav(uint8_t *out, size_t cap, uint32_t frames, uint32_t ch, uint32_t rate, uint16_t bits, uint32_t seed)
{
	const uint32_t bps = bits / 8u, bytes = frames * ch * bps;
	if (CC_WAV_HEADER_BYTES + bytes > cap)
		return 0;
	cc_wav_write_header(out, rate, (uint16_t)ch, bits, bytes);
	g_rng = seed;
	for (uint32_t i = 0; i < frames * ch; i++) {
		const uint32_t v = rnd();
		for (uint32_t b = 0; b < bps; b++)
			out[CC_WAV_HEADER_BYTES + i * bps + b] = (uint8_t)(v >> (8 * b));
	}
	return CC_WAV_HEADER_BYTES + bytes;
}

static void build_remote_media(void)
{
	g_rwav_n = build_wav(g_rwav, sizeof g_rwav, 96000, 2, 48000, 16, 0xC0FFEEu);
	g_rwav24_n = build_wav(g_rwav24, sizeof g_rwav24, 30000, 2, 44100, 24, 0xBEEFu);
	// VOB: LPCM packs (frames straddle packets) with video packs between.
	static uint8_t lp[40 * 2013];
	for (uint32_t i = 0; i < sizeof lp / 4; i++) {
		cc_wr_be16(lp + 4 * i, (uint16_t)(int16_t)(i * 5));
		cc_wr_be16(lp + 4 * i + 2, (uint16_t)(int16_t)(7 - (int32_t)i));
	}
	size_t left = sizeof lp;
	g_rvob_n = 0;
	for (uint32_t k = 0; k < 40; k++) {
		g_rvob_n += vob_pack(g_rvob + g_rvob_n, 0, lp + (sizeof lp - left), &left);
		if (k % 4 == 0)
			g_rvob_n += vob_pack(g_rvob + g_rvob_n, 2, NULL, NULL);
	}
	static int16_t st[800];
	for (int i = 0; i < 800; i++)
		st[i] = (int16_t)(i * 33);
	g_rxwb_n = make_xwb_x360(g_rxwb, st, 400, false);
}

static void test_peer_decode(void)
{
	build_remote_media();
	g_fake_count = 0;
	fake_add(1, 0x100, g_rwav, g_rwav_n);
	fake_add(1, 0x101, g_rwav24, g_rwav24_n);
	fake_add(1, 0x102, g_rvob, g_rvob_n);
	fake_add(1, 0x104, g_rxwb, g_rxwb_n);
	EXPECT(put_file("game:\\PeerTest\\src.wav", g_rwav, g_rwav_n));
	EXPECT(put_file("game:\\PeerTest\\src24.wav", g_rwav24, g_rwav24_n));
	EXPECT(put_file("game:\\PeerTest\\movie.vob", g_rvob, g_rvob_n));
	EXPECT(put_file("game:\\PeerTest\\bank.xwb", g_rxwb, g_rxwb_n));
	char msg[96];
	uint32_t chl = 0, chr = 0, rl = 0, rr = 0;
	const uint32_t cap = sizeof g_dec_local / 2;
	// 16-bit and 24-bit WAV: the Crate Digger decode (the Chop Lab's source) is byte-exact.
	uint32_t fl = cc_crate_decode_file("game:\\PeerTest\\src.wav", 0, g_dec_local, cap, &chl, &rl, msg, sizeof msg);
	uint32_t fr = cc_crate_decode_file("peer1:\\00000100.wav", 0, g_dec_remote, cap, &chr, &rr, msg, sizeof msg);
	EXPECT(fl == 96000 && fr == fl && chl == chr && rl == rr && !memcmp(g_dec_local, g_dec_remote, (size_t)fl * chl * 2));
	fl = cc_crate_decode_file("game:\\PeerTest\\src24.wav", 0, g_dec_local, cap, &chl, &rl, msg, sizeof msg);
	fr = cc_crate_decode_file("peer1:\\00000101.wav", 0, g_dec_remote, cap, &chr, &rr, msg, sizeof msg);
	EXPECT(fl == 30000 && fr == fl && rr == 44100 && !memcmp(g_dec_local, g_dec_remote, (size_t)fl * chl * 2));
	// Wave bank: same entries, same decode.
	static cc_crate_bank_view_t bl, br;
	EXPECT(cc_crate_read_bank("game:\\PeerTest\\bank.xwb", &bl) && cc_crate_read_bank("peer1:\\00000104.xwb", &br));
	EXPECT(bl.count == br.count && bl.count > 0 && !memcmp(bl.entries, br.entries, bl.count * sizeof bl.entries[0]));
	fl = cc_crate_decode_file("game:\\PeerTest\\bank.xwb", 0, g_dec_local, cap, &chl, &rl, msg, sizeof msg);
	fr = cc_crate_decode_file("peer1:\\00000104.xwb", 0, g_dec_remote, cap, &chr, &rr, msg, sizeof msg);
	EXPECT(fl > 0 && fr == fl && !memcmp(g_dec_local, g_dec_remote, (size_t)fl * chl * 2));
	// Single remote file browses as itself.
	static cc_crate_listing_t lst;
	EXPECT(cc_crate_list_folder("peer1:\\00000100.wav", &lst) && lst.count == 1 && lst.files[0].decodable &&
		lst.files[0].frames == 96000);
	// VOB: the LPCM probe and decode run unchanged on the peer drive.
	static cc_movie_t ml, mr;
	cc_movie_init(&ml, g_dec_local, cap);
	cc_movie_init(&mr, g_dec_remote, cap);
	EXPECT(cc_movie_load_vob(&ml, "game:\\PeerTest\\movie.vob", 0.0f));
	EXPECT(cc_movie_load_vob(&mr, "peer1:\\00000102.vob", 0.0f));
	EXPECT(mr.frames == 40 * 2013 / 4 && mr.frames == ml.frames && mr.rate == 48000 && mr.channels == 2 &&
		!memcmp(ml.pcm, mr.pcm, (size_t)mr.frames * 4) && mr.pcm[2] == 5 && mr.pcm[3] == 6);
	EXPECT(cc_movie_load_vob(&mr, "peer1:\\00000102.vob", 0.1f) && mr.pcm[0] == (int16_t)(4800 * 5));
	// .x360g project.
	make_test_song(&g_song);
	char path[CC_PATH_MAX];
	EXPECT(cc_project_save(&g_song, "game:\\PeerTest", "remote song", false, NULL, path, sizeof path) == CC_PROJECT_OK);
	EXPECT(cc_vfs_read_all(path, g_rx36g, sizeof g_rx36g, &g_rx36g_n));
	fake_add(1, 0x103, g_rx36g, g_rx36g_n);
	memset(&g_song2, 0, sizeof g_song2);
	EXPECT(cc_project_load("peer1:\\00000103.x360g", &g_song2, false) == CC_PROJECT_OK && songs_equal(&g_song, &g_song2));
	EXPECT(cc_project_load("peer1:\\00000199.x360g", &g_song2, false) == CC_PROJECT_ERR_IO);
}

// The shareable catalogue built from the crawler's index of the temp tree.
static cc_peer_catalog_t g_cat_test;

static const cc_peer_item_t *cat_find(const cc_peer_catalog_t *c, const char *path)
{
	for (uint32_t i = 0; i < c->count; i++)
		if (cc_str_ieq(c->items[i].path, path))
			return &c->items[i];
	return NULL;
}

static void test_peer_catalog(void)
{
	cc_scan_config_t cfg;
	cc_scan_config_default(&cfg);
	EXPECT(cc_scan_run(&cfg, &g_ix, NULL, NULL));
	EXPECT(put_file("hdd:\\Music\\Album1\\cover.jpg", "JPG", 3));
	EXPECT(cc_scan_run(&cfg, &g_ix, NULL, NULL));
	EXPECT(cc_peer_catalog_build(&g_ix, &g_cat_test) == g_cat_test.count && g_cat_test.count > 0);
	uint32_t per[CC_SHARE_COUNT] = { 0 }, bad_id = 0, dup = 0;
	for (uint32_t i = 0; i < g_cat_test.count; i++) {
		const cc_peer_item_t *it = &g_cat_test.items[i];
		per[it->category < CC_SHARE_COUNT ? it->category : 0]++;
		bad_id += it->id != cc_crc32(it->path, strlen(it->path)) || !it->size || !it->title[0] || it->ext[0] != '.';
		for (uint32_t k = 0; k < i; k++)
			dup += g_cat_test.items[k].id == it->id;
		// Never a game, an executable or a skipped system folder.
		EXPECT(!cc_path_has_ext(it->path, ".xex") && !cc_path_has_ext(it->path, ".xbe") && !strstr(it->path, "\\Cache\\") &&
			!cc_path_has_ext(it->path, ".mp3"));
	}
	EXPECT(bad_id == 0 && dup == 0);
	EXPECT(per[CC_SHARE_MUSIC] >= 2 && per[CC_SHARE_VIDEO] == 1 && per[CC_SHARE_SAMPLES] >= 2 && per[CC_SHARE_PROJECTS] >= 3);
	// Album tracks: MUSIC, titled by album, artist from meta.json, the album's cover.
	const cc_peer_item_t *t1 = cat_find(&g_cat_test, "hdd:\\Music\\Album1\\01.wav");
	EXPECT(t1 && t1->category == CC_SHARE_MUSIC && !strcmp(t1->title, "Lofi Album - 01") && !strcmp(t1->artist, "DJ") &&
		!strcmp(t1->ext, ".wav") && t1->has_cover && !strcmp(t1->cover_path, "hdd:\\Music\\Album1\\cover.jpg") &&
		t1->rate > 0 && t1->duration_ms > 0);
	// One-shots and banks: SAMPLES.
	const cc_peer_item_t *os = cat_find(&g_cat_test, "hdd:\\Samples\\one_shot.wav");
	EXPECT(os && os->category == CC_SHARE_SAMPLES && !strcmp(os->title, "one_shot") && !os->has_cover);
	const cc_peer_item_t *bk = cat_find(&g_cat_test, "hdd:\\Samples\\bank.xwb");
	EXPECT(bk && bk->category == CC_SHARE_SAMPLES && !strcmp(bk->ext, ".xwb"));
	// The DVD rip's main title VOB (not the menu), titled by its folder.
	const cc_peer_item_t *dvd = cat_find(&g_cat_test, "dvd:\\Movies\\Concert\\VIDEO_TS\\VTS_01_1.VOB");
	EXPECT(dvd && dvd->category == CC_SHARE_VIDEO && !strcmp(dvd->title, "Concert") && !strcmp(dvd->ext, ".vob"));
	// Projects from the device picker's folders and game:\Projects.
	uint32_t projects = 0;
	for (uint32_t i = 0; i < g_cat_test.count; i++)
		if (g_cat_test.items[i].category == CC_SHARE_PROJECTS)
			projects += cc_path_has_ext(g_cat_test.items[i].path, ".x360g") || cc_path_has_ext(g_cat_test.items[i].path, ".x360gb");
	EXPECT(projects == per[CC_SHARE_PROJECTS] && cat_find(&g_cat_test, "hdd:\\Projects\\bundle.x360gb") != NULL);
	// Bounces are MUSIC.
	bool bounce = false;
	for (uint32_t i = 0; i < g_cat_test.count; i++)
		bounce |= strstr(g_cat_test.items[i].path, "\\Bounces\\") && g_cat_test.items[i].category == CC_SHARE_MUSIC;
	EXPECT(bounce);
	EXPECT(cc_peer_catalog_build(NULL, &g_cat_test) >= 3); // projects only
}

// --- Engine stream input --------------------------------------------------------------------------------
void cc_audio_host_process_block(uint32_t block_index); // audio_thread.c, host builds
static cc_engine_t g_stream_engine;
static cc_audio_stream_t g_test_stream;
static int16_t g_stream_out[2 * CC_AUDIO_BLOCK];
static int16_t g_stream_in[2 * 4096];

static void test_stream_ring(void)
{
	static cc_song_t song;
	cc_song_init_default(&song);
	song.master_volume = 0.0f; // the song is silent: what comes out is the stream alone
	cc_engine_init(&g_stream_engine);
	cc_audio_stream_init(&g_test_stream);
	cc_engine_set_stream(&g_stream_engine, &g_test_stream);
	EXPECT(cc_audio_stream_buffered(&g_test_stream) == 0 && cc_audio_stream_free(&g_test_stream) == CC_AUDIO_STREAM_FRAMES);
	const unsigned long heap0 = cc_test_heap_calls();
	// Push a counting signal in uneven chunks and render: three times around the ring.
	uint32_t written = 0, read = 0, bad = 0, blocks = 0;
	const uint32_t total = 3 * CC_AUDIO_STREAM_FRAMES + 1000;
	while (read < total) {
		while (written < total && cc_audio_stream_free(&g_test_stream) > 4096) {
			const uint32_t n = 1 + (written * 7u) % 4000u;
			for (uint32_t i = 0; i < n; i++) {
				g_stream_in[2 * i] = (int16_t)((written + i) * 3u);
				g_stream_in[2 * i + 1] = (int16_t)~((written + i) * 3u);
			}
			const uint32_t m = n < total - written ? n : total - written;
			EXPECT(cc_audio_stream_push(&g_test_stream, g_stream_in, m) == m);
			written += m;
		}
		cc_engine_render(&g_stream_engine, &song, CC_AUDIO_BLOCK, g_stream_out, NULL);
		blocks++;
		for (uint32_t i = 0; i < CC_AUDIO_BLOCK && read < total; i++, read++) {
			const int32_t l = (int16_t)(read * 3u), r = (int16_t)~(read * 3u);
			bad += abs(g_stream_out[2 * i] - l) > 1 || abs(g_stream_out[2 * i + 1] - r) > 1;
		}
	}
	EXPECT(bad == 0);
	// Only the last, partial block ran short.
	EXPECT(g_test_stream.underruns == 1 && g_test_stream.frames_played == total && blocks == (total + CC_AUDIO_BLOCK - 1) / CC_AUDIO_BLOCK);
	// Underrun: 100 frames then nothing - the rest of the block and the next are silence, counted once.
	cc_audio_stream_discard(&g_test_stream);
	cc_engine_render(&g_stream_engine, &song, CC_AUDIO_BLOCK, g_stream_out, NULL);
	for (uint32_t i = 0; i < CC_AUDIO_BLOCK; i++)
		g_stream_in[2 * i] = g_stream_in[2 * i + 1] = 20000;
	EXPECT(cc_audio_stream_push(&g_test_stream, g_stream_in, CC_AUDIO_BLOCK) == CC_AUDIO_BLOCK);
	cc_engine_render(&g_stream_engine, &song, CC_AUDIO_BLOCK, g_stream_out, NULL); // full block
	const uint32_t u0 = g_test_stream.underruns;
	EXPECT(cc_audio_stream_push(&g_test_stream, g_stream_in, 100) == 100);
	cc_engine_render(&g_stream_engine, &song, CC_AUDIO_BLOCK, g_stream_out, NULL);
	EXPECT(abs(g_stream_out[2 * 99] - 20000) <= 1 && g_stream_out[2 * 100] == 0 && g_stream_out[2 * 255 + 1] == 0);
	EXPECT(g_test_stream.underruns == u0 + 1 && g_test_stream.level > 0.6f);
	cc_engine_render(&g_stream_engine, &song, CC_AUDIO_BLOCK, g_stream_out, NULL);
	uint32_t nz = 0;
	for (uint32_t i = 0; i < 2 * CC_AUDIO_BLOCK; i++)
		nz += g_stream_out[i] != 0;
	EXPECT(nz == 0 && g_test_stream.underruns == u0 + 1 && g_test_stream.level == 0.0f);
	// Full ring: push takes what fits; discard drops it all (producer side) and the engine skips it.
	uint32_t pushed = 0;
	for (uint32_t k = 0; k < 40; k++)
		pushed += cc_audio_stream_push(&g_test_stream, g_stream_in, 4096);
	EXPECT(pushed == CC_AUDIO_STREAM_FRAMES && cc_audio_stream_free(&g_test_stream) == 0);
	cc_audio_stream_discard(&g_test_stream);
	EXPECT(cc_audio_stream_buffered(&g_test_stream) == 0);
	cc_engine_render(&g_stream_engine, &song, CC_AUDIO_BLOCK, g_stream_out, NULL);
	EXPECT(g_stream_out[0] == 0 && cc_audio_stream_free(&g_test_stream) == CC_AUDIO_STREAM_FRAMES);
	// Gain.
	g_test_stream.gain = 0.5f;
	EXPECT(cc_audio_stream_push(&g_test_stream, g_stream_in, CC_AUDIO_BLOCK) == CC_AUDIO_BLOCK);
	cc_engine_render(&g_stream_engine, &song, CC_AUDIO_BLOCK, g_stream_out, NULL);
	EXPECT(abs(g_stream_out[10] - 10000) <= 1);
	EXPECT(cc_test_heap_calls() == heap0);
	// Without a stream the engine is untouched (the offline bounce never has one).
	cc_engine_set_stream(&g_stream_engine, NULL);
	EXPECT(cc_audio_stream_push(&g_test_stream, g_stream_in, CC_AUDIO_BLOCK) == CC_AUDIO_BLOCK);
	cc_engine_render(&g_stream_engine, &song, CC_AUDIO_BLOCK, g_stream_out, NULL);
	EXPECT(g_stream_out[10] == 0 && cc_audio_stream_buffered(&g_test_stream) == CC_AUDIO_BLOCK);
	// The live engine's input (audio_thread.c): same ring behind cc_audio_stream_*.
	EXPECT(cc_audio_init());
	cc_audio_stream_clear();
	EXPECT(cc_audio_stream_write(g_stream_in, 1000) == 1000 && cc_audio_stream_fill() == 1000 &&
		cc_audio_stream_space() == CC_AUDIO_STREAM_FRAMES - 1000);
	cc_audio_host_process_block(1);
	EXPECT(cc_audio_stream_fill() == 1000 - CC_AUDIO_BLOCK && cc_audio_stream_level() > 0.0f);
	cc_audio_stream_set_gain(9.0f);
	EXPECT(cc_audio_stream()->gain == 2.0f);
	cc_audio_stream_set_gain(1.0f);
	cc_audio_stream_clear();
	EXPECT(cc_audio_stream_fill() == 0);
}

// --- Remote items through the storage front end, clip cache, streaming --------------------------------
static bool lab_and_preview(void)
{
	return !cc_crate_busy() && cc_slot_get(CC_CRATE_PREVIEW_SLOT) != NULL && cc_crate_lab_ready();
}

static bool bank_open(void)
{
	return !cc_crate_busy() && cc_crate_bank()->open;
}

static bool catalog_ready(void)
{
	return cc_storage_peer_catalog()->count > 0;
}

static cc_song_t g_take;
static bool project_taken(void)
{
	return cc_storage_take_project(&g_take);
}

static bool movie_loaded(void)
{
	return !cc_movie_busy() && cc_movie()->frames > 0;
}

static bool stream_buffered(void)
{
	return cc_audio_stream_fill() > 0 && cc_storage_remote_playing();
}

static bool stream_stopped(void)
{
	return !cc_storage_remote_playing() && cc_worker_idle(cc_stream_worker());
}

static char g_cache_seen[CC_PATH_MAX];
static bool cache_changed(void)
{
	char p[CC_PATH_MAX];
	return cc_storage_last_cache(p, sizeof p) && strcmp(p, g_cache_seen) != 0;
}

static float g_pull_l[100000], g_pull_r[100000];

static void test_peer_storage(void)
{
	// Remote library of console "CHROMEKID" in slot 1.
	build_remote_media();
	g_fake_count = 0;
	g_fake_down = false;
	fake_add(1, 0x100, g_rwav, g_rwav_n);
	fake_add(1, 0x101, g_rwav24, g_rwav24_n);
	fake_add(1, 0x102, g_rvob, g_rvob_n);
	fake_add(1, 0x103, g_rx36g, g_rx36g_n);
	fake_add(1, 0x104, g_rxwb, g_rxwb_n);
	memset(&g_fake_lib, 0, sizeof g_fake_lib);
	lib_add(0x100, CC_SHARE_SAMPLES, "Breakbeat Loop", ".wav", g_rwav_n);
	lib_add(0x101, CC_SHARE_MUSIC, "Halo 3 OST - 01", ".wav", g_rwav24_n);
	lib_add(0x102, CC_SHARE_VIDEO, "Concert", ".vob", g_rvob_n);
	lib_add(0x103, CC_SHARE_PROJECTS, "remote song", ".x360g", g_rx36g_n);
	lib_add(0x104, CC_SHARE_SAMPLES, "Halo 3 OST", ".xwb", g_rxwb_n);
	const cc_peer_media_hooks_t hooks = { fake_library, fake_handle };
	cc_peer_media_set_hooks(&hooks);
	cc_vfs_set_peer_backend(fake_read_at, fake_size);

	char p[CC_PATH_MAX];
	EXPECT(cc_storage_remote_path(1, 0x104, p, sizeof p) && !strcmp(p, "peer1:\\00000104.xwb"));
	EXPECT(!cc_storage_remote_path(1, 0x999, p, sizeof p) && !cc_storage_remote_path(2, 0x104, p, sizeof p));
	cc_peer_media_label("peer1:\\00000104.xwb", p, sizeof p);
	EXPECT(!strcmp(p, "PEER CHROMEKID"));
	cc_peer_media_label("peer3:\\00000104.xwb", p, sizeof p);
	EXPECT(!strcmp(p, "PEER PEER3"));
	cc_peer_media_title("peer1:\\00000104.xwb", p, sizeof p);
	EXPECT(!strcmp(p, "Halo 3 OST.xwb"));

	cc_arena_init(&g_arena, "test-sample", g_arena.base, g_arena.size);
	cc_slot_set_installer(test_installer);
	EXPECT(cc_storage_init_with(&g_arena));
	cc_storage_ui_bind();
	EXPECT(cc_storage_peer_catalog() != NULL);
	// The local catalogue is built on the worker once the index is in, and double buffered.
	EXPECT(tick_until(scan_done, 5000) && tick_until(catalog_ready, 5000));
	const cc_peer_catalog_t *cat = cc_storage_peer_catalog();
	EXPECT(cat->count > 0 && cat->generation >= 2 && cat_find(cat, "hdd:\\Music\\Album1\\01.wav") != NULL);
	const unsigned long heap0 = cc_test_heap_calls();

	// SAMPLES bank: A opens it in the Crate Digger, entries listed under "PEER CHROMEKID".
	EXPECT(cc_storage_open_remote(1, 0x104));
	EXPECT(tick_until(bank_open, 3000));
	const cc_ui_data_t *d = cc_ui_data();
	EXPECT(d->storage && strstr(d->storage, "PEER CHROMEKID") && strstr(d->storage, "Halo 3 OST"));
	EXPECT(cc_crate_listing()->count == 1 && !strcmp(cc_crate_listing()->files[0].name, "Halo 3 OST.xwb"));
	EXPECT(cc_storage_file_total() == cc_crate_bank()->count && d->file_count == cc_crate_bank()->count && d->file_count > 0);
	// SAMPLES wave: preview decodes into the Chop Lab (byte-exact vs the local copy) and auditions.
	cc_slot_clear(CC_CRATE_PREVIEW_SLOT);
	cc_thread_sleep_ms(1);
	EXPECT(cc_storage_preview_remote(1, 0x100));
	EXPECT(tick_until(lab_and_preview, 5000));
	const cc_chop_lab_t *lab = cc_crate_lab();
	char msg[96];
	uint32_t ch = 0, rate = 0;
	const uint32_t fl = cc_crate_decode_file("game:\\PeerTest\\src.wav", 0, g_dec_local, sizeof g_dec_local / 2, &ch, &rate, msg,
		sizeof msg);
	EXPECT(lab->src_frames == fl && lab->channels == ch && !memcmp(lab->src, g_dec_local, (size_t)fl * ch * 2) &&
		!strcmp(lab->name, "Breakbeat Loop.wav") && !strcmp(cc_crate_lab_source_path(), "peer1:\\00000100.wav"));
	d = cc_ui_data();
	EXPECT(d->current && strstr(d->current, "BREAKBEAT LOOP"));
	// Preview slots are never cached.
	EXPECT(!cc_storage_last_cache(p, sizeof p));

	// Assign a slice of the remote sample to the kick: the clip is cached locally and the slot knows it.
	static cc_song_t song;
	cc_song_init_default(&song);
	cc_lab_set_region(cc_crate_lab(), 1000, 25000);
	EXPECT(cc_clip_should_cache("peer1:\\00000100.wav") && cc_clip_should_cache("dvd:\\x.wav") &&
		cc_clip_should_cache("hdd:\\Samples\\Ripped\\Lofi Album\\01.wav") && !cc_clip_should_cache("hdd:\\Samples\\one_shot.wav") &&
		!cc_clip_should_cache(""));
	const int32_t slot = cc_crate_assign(&song, 0);
	EXPECT(slot >= 0 && tick_until(crate_idle, 3000));
	char cache[CC_PATH_MAX];
	EXPECT(cc_storage_last_cache(cache, sizeof cache) && cc_str_iprefix(cache, CC_CLIP_CACHE_DIR "\\Breakbeat Loop_") &&
		cc_path_has_ext(cache, ".wav") && strlen(cc_path_basename(cache)) <= CC_FATX_NAME_MAX);
	const cc_sample_t *smp = slot >= 0 ? cc_slot_get((uint32_t)slot) : NULL;
	EXPECT(smp && smp->frames == 24000 && smp->channels == 2);
	char src[CC_PATH_MAX];
	EXPECT(slot >= 0 && cc_slot_source((uint32_t)slot, src, sizeof src) && !strcmp(src, cache));
	size_t n = 0;
	EXPECT(cc_vfs_read_all(cache, g_big, sizeof g_big, &n));
	cc_wav_info_t wi;
	EXPECT(cc_wav_parse(g_big, n, n, &wi) && wi.format == CC_WAVE_PCM && wi.bits == 16 && wi.channels == 2 && wi.rate == 48000 &&
		wi.frames == 24000);
	bool exact = smp != NULL;
	for (uint32_t i = 0; exact && i < 24000u * 2; i++)
		exact = (int16_t)cc_rd_le16(g_big + wi.data_offset + 2 * i) == smp->data[i] && smp->data[i] == g_dec_local[2000 + i];
	EXPECT(exact);
	EXPECT(!cc_vfs_exists("hdd:\\ColdChromeBox360\\Cache\\_part")); // no leftovers
	// The project refers to the cached clip and re-opens with the peer gone.
	char proj[CC_PATH_MAX];
	EXPECT(cc_project_save(&song, "game:\\PeerTest", "cached clip", false, cc_slot_table(), proj, sizeof proj) == CC_PROJECT_OK);
	EXPECT(cc_vfs_read_all(proj, g_big, sizeof g_big, &n) && memmem(g_big, n, "SREF", 4) && memmem(g_big, n, cache, strlen(cache)));
	g_fake_down = true;
	cc_slot_clear((uint32_t)slot);
	EXPECT(cc_slot_get((uint32_t)slot) == NULL);
	static cc_song_t back;
	EXPECT(cc_project_load(proj, &back, true) == CC_PROJECT_OK && back.tracks[0].kit == CC_KIT_USER_WAV &&
		back.tracks[0].sample_slot == (uint8_t)slot);
	const cc_sample_t *again = cc_slot_get((uint32_t)slot);
	EXPECT(again && again->frames == 24000 && again->channels == 2 && again->rate == 48000 &&
		!memcmp(again->data, g_dec_local + 2000, 24000u * 4));
	EXPECT(cc_slot_source((uint32_t)slot, src, sizeof src) && !strcmp(src, cache)); // saving again keeps the reference
	// A missing cache file leaves the slot empty but the project loads.
	EXPECT(cc_vfs_rename_replace(cache, "game:\\PeerTest\\moved.wav"));
	cc_slot_clear((uint32_t)slot);
	EXPECT(cc_project_load(proj, &back, true) == CC_PROJECT_OK && cc_slot_get((uint32_t)slot) == NULL);
	EXPECT(cc_vfs_rename_replace("game:\\PeerTest\\moved.wav", cache));
	g_fake_down = false;

	// PROJECTS: loads on the worker, handed over once.
	EXPECT(cc_storage_open_remote(1, 0x103));
	EXPECT(tick_until(project_taken, 3000));
	make_test_song(&g_song);
	EXPECT(songs_equal(&g_song, &g_take) && !cc_storage_take_project(&g_take));
	EXPECT(strstr(cc_storage_remote_message(), "loaded") != NULL);

	// VIDEO: the movie player decodes the remote VOB's LPCM; the scrub is heard through the stream input.
	EXPECT(cc_storage_open_remote(1, 0x102));
	EXPECT(tick_until(movie_loaded, 3000));
	cc_movie_t *mv = cc_movie();
	EXPECT(mv->frames == 40 * 2013 / 4 && mv->pcm[2] == 5);
	cc_audio_stream_clear();
	cc_storage_movie_monitor(true);
	EXPECT(cc_storage_movie_monitoring());
	cc_movie_set_playing(mv, true);
	cc_storage_tick();
	EXPECT(cc_audio_stream_fill() == CC_AUDIO_RATE / 20);
	const uint32_t pulled = cc_audio_stream_pull(cc_audio_stream(), g_pull_l, g_pull_r, 1000, 1.0f);
	EXPECT(pulled == 1000 && fabsf(g_pull_l[0]) < 1e-6f); // first frame of the movie is 0 / 7
	cc_storage_tick();
	EXPECT(cc_audio_stream_fill() == CC_AUDIO_RATE / 20);
	// IN-OUT to a drum track: bounced on the worker, cached.
	mv->in = 4800;
	mv->in_set = true;
	mv->out = 9600;
	mv->out_set = true;
	cc_str_copy(g_cache_seen, sizeof g_cache_seen, cache);
	const int32_t mslot = cc_storage_movie_assign(&song, 1);
	EXPECT(mslot >= 0 && song.tracks[1].kit == CC_KIT_USER_WAV && song.tracks[1].sample_slot == (uint8_t)mslot);
	EXPECT(tick_until(cache_changed, 3000));
	const cc_sample_t *ms = mslot >= 0 ? cc_slot_get((uint32_t)mslot) : NULL;
	EXPECT(ms && ms->frames == 4800 && ms->data[0] == (int16_t)(4800 * 5));
	EXPECT(mslot >= 0 && cc_slot_source((uint32_t)mslot, src, sizeof src) && strstr(src, "\\Concert_0s_") != NULL &&
		cc_vfs_exists(src));
	cc_storage_movie_monitor(false);
	cc_storage_tick();
	EXPECT(cc_audio_stream_fill() == 0);

	// MUSIC: streamed into the engine's input, decoded ahead, 44.1 kHz resampled to 48 kHz.
	EXPECT(cc_storage_open_remote(1, 0x101)); // a MUSIC .wav streams
	EXPECT(tick_until(stream_buffered, 3000));
	cc_storage_remote_status(p, sizeof p);
	EXPECT(strstr(p, "STREAMING") && strstr(p, "Halo 3 OST - 01") && strstr(p, "from CHROMEKID") && strstr(p, "BUF"));
	memset(g_pull_l, 0, sizeof g_pull_l);
	memset(g_pull_r, 0, sizeof g_pull_r);
	// Drain like the engine would: the whole track arrives (30000 frames at 44.1 kHz = ~32653 at 48 kHz).
	uint32_t total = 0;
	for (int k = 0; k < 400 && (cc_storage_remote_playing() || cc_audio_stream_fill()); k++) {
		total += cc_audio_stream_pull(cc_audio_stream(), g_pull_l + total, g_pull_r + total, 4096, 1.0f);
		cc_thread_sleep_ms(2);
	}
	EXPECT(total >= 32640 && total <= 32660 && !cc_storage_remote_playing());
	// 48 kHz track: sample-exact through the ring (pull mixes into its buffers: start from silence).
	memset(g_pull_l, 0, sizeof g_pull_l);
	memset(g_pull_r, 0, sizeof g_pull_r);
	EXPECT(cc_storage_play_media("peer1:\\00000100.wav", "Breakbeat Loop"));
	total = 0;
	for (int k = 0; k < 2000 && (cc_storage_remote_playing() || cc_audio_stream_fill() || !cc_worker_idle(cc_stream_worker())); k++) {
		total += cc_audio_stream_pull(cc_audio_stream(), g_pull_l + total, g_pull_r + total,
			total + 4096 <= 96000 ? 4096 : 96000 - total, 1.0f);
		cc_thread_sleep_ms(1);
		if (total >= 96000)
			break;
	}
	uint32_t wrong = 0;
	for (uint32_t i = 0; i < total; i++)
		wrong += (int32_t)lrintf(g_pull_l[i] * 32768.0f) != g_dec_local[2 * i] ||
			(int32_t)lrintf(g_pull_r[i] * 32768.0f) != g_dec_local[2 * i + 1];
	EXPECT(total == 96000 && wrong == 0);
	EXPECT(tick_until(stream_stopped, 3000));
	// Stop mid-song: the buffered audio is dropped at once.
	EXPECT(cc_storage_play_remote(1, 0x101) && tick_until(stream_buffered, 3000));
	cc_storage_stop_remote();
	EXPECT(tick_until(stream_stopped, 3000) && cc_audio_stream_fill() == 0);
	cc_storage_remote_status(p, sizeof p);
	EXPECT(p[0] == 0);
	EXPECT(!cc_storage_play_remote(1, 0x102)); // a video is not a song
	EXPECT(!cc_storage_open_remote(1, 0x999));
	EXPECT(cc_test_heap_calls() == heap0);

	cc_ui_data_bind(NULL);
	cc_storage_shutdown();
	cc_peer_media_set_hooks(NULL);
	cc_vfs_set_peer_backend(NULL, NULL);
}

void test_suite_storage_crate(void)
{
	const int passed0 = g_passed, failed0 = g_failed;
	snprintf(g_root, sizeof g_root, "/tmp/ccstorXXXXXX");
	if (!mkdtemp(g_root)) {
		EXPECT(!"mkdtemp");
		return;
	}
	cc_vfs_set_host_root(g_root);
	RUN(test_crc32);
	RUN(test_vfs_paths);
	RUN(test_wav_reader);
	RUN(test_xbox_adpcm);
	RUN(test_xwb);
	RUN(test_title_headers);
	RUN(test_meta_json);
	build_tree();
	RUN(test_scanner);
	RUN(test_crate_digger_sync);
	RUN(test_chop_dsp);
	RUN(test_chop_lab);
	RUN(test_project_codec);
	RUN(test_project_files);
	RUN(test_bounce);
	RUN(test_ripper);
	RUN(test_movie);
	RUN(test_vault);
	RUN(test_log_ring);
	RUN(test_storage_provider);
	RUN(test_peer_vfs);
	RUN(test_peer_decode);
	RUN(test_peer_catalog);
	RUN(test_stream_ring);
	RUN(test_peer_storage);
	cc_ui_data_bind(NULL);
	if (!getenv("CC_KEEP_TMP"))
		nftw(g_root, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
	else
		fprintf(stderr, "kept %s\n", g_root);
	cc_vfs_set_host_root(NULL);
	fprintf(stderr, "  storage_crate: %d checks passed, %d failed\n", g_passed - passed0, g_failed - failed0);
}
