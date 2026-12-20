// ColdChromeBox360 - platform selection.
//
// The console build uses xsdk's powerpc-xsdk-elf GCC, which defines __XSDK__ for every compile
// (xsdk: tools/toolchain/build.sh, SPECS). Everything else is a host build: the unit tests in
// tests/host compile the platform-independent modules (endian, ring buffers, pools, the audio
// render core, the theme engine, the pad normaliser) natively so they can run in CI.
#ifndef CC_PLATFORM_H
#define CC_PLATFORM_H

#if defined(__XSDK__)
#define CC_TARGET_XBOX360 1
#define CC_HOST 0
#else
#define CC_TARGET_XBOX360 0
#define CC_HOST 1
#endif

#define CC_APP_NAME "ColdChromeBox360"
#define CC_APP_VERSION "0.1.0-phase1"

#define CC_ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define CC_ALIGNED(n) __attribute__((aligned(n)))
#define CC_UNUSED(x) ((void)(x))
#define CC_LIKELY(x) __builtin_expect(!!(x), 1)
#define CC_UNLIKELY(x) __builtin_expect(!!(x), 0)

// Xenon's L1/L2 line is 128 bytes; producer and consumer indices of a ring live on separate lines.
#define CC_CACHE_LINE 128

// Compile-time assertion that works in C17 at file scope.
#define CC_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)

#endif
