#include "cc_log.h"

#include <stdarg.h>
#include <stdio.h>

#include "cc_platform.h"
#include "cc_thread.h"

#if CC_TARGET_XBOX360
#include "xsdk/log.h"
#endif

// --- The ring --------------------------------------------------------------------------------------
// A bounded multi-producer / single-consumer queue (Vyukov's sequence-numbered slots): a producer
// claims a slot with one CAS on the head, formats straight into it and publishes it by storing the
// slot's sequence. No locks and no system calls on the producer side, so Core 0 (or any worker)
// never waits on the disk. When the ring is full the line is dropped and counted; the flusher
// writes "N lines dropped" when it catches up.

enum {
	LOG_SLOTS = 256,      // power of two
	LOG_LINE = 512,       // a formatted line, "[INF] tag: text" (longer ones are cut)
	LOG_FLUSH_MS = 25,    // flusher wake interval
	LOG_STACK = 16 * 1024,
};
CC_STATIC_ASSERT((LOG_SLOTS & (LOG_SLOTS - 1)) == 0, "LOG_SLOTS must be a power of two");

typedef struct {
	uint32_t seq;
	char text[LOG_LINE];
} log_slot_t;

static log_slot_t g_ring[LOG_SLOTS];
static uint32_t g_head CC_ALIGNED(CC_CACHE_LINE); // next slot a producer claims
static uint32_t g_tail CC_ALIGNED(CC_CACHE_LINE); // next slot the consumer reads
static uint32_t g_draining;                      // consumer token (flusher or cc_log_flush)
static uint32_t g_dropped, g_dropped_reported;
static bool g_async;                             // ring on: lines are queued, not written
static bool g_stop;
static cc_thread_t g_flusher;

static cc_log_level_t g_level = CC_LOG_INFO;
static uint32_t g_passed;
static uint32_t g_failed;

static const char *const k_level_names[] = { "DBG", "INF", "WRN", "ERR" };

static cc_log_sink_t g_sink;

void cc_log_set_sink(cc_log_sink_t sink)
{
	__atomic_store_n(&g_sink, sink, __ATOMIC_RELEASE);
}

static void sink_write(const char *line)
{
	const cc_log_sink_t sink = __atomic_load_n(&g_sink, __ATOMIC_ACQUIRE);
	if (sink) {
		sink(line);
		return;
	}
#if CC_TARGET_XBOX360
	xsdk_log_write("%s", line);
#else
	fprintf(stderr, "%s\n", line);
#endif
}

// Writes every published line in order. One consumer at a time (g_draining); false if another one
// is busy. Returns after the ring is empty or an unpublished (still being formatted) slot is hit.
static bool drain(void)
{
	if (__atomic_exchange_n(&g_draining, 1u, __ATOMIC_ACQUIRE))
		return false;
	for (;;) {
		const uint32_t pos = g_tail;
		log_slot_t *s = &g_ring[pos & (LOG_SLOTS - 1)];
		if (__atomic_load_n(&s->seq, __ATOMIC_ACQUIRE) != pos + 1)
			break;
		sink_write(s->text);
		g_tail = pos + 1;
		__atomic_store_n(&s->seq, pos + LOG_SLOTS, __ATOMIC_RELEASE); // free for the next lap
	}
	const uint32_t dropped = __atomic_load_n(&g_dropped, __ATOMIC_RELAXED);
	if (dropped != g_dropped_reported) {
		char line[96];
		snprintf(line, sizeof line, "[WRN] log: %u line(s) dropped (log ring full)",
			(unsigned)(dropped - g_dropped_reported));
		g_dropped_reported = dropped;
		sink_write(line);
	}
	__atomic_store_n(&g_draining, 0u, __ATOMIC_RELEASE);
	return true;
}

