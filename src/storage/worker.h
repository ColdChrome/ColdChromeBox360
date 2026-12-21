// ColdChromeBox360 - Core 2 background job runner (storage_crate).
//
// Everything slow the storage modules do - crawling drives, parsing banks, decoding samples,
// writing projects and bounces, ripping discs - runs on Core 2, never on Core 0 (UI) or the DSP
// thread: "storage" and "ripper" on hw thread 4 at CC_PRIORITY_WORKER, "stream" on hw thread 5 at
// CC_PRIORITY_STREAM (cc_thread.h has the whole map). Worker threads set the per-thread "may block"
// flag, so their jobs may use the LAN peer drive. A worker is a thread with a small
// lock-free job ring that Core 0 alone submits to (SPSC); when the ring is empty the thread
// blocks on a condition variable instead of spinning, so it costs nothing while idle and never
// delays the kernel's audio callback that also runs on hw thread 4 (xsdk docs/GUIDE.md, Audio).
//
// Three workers run: "storage" (scan, banks, decode, project, bounce, peer catalogue), "ripper"
// (long copies) and "stream" (streamed music playback), so a rip or a song playing in the background
// never stalls a crate scan. Jobs report progress through atomics or
// their own SPSC rings and never touch UI state directly.
#ifndef CC_WORKER_H
#define CC_WORKER_H

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#include "../core/cc_spsc.h"
#include "../core/cc_thread.h"

enum {
	CC_WORKER_QUEUE = 16,
	CC_WORKER_STACK = 256 * 1024,
};

typedef void (*cc_job_fn_t)(void *context);

typedef struct {
	cc_job_fn_t fn;
	void *context;
} cc_job_t;

typedef struct {
	cc_spsc_t ring;
	cc_job_t storage[CC_WORKER_QUEUE];
	cc_thread_t thread;
	pthread_mutex_t mutex;
	pthread_cond_t wake;
	const char *name;
	uint32_t submitted; // Core 0 writes
	uint32_t completed; // worker writes (atomic)
	bool stop;
	bool started;
} cc_worker_t;

// On CC_HW_THREAD_WORKER at CC_PRIORITY_WORKER.
bool cc_worker_start(cc_worker_t *w, const char *name);
bool cc_worker_start_on(cc_worker_t *w, const char *name, uint32_t hw_thread, int32_t priority);
// Lets queued jobs finish, then joins.
void cc_worker_stop(cc_worker_t *w);
// Core 0 only. False if the queue is full.
bool cc_worker_submit(cc_worker_t *w, cc_job_fn_t fn, void *context);
// True when every submitted job has completed.
bool cc_worker_idle(const cc_worker_t *w);
// Waits (sleeping) for idle; for shutdown and tests. Returns false on timeout.
bool cc_worker_wait_idle(const cc_worker_t *w, uint32_t timeout_ms);

// The application workers (started by cc_storage_init). "stream" runs one long job at a time: the
// Song Player's streamed playback (local or peer WAV decoded ahead into the engine's stream input).
cc_worker_t *cc_storage_worker(void);
cc_worker_t *cc_ripper_worker(void);
cc_worker_t *cc_stream_worker(void);

#endif
