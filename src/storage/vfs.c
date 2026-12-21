#include "vfs.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../core/cc_platform.h"
#include "../core/cc_thread.h"
#include "../net/peer_stream.h"

#ifndef O_BINARY
#define O_BINARY 0
#endif

typedef struct {
	const char *prefix;  // canonical, with the colon
	const char *display; // the reference renders' spelling
	const char *host_dir;
} cc_drive_info_t;

static const cc_drive_info_t g_drives[CC_DRIVE_COUNT] = {
	{ "hdd:", "HDD1:", "hdd" },
	{ "usb0:", "USB0:", "usb0" },
	{ "usb1:", "USB1:", "usb1" },
	{ "usb2:", "USB2:", "usb2" },
	{ "dvd:", "DVD:", "dvd" },
	{ "game:", "GAME:", "game" },
	{ "mu0:", "MU0:", "mu0" },
	{ "mu1:", "MU1:", "mu1" },
};

// Spellings that mean a canonical drive (xsdk's own aliases plus the XDK-era "Hdd1:").
static const struct {
	const char *alias;
	cc_drive_t drive;
} g_aliases[] = {
	{ "hdd1:", CC_DRIVE_HDD },
	{ "usb:", CC_DRIVE_USB0 },
	{ "mu:", CC_DRIVE_MU0 },
};

static const char *const g_peer_prefix[CC_VFS_PEER_SLOTS] = { "peer0:", "peer1:", "peer2:", "peer3:", "peer4:", "peer5:",
	"peer6:", "peer7:" };
static const char *const g_peer_display[CC_VFS_PEER_SLOTS] = { "PEER0:", "PEER1:", "PEER2:", "PEER3:", "PEER4:", "PEER5:",
	"PEER6:", "PEER7:" };

#if CC_HOST
static char g_host_root[CC_PATH_MAX];
#endif

void cc_vfs_set_host_root(const char *dir)
{
#if CC_HOST
	cc_str_copy(g_host_root, sizeof g_host_root, dir ? dir : "");
#else
	CC_UNUSED(dir);
#endif
}