// Claims a slot; NULL when the ring is full (the line is dropped and counted).
static log_slot_t *claim(uint32_t *pos_out)
{
	uint32_t pos = __atomic_load_n(&g_head, __ATOMIC_RELAXED);
	for (;;) {
		log_slot_t *s = &g_ring[pos & (LOG_SLOTS - 1)];
		const uint32_t seq = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
		const int32_t diff = (int32_t)(seq - pos);
		if (diff == 0) {
			if (__atomic_compare_exchange_n(&g_head, &pos, pos + 1, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
				*pos_out = pos;
				return s;
			}
		} else if (diff < 0) {
			__atomic_fetch_add(&g_dropped, 1u, __ATOMIC_RELAXED);
			return NULL;
		} else {
			pos = __atomic_load_n(&g_head, __ATOMIC_RELAXED);
		}
	}
}

static void emitv(const char *prefix_fmt, const char *a, const char *b, const char *format, va_list args)
{
	if (__atomic_load_n(&g_async, __ATOMIC_ACQUIRE)) {
		uint32_t pos;
		log_slot_t *s = claim(&pos);
		if (!s)
			return;
		int n = snprintf(s->text, LOG_LINE, prefix_fmt, a, b);
		if (n < 0)
			n = 0;
		if ((size_t)n < LOG_LINE)
			vsnprintf(s->text + n, LOG_LINE - (size_t)n, format, args);
		__atomic_store_n(&s->seq, pos + 1, __ATOMIC_RELEASE);
		return;
	}
	// Synchronous (before cc_log_start, after cc_log_stop, or the flusher could not start).
	char line[512];
	int n = snprintf(line, sizeof line, prefix_fmt, a, b);
	if (n < 0)
		n = 0;
	if ((size_t)n < sizeof line)
		vsnprintf(line + n, sizeof line - (size_t)n, format, args);
	sink_write(line);
}

static void emitf(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void emitf(const char *format, ...)
{
	va_list args;
	va_start(args, format);
	emitv("%s%s", "", "", format, args);
	va_end(args);
}

static uint32_t flusher_main(void *ctx)
{
	(void)ctx;
	while (!__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE)) {
		(void)drain();
		cc_thread_sleep_ms(LOG_FLUSH_MS);
	}
	(void)drain();
	return 0;
}

bool cc_log_start(void)
{
	if (__atomic_load_n(&g_async, __ATOMIC_ACQUIRE))
		return true;
	// The ring may restart after a stop: continue from g_tail (slot p & mask expects position p).
	for (uint32_t p = g_tail; p != g_tail + LOG_SLOTS; p++)
		g_ring[p & (LOG_SLOTS - 1)].seq = p;
	g_head = g_tail;
	__atomic_store_n(&g_stop, false, __ATOMIC_RELEASE);
	__atomic_store_n(&g_async, true, __ATOMIC_RELEASE);
	if (!cc_thread_start(&g_flusher, "logflush", flusher_main, NULL, CC_HW_THREAD_LOG, CC_PRIORITY_LOG,
			LOG_STACK)) {
		__atomic_store_n(&g_async, false, __ATOMIC_RELEASE);
		cc_log_flush();
		CC_LOGW("log", "log flusher thread failed to start: logging synchronously");
		return false;
	}
	return true;
}

void cc_log_flush(void)
{
	// Spin politely while the flusher holds the consumer token, then drain ourselves. Slots that are
	// mid-format by another thread are left for the next drain.
	for (uint32_t tries = 0; tries < 200 && !drain(); tries++)
		cc_thread_sleep_ms(1);
}

void cc_log_stop(void)
{
	if (!__atomic_load_n(&g_async, __ATOMIC_ACQUIRE))
		return;
	__atomic_store_n(&g_stop, true, __ATOMIC_RELEASE);
	(void)cc_thread_join(&g_flusher, 2000);
	__atomic_store_n(&g_async, false, __ATOMIC_RELEASE);
	cc_log_flush(); // anything published between the flusher's last drain and the switch
}

bool cc_log_async(void)
{
	return __atomic_load_n(&g_async, __ATOMIC_ACQUIRE);
}

uint32_t cc_log_dropped(void)
{
	return __atomic_load_n(&g_dropped, __ATOMIC_RELAXED);
}

void cc_log_set_level(cc_log_level_t level)
{
	g_level = level;
}

void cc_log(cc_log_level_t level, const char *tag, const char *format, ...)
{
	if (level < g_level)
		return;
	const char *name = (unsigned)level < CC_ARRAY_COUNT(k_level_names) ? k_level_names[level] : "???";
	va_list args;
	va_start(args, format);
	emitv("[%s] %s: ", name, tag, format, args);
	va_end(args);
}

bool cc_check(const char *what, bool passed)
{
	emitf("%s: %s", passed ? "PASS" : "FAIL", what);
	if (passed)
		__atomic_fetch_add(&g_passed, 1u, __ATOMIC_RELAXED);
	else
		__atomic_fetch_add(&g_failed, 1u, __ATOMIC_RELAXED);
	return passed;
}

void cc_check_summary(void)
{
	cc_log(CC_LOG_INFO, "checks", "%u passed, %u failed", (unsigned)g_passed, (unsigned)g_failed);
}

uint32_t cc_check_failures(void)
{
	return g_failed;
}
