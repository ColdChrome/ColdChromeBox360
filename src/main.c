// ColdChromeBox360 - native Xbox 360 groovebox, sampler and physical-media vault.
//
// Start-up order (sys_arch):
//   1. fixed memory pools (no heap use after this point on the hot paths)
//   2. pin the main thread to Core 0 / hw thread 0 and run the self-checks
//   3. xsdk logo, Xenos GPU, bitmap text, 2D renderer, 720p presentation
//   4. Core 1 audio: rings, engine, xsdk audio client, feeder on hw thread 2
//   5. XInput, theme engine, blades UI
//   6. 60 FPS main loop paced by xsdk_present_begin (vblank), until Back + Start
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "audio/audio_thread.h"
#include "core/cc_endian.h"
#include "core/cc_log.h"
#include "core/cc_platform.h"
#include "core/cc_pool.h"
#include "core/cc_spsc.h"
#include "core/cc_thread.h"
#include "input/controllers.h"
#include "ui/blades.h"
#include "ui/renderer.h"
#include "ui/theme.h"

#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/present.h"
#include "xsdk/splash.h"
#include "xsdk/text.h"

enum {
	SPLASH_MS = 1500,
	BUFFERS = 2,
	SWAP_INTERVAL = 1,
	// The Guide's first opening held a frame up 2.7 s (xsdk docs/HARDWARE.md, milestone 37).
	BEGIN_TIMEOUT_MS = 5000,
	CLEAR_ARGB = 0xFF101418,
	STATS_EVERY_FRAMES = 60 * 30,
};

// --- Start-up self-checks (logged as PASS/FAIL to game:\coldchromebox360.log) ------------------

static void self_checks(void)
{
	// Endianness: the console must be big-endian, and our LE/BE readers must agree with bytes.
	const uint8_t bytes[8] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08 };
	cc_check("endian: CPU is big-endian", CC_HOST_BIG_ENDIAN == 1);
	cc_check("endian: cc_rd_le32 reads RIFF-order bytes", cc_rd_le32(bytes) == 0x04030201u);
	cc_check("endian: cc_rd_be32 reads X36G-order bytes", cc_rd_be32(bytes) == 0x01020304u);
	cc_check("endian: cc_rd_le64 / be64", cc_rd_le64(bytes) == 0x0807060504030201ull &&
		cc_rd_be64(bytes) == 0x0102030405060708ull);
	cc_check("endian: unaligned le16", cc_rd_le16(bytes + 1) == 0x0302u);
	uint8_t out[4];
	cc_wr_le32(out, 0xAABBCCDDu);
	cc_check("endian: cc_wr_le32", out[0] == 0xDD && out[3] == 0xAA);
	cc_check("endian: FourCC 'RIFF'", cc_rd_fourcc("RIFF") == CC_FOURCC('R', 'I', 'F', 'F'));

	// SPSC ring: fill, overflow, drain in order.
	static uint32_t storage[8];
	cc_spsc_t q;
	bool ok = cc_spsc_init(&q, storage, 8, sizeof(uint32_t));
	for (uint32_t i = 0; i < 8; i++)
		ok = ok && cc_spsc_push(&q, &i);
	const uint32_t extra = 99;
	ok = ok && !cc_spsc_push(&q, &extra);
	for (uint32_t i = 0; i < 8; i++) {
		uint32_t v = 0;
		ok = ok && cc_spsc_pop(&q, &v) && v == i;
	}
	uint32_t none;
	ok = ok && !cc_spsc_pop(&q, &none);
	cc_check("spsc: fifo order, full and empty", ok);

	cc_check("thread: main loop on hw thread 0 (Core 0)", cc_thread_current_hw() == CC_HW_THREAD_UI);
}

