#include "disc_ripper.h"

#include <stdio.h>
#include <string.h>

#include "../core/cc_endian.h"
#include "../core/cc_log.h"
#include "../core/cc_thread.h"
#include "title_hdr.h"
#include "wav.h"
#include "worker.h"

// --- Status sequence lock ---------------------------------------------------------------------------
// The worker brackets every update with seq++ (odd = writing); readers retry until they copy a
// stable even sequence. No locks, Core 0 never waits for long.

static void st_begin(cc_rip_status_t *st)
{
	__atomic_add_fetch(&st->seq, 1, __ATOMIC_ACQ_REL);
}

static void st_end(cc_rip_status_t *st)
{
	__atomic_add_fetch(&st->seq, 1, __ATOMIC_RELEASE);
}

static void st_read(const cc_rip_status_t *st, cc_rip_status_t *out)
{
	for (int tries = 0; tries < 1000; tries++) {
		const uint32_t a = __atomic_load_n(&st->seq, __ATOMIC_ACQUIRE);
		if (a & 1u)
			continue;
		memcpy(out, (const void *)st, sizeof *out);
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&st->seq, __ATOMIC_RELAXED) == a)
			return;
	}
	memcpy(out, (const void *)st, sizeof *out); // give up waiting: a torn number for one frame at worst
}

// --- Probe -------------------------------------------------------------------------------------------

const char *cc_disc_kind_name(cc_disc_kind_t kind)
{
	switch (kind) {
	case CC_DISC_DVD_VIDEO:
		return "DVD Video";
	case CC_DISC_X360:
		return "Xbox 360 Disc";
	case CC_DISC_XBOX:
		return "OG Xbox Disc";
	case CC_DISC_DATA:
		return "Data Disc";
	case CC_DISC_AUDIO_CD:
		return "Audio CD";
	default:
		return "No Disc";
	}
}

static uint8_t g_probe_scratch[CC_XEX_HEADER_READ];

bool cc_disc_probe(const char *root, cc_disc_info_t *out)
{
	memset(out, 0, sizeof *out);
	cc_dir_t d;
	if (!cc_dir_open(&d, root)) {
		out->kind = CC_DISC_NONE;
		cc_str_copy(out->kind_name, sizeof out->kind_name, cc_disc_kind_name(CC_DISC_NONE));
		char reason[112];
		CC_FMT(reason, sizeof reason, "No disc mounted. Audio CDs need raw CD-DA access: %s",
			"unsupported by xsdk");
		cc_str_copy(out->reason, sizeof out->reason, reason);
		// An Audio CD can be named only by an optical backend.
		char why[96];
		const cc_optical_backend_t *ob = cc_optical_internal();
		if (ob->available(ob, why, sizeof why))
			out->kind = CC_DISC_AUDIO_CD;
		return false;
	}
	out->mounted = true;
	bool video_ts = false, xex = false, xbe = false;
	cc_dirent_t e;
	while (cc_dir_next(&d, &e)) {
		if (e.is_dir && cc_str_ieq(e.name, "VIDEO_TS"))
			video_ts = true;
		if (!e.is_dir && cc_str_ieq(e.name, "default.xex"))
			xex = true;
		if (!e.is_dir && cc_str_ieq(e.name, "default.xbe"))
			xbe = true;
		if (out->entry_count < CC_RIP_LISTED) {
			cc_disc_entry_t *de = &out->entries[out->entry_count];
			cc_str_copy(de->name, sizeof de->name, e.name);
			de->is_dir = e.is_dir;
			char path[CC_PATH_MAX];
			if (!e.is_dir && cc_path_join(path, sizeof path, d.path, e.name))
				cc_vfs_stat(path, &de->bytes, NULL);
		}
		out->entry_count++;
	}
	cc_dir_close(&d);
	char exe[CC_PATH_MAX];
	cc_title_info_t ti;
	if (xex) {
		out->kind = CC_DISC_X360;
		if (cc_path_join(exe, sizeof exe, root, "default.xex") &&
			cc_title_read(exe, 1, g_probe_scratch, sizeof g_probe_scratch, &ti))
			out->title_id = ti.title_id;
		CC_FMT(out->label, sizeof out->label, "Xbox 360 Game %08X", (unsigned)out->title_id);
	} else if (xbe) {
		out->kind = CC_DISC_XBOX;
		if (cc_path_join(exe, sizeof exe, root, "default.xbe") &&
			cc_title_read(exe, 0, g_probe_scratch, sizeof g_probe_scratch, &ti)) {
			out->title_id = ti.title_id;
			cc_str_copy(out->label, sizeof out->label, ti.name);
		}
		if (!out->label[0])
			cc_str_copy(out->label, sizeof out->label, "OG Xbox Game");
	} else if (video_ts) {
		out->kind = CC_DISC_DVD_VIDEO;
		cc_str_copy(out->label, sizeof out->label, "DVD VIDEO");
	} else {
		out->kind = CC_DISC_DATA;
		cc_str_copy(out->label, sizeof out->label, out->entry_count ? "DATA DISC" : "EMPTY DISC");
	}
	cc_str_copy(out->kind_name, sizeof out->kind_name, cc_disc_kind_name((cc_disc_kind_t)out->kind));
	return true;
}

