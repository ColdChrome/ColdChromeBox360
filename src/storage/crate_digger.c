#include "crate_digger.h"

#include <stdio.h>
#include <string.h>

#include "../audio/audio_thread.h"
#include "../audio/dsp_drumkit.h"
#include "../core/cc_log.h"
#include "peer_media.h"
#include "sample_mem.h"
#include "wav.h"
#include "worker.h"

enum {
	IO_BYTES = 1024 * 1024,       // decode read chunk (a multiple of every frame/block size we accept: see below)
	WAV_HEADER_READ = 64 * 1024,
	BANK_LIST_READ = 128 * 1024,  // enough header for entry counts while listing
};

// Worker-only scratch (one job at a time).
static uint8_t g_io[IO_BYTES];
static uint8_t g_hdr[CC_XWB_HEADER_READ];
static cc_xwb_entry_t g_entries_tmp[CC_CRATE_MAX_ENTRIES];

static cc_crate_listing_t g_list_a, g_list_b;
static cc_crate_listing_t *g_list = &g_list_a, *g_list_back = &g_list_b;
static cc_crate_bank_view_t g_bank_a, g_bank_b;
static cc_crate_bank_view_t *g_bank = &g_bank_a, *g_bank_back = &g_bank_b;
static cc_chop_lab_t g_lab;
static bool g_lab_ready;
static char g_lab_path[CC_PATH_MAX]; // where the lab source was decoded from (peer drive, rip, ...)
static char g_status[96] = "Select a title and press A to browse its audio";

typedef enum { JOB_NONE = 0, JOB_BROWSE, JOB_BANK, JOB_LOAD, JOB_STRETCH, JOB_EXPORT } job_type_t;

static struct {
	uint8_t type;
	char path[CC_PATH_MAX];
	char name[64];
	uint32_t entry, file_index, slot;
	float bpm;
	bool ok;
	char msg[96];
	uint32_t frames, channels, rate;
	bool cache;                    // export: also write the clip cache (remote / fresh-rip source)
	char cache_name[64];
	char cache_path[CC_PATH_MAX];  // worker -> Core 0: the cache file written ("" if none)
} g_job;
static uint32_t g_job_done; // worker -> Core 0 (release/acquire)
static bool g_busy;
static bool g_ready;

// --- Synchronous building blocks -------------------------------------------------------------------

static bool read_head(const char *path, uint8_t *buf, size_t cap, size_t *got, uint64_t *size)
{
	cc_file_t f;
	if (!cc_file_open_read(&f, path))
		return false;
	*size = cc_file_size(&f);
	*got = cc_file_read(&f, buf, cap);
	cc_file_close(&f);
	return *got > 0;
}

static void add_file(cc_crate_listing_t *out, const char *path, const char *name)
{
	if (out->count >= CC_CRATE_MAX_FILES)
		return;
	cc_crate_file_t *f = &out->files[out->count];
	memset(f, 0, sizeof *f);
	cc_str_copy(f->name, sizeof f->name, name);
	cc_str_copy(f->path, sizeof f->path, path);
	size_t got = 0;
	uint64_t size = 0;
	if (cc_path_has_ext(name, ".wav")) {
		f->kind = CC_CFILE_WAV;
		f->entries = 1;
		cc_wav_info_t wi;
		if (read_head(path, g_hdr, WAV_HEADER_READ, &got, &size) && cc_wav_parse(g_hdr, got, size, &wi)) {
			f->decodable = true;
			f->decodable_entries = 1;
			f->frames = wi.frames;
			f->rate = wi.rate;
		}
	} else if (cc_path_has_ext(name, ".xwb")) {
		f->kind = CC_CFILE_XWB;
		cc_xwb_bank_t bank;
		if (read_head(path, g_hdr, BANK_LIST_READ, &got, &size) &&
			cc_xwb_parse(g_hdr, got, size, &bank, g_entries_tmp, CC_CRATE_MAX_ENTRIES)) {
			f->entries = bank.entry_count;
			f->decodable_entries = bank.decodable;
			f->decodable = bank.decodable > 0;
		}
	} else if (cc_path_has_ext(name, ".xma")) {
		f->kind = CC_CFILE_XMA;
		f->entries = 1;
	} else {
		f->kind = CC_CFILE_MP3;
		f->entries = 1;
	}
	if (!size)
		cc_vfs_stat(path, &size, NULL);
	f->bytes = size;
	out->count++;
}

