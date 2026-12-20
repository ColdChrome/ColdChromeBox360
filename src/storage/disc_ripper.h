// ColdChromeBox360 - Core 2 background disc ripper (storage_crate).
// Song Player "CD / DVD RIP & PLAYLIST" (ui_concepts/03), Quick Menu extraction card and the
// persistent top-right toast (ui_concepts/11): title, progress, MB/s, ETA, destination, X pause,
// Y cancel.
//
// Backends:
//   (a) dvd: file-level copy. Whatever the console's kernel mounts as files on the internal drive -
//       data DVDs (VIDEO_TS / .vob / .iso files), and Xbox 360 or OG Xbox game discs where the kernel
//       exposes their file system through dvd: (an RGH console mounts authenticated retail discs) -
//       is copied file by file to hdd:\Samples\Ripped\<title>\ (or usb0:\...). The probe reports
//       what it found, or clearly that nothing is mountable. Any folder (an HDD game, a USB stick)
//       can be ripped the same way.
//   (b) cc_optical_backend_t: raw sector access for Audio CDs (CD-DA has no file system, so dvd:
//       never shows it) and for USB optical drives, through SCSI-MMC READ TOC (0x43) and READ CD
//       (0xBE). The rip pipeline (TOC parse, 2352-byte CD-DA sectors -> 44.1 kHz 16-bit stereo RIFF
//       WAV, progress, x-speed) is complete and tested against a simulated drive; the console
//       transport is behind a capability check that reports "unsupported by xsdk". Implementing it
//       needs, from xboxkrnl:
//         ObReferenceObjectByName("\Device\Cdrom0", IoDeviceObjectType) -> device object
//         IoSynchronousDeviceIoControlRequest(IOCTL_SCSI_PASS_THROUGH_DIRECT = 0x0004D014, device,
//             SCSI_PASS_THROUGH_DIRECT {Length, CdbLength 10/12, DataIn, DataTransferLength,
//             TimeOutValue, DataBuffer, Cdb[16]}, ...) carrying the CDBs below
//         ObDereferenceObject(device)
//       xsdk's kernel.h declares the first two (milestones 69/77, "not in Xenia") but xsdk neither
//       documents nor tests SCSI pass-through on the optical drive, and the console's
//       SCSI_PASS_THROUGH_DIRECT layout and the drive firmware's acceptance of READ CD are unverified,
//       so the backend stays off until it can be validated on hardware. USB optical drives also
//       need a mass-storage class path that xsdk does not expose.
//
// All copying runs on the dedicated "ripper" worker (Core 2, low priority), so a long rip never
// stalls a crate scan. Status crosses to Core 0 through a sequence lock (cc_ripper_snapshot).
#ifndef CC_DISC_RIPPER_H
#define CC_DISC_RIPPER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "vfs.h"

#define CC_RIP_DEFAULT_DEST "hdd:\\Samples\\Ripped"

enum {
	CC_RIP_LISTED = 8,
	CC_CD_MAX_TRACKS = 99,
	CC_CD_SECTOR = 2352,           // CD-DA: 588 stereo frames of 16-bit little-endian PCM
	CC_CD_SECTORS_PER_SECOND = 75,
	CC_RIP_CHUNK_DEFAULT = 1024 * 1024,
};

typedef enum {
	CC_DISC_NONE = 0,     // nothing mounted on dvd:
	CC_DISC_DVD_VIDEO,
	CC_DISC_X360,
	CC_DISC_XBOX,
	CC_DISC_DATA,
	CC_DISC_AUDIO_CD,     // only through an optical backend
} cc_disc_kind_t;

typedef struct {
	char name[64];
	uint64_t bytes;
	bool is_dir;
} cc_disc_entry_t;

typedef struct {
	uint8_t kind;          // cc_disc_kind_t
	bool mounted;
	char label[64];        // "Halo 3", "DVD VIDEO", ...
	char kind_name[32];    // "Xbox 360 Disc"
	char reason[112];      // why nothing can be ripped (kind NONE)
	uint32_t title_id;
	uint32_t entry_count;  // top-level entries (first CC_RIP_LISTED kept)
	cc_disc_entry_t entries[CC_RIP_LISTED];
} cc_disc_info_t;

// Probes a root ("dvd:\" normally) for what it holds. Synchronous file-system reads.
bool cc_disc_probe(const char *root, cc_disc_info_t *out);
const char *cc_disc_kind_name(cc_disc_kind_t kind);

// --- Raw optical access (SCSI-MMC) ----------------------------------------------------------------
typedef struct {
	uint8_t number;
	bool audio;
	uint32_t lba;      // start sector
	uint32_t sectors;  // length
} cc_cd_track_t;

