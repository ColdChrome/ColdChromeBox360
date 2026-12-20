// ColdChromeBox360 - thread placement (sys_arch).
//
// Xenon has 3 cores x 2 hardware threads, numbered 0..5 (core = hw_thread / 2). The spec pins:
//   Core 0 / hw thread 0 : main loop - Xenos rendering, input polling, UI state and animation
//   Core 1 / hw thread 2 : real-time DSP audio feeder (48 kHz), nothing else scheduled there
//   Core 2 / hw thread 4 : low-priority background disc ripper + metadata scraper (Phase 5)
//
// Note from xsdk docs/GUIDE.md ("Audio"): the kernel's own audio callback runs briefly on hw
// thread 4 every 5.33 ms. The worker therefore runs at a LOW priority there so that callback is
// never delayed, and blocks on events when idle rather than spinning.
#ifndef CC_THREAD_H
#define CC_THREAD_H

#include <stdbool.h>
#include <stdint.h>

enum {
	CC_HW_THREAD_UI = 0,
	CC_HW_THREAD_AUDIO = 2,
	CC_HW_THREAD_WORKER = 4,
};

enum {
	CC_PRIORITY_UI = 0,
	// xsdk raises a feeder to +1 on its first xsdk_audio_next_frame; we ask for a little more since
	// the audio core has nothing else to run. Requests 5..15 read back as 4 (xsdk GUIDE.md).
	CC_PRIORITY_AUDIO = 4,
	CC_PRIORITY_WORKER = -3,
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

#endif