static void list_rec(const char *dir, uint32_t depth, cc_crate_listing_t *out)
{
	cc_dir_t d;
	if (depth > CC_CRATE_BROWSE_DEPTH || !cc_dir_open(&d, dir))
		return;
	cc_dirent_t e;
	// Files first (collected while the folder is open), then subfolders: a second pass reopens
	// the folder so no handle is held while recursing deep.
	while (cc_dir_next(&d, &e) && out->count < CC_CRATE_MAX_FILES) {
		if (e.is_dir)
			continue;
		if (cc_path_has_ext(e.name, ".wav") || cc_path_has_ext(e.name, ".xwb") || cc_path_has_ext(e.name, ".xma") ||
			cc_path_has_ext(e.name, ".mp3")) {
			char path[CC_PATH_MAX];
			if (cc_path_join(path, sizeof path, dir, e.name))
				add_file(out, path, e.name);
		}
	}
	cc_dir_close(&d);
	if (depth == CC_CRATE_BROWSE_DEPTH || !cc_dir_open(&d, dir))
		return;
	while (cc_dir_next(&d, &e) && out->count < CC_CRATE_MAX_FILES) {
		if (!e.is_dir)
			continue;
		char sub[CC_PATH_MAX];
		if (cc_path_join(sub, sizeof sub, dir, e.name))
			list_rec(sub, depth + 1, out);
	}
	cc_dir_close(&d);
}

bool cc_crate_list_folder(const char *folder, cc_crate_listing_t *out)
{
	out->count = 0;
	cc_str_copy(out->folder, sizeof out->folder, folder);
	bool is_dir = false;
	uint64_t size = 0;
	if (!cc_vfs_stat(folder, &size, &is_dir)) {
		snprintf(out->status, sizeof out->status, "Not found: %s", cc_path_basename(folder));
		return false;
	}
	if (!is_dir)
		add_file(out, folder, cc_path_basename(folder)); // a single audio file browses as itself
	else
		list_rec(folder, 0, out);
	uint32_t banks = 0, waves = 0;
	for (uint32_t i = 0; i < out->count; i++)
		*(out->files[i].kind == CC_CFILE_XWB ? &banks : &waves) += 1;
	snprintf(out->status, sizeof out->status, "%u bank%s, %u wave%s", (unsigned)banks, banks == 1 ? "" : "s",
		(unsigned)waves, waves == 1 ? "" : "s");
	return true;
}

bool cc_crate_read_bank(const char *path, cc_crate_bank_view_t *out)
{
	size_t got = 0;
	uint64_t size = 0;
	out->open = false;
	out->count = 0;
	if (!read_head(path, g_hdr, sizeof g_hdr, &got, &size) ||
		!cc_xwb_parse(g_hdr, got, size, &out->bank, out->entries, CC_CRATE_MAX_ENTRIES))
		return false;
	out->count = out->bank.entries_read;
	out->open = true;
	return true;
}

