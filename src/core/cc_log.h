// ColdChromeBox360 - runtime diagnostics (sys_arch).
//
// On the console every line goes to xsdk's per-title log. xsdk names it after the .xex and puts
// it beside it, so building the target as `coldchromebox360` yields game:\coldchromebox360.log
// (xsdk docs/GUIDE.md, "The log"). On the host the lines go to stderr.
//
// Non-blocking: after cc_log_start, cc_log / cc_check only format into a fixed lock-free ring of
// LOG_SLOTS lines (no heap, no lock, no system call); the low-priority "logflush" thread on hw 4
// writes them to the same file in the same "[LVL] tag: text" format. A full ring drops the line and
// counts it (cc_log_dropped; the flusher logs "N line(s) dropped"). Before cc_log_start and after
// cc_log_stop every line is written synchronously, as before. cc_storage_init starts the ring and
// cc_storage_shutdown stops it (flushing everything), so main.c needs no change; call
// cc_log_flush() before a deliberate exit or after a fatal error to get pending lines on disk.
//
// The audio thread must not log from its render loop (xsdk_log_write formats and does file I/O).
// It reports through counters in its meter frames instead; see audio_thread.c.
#ifndef CC_LOG_H
#define CC_LOG_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
	CC_LOG_DEBUG = 0,
	CC_LOG_INFO = 1,
	CC_LOG_WARN = 2,
	CC_LOG_ERROR = 3,
} cc_log_level_t;

#define CC_LOG_PATH "game:\\coldchromebox360.log"

void cc_log_set_level(cc_log_level_t level);
// Starts the ring and its flusher thread (idempotent). False: the thread didn't start, logging
// stays synchronous.
bool cc_log_start(void);
// Writes every queued line now, from the calling thread (shutdown, fatal errors). Blocks on disk.
void cc_log_flush(void);
// Stops the flusher after a final drain; later lines are synchronous again.
void cc_log_stop(void);
bool cc_log_async(void);
// Lines dropped because the ring was full, since boot.
uint32_t cc_log_dropped(void);
// Tests: every written line goes to sink instead of the file / stderr (NULL = default). Called from
// the flusher (or the synchronous writer), one line at a time.
typedef void (*cc_log_sink_t)(const char *line);
void cc_log_set_sink(cc_log_sink_t sink);
void cc_log(cc_log_level_t level, const char *tag, const char *format, ...) __attribute__((format(printf, 3, 4)));

#define CC_LOGD(tag, ...) cc_log(CC_LOG_DEBUG, tag, __VA_ARGS__)
#define CC_LOGI(tag, ...) cc_log(CC_LOG_INFO, tag, __VA_ARGS__)
#define CC_LOGW(tag, ...) cc_log(CC_LOG_WARN, tag, __VA_ARGS__)
#define CC_LOGE(tag, ...) cc_log(CC_LOG_ERROR, tag, __VA_ARGS__)

// Logs a failing NTSTATUS-style call as `<what> failed: 0x%08X`, as xsdk's conventions ask.
#define CC_LOG_STATUS(tag, what, status) CC_LOGE(tag, "%s failed: 0x%08X", what, (unsigned)(status))

// Self-checks, in xsdk's `PASS: <what>` / `FAIL: <what>` log format, summarised at exit.
bool cc_check(const char *what, bool passed);
void cc_check_summary(void);
uint32_t cc_check_failures(void);

#endif
