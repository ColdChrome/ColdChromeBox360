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

// Length of the drive prefix (including the colon) and its drive, or 0.
static size_t drive_prefix(const char *path, cc_drive_t *drive)
{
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
		const char *p = g_drives[d].prefix;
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
	const size_t root = d != CC_DRIVE_NONE ? strlen(g_drives[d].prefix) + 1 : 1;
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
	for (const char *s = g_drives[d].display; *s && n + 1 < out_size; s++)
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

// --- Files ----------------------------------------------------------------------------------------

bool cc_file_open_read(cc_file_t *f, const char *path)
{
	char native[CC_PATH_MAX];
	f->fd = -1;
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
	return lseek(f->fd, (off_t)offset, SEEK_SET) == (off_t)offset;
}

uint64_t cc_file_size(cc_file_t *f)
{
	struct stat st;
	return fstat(f->fd, &st) == 0 ? (uint64_t)st.st_size : 0;
}

void cc_file_close(cc_file_t *f)
{
	if (f->fd >= 0)
		close(f->fd);
	f->fd = -1;
}

bool cc_vfs_stat(const char *path, uint64_t *size, bool *is_dir)
{
	char native[CC_PATH_MAX];
	struct stat st;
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
