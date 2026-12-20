// Shared host-test harness. Each role adds tests/host/test_<role>.c defining test_suite_<role>().
#ifndef CC_TEST_HARNESS_H
#define CC_TEST_HARNESS_H

#include <stdio.h>

extern int g_failed, g_passed;

#define EXPECT(cond)                                                                   \
	do {                                                                               \
		if (cond) {                                                                    \
			g_passed++;                                                                \
		} else {                                                                       \
			g_failed++;                                                                \
			fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                              \
	} while (0)
#define RUN(fn)                                \
	do {                                       \
		fprintf(stderr, "test %s\n", #fn);    \
		fn();                                  \
	} while (0)

// Heap calls counted by the --wrap allocator trap in test_main.c (prove real-time paths are clean).
unsigned long cc_test_heap_calls(void);

void test_suite_seq_theory(void) __attribute__((weak));
void test_suite_dsp_audio(void) __attribute__((weak));
void test_suite_storage_crate(void) __attribute__((weak));
void test_suite_ui_blades(void) __attribute__((weak));
void test_suite_io_net(void) __attribute__((weak));
void test_suite_integration(void) __attribute__((weak));

#endif