static uint32_t decode_wav(const char *path, int16_t *dst, uint32_t max_samples, uint32_t *channels, uint32_t *rate,
	char *msg, uint32_t msg_size)
{
	cc_file_t f;
	if (!cc_file_open_read(&f, path)) {
		snprintf(msg, msg_size, "Cannot open %s", cc_path_basename(path));
		return 0;
	}
	const uint64_t size = cc_file_size(&f);
	const size_t got = cc_file_read(&f, g_hdr, WAV_HEADER_READ);
	cc_wav_info_t wi;
	if (!cc_wav_parse(g_hdr, got, size, &wi)) {
		cc_file_close(&f);
		snprintf(msg, msg_size, "Unsupported WAV format");
		return 0;
	}
	const uint32_t out_ch = cc_wav_out_channels(&wi);
	uint32_t want = wi.frames;
	if ((uint64_t)want * out_ch > max_samples)
		want = max_samples / out_ch;
	const uint32_t quantum = cc_wav_frame_quantum(&wi);
	want -= want % quantum;
	// Read whole frames/blocks per chunk.
	const uint32_t unit = wi.block_align; // a PCM frame, or one ADPCM block of 64 frames
	const uint32_t frames_per_unit = quantum;
	const uint32_t units_per_chunk = IO_BYTES / unit;
	uint32_t done = 0;
	uint64_t off = wi.data_offset;
	while (done < want) {
		uint32_t units = (want - done) / frames_per_unit;
		if (units > units_per_chunk)
			units = units_per_chunk;
		if (!units)
			break;
		const size_t bytes = (size_t)units * unit;
		const size_t r = cc_file_pread(&f, g_io, bytes, off);
		const uint32_t ok_units = (uint32_t)(r / unit);
		if (!ok_units)
			break;
		done += cc_wav_convert(&wi, g_io, ok_units * frames_per_unit, dst + (size_t)done * out_ch);
		off += (uint64_t)ok_units * unit;
		if (ok_units < units)
			break;
	}
	cc_file_close(&f);
	*channels = out_ch;
	*rate = wi.rate;
	snprintf(msg, msg_size, "%s%s", cc_path_basename(path), done < wi.frames ? " (truncated to lab memory)" : "");
	return done;
}

static uint32_t decode_xwb(const char *path, uint32_t entry, int16_t *dst, uint32_t max_samples, uint32_t *channels,
	uint32_t *rate, char *msg, uint32_t msg_size)
{
	cc_file_t f;
	if (!cc_file_open_read(&f, path)) {
		snprintf(msg, msg_size, "Cannot open %s", cc_path_basename(path));
		return 0;
	}
	const uint64_t size = cc_file_size(&f);
	const size_t got = cc_file_read(&f, g_hdr, sizeof g_hdr);
	cc_xwb_bank_t bank;
	if (!cc_xwb_parse(g_hdr, got, size, &bank, g_entries_tmp, CC_CRATE_MAX_ENTRIES) || entry >= bank.entries_read) {
		cc_file_close(&f);
		snprintf(msg, msg_size, "Bad wave bank or entry");
		return 0;
	}
	const cc_xwb_entry_t *e = &g_entries_tmp[entry];
	if (!e->decodable) {
		cc_file_close(&f);
		snprintf(msg, msg_size, "%s: %s not supported", e->name, cc_xwb_codec_name((cc_xwb_codec_t)e->codec));
		return 0;
	}
	const uint32_t out_ch = cc_xwb_out_channels(e);
	const uint32_t unit = e->codec == CC_XWB_XBOX_ADPCM ? e->block_align : e->channels * (e->bits / 8u);
	const uint32_t frames_per_unit = e->codec == CC_XWB_XBOX_ADPCM ? 64u : 1u;
	const uint32_t units_per_chunk = IO_BYTES / unit;
	const uint32_t max_frames = max_samples / out_ch;
	uint32_t units_left = e->bytes / unit;
	uint32_t done = 0;
	uint64_t off = e->offset;
	while (units_left && done + frames_per_unit <= max_frames) {
		uint32_t units = units_left < units_per_chunk ? units_left : units_per_chunk;
		if ((uint64_t)(done + units * frames_per_unit) > max_frames)
			units = (max_frames - done) / frames_per_unit;
		if (!units)
			break;
		const size_t r = cc_file_pread(&f, g_io, (size_t)units * unit, off);
		const uint32_t ok_units = (uint32_t)(r / unit);
		if (!ok_units)
			break;
		done += cc_xwb_decode(e, g_io, ok_units * unit, dst + (size_t)done * out_ch, max_frames - done);
		off += (uint64_t)ok_units * unit;
		units_left -= ok_units;
		if (ok_units < units)
			break;
	}
	cc_file_close(&f);
	*channels = out_ch;
	*rate = e->rate;
	snprintf(msg, msg_size, "%s [%s]%s", e->name, cc_xwb_codec_name((cc_xwb_codec_t)e->codec),
		units_left ? " (truncated)" : "");
	return done;
}

