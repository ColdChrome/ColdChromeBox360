#include "cc_thread.h"

#include <time.h>

#include "cc_log.h"
#include "cc_platform.h"

#if CC_TARGET_XBOX360
#include "xsdk/kernel.h"
#include "xsdk/thread.h"
#else
#include <stdlib.h>
#endif
#include <pthread.h>

#if CC_TARGET_XBOX360

bool cc_thread_start(cc_thread_t *thread, const char *name, cc_thread_entry_t entry, void *context,
	uint32_t hw_thread, int32_t priority, uint32_t stack_bytes)
{
	HANDLE handle = 0;
	NTSTATUS status = xsdk_thread_create_on(&handle, stack_bytes, entry, context, hw_thread);
	if (!NT_SUCCESS(status)) {
		CC_LOGE("thread", "%s: xsdk_thread_create_on(hw %u) failed: 0x%08X", name, (unsigned)hw_thread,
			(unsigned)status);
		return false;
	}
	int32_t previous = 0;
	status = xsdk_thread_set_priority(handle, priority, &previous);
	if (!NT_SUCCESS(status))
		CC_LOGW("thread", "%s: xsdk_thread_set_priority(%d) failed: 0x%08X", name, (int)priority, (unsigned)status);
	thread->handle = (uintptr_t)handle;
	thread->running = true;
	CC_LOGI("thread", "%s started on hw thread %u (core %u), priority %d", name, (unsigned)hw_thread,
		(unsigned)hw_thread / 2, (int)priority);
	return true;
}

bool cc_thread_join(cc_thread_t *thread, uint32_t timeout_ms)
{
	if (!thread->running)
		return true;
	// Relative timeouts are negative, in 100 ns units.
	const int64_t timeout = -(int64_t)timeout_ms * 10000;
	const NTSTATUS status = NtWaitForSingleObjectEx((HANDLE)thread->handle, USER_MODE, 0, &timeout);
	if (status != STATUS_SUCCESS)
		CC_LOGE("thread", "join timed out or failed: 0x%08X", (unsigned)status);
	(void)NtClose((HANDLE)thread->handle);
	thread->running = false;
	return status == STATUS_SUCCESS;
}

bool cc_thread_pin_self(uint32_t hw_thread)
{
	const NTSTATUS status = xsdk_thread_move(hw_thread);
	if (!NT_SUCCESS(status)) {
		CC_LOG_STATUS("thread", "xsdk_thread_move", status);
		return false;
	}
	return true;
}

uint32_t cc_thread_current_hw(void)
{
	return xsdk_thread_hardware_thread();
}

void cc_thread_sleep_ms(uint32_t ms)
{
	(void)xsdk_thread_sleep(ms);
}

#else // host

typedef struct {
	cc_thread_entry_t entry;
	void *context;
} host_start_t;

static void *host_trampoline(void *arg)
{
	host_start_t start = *(host_start_t *)arg;
	free(arg);
	return (void *)(uintptr_t)start.entry(start.context);
}

bool cc_thread_start(cc_thread_t *thread, const char *name, cc_thread_entry_t entry, void *context,
	uint32_t hw_thread, int32_t priority, uint32_t stack_bytes)
{
	CC_UNUSED(hw_thread);
	CC_UNUSED(priority);
	CC_UNUSED(stack_bytes);
	pthread_t *t = malloc(sizeof *t);
	host_start_t *start = malloc(sizeof *start);
	if (!t || !start) {
		free(t);
		free(start);
		return false;
	}
	start->entry = entry;
	start->context = context;
	if (pthread_create(t, NULL, host_trampoline, start) != 0) {
		CC_LOGE("thread", "%s: pthread_create failed", name);
		free(t);
		free(start);
		return false;
	}
	thread->handle = (uintptr_t)t;
	thread->running = true;
	return true;
}

bool cc_thread_join(cc_thread_t *thread, uint32_t timeout_ms)
{
	CC_UNUSED(timeout_ms);
	if (!thread->running)
		return true;
	pthread_t *t = (pthread_t *)thread->handle;
	pthread_join(*t, NULL);
	free(t);
	thread->running = false;
	return true;
}

bool cc_thread_pin_self(uint32_t hw_thread)
{
	CC_UNUSED(hw_thread);
	return true;
}

uint32_t cc_thread_current_hw(void)
{
	return 0;
}

void cc_thread_sleep_ms(uint32_t ms)
{
	struct timespec ts = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
	nanosleep(&ts, NULL);
}

#endif

// --- May-block flag: one pthread key (KeTls slot on the console), created once. ------------------

static pthread_key_t g_block_key;
static pthread_once_t g_block_once = PTHREAD_ONCE_INIT;
static bool g_block_key_ok;

static void block_key_create(void)
{
	g_block_key_ok = pthread_key_create(&g_block_key, NULL) == 0;
}

// xsdk maps pthread keys straight onto KeTlsAlloc/KeTlsSetValue (src/pthread.c): no heap, unlike
// pthread_self(), which callocs a record for threads not made by pthread_create (all of ours).
void cc_thread_set_may_block(bool may_block)
{
	(void)pthread_once(&g_block_once, block_key_create);
	if (g_block_key_ok) {
		(void)pthread_setspecific(g_block_key, may_block ? (void *)1 : NULL);
	} else {
		static bool warned;
		if (!warned)
			CC_LOGE("thread", "no TLS slot for the may-block flag: LAN peer files can't be opened");
		warned = true;
	}
}

bool cc_thread_may_block(void)
{
	(void)pthread_once(&g_block_once, block_key_create);
	return g_block_key_ok && pthread_getspecific(g_block_key) != NULL;
}

uint64_t cc_time_us(void)
{
	struct timespec now;
	(void)clock_gettime(CLOCK_MONOTONIC, &now);
	return (uint64_t)now.tv_sec * 1000000u + (uint64_t)now.tv_nsec / 1000u;
}