// --- SCSI-MMC ------------------------------------------------------------------------------------------

void cc_mmc_cdb_read_toc(uint8_t cdb[10], uint16_t alloc_bytes)
{
	memset(cdb, 0, 10);
	cdb[0] = 0x43; // READ TOC/PMA/ATIP
	cdb[1] = 0x00; // LBA addressing (MSF bit clear)
	cdb[2] = 0x00; // format 0: TOC
	cdb[6] = 0x01; // from track 1
	cc_wr_be16(cdb + 7, alloc_bytes);
}

void cc_mmc_cdb_read_cd(uint8_t cdb[12], uint32_t lba, uint32_t sectors)
{
	memset(cdb, 0, 12);
	cdb[0] = 0xBE;          // READ CD
	cdb[1] = 1u << 2;       // expected sector type: CD-DA
	cc_wr_be32(cdb + 2, lba);
	cdb[6] = (uint8_t)(sectors >> 16);
	cdb[7] = (uint8_t)(sectors >> 8);
	cdb[8] = (uint8_t)sectors;
	cdb[9] = 0x10;          // user data only (2352 bytes per CD-DA sector)
}

bool cc_mmc_parse_toc(const uint8_t *buf, size_t len, cc_cd_toc_t *toc)
{
	memset(toc, 0, sizeof *toc);
	if (len < 4)
		return false;
	const uint32_t data_len = cc_rd_be16(buf); // excludes its own 2 bytes
	if (data_len < 2 || data_len + 2u > len || (data_len - 2u) % 8u != 0)
		return false;
	toc->first = buf[2];
	toc->last = buf[3];
	const uint32_t n = (data_len - 2u) / 8u;
	bool leadout = false;
	for (uint32_t i = 0; i < n; i++) {
		const uint8_t *d = buf + 4 + 8 * i;
		const uint8_t track = d[2];
		const uint32_t lba = cc_rd_be32(d + 4);
		if (track == 0xAA) {
			toc->leadout_lba = lba;
			leadout = true;
			continue;
		}
		if (track < 1 || track > 99 || toc->count >= CC_CD_MAX_TRACKS)
			return false;
		cc_cd_track_t *t = &toc->tracks[toc->count++];
		t->number = track;
		t->audio = (d[1] & 0x04) == 0; // control bit 2 set = data track
		t->lba = lba;
	}
	if (!leadout || toc->count == 0)
		return false;
	for (uint32_t i = 0; i < toc->count; i++) {
		const uint32_t end = i + 1 < toc->count ? toc->tracks[i + 1].lba : toc->leadout_lba;
		if (end <= toc->tracks[i].lba)
			return false;
		toc->tracks[i].sectors = end - toc->tracks[i].lba;
	}
	return true;
}

void cc_cd_track_time(const cc_cd_track_t *t, char *out, size_t out_size)
{
	const uint32_t s = t->sectors / CC_CD_SECTORS_PER_SECOND;
	CC_FMT(out, out_size, "%u:%02u", (unsigned)(s / 60), (unsigned)(s % 60));
}