static char lower(char c)
{
	return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

bool cc_str_ieq(const char *a, const char *b)
{
	for (;; a++, b++) {
		if (lower(*a) != lower(*b))
			return false;
		if (!*a)
			return true;
	}
}

bool cc_str_iprefix(const char *s, const char *prefix)
{
	for (; *prefix; s++, prefix++)
		if (lower(*s) != lower(*prefix))
			return false;
	return true;
}

bool cc_str_copy(char *dst, size_t dst_size, const char *src)
{
	if (!dst_size)
		return false;
	size_t i = 0;
	for (; src && src[i] && i + 1 < dst_size; i++)
		dst[i] = src[i];
	dst[i] = 0;
	return !src || !src[i];
}

const char *cc_vfs_drive_prefix(cc_drive_t d)
{
	return (unsigned)d < CC_DRIVE_COUNT ? g_drives[d].prefix : "";
}

const char *cc_vfs_drive_display(cc_drive_t d)
{
	return (unsigned)d < CC_DRIVE_COUNT ? g_drives[d].display : "";
}

// "peerN:" -> N (0..7), else -1.
static int peer_slot_of(const char *path)
{
	if (!cc_str_iprefix(path, "peer") || path[4] < '0' || path[4] >= '0' + CC_VFS_PEER_SLOTS || path[5] != ':')
		return -1;
	return path[4] - '0';
}

// Canonical prefix / display spelling of the drive a path starts with.
static const char *drive_canon(cc_drive_t d, const char *path)
{
	if (d == CC_DRIVE_PEER)
		return g_peer_prefix[peer_slot_of(path)];
	return (unsigned)d < CC_DRIVE_COUNT ? g_drives[d].prefix : "";
}

// Length of the drive prefix (including the colon) and its drive, or 0.
static size_t drive_prefix(const char *path, cc_drive_t *drive)
{
	if (peer_slot_of(path) >= 0) {
		*drive = CC_DRIVE_PEER;
		return 6;
	}
	for (uint32_t i = 0; i < CC_DRIVE_COUNT; i++)
		if (cc_str_iprefix(path, g_drives[i].prefix)) {
			*drive = (cc_drive_t)i;
			return strlen(g_drives[i].prefix);
		}
	for (uint32_t i = 0; i < CC_ARRAY_COUNT(g_aliases); i++)
		if (cc_str_iprefix(path, g_aliases[i].alias)) {
			*drive = g_aliases[i].drive;
			return strlen(g_aliases[i].alias);
		}
	*drive = CC_DRIVE_NONE;
	return 0;
}

cc_drive_t cc_vfs_drive_of(const char *path)
{
	cc_drive_t d;
	drive_prefix(path ? path : "", &d);
	return d;
}

bool cc_vfs_normalize(const char *path, char *out, size_t out_size)
{
	if (!path || out_size < 2)
		return false;
	cc_drive_t d;
	const size_t skip = drive_prefix(path, &d);
	size_t n = 0;
	if (d != CC_DRIVE_NONE) {
		const char *p = drive_canon(d, path);
		while (*p && n + 1 < out_size)
			out[n++] = *p++;
		if (n + 1 >= out_size)
			return false;
		out[n++] = '\\';
	}
	bool sep = d != CC_DRIVE_NONE;
	for (const char *s = path + skip; *s; s++) {
		const char c = (*s == '/') ? '\\' : *s;
		if (c == '\\') {
			if (sep)
				continue;
			sep = true;
		} else {
			sep = false;
		}
		if (n + 1 >= out_size) {
			out[n] = 0;
			return false;
		}
		out[n++] = c;
	}
	// Drop a trailing separator, except a drive root's.
	const size_t root = d != CC_DRIVE_NONE ? strlen(drive_canon(d, path)) + 1 : 1;
	if (n > root && out[n - 1] == '\\')
		n--;
	out[n] = 0;
	return true;
}

bool cc_vfs_native(const char *path, char *out, size_t out_size)
{
	char canon[CC_PATH_MAX];
	if (!cc_vfs_normalize(path, canon, sizeof canon))
		return false;
	if (cc_vfs_drive_of(canon) == CC_DRIVE_PEER) {
		// No file-system path behind a peer drive: every POSIX call on it fails cleanly.
		if (out_size)
			out[0] = 0;
		return false;
	}
#if CC_TARGET_XBOX360
	return cc_str_copy(out, out_size, canon);
#else
	cc_drive_t d;
	const size_t skip = drive_prefix(canon, &d);
	size_t n = 0;
	if (path[0] == '/' || path[0] == '.') {
		// Host-absolute or explicitly relative: as given (tests use these for their own files).
		if (!cc_str_copy(out, out_size, path))
			return false;
		for (char *p = out; *p; p++)
			if (*p == '\\')
				*p = '/';
		return true;
	}
	const char *root = g_host_root[0] ? g_host_root : ".";
	const char *dir = d != CC_DRIVE_NONE ? g_drives[d].host_dir : "game";
	for (const char *s = root; *s && n + 1 < out_size; s++)
		out[n++] = *s;
	if (n + 1 < out_size)
		out[n++] = '/';
	for (const char *s = dir; *s && n + 1 < out_size; s++)
		out[n++] = *s;
	const char *rest = canon + skip;
	if (*rest && *rest != '\\' && n + 1 < out_size)
		out[n++] = '/';
	for (; *rest && n + 1 < out_size; rest++)
		out[n++] = *rest == '\\' ? '/' : *rest;
	if (n + 1 >= out_size && *rest)
		return false;
	out[n] = 0;
	return true;
#endif
}

void cc_vfs_display(const char *path, char *out, size_t out_size)
{
	char canon[CC_PATH_MAX];
	if (!cc_vfs_normalize(path, canon, sizeof canon)) {
		cc_str_copy(out, out_size, path);
		return;
	}
	cc_drive_t d;
	const size_t skip = drive_prefix(canon, &d);
	if (d == CC_DRIVE_NONE) {
		cc_str_copy(out, out_size, canon);
		return;
	}
	size_t n = 0;
	const char *disp = d == CC_DRIVE_PEER ? g_peer_display[peer_slot_of(canon)] : g_drives[d].display;
	for (const char *s = disp; *s && n + 1 < out_size; s++)
		out[n++] = *s;
	for (const char *s = canon + skip; *s && n + 1 < out_size; s++)
		out[n++] = *s;
	out[n < out_size ? n : out_size - 1] = 0;
}

bool cc_fmt(char *buf, size_t size, const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	const int n = vsnprintf(buf, size, format, ap);
	va_end(ap);
	return n >= 0 && (size_t)n < size;
}

// --- Path strings ---------------------------------------------------------------------------------

bool cc_path_join(char *out, size_t out_size, const char *dir, const char *name)
{
	size_t n = 0;
	for (const char *s = dir; *s; s++) {
		if (n + 1 >= out_size)
			return false;
		out[n++] = *s;
	}
	if (n && out[n - 1] != '\\' && out[n - 1] != '/' && out[n - 1] != ':') {
		if (n + 1 >= out_size)
			return false;
		out[n++] = '\\';
	} else if (n && out[n - 1] == ':') {
		if (n + 1 >= out_size)
			return false;
		out[n++] = '\\';
	}
	while (*name == '\\' || *name == '/')
		name++;
	for (const char *s = name; *s; s++) {
		if (n + 1 >= out_size) {
			out[n] = 0;
			return false;
		}
		out[n++] = *s;
	}
	out[n] = 0;
	return true;
}

const char *cc_path_basename(const char *path)
{
	const char *b = path;
	for (const char *s = path; *s; s++)
		if ((*s == '\\' || *s == '/' || *s == ':') && s[1])
			b = s + 1;
	return b;
}

void cc_path_parent(const char *path, char *out, size_t out_size)
{
	char canon[CC_PATH_MAX];
	if (!cc_vfs_normalize(path, canon, sizeof canon)) {
		cc_str_copy(out, out_size, path);
		return;
	}
	char *last = NULL;
	for (char *s = canon; *s; s++)
		if (*s == '\\')
			last = s;
	if (last) {
		// Keep the separator of a drive root ("hdd:\").
		if (last > canon && last[-1] == ':')
			last[1] = 0;
		else
			*last = 0;
	}
	cc_str_copy(out, out_size, canon);
}

bool cc_path_has_ext(const char *path, const char *ext)
{
	const size_t n = strlen(path), e = strlen(ext);
	return n > e && cc_str_ieq(path + n - e, ext);
}

void cc_fatx_name(const char *in, char *out, size_t out_size, size_t max_len)
{
	if (max_len > CC_FATX_NAME_MAX)
		max_len = CC_FATX_NAME_MAX;
	size_t n = 0;
	for (const char *s = in ? in : ""; *s && n < max_len && n + 1 < out_size; s++) {
		char c = *s;
		// FATX: no control characters, no <>:"/\|*? and keep to printable ASCII so every
		// dashboard and FTP client shows the name.
		if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7E || strchr("<>:\"/\\|*?", c))
			c = '_';
		out[n++] = c;
	}
	// FATX trims trailing spaces/dots on some tools; avoid them.
	while (n && (out[n - 1] == ' ' || out[n - 1] == '.'))
		n--;
	if (!n && out_size > 1)
		out[n++] = '_';
	out[n] = 0;
}

