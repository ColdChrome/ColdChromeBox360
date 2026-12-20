// ColdChromeBox360 - shared read-only DSP tables (dsp_audio). See cc_noise() in dsp_common.h.
#include "dsp_common.h"

float cc_noise_a[CC_NOISE_A];
float cc_noise_b[CC_NOISE_B];
static volatile uint32_t g_tables_ready;

static void fill(float *t, uint32_t n, uint32_t seed)
{
	uint32_t x = seed;
	for (uint32_t i = 0; i < n; i++) {
		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		t[i] = (float)(int32_t)x * (0.5f / 2147483648.0f); // -0.5..0.5
	}
}

void cc_dsp_tables_init(void)
{
	// Idempotent and deterministic: two cores initialising engines at once write the same values.
	if (g_tables_ready)
		return;
	fill(cc_noise_a, CC_NOISE_A, 0x2545F491u);
	fill(cc_noise_b, CC_NOISE_B, 0x9E3779B9u);
	__atomic_store_n(&g_tables_ready, 1u, __ATOMIC_RELEASE);
}
