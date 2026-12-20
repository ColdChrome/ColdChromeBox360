#include "cc_log.h"

#include <stdarg.h>
#include <stdio.h>

#include "cc_platform.h"

#if CC_TARGET_XBOX360
#include "xsdk/log.h"
#endif

static cc_log_level_t g_level = CC_LOG_INFO;
static uint32_t g_passed;
static uint32_t g_failed;

static const char *const k_level_names[] = { "DBG", "INF", "WRN", "ERR" };

void cc_log_set_level(cc_log_level_t level)
{
	g_level = level;
}

void cc_log(cc_log_level_t level, const char *tag, const char *format, ...)
{
	if (level < g_level)
		return;
	// Fixed stack buffer: logging never allocates.
	char line[512];
	va_list args;
	va_start(args, format);
	vsnprintf(line, sizeof line, format, args);
	va_end(args);
	const char *name = (unsigned)level < CC_ARRAY_COUNT(k_level_names) ? k_level_names[level] : "???";
#if CC_TARGET_XBOX360
	xsdk_log_write("[%s] %s: %s", name, tag, line);
#else
	fprintf(stderr, "[%s] %s: %s\n", name, tag, line);
#endif
}

bool cc_check(const char *what, bool passed)
{
#if CC_TARGET_XBOX360
	xsdk_log_write("%s: %s", passed ? "PASS" : "FAIL", what);
#else
	fprintf(stderr, "%s: %s\n", passed ? "PASS" : "FAIL", what);
#endif
	if (passed)
		g_passed++;
	else
		g_failed++;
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