// --- Peer files -----------------------------------------------------------------------------------

static cc_vfs_peer_read_fn g_peer_read = cc_peer_read_at;
static cc_vfs_peer_size_fn g_peer_size = cc_peer_item_size;
static uint32_t g_peer_reads;
static bool g_host_enforce; // host tests only: honour the may-block flag as the console does

typedef struct {
	uint32_t in_use; // claimed with a CAS: any worker thread may open
	uint32_t slot, id;
	uint64_t size, pos;
	uint64_t cache_off; // file offset of cache[0]
	uint32_t cache_len;
	CC_ALIGNED(CC_CACHE_LINE) uint8_t cache[CC_VFS_PEER_CACHE];
} peer_file_t;

static peer_file_t g_peer_files[CC_VFS_PEER_FILES]; // 256 KB of read-ahead, static

void cc_vfs_set_peer_backend(cc_vfs_peer_read_fn read_at, cc_vfs_peer_size_fn item_size)
{
	g_peer_read = read_at ? read_at : cc_peer_read_at;
	g_peer_size = item_size ? item_size : cc_peer_item_size;
}

void cc_vfs_peer_enforce(bool on)
{
	__atomic_store_n(&g_host_enforce, on, __ATOMIC_RELAXED);
}

bool cc_vfs_peer_io_allowed(void)
{
	// The UI and DSP threads must never block on the network; worker and network threads mark
	// themselves (cc_thread_set_may_block), wherever they are placed. A pthread key, not a hardware
	// thread number: TLS slots need no heap, and placement can change without touching this.
#if CC_TARGET_XBOX360
	return cc_thread_may_block();
#else
	return !__atomic_load_n(&g_host_enforce, __ATOMIC_RELAXED) || cc_thread_may_block();
#endif
}