static bool internal_available(const cc_optical_backend_t *self, char *reason, size_t reason_size)
{
	(void)self;
	cc_str_copy(reason, reason_size,
		"Raw CD-DA / SCSI-MMC access is unsupported by xsdk (needs IOCTL_SCSI_PASS_THROUGH_DIRECT on \\Device\\Cdrom0)");
	return false;
}

static bool internal_read_toc(const cc_optical_backend_t *self, cc_cd_toc_t *toc)
{
	(void)self;
	memset(toc, 0, sizeof *toc);
	return false;
}

static bool internal_read_audio(const cc_optical_backend_t *self, uint32_t lba, uint32_t sectors, uint8_t *buf)
{
	(void)self;
	(void)lba;
	(void)sectors;
	(void)buf;
	return false;
}

static const cc_optical_backend_t g_internal = { "xsdk internal drive", internal_available, internal_read_toc,
	internal_read_audio, NULL };

const cc_optical_backend_t *cc_optical_internal(void)
{
	return &g_internal;
}

// --- Copy engine ---------------------------------------------------------------------------------------

typedef struct {
	const cc_rip_request_t *req;
	cc_rip_control_t *ctl;
	cc_rip_status_t *st;
	uint8_t *buf;
	uint32_t chunk;
	uint64_t window_start_us, window_bytes;
	uint64_t last_update_us;
	bool failed;
} rip_t;

static uint8_t g_rip_buf[CC_RIP_CHUNK_DEFAULT];

static bool rip_cancelled(rip_t *r)
{
	return __atomic_load_n(&r->ctl->cancel, __ATOMIC_ACQUIRE);
}

// Blocks while paused (sleeping; the worker stays idle). Returns false if cancelled.
static bool rip_wait(rip_t *r)
{
	if (__atomic_load_n(&r->ctl->pause, __ATOMIC_ACQUIRE)) {
		st_begin(r->st);
		r->st->state = CC_RIP_PAUSED;
		r->st->mb_per_s = 0.0f;
		st_end(r->st);
		while (__atomic_load_n(&r->ctl->pause, __ATOMIC_ACQUIRE) && !rip_cancelled(r))
			cc_thread_sleep_ms(20);
		st_begin(r->st);
		r->st->state = CC_RIP_RUNNING;
		st_end(r->st);
		r->window_start_us = cc_time_us();
		r->window_bytes = 0;
	}
	return !rip_cancelled(r);
}

static void rip_progress(rip_t *r, uint64_t bytes, bool cd)
{
	const uint64_t now = cc_time_us();
	r->window_bytes += bytes;
	st_begin(r->st);
	r->st->bytes_done += bytes;
	const uint64_t span = now - r->window_start_us;
	if (span >= 250000) {
		// Rate over the last ~quarter second, smoothed.
		const float inst = (float)r->window_bytes / ((float)span * 1e-6f) / (1024.0f * 1024.0f);
		r->st->mb_per_s = r->st->mb_per_s > 0.0f ? r->st->mb_per_s * 0.7f + inst * 0.3f : inst;
		if (cd)
			r->st->speed_x = r->st->mb_per_s * 1024.0f * 1024.0f / (CC_CD_SECTOR * CC_CD_SECTORS_PER_SECOND);
		r->window_start_us = now;
		r->window_bytes = 0;
	}
	if (r->st->mb_per_s > 0.01f && r->st->bytes_total > r->st->bytes_done)
		r->st->eta_s = (uint32_t)((float)(r->st->bytes_total - r->st->bytes_done) / (r->st->mb_per_s * 1024.0f * 1024.0f));
	else if (r->st->bytes_total <= r->st->bytes_done)
		r->st->eta_s = 0;
	st_end(r->st);
}

