// ColdChromeBox360 - runtime diagnostics (sys_arch).
//
// On the console every line goes to xsdk's per-title log. xsdk names it after the .xex and puts
// it beside it, so building the target as `coldchromebox360` yields game:\coldchromebox360.log
// (xsdk docs/GUIDE.md, "The log"). On the host the lines go to stderr.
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