uint32_t cc_vfs_peer_backend_reads(void)
{
	return __atomic_load_n(&g_peer_reads, __ATOMIC_RELAXED);
}

static uint32_t hex_digit(char c)
{
	if (c >= '0' && c <= '9')
		return (uint32_t)(c - '0');
	if (c >= 'a' && c <= 'f')
		return (uint32_t)(c - 'a' + 10);
	if (c >= 'A' && c <= 'F')
		return (uint32_t)(c - 'A' + 10);
	return 16;
}

bool cc_vfs_peer_parse(const char *path, uint32_t *slot, uint32_t *item_id)
{
	if (!path)
		return false;
	const int s = peer_slot_of(path);
	if (s < 0)
		return false;
	const char *p = path + 6;
	while (*p == '\\' || *p == '/')
		p++;
	uint32_t id = 0;
	for (uint32_t i = 0; i < 8; i++) {
		const uint32_t d = hex_digit(p[i]);
		if (d > 15)
			return false;
		id = id << 4 | d;
	}
	// The id may be followed by an extension only (no subfolders on a peer drive).
	for (const char *q = p + 8; *q; q++)
		if (*q == '\\' || *q == '/' || *q == ':')
			return false;
	if (slot)
		*slot = (uint32_t)s;
	if (item_id)
		*item_id = id;
	return true;
}

static peer_file_t *peer_of(const cc_file_t *f)
{
	const int i = -2 - f->fd;
	return (f->fd <= -2 && i < CC_VFS_PEER_FILES) ? &g_peer_files[i] : NULL;
}