static void measure(const char *dir, uint32_t depth, uint64_t *bytes, uint32_t *files)
{
	cc_dir_t d;
	if (depth > 16 || !cc_dir_open(&d, dir))
		return;
	cc_dirent_t e;
	while (cc_dir_next(&d, &e)) {
		char path[CC_PATH_MAX];
		if (!cc_path_join(path, sizeof path, d.path, e.name))
			continue;
		if (e.is_dir) {
			measure(path, depth + 1, bytes, files);
		} else {
			uint64_t size = 0;
			cc_vfs_stat(path, &size, NULL);
			*bytes += size;
			(*files)++;
		}
	}
	cc_dir_close(&d);
}

static bool copy_file(rip_t *r, const char *src, const char *dst)
{
	char part[CC_PATH_MAX];
	if (!cc_fmt(part, sizeof part, "%s.part", dst))
		return false;
	cc_file_t in, out;
	if (!cc_file_open_read(&in, src))
		return false;
	if (!cc_file_create(&out, part)) {
		cc_file_close(&in);
		return false;
	}
	st_begin(r->st);
	cc_str_copy(r->st->current, sizeof r->st->current, cc_path_basename(src));
	st_end(r->st);
	bool ok = true;
	for (;;) {
		if (!rip_wait(r)) {
			ok = false;
			break;
		}
		const size_t n = cc_file_read(&in, r->buf, r->chunk);
		if (n == 0)
			break;
		if (!cc_file_write(&out, r->buf, n)) {
			ok = false;
			r->failed = true;
			break;
		}
		rip_progress(r, n, false);
		if (r->req->throttle_ms)
			cc_thread_sleep_ms(r->req->throttle_ms);
		if (n < r->chunk)
			break;
	}
	cc_file_close(&in);
	cc_file_close(&out); // both closed before rename/remove (FATX)
	if (!ok) {
		cc_vfs_remove(part);
		return false;
	}
	if (!cc_vfs_rename_replace(part, dst)) {
		r->failed = true;
		return false;
	}
	st_begin(r->st);
	r->st->files_done++;
	st_end(r->st);
	return true;
}

static bool copy_tree(rip_t *r, const char *src, const char *dst, uint32_t depth)
{
	cc_dir_t d;
	if (depth > 16 || !cc_vfs_mkdirs(dst) || !cc_dir_open(&d, src)) {
		r->failed = true;
		return false;
	}
	cc_dirent_t e;
	bool ok = true;
	while (ok && cc_dir_next(&d, &e)) {
		char s[CC_PATH_MAX], t[CC_PATH_MAX], fat[CC_FATX_NAME_MAX + 1];
		cc_fatx_name(e.name, fat, sizeof fat, CC_FATX_NAME_MAX); // FATX: 42 characters max
		if (!cc_path_join(s, sizeof s, d.path, e.name) || !cc_path_join(t, sizeof t, dst, fat))
			continue;
		ok = e.is_dir ? copy_tree(r, s, t, depth + 1) : copy_file(r, s, t);
		if (!ok && !rip_cancelled(r) && !r->failed)
			ok = true; // one unreadable file (a scratched sector) doesn't end the rip
	}
	cc_dir_close(&d);
	return ok;
}

static void rip_begin(rip_t *r, const cc_rip_request_t *req, cc_rip_control_t *ctl, cc_rip_status_t *st)
{
	memset(r, 0, sizeof *r);
	r->req = req;
	r->ctl = ctl;
	r->st = st;
	r->buf = g_rip_buf;
	r->chunk = req->chunk_bytes && req->chunk_bytes <= sizeof g_rip_buf ? req->chunk_bytes : (uint32_t)sizeof g_rip_buf;
	r->window_start_us = cc_time_us();
}

static void dest_folder(const cc_rip_request_t *req, char *out, size_t out_size)
{
	char fat[CC_FATX_NAME_MAX + 1];
	cc_fatx_name(req->title[0] ? req->title : "Rip", fat, sizeof fat, CC_FATX_NAME_MAX);
	if (!cc_path_join(out, out_size, req->dest_root[0] ? req->dest_root : CC_RIP_DEFAULT_DEST, fat))
		cc_str_copy(out, out_size, CC_RIP_DEFAULT_DEST);
}