uint32_t cc_crate_decode_file(const char *path, uint32_t entry_index, int16_t *dst, uint32_t max_samples,
	uint32_t *channels, uint32_t *rate, char *msg, uint32_t msg_size)
{
	if (cc_path_has_ext(path, ".wav"))
		return decode_wav(path, dst, max_samples, channels, rate, msg, msg_size);
	if (cc_path_has_ext(path, ".xwb"))
		return decode_xwb(path, entry_index, dst, max_samples, channels, rate, msg, msg_size);
	if (cc_path_has_ext(path, ".mp3"))
		snprintf(msg, msg_size, "MP3 decoding is not available in this build");
	else if (cc_path_has_ext(path, ".xma"))
		snprintf(msg, msg_size, "XMA decoding is not available (Xbox 360 hardware codec)");
	else
		snprintf(msg, msg_size, "Not an audio file");
	return 0;
}

// --- Worker jobs ---------------------------------------------------------------------------------

static void job_main(void *context)
{
	(void)context;
	const cc_sample_regions_t *r = cc_sample_regions();
	g_job.ok = false;
	g_job.msg[0] = 0;
	switch (g_job.type) {
	case JOB_BROWSE:
		g_job.ok = cc_crate_list_folder(g_job.path, g_list_back);
		cc_str_copy(g_job.msg, sizeof g_job.msg, g_list_back->status);
		break;
	case JOB_BANK:
		g_job.ok = cc_crate_read_bank(g_job.path, g_bank_back);
		g_bank_back->file_index = g_job.file_index;
		if (g_job.ok)
			snprintf(g_job.msg, sizeof g_job.msg, "%s: %u entries, %u playable", g_bank_back->bank.name[0] ?
				g_bank_back->bank.name : cc_path_basename(g_job.path), (unsigned)g_bank_back->bank.entry_count,
				(unsigned)g_bank_back->bank.decodable);
		else
			snprintf(g_job.msg, sizeof g_job.msg, "Not a readable XACT wave bank");
		break;
	case JOB_LOAD:
		g_job.frames = cc_crate_decode_file(g_job.path, g_job.entry, r->lab_source, r->lab_source_samples,
			&g_job.channels, &g_job.rate, g_job.msg, sizeof g_job.msg);
		g_job.ok = g_job.frames > 0;
		break;
	case JOB_STRETCH:
		g_job.ok = cc_lab_stretch(&g_lab, g_job.bpm);
		snprintf(g_job.msg, sizeof g_job.msg, g_job.ok ? "Stretched to %.1f BPM (pitch locked)" : "Stretch failed (%.1f BPM)",
			(double)g_job.bpm);
		break;
	case JOB_EXPORT:
		g_job.cache_path[0] = 0;
		g_job.ok = cc_lab_export_ex(&g_lab, g_job.slot, true, g_job.cache ? g_job.cache_name : NULL, g_job.cache_path,
			sizeof g_job.cache_path);
		if (g_job.ok && g_job.cache)
			snprintf(g_job.msg, sizeof g_job.msg, g_job.cache_path[0] ? "Slice in slot %u, cached locally" :
				"Slice in slot %u (cache write failed)", (unsigned)g_job.slot);
		else
			snprintf(g_job.msg, sizeof g_job.msg, g_job.ok ? "Slice exported to slot %u" : "Slot memory full (slot %u)",
				(unsigned)g_job.slot);
		break;
	default:
		break;
	}
	__atomic_store_n(&g_job_done, 1, __ATOMIC_RELEASE);
}

static bool submit(job_type_t type)
{
	if (!g_ready || g_busy)
		return false;
	g_job.type = (uint8_t)type;
	__atomic_store_n(&g_job_done, 0, __ATOMIC_RELEASE);
	if (!cc_worker_submit(cc_storage_worker(), job_main, NULL))
		return false;
	g_busy = true;
	return true;
}