static bool peer_open(cc_file_t *f, const char *path)
{
	uint32_t slot, id;
	uint64_t size = 0;
	if (!cc_vfs_peer_parse(path, &slot, &id) || !cc_vfs_peer_io_allowed() || !g_peer_size(slot, id, &size))
		return false;
	for (int i = 0; i < CC_VFS_PEER_FILES; i++) {
		peer_file_t *p = &g_peer_files[i];
		uint32_t expect = 0;
		if (!__atomic_compare_exchange_n(&p->in_use, &expect, 1u, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
			continue;
		p->slot = slot;
		p->id = id;
		p->size = size;
		p->pos = 0;
		p->cache_off = 0;
		p->cache_len = 0;
		f->fd = -2 - i;
		return true;
	}
	return false; // table full
}

static bool peer_fetch(peer_file_t *p, uint64_t off, void *dst, size_t n, size_t *got)
{
	__atomic_add_fetch(&g_peer_reads, 1, __ATOMIC_RELAXED);
	const int64_t r = g_peer_read(p->slot, p->id, off, dst, n);
	*got = r > 0 ? (size_t)r : 0;
	return r >= 0;
}

// Reads through the read-ahead window: requests at least a window long go straight to the backend
// (bulk decode reads); short ones are served from, or refill, the window.
static size_t peer_pread(peer_file_t *p, void *buf, size_t n, uint64_t offset)
{
	if (offset >= p->size)
		return 0;
	if (n > p->size - offset)
		n = (size_t)(p->size - offset);
	uint8_t *out = (uint8_t *)buf;
	size_t done = 0;
	while (done < n) {
		const uint64_t at = offset + done;
		if (p->cache_len && at >= p->cache_off && at < p->cache_off + p->cache_len) {
			const size_t in = (size_t)(p->cache_off + p->cache_len - at);
			const size_t take = in < n - done ? in : n - done;
			memcpy(out + done, p->cache + (at - p->cache_off), take);
			done += take;
			continue;
		}
		size_t got = 0;
		if (n - done >= CC_VFS_PEER_CACHE) {
			const size_t want = (n - done) / CC_VFS_PEER_CACHE * CC_VFS_PEER_CACHE;
			if (!peer_fetch(p, at, out + done, want, &got) || !got)
				break;
			done += got;
			if (got < want)
				break; // short only at the end
			continue;
		}
		const uint64_t left = p->size - at;
		const size_t fill = left < CC_VFS_PEER_CACHE ? (size_t)left : CC_VFS_PEER_CACHE;
		p->cache_len = 0;
		if (!peer_fetch(p, at, p->cache, fill, &got) || !got)
			break;
		p->cache_off = at;
		p->cache_len = (uint32_t)got;
	}
	return done;
}

// --- Files ----------------------------------------------------------------------------------------

bool cc_file_open_read(cc_file_t *f, const char *path)
{
	char native[CC_PATH_MAX];
	f->fd = -1;
	if (cc_vfs_drive_of(path) == CC_DRIVE_PEER)
		return peer_open(f, path);
	if (!cc_vfs_native(path, native, sizeof native))
		return false;
	f->fd = open(native, O_RDONLY | O_BINARY);
	return f->fd >= 0;
}

bool cc_file_create(cc_file_t *f, const char *path)
{
	char native[CC_PATH_MAX];
	f->fd = -1;
	if (!cc_vfs_native(path, native, sizeof native))
		return false;
	f->fd = open(native, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, 0644);
	return f->fd >= 0;
}

size_t cc_file_read(cc_file_t *f, void *buf, size_t n)
{
	peer_file_t *p = peer_of(f);
	if (p) {
		const size_t got = peer_pread(p, buf, n, p->pos);
		p->pos += got;
		return got;
	}
	size_t done = 0;
	while (done < n) {
		const ssize_t r = read(f->fd, (uint8_t *)buf + done, n - done);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		done += (size_t)r;
	}
	return done;
}

size_t cc_file_pread(cc_file_t *f, void *buf, size_t n, uint64_t offset)
{
	peer_file_t *p = peer_of(f);
	if (p)
		return peer_pread(p, buf, n, offset);
	size_t done = 0;
	while (done < n) {
		const ssize_t r = pread(f->fd, (uint8_t *)buf + done, n - done, (off_t)(offset + done));
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			break;
		done += (size_t)r;
	}
	return done;
}

bool cc_file_write(cc_file_t *f, const void *buf, size_t n)
{
	size_t done = 0;
	while (done < n) {
		const ssize_t w = write(f->fd, (const uint8_t *)buf + done, n - done);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return false;
		done += (size_t)w;
	}
	return true;
}

bool cc_file_pwrite(cc_file_t *f, const void *buf, size_t n, uint64_t offset)
{
	size_t done = 0;
	while (done < n) {
		const ssize_t w = pwrite(f->fd, (const uint8_t *)buf + done, n - done, (off_t)(offset + done));
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return false;
		done += (size_t)w;
	}
	return true;
}

bool cc_file_seek(cc_file_t *f, uint64_t offset)
{
	peer_file_t *p = peer_of(f);
	if (p) {
		p->pos = offset;
		return true;
	}
	return lseek(f->fd, (off_t)offset, SEEK_SET) == (off_t)offset;
}

uint64_t cc_file_size(cc_file_t *f)
{
	const peer_file_t *p = peer_of(f);
	if (p)
		return p->size;
	struct stat st;
	return fstat(f->fd, &st) == 0 ? (uint64_t)st.st_size : 0;
}

void cc_file_close(cc_file_t *f)
{
	peer_file_t *p = peer_of(f);
	if (p)
		__atomic_store_n(&p->in_use, 0u, __ATOMIC_RELEASE);
	else if (f->fd >= 0)
		close(f->fd);
	f->fd = -1;
}

bool cc_vfs_stat(const char *path, uint64_t *size, bool *is_dir)
{
	char native[CC_PATH_MAX];
	struct stat st;
	if (cc_vfs_drive_of(path) == CC_DRIVE_PEER) {
		// A peer item is a plain file (never a directory); asking blocks, so workers only.
		uint32_t slot, id;
		uint64_t sz = 0;
		if (!cc_vfs_peer_parse(path, &slot, &id) || !cc_vfs_peer_io_allowed() || !g_peer_size(slot, id, &sz))
			return false;
		if (size)
			*size = sz;
		if (is_dir)
			*is_dir = false;
		return true;
	}
	if (!cc_vfs_native(path, native, sizeof native) || stat(native, &st) != 0)
		return false;
	if (size)
		*size = (uint64_t)st.st_size;
	if (is_dir)
		*is_dir = S_ISDIR(st.st_mode);
	return true;
}

bool cc_vfs_exists(const char *path)
{
	return cc_vfs_stat(path, NULL, NULL);
}

bool cc_vfs_mkdirs(const char *path)
{
	char canon[CC_PATH_MAX];
	if (!cc_vfs_normalize(path, canon, sizeof canon))
		return false;
	cc_drive_t d;
	size_t i = drive_prefix(canon, &d);
	if (d == CC_DRIVE_PEER)
		return false; // read-only
	if (d != CC_DRIVE_NONE)
		i++; // the root's separator
#if !CC_TARGET_XBOX360
	{
		// On the host a drive is a plain folder under the root that may not exist yet (on the
		// console the device root always does).
		char root[CC_PATH_MAX];
		if (cc_vfs_native(d != CC_DRIVE_NONE ? g_drives[d].prefix : "game:", root, sizeof root) && g_host_root[0])
			(void)mkdir(g_host_root, 0755), (void)mkdir(root, 0755);
	}
#endif
	for (;; i++) {
		const char c = canon[i];
		if (c == '\\' || c == 0) {
			canon[i] = 0;
			bool is_dir = false;
			if (canon[0] && !(cc_vfs_stat(canon, NULL, &is_dir) && is_dir)) {
				char native[CC_PATH_MAX];
				if (!cc_vfs_native(canon, native, sizeof native))
					return false;
				if (mkdir(native, 0755) != 0 && errno != EEXIST)
					return false;
			}
			if (c == 0)
				break;
			canon[i] = '\\';
		}
	}
	return true;
}

bool cc_vfs_remove(const char *path)
{
	char native[CC_PATH_MAX];
	return cc_vfs_native(path, native, sizeof native) && unlink(native) == 0;
}

bool cc_vfs_rename_replace(const char *from, const char *to)
{
	char a[CC_PATH_MAX], b[CC_PATH_MAX];
	if (!cc_vfs_native(from, a, sizeof a) || !cc_vfs_native(to, b, sizeof b))
		return false;
	(void)unlink(b);
	return rename(a, b) == 0;
}

bool cc_vfs_read_all(const char *path, void *buf, size_t cap, size_t *len)
{
	cc_file_t f;
	if (!cc_file_open_read(&f, path))
		return false;
	const uint64_t size = cc_file_size(&f);
	bool ok = size <= cap;
	if (ok) {
		const size_t got = cc_file_read(&f, buf, (size_t)size);
		ok = got == size;
		if (len)
			*len = got;
	}
	cc_file_close(&f);
	return ok;
}

bool cc_vfs_write_atomic(const char *path, const void *data, size_t n)
{
	char part[CC_PATH_MAX];
	if (strlen(path) + 6 >= sizeof part)
		return false;
	cc_str_copy(part, sizeof part, path);
	strcat(part, ".part");
	cc_file_t f;
	if (!cc_file_create(&f, part))
		return false;
	const bool ok = cc_file_write(&f, data, n);
	cc_file_close(&f); // FATX: must be closed before the rename
	if (!ok) {
		cc_vfs_remove(part);
		return false;
	}
	return cc_vfs_rename_replace(part, path);
}

// --- Directories ------------------------------------------------------------------------------------

bool cc_dir_open(cc_dir_t *d, const char *path)
{
	char native[CC_PATH_MAX];
	d->dir = NULL;
	if (!cc_vfs_normalize(path, d->path, sizeof d->path) || !cc_vfs_native(path, native, sizeof native))
		return false;
	d->dir = opendir(native);
	return d->dir != NULL;
}

bool cc_dir_next(cc_dir_t *d, cc_dirent_t *e)
{
	if (!d->dir)
		return false;
	for (;;) {
		struct dirent *de = readdir((DIR *)d->dir);
		if (!de)
			return false;
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		cc_str_copy(e->name, sizeof e->name, de->d_name);
		if (de->d_type == DT_DIR || de->d_type == DT_REG) {
			e->is_dir = de->d_type == DT_DIR;
		} else {
			// Unknown type (some file systems): ask stat.
			char full[CC_PATH_MAX];
			bool is_dir = false;
			e->is_dir = cc_path_join(full, sizeof full, d->path, e->name) && cc_vfs_stat(full, NULL, &is_dir) && is_dir;
		}
		return true;
	}
}

void cc_dir_close(cc_dir_t *d)
{
	if (d->dir)
		closedir((DIR *)d->dir);
	d->dir = NULL;
}