static bool rip_finish(rip_t *r, bool ok)
{
	st_begin(r->st);
	if (rip_cancelled(r)) {
		r->st->state = CC_RIP_CANCELLED;
		cc_str_copy(r->st->message, sizeof r->st->message, "Extraction cancelled");
	} else if (ok && !r->failed) {
		r->st->state = CC_RIP_DONE;
		CC_FMT(r->st->message, sizeof r->st->message, "Ripped %u files (%.1f MB)", (unsigned)r->st->files_done,
			(double)r->st->bytes_done / (1024.0 * 1024.0));
	} else {
		r->st->state = CC_RIP_FAILED;
		if (!r->st->message[0])
			cc_str_copy(r->st->message, sizeof r->st->message, "Extraction failed (read or write error)");
	}
	r->st->mb_per_s = 0.0f;
	r->st->eta_s = 0;
	st_end(r->st);
	return r->st->state == CC_RIP_DONE;
}

bool cc_rip_copy_run(const cc_rip_request_t *req, cc_rip_control_t *ctl, cc_rip_status_t *st)
{
	rip_t r;
	rip_begin(&r, req, ctl, st);
	char dest[CC_PATH_MAX];
	dest_folder(req, dest, sizeof dest);
	uint64_t bytes = 0;
	uint32_t files = 0;
	measure(req->source, 0, &bytes, &files);
	st_begin(st);
	st->state = CC_RIP_RUNNING;
	CC_FMT(st->title, sizeof st->title, "%s%s%s%s", req->title, req->kind_name[0] ? " [" : "", req->kind_name,
		req->kind_name[0] ? "]" : "");
	cc_str_copy(st->source, sizeof st->source, req->source);
	cc_str_copy(st->dest, sizeof st->dest, dest);
	st->bytes_total = bytes;
	st->bytes_done = 0;
	st->files_total = files;
	st->files_done = 0;
	st->mb_per_s = st->speed_x = 0.0f;
	st->eta_s = 0;
	st->message[0] = 0;
	st_end(st);
	bool ok = files > 0 || cc_vfs_exists(req->source);
	if (!ok) {
		st_begin(st);
		cc_str_copy(st->message, sizeof st->message, "Source not readable");
		st_end(st);
		r.failed = true;
	} else {
		ok = copy_tree(&r, req->source, dest, 0);
	}
	return rip_finish(&r, ok);
}

