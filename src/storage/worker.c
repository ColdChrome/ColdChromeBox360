#include "worker.h"

#include <string.h>

#include "../core/cc_log.h"

static uint32_t worker_main(void *context)
{
	cc_worker_t *w = (cc_worker_t *)context;
	cc_thread_set_may_block(true); // jobs may read the LAN peer drive (vfs.h)
	for (;;) {
		cc_job_t job;
		if (cc_spsc_pop(&w->ring, &job)) {
			job.fn(job.context);
			__atomic_add_fetch(&w->completed, 1, __ATOMIC_RELEASE);
			continue;
		}
		pthread_mutex_lock(&w->mutex);
		// Re-check under the lock: submit pushes, then signals under the same lock, so a job
		// pushed between the pop above and this wait is never slept through.
		while (cc_spsc_count(&w->ring) == 0 && !__atomic_load_n(&w->stop, __ATOMIC_ACQUIRE))
			pthread_cond_wait(&w->wake, &w->mutex);
		const bool stop = __atomic_load_n(&w->stop, __ATOMIC_ACQUIRE) && cc_spsc_count(&w->ring) == 0;
		pthread_mutex_unlock(&w->mutex);
		if (stop)
			break;
	}
	return 0;
}

bool cc_worker_start(cc_worker_t *w, const char *name)
{
	return cc_worker_start_on(w, name, CC_HW_THREAD_WORKER, CC_PRIORITY_WORKER);
}

bool cc_worker_start_on(cc_worker_t *w, const char *name, uint32_t hw_thread, int32_t priority)
{
	if (w->started)
		return true;
	memset(w, 0, sizeof *w);
	w->name = name;
	if (!cc_spsc_init(&w->ring, w->storage, CC_WORKER_QUEUE, sizeof(cc_job_t)))
		return false;
	pthread_mutex_init(&w->mutex, NULL);
	pthread_cond_init(&w->wake, NULL);
	if (!cc_thread_start(&w->thread, name, worker_main, w, hw_thread, priority, CC_WORKER_STACK)) {
		CC_LOGE("worker", "%s: could not start", name);
		return false;
	}
	w->started = true;
	return true;
}

void cc_worker_stop(cc_worker_t *w)
{
	if (!w->started)
		return;
	pthread_mutex_lock(&w->mutex);
	__atomic_store_n(&w->stop, true, __ATOMIC_RELEASE);
	pthread_cond_signal(&w->wake);
	pthread_mutex_unlock(&w->mutex);
	cc_thread_join(&w->thread, 10000);
	pthread_cond_destroy(&w->wake);
	pthread_mutex_destroy(&w->mutex);
	w->started = false;
}

bool cc_worker_submit(cc_worker_t *w, cc_job_fn_t fn, void *context)
{
	if (!w->started || !fn)
		return false;
	const cc_job_t job = { fn, context };
	if (!cc_spsc_push(&w->ring, &job))
		return false;
	w->submitted++;
	pthread_mutex_lock(&w->mutex);
	pthread_cond_signal(&w->wake);
	pthread_mutex_unlock(&w->mutex);
	return true;
}

bool cc_worker_idle(const cc_worker_t *w)
{
	return __atomic_load_n(&w->completed, __ATOMIC_ACQUIRE) == w->submitted;
}

bool cc_worker_wait_idle(const cc_worker_t *w, uint32_t timeout_ms)
{
	const uint64_t end = cc_time_us() + (uint64_t)timeout_ms * 1000u;
	while (!cc_worker_idle(w)) {
		if (cc_time_us() > end)
			return false;
		cc_thread_sleep_ms(1);
	}
	return true;
}

static cc_worker_t g_storage_worker, g_ripper_worker, g_stream_worker;

cc_worker_t *cc_storage_worker(void)
{
	return &g_storage_worker;
}

cc_worker_t *cc_ripper_worker(void)
{
	return &g_ripper_worker;
}

cc_worker_t *cc_stream_worker(void)
{
	return &g_stream_worker;
}