// --- Core 0 API --------------------------------------------------------------------------------

bool cc_crate_init(void)
{
	const cc_sample_regions_t *r = cc_sample_regions();
	if (!r->lab_work)
		return false;
	cc_lab_init(&g_lab, r->lab_work, r->lab_work_samples);
	g_lab_ready = false;
	g_busy = false;
	g_ready = true;
	return true;
}

bool cc_crate_busy(void)
{
	return g_busy;
}

bool cc_crate_poll(void)
{
	cc_slot_flush();
	if (!g_busy || !__atomic_load_n(&g_job_done, __ATOMIC_ACQUIRE))
		return false;
	g_busy = false;
	cc_str_copy(g_status, sizeof g_status, g_job.msg);
	switch (g_job.type) {
	case JOB_BROWSE: {
		cc_crate_listing_t *t = g_list;
		g_list = g_list_back;
		g_list_back = t;
		g_list->generation = g_list_back->generation + 1;
		g_bank->open = false;
		// Peer items are listed by id ("1A2B3C4D.wav"): show the catalogue title instead (Core 0:
		// the peer's library lives here).
		for (uint32_t i = 0; i < g_list->count; i++)
			if (cc_vfs_drive_of(g_list->files[i].path) == CC_DRIVE_PEER)
				cc_peer_media_title(g_list->files[i].path, g_list->files[i].name, sizeof g_list->files[i].name);
		break;
	}
	case JOB_BANK:
		if (g_job.ok) {
			cc_crate_bank_view_t *t = g_bank;
			g_bank = g_bank_back;
			g_bank_back = t;
			g_bank->generation = g_bank_back->generation + 1;
		}
		break;
	case JOB_LOAD:
		// Peer files are named by catalogue id ("C1E5D2BC.wav"): report the title instead.
		if (g_job.ok && g_job.name[0] && cc_vfs_drive_of(g_job.path) == CC_DRIVE_PEER &&
			!strcmp(g_status, cc_path_basename(g_job.path)))
			cc_str_copy(g_status, sizeof g_status, g_job.name);
		if (g_job.ok) {
			cc_lab_set_source(&g_lab, cc_sample_regions()->lab_source, g_job.frames, g_job.channels, g_job.rate,
				g_job.name);
			cc_str_copy(g_lab_path, sizeof g_lab_path, g_job.path);
			g_lab_ready = true;
		}
		break;
	case JOB_EXPORT:
		cc_slot_flush(); // the worker's commit goes live now
		// A preview export is an audition: play it once the engine has the slot (same command ring,
		// queued after the slot install).
		if (g_job.ok && g_job.slot == CC_CRATE_PREVIEW_SLOT)
			(void)cc_audio_preview_slot(CC_CRATE_PREVIEW_SLOT);
		break;
	default:
		break;
	}
	return true;
}

const char *cc_crate_status(void)
{
	return g_status;
}

bool cc_crate_browse(const char *folder)
{
	if (g_busy || !cc_str_copy(g_job.path, sizeof g_job.path, folder))
		return false;
	cc_str_copy(g_status, sizeof g_status, "Reading audio banks...");
	return submit(JOB_BROWSE);
}

bool cc_crate_browse_item(const cc_crate_item_t *item)
{
	if (!item)
		return false;
	if (item->kind == CC_ITEM_X360_GOD) {
		// GOD data lives inside SVOD Data0000.. parts (a GDFX image split in hash-interleaved
		// blocks); without that reader there are no loose files to list.
		if (g_busy)
			return false;
		g_list->count = 0;
		g_list->generation++;
		g_bank->open = false;
		cc_str_copy(g_list->folder, sizeof g_list->folder, item->path);
		snprintf(g_status, sizeof g_status, "GOD container: audio inside the SVOD image isn't browsable yet");
		cc_str_copy(g_list->status, sizeof g_list->status, g_status);
		return true;
	}
	return cc_crate_browse(item->path);
}