bool cc_rip_cd_run(const cc_rip_request_t *req, cc_rip_control_t *ctl, cc_rip_status_t *st)
{
	rip_t r;
	rip_begin(&r, req, ctl, st);
	const cc_optical_backend_t *ob = req->optical ? req->optical : cc_optical_internal();
	char reason[112];
	st_begin(st);
	st->state = CC_RIP_RUNNING;
	st->message[0] = 0;
	st->bytes_done = st->bytes_total = 0;
	st->files_done = st->files_total = 0;
	st_end(st);
	static cc_cd_toc_t toc;
	if (!ob->available(ob, reason, sizeof reason) || !ob->read_toc(ob, &toc)) {
		st_begin(st);
		cc_str_copy(st->message, sizeof st->message, ob->available(ob, reason, sizeof reason) ? "Cannot read the TOC" : reason);
		st_end(st);
		r.failed = true;
		return rip_finish(&r, false);
	}
	char dest[CC_PATH_MAX];
	dest_folder(req, dest, sizeof dest);
	uint64_t total = 0;
	uint32_t tracks = 0;
	for (uint32_t i = 0; i < toc.count; i++)
		if (toc.tracks[i].audio && (!req->cd_track_mask || (req->cd_track_mask >> i) & 1u)) {
			total += (uint64_t)toc.tracks[i].sectors * CC_CD_SECTOR;
			tracks++;
		}
	st_begin(st);
	CC_FMT(st->title, sizeof st->title, "%s [Audio CD]", req->title[0] ? req->title : "Audio CD");
	cc_str_copy(st->source, sizeof st->source, ob->name);
	cc_str_copy(st->dest, sizeof st->dest, dest);
	st->bytes_total = total;
	st->files_total = tracks;
	st_end(st);
	bool ok = cc_vfs_mkdirs(dest);
	const uint32_t per_read = r.chunk / CC_CD_SECTOR ? r.chunk / CC_CD_SECTOR : 1;
	for (uint32_t i = 0; ok && i < toc.count; i++) {
		const cc_cd_track_t *t = &toc.tracks[i];
		if (!t->audio || (req->cd_track_mask && !((req->cd_track_mask >> i) & 1u)))
			continue;
		char name[32], path[CC_PATH_MAX], part[CC_PATH_MAX];
		CC_FMT(name, sizeof name, "Track %02u.wav", (unsigned)t->number);
		if (!cc_path_join(path, sizeof path, dest, name) || !cc_fmt(part, sizeof part, "%s.part", path)) {
			ok = false;
			break;
		}
		st_begin(st);
		cc_str_copy(st->current, sizeof st->current, name);
		st_end(st);
		cc_file_t f;
		const uint64_t bytes = (uint64_t)t->sectors * CC_CD_SECTOR;
		uint8_t hdr[CC_WAV_HEADER_BYTES];
		cc_wav_write_header(hdr, 44100, 2, 16, (uint32_t)bytes);
		if (!cc_file_create(&f, part) || !cc_file_write(&f, hdr, sizeof hdr)) {
			r.failed = true;
			ok = false;
			break;
		}
		for (uint32_t s = 0; ok && s < t->sectors;) {
			if (!rip_wait(&r)) {
				ok = false;
				break;
			}
			const uint32_t n = t->sectors - s < per_read ? t->sectors - s : per_read;
			// CD-DA sectors are little-endian 16-bit stereo already: straight into the WAV.
			if (!ob->read_audio(ob, t->lba + s, n, r.buf) || !cc_file_write(&f, r.buf, (size_t)n * CC_CD_SECTOR)) {
				r.failed = true;
				ok = false;
				break;
			}
			s += n;
			rip_progress(&r, (uint64_t)n * CC_CD_SECTOR, true);
			if (req->throttle_ms)
				cc_thread_sleep_ms(req->throttle_ms);
		}
		cc_file_close(&f);
		if (!ok || !cc_vfs_rename_replace(part, path)) {
			cc_vfs_remove(part);
			ok = false;
			break;
		}
		st_begin(st);
		st->files_done++;
		st_end(st);
	}
	return rip_finish(&r, ok);
}

// --- Core 0 front end --------------------------------------------------------------------------------

static cc_rip_status_t g_status;
static cc_rip_control_t g_ctl;
static cc_rip_request_t g_req;
static cc_disc_info_t g_disc, g_disc_back;
static uint32_t g_probe_done;
static bool g_probe_busy;
static bool g_disc_valid;
static bool g_rip_is_cd;

static void probe_job(void *context)
{
	(void)context;
	if (!cc_disc_probe("dvd:\\", &g_disc_back)) {
		// No disc: the playlist shows what was ripped before ("Content from inserted disc or HDD
		// folder").
		cc_dir_t d;
		cc_dirent_t e;
		if (cc_dir_open(&d, CC_RIP_DEFAULT_DEST)) {
			while (cc_dir_next(&d, &e)) {
				if (g_disc_back.entry_count < CC_RIP_LISTED) {
					cc_disc_entry_t *de = &g_disc_back.entries[g_disc_back.entry_count];
					cc_str_copy(de->name, sizeof de->name, e.name);
					de->is_dir = e.is_dir;
				}
				g_disc_back.entry_count++;
			}
			cc_dir_close(&d);
		}
	}
	__atomic_store_n(&g_probe_done, 1, __ATOMIC_RELEASE);
}

static void rip_job(void *context)
{
	(void)context;
	if (g_rip_is_cd)
		cc_rip_cd_run(&g_req, &g_ctl, &g_status);
	else
		cc_rip_copy_run(&g_req, &g_ctl, &g_status);
	CC_LOGI("ripper", "%s: %s", g_status.title, g_status.message);
}

