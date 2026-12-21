// ColdChromeBox360 - thread placement (sys_arch).
//
// Xenon has 3 cores x 2 hardware threads, numbered 0..5 (core = hw_thread / 2). The spec pins the
// main loop to Core 0 and the DSP to Core 1; the background threads are spread so that no two
// latency-sensitive jobs share a hardware thread:
//
//   hw 0 (Core 0) : main loop - Xenos rendering, input polling, UI state and animation
//   hw 1 (Core 0) : idle on purpose (the UI thread keeps Core 0's issue slots to itself)
//   hw 2 (Core 1) : real-time DSP audio feeder (48 kHz), nothing else scheduled there
//   hw 3 (Core 1) : kept light: only "logflush" (drains the RAM log ring to the log file every 25 ms,
//                   asleep or blocked in the file write the rest of the time), so the DSP keeps
//                   nearly all of Core 1's issue slots.
//   hw 4 (Core 2) : the kernel's audio callback (every 5.33 ms, xsdk GUIDE.md "Audio") plus the
//                   low-priority bulk workers: "storage" (scans, bank parsing, decodes, project and
//                   bounce I/O) and "ripper" (long disc copies).
//   hw 5 (Core 2) : streaming and the LAN: "stream" (decodes streamed songs ahead into the engine's
//                   stream ring; latency-sensitive, so normal priority), "peernet" (beacon, HTTP
//                   server, library fetches; blocked in poll() nearly always) and "peerfetch" (LAN
//                   stream read-ahead and Save-to-Local copies feeding "stream"). A rip or a crate
//                   scan on hw 4 can no longer delay a LAN stream.
//
// Everything off hw 0/2 runs at or below normal priority and blocks on events/poll when idle (no
// spinning), so the kernel's callback on hw 4 is never delayed.
//
// Blocking I/O (the LAN "peerN:" drive, cc_peer_read_at) is allowed only on threads that said they
// may block (cc_thread_set_may_block); the UI and DSP threads never do.
#ifndef CC_THREAD_H
#define CC_THREAD_H

#include <stdbool.h>
#include <stdint.h>

enum {
	CC_HW_THREAD_UI = 0,
	CC_HW_THREAD_AUDIO = 2,
	CC_HW_THREAD_LOG = 3,     // logflush only (Core 1's spare thread: keep it light)
	CC_HW_THREAD_WORKER = 4,  // storage, ripper (+ the kernel's audio callback)
	CC_HW_THREAD_STREAM = 5,  // stream decoder, peerfetch
	CC_HW_THREAD_NET = 5,     // peernet
};

enum {
	CC_PRIORITY_UI = 0,
	// xsdk raises a feeder to +1 on its first xsdk_audio_next_frame; we ask for a little more since
	// the audio core has nothing else to run. Requests 5..15 read back as 4 (xsdk GUIDE.md).
	CC_PRIORITY_AUDIO = 4,
	CC_PRIORITY_WORKER = -3,
	// The stream decoder on hw 5: above peerfetch so a decode never waits out a 20 ms turn behind a
	// copy (two threads of one priority alternate in 20 ms turns, xsdk GUIDE.md "Audio").
	CC_PRIORITY_STREAM = 0,
	// "logflush": it only drains a RAM ring to the log file.
	CC_PRIORITY_LOG = -3,
};

typedef uint32_t (*cc_thread_entry_t)(void *context);

typedef struct {
	uintptr_t handle; // HANDLE on the console, pthread_t* on the host
	bool running;
} cc_thread_t;

// Starts entry(context) on the given hardware thread with the given priority.
bool cc_thread_start(cc_thread_t *thread, const char *name, cc_thread_entry_t entry, void *context,
	uint32_t hw_thread, int32_t priority, uint32_t stack_bytes);
// Waits for the thread to return (up to timeout_ms) and releases it.
bool cc_thread_join(cc_thread_t *thread, uint32_t timeout_ms);
// Moves the calling thread (used by main to pin itself to hw thread 0).
bool cc_thread_pin_self(uint32_t hw_thread);
uint32_t cc_thread_current_hw(void);
void cc_thread_sleep_ms(uint32_t ms);
// Monotonic microseconds.
uint64_t cc_time_us(void);

// Per-thread "may block" flag (default false). Worker and network threads set it at their entry;
// cc_vfs_peer_io_allowed() and other blocking paths refuse threads that didn't (Core 0 UI, Core 1
// DSP), whatever hardware thread they run on. One pthread key: on the console xsdk maps it straight
// onto a kernel TLS slot (KeTlsAlloc/KeTlsSetValue, xsdk src/pthread.c), so no heap is involved.
void cc_thread_set_may_block(bool may_block);
bool cc_thread_may_block(void);

#endif