bool cc_crate_open_bank(uint32_t file_index)
{
	if (g_busy || file_index >= g_list->count || g_list->files[file_index].kind != CC_CFILE_XWB)
		return false;
	cc_str_copy(g_job.path, sizeof g_job.path, g_list->files[file_index].path);
	g_job.file_index = file_index;
	return submit(JOB_BANK);
}

void cc_crate_close_bank(void)
{
	if (!g_busy)
		g_bank->open = false;
}

static bool start_load(const char *path, uint32_t entry, const char *name)
{
	if (g_busy)
		return false;
	cc_str_copy(g_job.path, sizeof g_job.path, path);
	cc_str_copy(g_job.name, sizeof g_job.name, name);
	g_job.entry = entry;
	// Detach the lab from the source region before the worker overwrites it.
	g_lab.src = NULL;
	g_lab.src_frames = 0;
	g_lab.work_valid = false;
	g_lab_ready = false;
	cc_str_copy(g_status, sizeof g_status, "Decoding...");
	return submit(JOB_LOAD);
}

bool cc_crate_load(uint32_t file_index, uint32_t entry_index)
{
	if (file_index >= g_list->count)
		return false;
	const cc_crate_file_t *f = &g_list->files[file_index];
	const char *name = f->name;
	if (f->kind == CC_CFILE_XWB && g_bank->open && g_bank->file_index == file_index && entry_index < g_bank->count)
		name = g_bank->entries[entry_index].name;
	return start_load(f->path, entry_index, name);
}

bool cc_crate_load_path(const char *path, uint32_t entry_index)
{
	return start_load(path, entry_index, cc_path_basename(path));
}

bool cc_crate_load_path_named(const char *path, uint32_t entry_index, const char *name)
{
	return start_load(path, entry_index, name && name[0] ? name : cc_path_basename(path));
}

const char *cc_crate_lab_source_path(void)
{
	return g_lab_ready ? g_lab_path : "";
}

bool cc_crate_stretch(float target_bpm)
{
	if (!g_lab_ready)
		return false;
	g_job.bpm = target_bpm;
	return submit(JOB_STRETCH);
}

bool cc_crate_preview(void)
{
	if (!g_lab_ready)
		return false;
	g_job.slot = CC_CRATE_PREVIEW_SLOT;
	g_job.cache = false; // auditions are never cached
	return submit(JOB_EXPORT);
}

int32_t cc_crate_assign(cc_song_t *song, uint32_t track)
{
	if (!g_lab_ready || !song || track >= CC_DRUMKIT_TRACKS || cc_storage_movie_assign_busy())
		return -1;
	const cc_track_t *t = &song->tracks[track];
	uint32_t slot = (t->kit == CC_KIT_USER_WAV && t->sample_slot < CC_CRATE_PREVIEW_SLOT) ? t->sample_slot :
		cc_slot_find_free(0);
	if (slot >= CC_CRATE_PREVIEW_SLOT)
		return -1;
	g_job.slot = slot;
	// A slice from a peer, a disc or a fresh rip is also written to the clip cache, so the project
	// re-opens without the source (peer_media.h).
	g_job.cache = cc_clip_should_cache(g_lab_path);
	cc_str_copy(g_job.cache_name, sizeof g_job.cache_name, g_lab.name);
	if (!submit(JOB_EXPORT))
		return -1;
	// The track points at the slot now; the audio arrives when the export finishes (the engine
	// plays silence on an empty slot meanwhile). The caller publishes the song.
	cc_lab_assign(song, track, slot, g_lab.loop);
	return (int32_t)slot;
}

const cc_crate_listing_t *cc_crate_listing(void)
{
	return g_list;
}

const cc_crate_bank_view_t *cc_crate_bank(void)
{
	return g_bank;
}

cc_chop_lab_t *cc_crate_lab(void)
{
	return &g_lab;
}

bool cc_crate_lab_ready(void)
{
	return g_lab_ready;
}