int main(void)
{
	cc_pools_init();
	cc_log_set_level(CC_LOG_INFO);
	CC_LOGI("main", "%s %s - log: %s", CC_APP_NAME, CC_APP_VERSION, CC_LOG_PATH);
	cc_thread_pin_self(CC_HW_THREAD_UI);
	self_checks();

	NTSTATUS status = xsdk_splash_show(SPLASH_MS);
	if (!NT_SUCCESS(status))
		CC_LOG_STATUS("main", "xsdk_splash_show", status);
	status = xsdk_gpu_open();
	if (!NT_SUCCESS(status)) {
		CC_LOG_STATUS("main", "xsdk_gpu_open", status);
		return 1;
	}
	status = xsdk_text_open();
	if (!NT_SUCCESS(status)) {
		CC_LOG_STATUS("main", "xsdk_text_open", status);
		return 1;
	}
	if (!cc_r_init())
		return 1;
	uint32_t width = 0, height = 0;
	status = xsdk_present_open(XSDK_DISPLAY_720P, BUFFERS, SWAP_INTERVAL, &width, &height);
	if (!NT_SUCCESS(status)) {
		// Xenia has no display controller, so this fails there (xsdk docs/GETTING_STARTED.md).
		CC_LOG_STATUS("main", "xsdk_present_open", status);
		return 1;
	}
	CC_LOGI("main", "display %ux%u", (unsigned)width, (unsigned)height);

	if (!cc_audio_init() || !cc_audio_start())
		CC_LOGE("main", "audio unavailable; continuing without sound");

	cc_input_init();
	cc_theme_init(CC_THEME_LIGHT);
	// The UI owns the song: cc_blades_init builds the default song and primes the Core 1 exchange
	// (cc_song_exchange_init) before the first block reads it.
	static cc_ui_t ui;
	cc_blades_init(&ui);
	cc_pools_log_usage();

	uint64_t last_us = cc_time_us();
	cc_audio_meter_t meter;
	memset(&meter, 0, sizeof meter);
	bool checked_audio = false;
	for (uint32_t frame = 0;; frame++) {
		uint32_t address = 0;
		status = xsdk_present_begin(&address, BEGIN_TIMEOUT_MS);
		if (!NT_SUCCESS(status)) {
			CC_LOG_STATUS("main", "xsdk_present_begin", status);
			break;
		}
		const uint64_t now_us = cc_time_us();
		float dt = (float)(now_us - last_us) * 1.0e-6f;
		last_us = now_us;
		if (dt > 0.1f)
			dt = 0.1f; // after the Guide or a hitch, don't jump animations

		cc_input_poll();
		if (cc_blades_input(&ui, cc_input_primary())) {
			xsdk_present_end();
			break;
		}
		const bool have_meter = cc_audio_poll_meter(&meter);
		cc_theme_update(dt);
		cc_blades_update(&ui, dt, have_meter ? &meter : NULL);

		cc_r_begin_frame(width, height);
		cc_blades_draw(&ui);
		cc_r_end_frame();
		xsdk_gpu_resolve(address, width, height, CLEAR_ARGB);
		xsdk_present_end();

		if (!checked_audio && frame == 120) {
			checked_audio = true;
			cc_check("audio: Core 1 feeder is rendering blocks", meter.blocks_rendered > 300);
			cc_check("audio: no driver underruns in the first 2 s", meter.driver_silent == 0);
		}
		if (frame % STATS_EVERY_FRAMES == STATS_EVERY_FRAMES - 1) {
			XsdkPresentStats ps;
			xsdk_present_stats(&ps);
			const cc_r_stats_t *rs = cc_r_stats();
			CC_LOGI("main", "frame %u: %u vertices, %u draws, %u text, dsp %.1f%%, xrun %u, cmd drops %u",
				(unsigned)frame, (unsigned)rs->vertices, (unsigned)rs->draws, (unsigned)rs->text_draws,
				(double)(meter.dsp_load * 100.0f), (unsigned)meter.driver_silent, (unsigned)meter.cmd_dropped);
		}
	}

	cc_audio_shutdown();
	xsdk_present_close();
	cc_r_shutdown();
	xsdk_text_close();
	status = xsdk_gpu_close();
	if (!NT_SUCCESS(status))
		CC_LOG_STATUS("main", "xsdk_gpu_close", status);
	cc_pools_log_usage();
	cc_check_summary();
	CC_LOGI("main", "bye");
	return 0;
}