typedef struct {
	uint8_t first, last;
	uint32_t count;
	uint32_t leadout_lba;
	cc_cd_track_t tracks[CC_CD_MAX_TRACKS];
} cc_cd_toc_t;

typedef struct cc_optical_backend {
	const char *name;
	// Capability check: false (with a reason) when the transport isn't usable.
	bool (*available)(const struct cc_optical_backend *self, char *reason, size_t reason_size);
	bool (*read_toc)(const struct cc_optical_backend *self, cc_cd_toc_t *toc);
	// Reads `sectors` CD-DA sectors (2352 bytes each) from lba into buf.
	bool (*read_audio)(const struct cc_optical_backend *self, uint32_t lba, uint32_t sectors, uint8_t *buf);
	void *context;
} cc_optical_backend_t;

// The console's internal drive through xsdk: always reports unsupported (see above).
const cc_optical_backend_t *cc_optical_internal(void);
// SCSI-MMC command blocks (pure; what a transport sends).
void cc_mmc_cdb_read_toc(uint8_t cdb[10], uint16_t alloc_bytes);
void cc_mmc_cdb_read_cd(uint8_t cdb[12], uint32_t lba, uint32_t sectors);
// Parses a READ TOC (format 0, LBA addressing) response.
bool cc_mmc_parse_toc(const uint8_t *buf, size_t len, cc_cd_toc_t *toc);
// "2:14" style length of a track.
void cc_cd_track_time(const cc_cd_track_t *t, char *out, size_t out_size);

// --- Ripper ------------------------------------------------------------------------------------------
typedef enum {
	CC_RIP_IDLE = 0,
	CC_RIP_RUNNING,
	CC_RIP_PAUSED,
	CC_RIP_DONE,
	CC_RIP_FAILED,
	CC_RIP_CANCELLED,
} cc_rip_state_t;

typedef struct {
	uint32_t seq;             // sequence lock: odd while the worker is writing
	uint32_t state;           // cc_rip_state_t
	char title[64];           // "Halo 3 [Xbox 360 Disc]"
	char source[CC_PATH_MAX];
	char dest[CC_PATH_MAX];   // folder being written
	char current[64];         // file being copied
	char message[96];
	uint64_t bytes_total, bytes_done;
	uint32_t files_total, files_done;
	float mb_per_s;
	float speed_x;            // CD rips: x 176.4 KB/s
	uint32_t eta_s;
} cc_rip_status_t;

typedef struct {
	char source[CC_PATH_MAX];      // folder to copy (file-level) - ignored for CD rips
	char dest_root[CC_PATH_MAX];   // e.g. CC_RIP_DEFAULT_DEST; a <title> folder is made inside
	char title[64];
	char kind_name[32];
	uint32_t chunk_bytes;          // 0 = 1 MB
	uint32_t throttle_ms;          // sleep per chunk (tests; 0 = full speed)
	// CD rips (optical backend):
	const cc_optical_backend_t *optical;
	uint32_t cd_track_mask;        // bit per track index; 0 = all audio tracks
} cc_rip_request_t;

typedef struct {
	bool pause;
	bool cancel;
} cc_rip_control_t;

// Synchronous rips (the worker job; tests). status is updated through the sequence lock.
bool cc_rip_copy_run(const cc_rip_request_t *req, cc_rip_control_t *ctl, cc_rip_status_t *status);
bool cc_rip_cd_run(const cc_rip_request_t *req, cc_rip_control_t *ctl, cc_rip_status_t *status);

// Core 0 API (needs the ripper worker, storage.h).
// Probes dvd: on the ripper worker; result through cc_ripper_disc().
bool cc_ripper_probe_disc(void);
const cc_disc_info_t *cc_ripper_disc(void);
bool cc_ripper_disc_ready(void);
// Rips the inserted disc (file level, or the optical backend for an Audio CD) to dest_root.
bool cc_ripper_start_disc(const char *dest_root);
// Rips any folder (an installed game's folder, a USB stick) to dest_root.
bool cc_ripper_start_folder(const char *source, const char *dest_root, const char *title, const char *kind_name);
void cc_ripper_pause(bool paused);   // Quick Menu card X
void cc_ripper_toggle_pause(void);
void cc_ripper_cancel(void);         // Quick Menu card Y
bool cc_ripper_paused(void);         // the requested pause state (shown at once)
bool cc_ripper_active(void);         // running or paused
// Consistent copy of the status for the UI.
void cc_ripper_snapshot(cc_rip_status_t *out);

#endif
