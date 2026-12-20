// ColdChromeBox360 - drives, paths and plain file I/O for the storage modules (storage_crate).
//
// Paths are written the console's way everywhere in this code: a drive prefix, backslashes,
// "hdd:\Games\Halo3\default.xex". xsdk's POSIX layer takes them as they are (docs/GUIDE.md "Files
// and paths": hdd:, usb0:..usb2:, mu0:/mu1:, dvd:, game:). The legacy spellings people type and the
// reference renders show ("Hdd1:", "Usb:", "Mu:") are accepted and canonicalised.
//
// On the host (unit tests, tools) the same code runs against a directory tree: cc_vfs_set_host_root
// maps "hdd:\X" to "<root>/hdd/X", "usb0:\X" to "<root>/usb0/X", and so on, so scanners, the ripper
// and the project writer are exercised on real files without a console.
//
// File I/O is POSIX open/read/write (no stdio): no hidden heap buffers, no locale, and the same
// behaviour on newlib and glibc. FATX limits apply on the console: 42-character names, and an open
// file can't be renamed or removed (xsdk docs/PITFALLS.md), so every writer closes before renaming.
#ifndef CC_VFS_H
#define CC_VFS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
	CC_PATH_MAX = 256,
	CC_FATX_NAME_MAX = 42,
	CC_NAME_MAX = 128, // longest directory-entry name we keep (FATX has 42; host trees may have more)
};

typedef enum {
	CC_DRIVE_HDD = 0,
	CC_DRIVE_USB0,
	CC_DRIVE_USB1,
	CC_DRIVE_USB2,
	CC_DRIVE_DVD,
	CC_DRIVE_GAME,
	CC_DRIVE_MU0,
	CC_DRIVE_MU1,
	CC_DRIVE_COUNT,
	CC_DRIVE_NONE = 0xFF,
} cc_drive_t;

// Host only: the directory standing in for the console's drives (NULL or "" = current directory).
void cc_vfs_set_host_root(const char *dir);

// Canonical prefix "hdd:", display name "HDD1:" (as the reference renders write drives).
const char *cc_vfs_drive_prefix(cc_drive_t d);
const char *cc_vfs_drive_display(cc_drive_t d);
// Which drive a path is on (CC_DRIVE_NONE for a relative or host-absolute path).
cc_drive_t cc_vfs_drive_of(const char *path);
// Canonical spelling: lower-case known drive, backslashes, no doubled or trailing separators
// (a drive root keeps its one: "hdd:\"). Returns false if it doesn't fit.
bool cc_vfs_normalize(const char *path, char *out, size_t out_size);
// The path handed to open()/opendir(): canonical on the console, mapped under the root on the host.
bool cc_vfs_native(const char *path, char *out, size_t out_size);
// "HDD1:\Games\Halo3" for the UI.
void cc_vfs_display(const char *path, char *out, size_t out_size);

// Bounded formatting for display strings where truncation is acceptable (vsnprintf behind a call,
// so GCC's -Wformat-truncation doesn't flag every long path that can't actually occur). Returns
// false if the output was truncated.
bool cc_fmt(char *buf, size_t size, const char *format, ...) __attribute__((format(printf, 3, 4)));
#define CC_FMT(buf, size, ...) ((void)cc_fmt((buf), (size), __VA_ARGS__))

// --- Path strings ------------------------------------------------------------------------------
bool cc_path_join(char *out, size_t out_size, const char *dir, const char *name);
const char *cc_path_basename(const char *path);
void cc_path_parent(const char *path, char *out, size_t out_size);
bool cc_path_has_ext(const char *path, const char *ext); // ext with the dot: ".wav"; case-insensitive
bool cc_str_ieq(const char *a, const char *b);
bool cc_str_iprefix(const char *s, const char *prefix);
// Copies with truncation, always terminated; returns false if it truncated.
bool cc_str_copy(char *dst, size_t dst_size, const char *src);
// A file or folder name the console's FATX accepts: printable ASCII minus FATX's reserved
// characters (replaced by '_'), at most max_len (<= 42) characters, never empty.
void cc_fatx_name(const char *in, char *out, size_t out_size, size_t max_len);

// --- Files --------------------------------------------------------------------------------------
typedef struct {
	int fd;
} cc_file_t;

bool cc_file_open_read(cc_file_t *f, const char *path);
// Creates or truncates.
bool cc_file_create(cc_file_t *f, const char *path);
// Full reads / writes (loops over short transfers). read returns bytes read (< n only at EOF).
size_t cc_file_read(cc_file_t *f, void *buf, size_t n);
size_t cc_file_pread(cc_file_t *f, void *buf, size_t n, uint64_t offset);
bool cc_file_write(cc_file_t *f, const void *buf, size_t n);
bool cc_file_pwrite(cc_file_t *f, const void *buf, size_t n, uint64_t offset);
bool cc_file_seek(cc_file_t *f, uint64_t offset);
uint64_t cc_file_size(cc_file_t *f);
void cc_file_close(cc_file_t *f);

bool cc_vfs_stat(const char *path, uint64_t *size, bool *is_dir);
bool cc_vfs_exists(const char *path);
// mkdir -p (each component; existing folders are fine).
bool cc_vfs_mkdirs(const char *path);
bool cc_vfs_remove(const char *path);
// rename that replaces an existing target (removed first: FATX's rename does not overwrite).
bool cc_vfs_rename_replace(const char *from, const char *to);
// Reads a whole file into buf (fails if larger than cap).
bool cc_vfs_read_all(const char *path, void *buf, size_t cap, size_t *len);
// Writes "<path>.part", closes it, then renames it over path: a crash leaves the old file intact.
bool cc_vfs_write_atomic(const char *path, const void *data, size_t n);

// --- Directories ---------------------------------------------------------------------------------
typedef struct {
	void *dir; // DIR *
	char path[CC_PATH_MAX];
} cc_dir_t;

typedef struct {
	char name[CC_NAME_MAX];
	bool is_dir;
} cc_dirent_t;

bool cc_dir_open(cc_dir_t *d, const char *path);
// Skips "." and "..". Returns false at the end.
bool cc_dir_next(cc_dir_t *d, cc_dirent_t *e);
void cc_dir_close(cc_dir_t *d);

#endif
