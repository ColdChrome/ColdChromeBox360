// ColdChromeBox360 - explicit byte-order handling (sys_arch).
//
// The Xbox 360's Xenon CPU is BIG-ENDIAN. Most media formats we touch are little-endian (RIFF WAV,
// XACT .xwb wave banks, Xbox ADPCM, network packets from PCs), while our own .x360g/.x360gb
// project files are defined as big-endian. The rule in this codebase:
//
//   * Never reinterpret a file or network buffer by casting it to a struct of multi-byte fields.
//   * Read and write every multi-byte field through cc_rd_* / cc_wr_*, naming the byte order of
//     the FORMAT (le or be), never of the machine. The helpers byte-swap with __builtin_bswap*
//     only when the host order differs, so the same code is correct on the console and on a PC.
//   * Byte-wise loads make the helpers safe on unaligned pointers (Xenon faults on some
//     unaligned accesses to write-combined memory; see xsdk docs/PITFALLS.md).
#ifndef CC_ENDIAN_H
#define CC_ENDIAN_H

#include <stdint.h>
#include <string.h>

#if !defined(__BYTE_ORDER__) || !defined(__ORDER_BIG_ENDIAN__) || !defined(__ORDER_LITTLE_ENDIAN__)
#error "cc_endian.h needs GCC/Clang's __BYTE_ORDER__ macros"
#endif

#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define CC_HOST_BIG_ENDIAN 1
#else
#define CC_HOST_BIG_ENDIAN 0
#endif

#if defined(__XSDK__) && !CC_HOST_BIG_ENDIAN
#error "xsdk build is expected to be big-endian (powerpc-xsdk-elf)"
#endif

// --- Raw swaps ----------------------------------------------------------------------------------
#define CC_BSWAP16(x) __builtin_bswap16((uint16_t)(x))
#define CC_BSWAP32(x) __builtin_bswap32((uint32_t)(x))
#define CC_BSWAP64(x) __builtin_bswap64((uint64_t)(x))

// --- Host <-> format conversions for values already in registers -------------------------------
#if CC_HOST_BIG_ENDIAN
#define CC_BE16(x) ((uint16_t)(x))
#define CC_BE32(x) ((uint32_t)(x))
#define CC_BE64(x) ((uint64_t)(x))
#define CC_LE16(x) CC_BSWAP16(x)
#define CC_LE32(x) CC_BSWAP32(x)
#define CC_LE64(x) CC_BSWAP64(x)
#else
#define CC_BE16(x) CC_BSWAP16(x)
#define CC_BE32(x) CC_BSWAP32(x)
#define CC_BE64(x) CC_BSWAP64(x)
#define CC_LE16(x) ((uint16_t)(x))
#define CC_LE32(x) ((uint32_t)(x))
#define CC_LE64(x) ((uint64_t)(x))
#endif
// The conversions are involutions: host->le and le->host are the same operation.

// --- Unaligned-safe reads from byte buffers ----------------------------------------------------
static inline uint16_t cc_rd_le16(const void *p)
{
	uint16_t v;
	memcpy(&v, p, sizeof v);
	return CC_LE16(v);
}
static inline uint32_t cc_rd_le32(const void *p)
{
	uint32_t v;
	memcpy(&v, p, sizeof v);
	return CC_LE32(v);
}
static inline uint64_t cc_rd_le64(const void *p)
{
	uint64_t v;
	memcpy(&v, p, sizeof v);
	return CC_LE64(v);
}
static inline uint16_t cc_rd_be16(const void *p)
{
	uint16_t v;
	memcpy(&v, p, sizeof v);
	return CC_BE16(v);
}
static inline uint32_t cc_rd_be32(const void *p)
{
	uint32_t v;
	memcpy(&v, p, sizeof v);
	return CC_BE32(v);
}
static inline uint64_t cc_rd_be64(const void *p)
{
	uint64_t v;
	memcpy(&v, p, sizeof v);
	return CC_BE64(v);
}
static inline int16_t cc_rd_le16s(const void *p)
{
	return (int16_t)cc_rd_le16(p);
}
static inline int32_t cc_rd_le32s(const void *p)
{
	return (int32_t)cc_rd_le32(p);
}

// --- Unaligned-safe writes into byte buffers ---------------------------------------------------
static inline void cc_wr_le16(void *p, uint16_t v)
{
	v = CC_LE16(v);
	memcpy(p, &v, sizeof v);
}
static inline void cc_wr_le32(void *p, uint32_t v)
{
	v = CC_LE32(v);
	memcpy(p, &v, sizeof v);
}
static inline void cc_wr_le64(void *p, uint64_t v)
{
	v = CC_LE64(v);
	memcpy(p, &v, sizeof v);
}
static inline void cc_wr_be16(void *p, uint16_t v)
{
	v = CC_BE16(v);
	memcpy(p, &v, sizeof v);
}
static inline void cc_wr_be32(void *p, uint32_t v)
{
	v = CC_BE32(v);
	memcpy(p, &v, sizeof v);
}
static inline void cc_wr_be64(void *p, uint64_t v)
{
	v = CC_BE64(v);
	memcpy(p, &v, sizeof v);
}

// --- Floats (IEEE-754 bit patterns travel with the same byte order rules) ----------------------
static inline float cc_rd_le_f32(const void *p)
{
	const uint32_t bits = cc_rd_le32(p);
	float f;
	memcpy(&f, &bits, sizeof f);
	return f;
}
static inline float cc_rd_be_f32(const void *p)
{
	const uint32_t bits = cc_rd_be32(p);
	float f;
	memcpy(&f, &bits, sizeof f);
	return f;
}
static inline void cc_wr_le_f32(void *p, float f)
{
	uint32_t bits;
	memcpy(&bits, &f, sizeof bits);
	cc_wr_le32(p, bits);
}
static inline void cc_wr_be_f32(void *p, float f)
{
	uint32_t bits;
	memcpy(&bits, &f, sizeof bits);
	cc_wr_be32(p, bits);
}

// --- Bulk PCM conversion ----------------------------------------------------------------------
// Little-endian 16-bit PCM (RIFF WAV / XWB / exported stems) <-> host int16 samples, in place or
// out of place. count is in samples.
static inline void cc_pcm16_le_to_host(int16_t *dst, const void *src_le, uint32_t count)
{
	const uint8_t *s = (const uint8_t *)src_le;
	for (uint32_t i = 0; i < count; i++)
		dst[i] = cc_rd_le16s(s + 2u * i);
}
static inline void cc_pcm16_host_to_le(void *dst_le, const int16_t *src, uint32_t count)
{
	uint8_t *d = (uint8_t *)dst_le;
	for (uint32_t i = 0; i < count; i++)
		cc_wr_le16(d + 2u * i, (uint16_t)src[i]);
}

// FourCC as it appears in a byte stream ("RIFF", "X36G"), independent of host order.
#define CC_FOURCC(a, b, c, d) \
	((uint32_t)(uint8_t)(a) << 24 | (uint32_t)(uint8_t)(b) << 16 | (uint32_t)(uint8_t)(c) << 8 | (uint32_t)(uint8_t)(d))
static inline uint32_t cc_rd_fourcc(const void *p)
{
	return cc_rd_be32(p);
}

#endif