bool cc_ripper_probe_disc(void)
{
	if (g_probe_busy)
		return false;
	__atomic_store_n(&g_probe_done, 0, __ATOMIC_RELEASE);
	g_probe_busy = cc_worker_submit(cc_ripper_worker(), probe_job, NULL);
	return g_probe_busy;
}

const cc_disc_info_t *cc_ripper_disc(void)
{
	if (g_probe_busy && __atomic_load_n(&g_probe_done, __ATOMIC_ACQUIRE)) {
		g_disc = g_disc_back;
		g_disc_valid = true;
		g_probe_busy = false;
	}
	return &g_disc;
}

bool cc_ripper_disc_ready(void)
{
	cc_ripper_disc();
	return g_disc_valid;
}

bool cc_ripper_active(void)
{
	const uint32_t s = __atomic_load_n(&g_status.state, __ATOMIC_ACQUIRE);
	return s == CC_RIP_RUNNING || s == CC_RIP_PAUSED;
}

static bool start(bool cd)
{
	if (cc_ripper_active())
		return false;
	g_rip_is_cd = cd;
	__atomic_store_n(&g_ctl.pause, false, __ATOMIC_RELEASE);
	__atomic_store_n(&g_ctl.cancel, false, __ATOMIC_RELEASE);
	// Visible as running at once (the job fills in totals when it starts).
	st_begin(&g_status);
	g_status.state = CC_RIP_RUNNING;
	g_status.bytes_done = g_status.bytes_total = 0;
	g_status.mb_per_s = 0.0f;
	CC_FMT(g_status.title, sizeof g_status.title, "%s", g_req.title);
	cc_str_copy(g_status.message, sizeof g_status.message, "Preparing...");
	st_end(&g_status);
	if (!cc_worker_submit(cc_ripper_worker(), rip_job, NULL)) {
		st_begin(&g_status);
		g_status.state = CC_RIP_FAILED;
		st_end(&g_status);
		return false;
	}
	return true;
}

bool cc_ripper_start_folder(const char *source, const char *dest_root, const char *title, const char *kind_name)
{
	if (cc_ripper_active())
		return false;
	memset(&g_req, 0, sizeof g_req);
	cc_str_copy(g_req.source, sizeof g_req.source, source);
	cc_str_copy(g_req.dest_root, sizeof g_req.dest_root, dest_root && dest_root[0] ? dest_root : CC_RIP_DEFAULT_DEST);
	cc_str_copy(g_req.title, sizeof g_req.title, title && title[0] ? title : cc_path_basename(source));
	cc_str_copy(g_req.kind_name, sizeof g_req.kind_name, kind_name ? kind_name : "");
	return start(false);
}

bool cc_ripper_start_disc(const char *dest_root)
{
	if (cc_ripper_active() || !cc_ripper_disc_ready())
		return false;
	const cc_disc_info_t *d = &g_disc;
	if (d->kind == CC_DISC_AUDIO_CD) {
		memset(&g_req, 0, sizeof g_req);
		cc_str_copy(g_req.dest_root, sizeof g_req.dest_root, dest_root && dest_root[0] ? dest_root : CC_RIP_DEFAULT_DEST);
		cc_str_copy(g_req.title, sizeof g_req.title, "Audio CD");
		g_req.optical = cc_optical_internal();
		return start(true);
	}
	if (!d->mounted)
		return false;
	return cc_ripper_start_folder("dvd:\\", dest_root, d->label, d->kind_name);
}

void cc_ripper_pause(bool paused)
{
	__atomic_store_n(&g_ctl.pause, paused, __ATOMIC_RELEASE);
}

void cc_ripper_toggle_pause(void)
{
	cc_ripper_pause(!__atomic_load_n(&g_ctl.pause, __ATOMIC_ACQUIRE));
}

bool cc_ripper_paused(void)
{
	return __atomic_load_n(&g_ctl.pause, __ATOMIC_ACQUIRE);
}

void cc_ripper_cancel(void)
{
	__atomic_store_n(&g_ctl.cancel, true, __ATOMIC_RELEASE);
}

void cc_ripper_snapshot(cc_rip_status_t *out)
{
	st_read(&g_status, out);
}
