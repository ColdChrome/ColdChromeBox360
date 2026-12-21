// ColdChromeBox360 - native Xbox 360 groovebox, sampler and physical-media vault.
//
// Start-up order (sys_arch):
//   1. fixed memory pools (no heap use after this point on the hot paths)
//   2. pin the main thread to Core 0 / hw thread 0 and run the self-checks
//   3. xsdk logo, Xenos GPU, bitmap text, 2D renderer, 720p presentation
//   4. Core 1 audio rings and engine (no thread yet)
//   5. XInput, theme engine, blades UI - which builds the song and primes the Core 1 song exchange
//   5b. storage (Core 2 workers: crawler, ripper, Chop Lab jobs) right after the audio rings, then
//       the peer network (io_net; failure only means "NETWORK OFFLINE"); after the blades exist,
//       cc_storage_ui_bind swaps the placeholder screen data for the live crate / rip / vault data
//   6. xsdk audio client and the feeder on hw thread 2: it reads the exchange from its first block,
//      so the exchange must be initialised before it starts (cc_song_exchange_init rewrites all
//      three slots and the reader's index, which would race a running feeder)
//   7. 60 FPS main loop paced by xsdk_present_begin (vblank), until Back + Start (confirmed). Two front buffers
//      at swap interval 1: the lowest latency xsdk's presentation offers (a frame is on screen the
//      vblank after it is drawn), with the whole 16.7 ms for the CPU frame. Input is polled after
//      present_begin, right before the update that uses it. Back held + RS click shows the perf HUD.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "audio/audio_thread.h"
#include "core/cc_endian.h"
#include "core/cc_log.h"
#include "core/cc_platform.h"
#include "core/cc_pool.h"
#include "core/cc_spsc.h"
#include "core/cc_thread.h"
#include "input/controllers.h"
#include "input/kb_mouse.h"
#include "net/midi_udp.h"
#include "net/peer_stream.h"
#include "storage/storage.h"
#include "ui/blades.h"
#include "ui/perf_hud.h"
#include "ui/renderer.h"
#include "ui/theme.h"

#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/present.h"
#include "xsdk/splash.h"
#include "xsdk/text.h"

enum {
	SPLASH_MS = 1500,
	// Double buffering at 60 Hz: present_begin hands out the buffer that just left the screen, so a
	// frame drawn now shows at the next vblank. A third buffer would only add a frame of latency
	// while the CPU frame fits in 16.7 ms (tools/perf; the HUD shows it on the console).
	BUFFERS = 2,
	SWAP_INTERVAL = 1,
	// The Guide's first opening held a frame up 2.7 s (xsdk docs/HARDWARE.md, milestone 37).
	BEGIN_TIMEOUT_MS = 5000,
	CLEAR_ARGB = 0xFF101418,
	STATS_EVERY_FRAMES = 60 * 10,
	// The peer service and the MIDI socket are retried this often while they failed to start (no
	// network yet at boot: XAM brings DHCP up after the title starts).
	NET_RETRY_US = 5000000,
	MIDI_MAX_PER_FRAME = 64,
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

	// Rings and engine first: the UI may queue commands from its first frame.
	const bool audio_ready = cc_audio_init();
	// Storage after the pools and the audio rings (storage.h); the peer network needs its workers.
	cc_check("storage: workers and sample RAM ready", cc_storage_init());
	const bool peers_up = cc_peer_init(NULL);
	if (!peers_up)
		CC_LOGW("main", "peer network %s: NETWORK PEERS shows NETWORK OFFLINE",
			cc_peer_running() ? "not up yet (retrying)" : "unavailable (retried every 5 s)");
	// PermaLAN MIDI over UDP: Start / Stop / clock and notes from the LAN (retried like the peers).
	bool midi_up = cc_midi_udp_init();
	if (!midi_up)
		CC_LOGW("main", "MIDI over UDP not open yet (retried every 5 s)");
	cc_input_init();
	if (!cc_kb_mouse_init())
		CC_LOGI("main", "USB keyboard / mouse: not available on this platform (controller only)");
	cc_theme_init(CC_THEME_LIGHT);
	// The UI owns the song: cc_blades_init builds the default song and primes the Core 1 exchange
	// (cc_song_exchange_init) - before the feeder starts reading it.
	static cc_ui_t ui;
	cc_blades_init(&ui);
	cc_storage_ui_bind(); // live Crate Digger / ripper / Media Vault data from here on
	const bool audio_running = audio_ready && cc_audio_start();
	cc_check("audio: xsdk audio client open, Core 1 feeder started", audio_running);
	if (!audio_running)
		CC_LOGE("main", "audio unavailable; continuing without sound");
	cc_pools_log_usage();

	uint64_t last_us = cc_time_us();
	cc_audio_meter_t meter;
	memset(&meter, 0, sizeof meter);
	bool checked_audio = false;
	uint64_t net_retry_us = cc_time_us() + NET_RETRY_US;
	static cc_midi_msg_t midi[MIDI_MAX_PER_FRAME];
	uint32_t wrap_frames = 0;
	// Frame CPU time (present_begin returned .. present_end returned): the average and worst over each
	// stats period, and the same per phase (perf_hud.h). Over ~16 ms means missed vblanks.
	uint64_t cpu_sum_us = 0, cpu_max_us = 0, draw_max_us = 0;
	uint32_t cpu_frames = 0, last_missed = 0, overflow_frames = 0;
	for (uint32_t frame = 0;; frame++) {
		uint32_t address = 0;
		status = xsdk_present_begin(&address, BEGIN_TIMEOUT_MS);
		if (!NT_SUCCESS(status)) {
			CC_LOG_STATUS("main", "xsdk_present_begin", status);
			break;
		}
		// The frame starts the moment a buffer is free (vblank): everything below has the whole 16.7 ms.
		uint64_t mark = cc_perf_now();
		const uint64_t frame_start = mark;
		const uint64_t now_us = cc_time_us();
		const uint64_t work_start_us = now_us;
		float dt = (float)(now_us - last_us) * 1.0e-6f;
		last_us = now_us;
		if (dt > 0.1f)
			dt = 0.1f; // after the Guide or a hitch, don't jump animations
#define PHASE(p)                                                                                                       \
	do {                                                                                                               \
		const uint64_t t_ = cc_perf_now();                                                                             \
		cc_perf_add((p), t_ - mark);                                                                                   \
		mark = t_;                                                                                                     \
	} while (0)

		// Storage and peers first: worker results and peer snapshots land before input and drawing.
		cc_storage_tick();
		PHASE(CC_PERF_STORAGE);
		// A peer service that failed hard at boot (not the one retrying by itself) and a MIDI socket
		// that couldn't open are retried every few seconds; both calls return at once.
		if (now_us >= net_retry_us) {
			net_retry_us = now_us + NET_RETRY_US;
			if (!cc_peer_running() && cc_peer_init(NULL))
				CC_LOGI("main", "peer network up (retry)");
			if (!midi_up && (midi_up = cc_midi_udp_init()))
				CC_LOGI("main", "MIDI over UDP open (retry)");
		}
		cc_peer_tick();
		const uint32_t midi_count = midi_up ? cc_midi_udp_poll(midi, MIDI_MAX_PER_FRAME) : 0;
		PHASE(CC_PERF_NET);
		// Input as late as possible before the update that acts on it (the lowest input latency).
		cc_input_poll();
		ui.frame_dt = dt;
		if (cc_blades_input(&ui, cc_input_primary())) {
			xsdk_present_end();
			break;
		}
		PHASE(CC_PERF_INPUT);
		if (midi_up)
			cc_blades_midi(&ui, midi, midi_count, cc_midi_udp_clock());
		const bool have_meter = cc_audio_poll_meter(&meter);
		cc_theme_update(dt);
		cc_blades_update(&ui, dt, have_meter ? &meter : NULL);
		PHASE(CC_PERF_UPDATE);

		const uint64_t draw_start_us = cc_time_us();
		cc_r_begin_frame(width, height); // waits for the GPU only if it is 3 frames behind
		PHASE(CC_PERF_PRESENT);
		cc_blades_draw(&ui); // times its own draw phases
		mark = cc_perf_now();
		cc_r_end_frame();
		xsdk_gpu_resolve(address, width, height, CLEAR_ARGB);
		xsdk_present_end();
		PHASE(CC_PERF_PRESENT);
#undef PHASE
		cc_perf_add(CC_PERF_FRAME, mark - frame_start);
		cc_perf_frame_end();
		const uint64_t work_end_us = cc_time_us();
		const uint64_t cpu_us = work_end_us - work_start_us;
		cpu_sum_us += cpu_us;
		cpu_frames++;
		cpu_max_us = cpu_us > cpu_max_us ? cpu_us : cpu_max_us;
		draw_max_us = work_end_us - draw_start_us > draw_max_us ? work_end_us - draw_start_us : draw_max_us;
		const cc_r_stats_t *frame_stats = cc_r_stats();
		if (frame_stats->overflows)
			overflow_frames++; // geometry dropped (a single primitive bigger than a batch)
		if (frame_stats->wraps)
			wrap_frames++; // the frame's vertex region filled and was reused after a GPU wait
		if (cc_perf_hud_visible()) {
			XsdkPresentStats hs;
			xsdk_present_stats(&hs);
			const cc_perf_hud_info_t info = { frame_stats->vertices, frame_stats->indices, frame_stats->draws,
				(uint32_t)hs.missed, overflow_frames };
			cc_perf_hud_set_info(&info);
		}

		if (!checked_audio && frame == 120) {
			checked_audio = true;
			cc_check("audio: Core 1 feeder is rendering blocks", meter.blocks_rendered > 300);
			cc_check("audio: no driver underruns in the first 2 s", meter.driver_silent == 0);
			cc_check("render: first 2 s drew without vertex overflow", overflow_frames == 0);
			// Leaving through Xbox Home skips the summary at exit, so give it now too.
			cc_check_summary();
		}
		if (frame % STATS_EVERY_FRAMES == STATS_EVERY_FRAMES - 1) {
			XsdkPresentStats ps;
			xsdk_present_stats(&ps);
			const cc_r_stats_t *rs = cc_r_stats();
			CC_LOGI("perf",
				"frame %u: cpu avg %.2f ms max %.2f ms (draw max %.2f), missed vblanks +%u (total %u, late %u), "
				"present wait max %u us; %u vertices, %u indices, %u draws, %u overflow frames; dsp %.1f%%, "
				"voices %u, xrun %u, cmd drops %u, meter drops %u, view %s",
				(unsigned)frame, (double)cpu_sum_us / 1000.0 / (double)(cpu_frames ? cpu_frames : 1),
				(double)cpu_max_us / 1000.0, (double)draw_max_us / 1000.0, (unsigned)(ps.missed - last_missed),
				(unsigned)ps.missed, (unsigned)ps.late, (unsigned)ps.longest_wait_us, (unsigned)rs->vertices,
				(unsigned)rs->indices, (unsigned)rs->draws, (unsigned)overflow_frames,
				(double)(meter.dsp_load * 100.0f), (unsigned)meter.active_voices, (unsigned)meter.driver_silent,
				(unsigned)meter.cmd_dropped, (unsigned)meter.meter_dropped, cc_view_name(ui.view));
			// The breakdown, "phase avg/max" in ms over the same 10 s (text and gpu are parts of the
			// draw phases; data is part of update).
			cc_perf_window_t pw;
			cc_perf_window(&pw, true);
			char line[512];
			size_t used = 0;
			for (uint32_t p = 0; p < CC_PERF_PHASES && used < sizeof line; p++) {
				const int n = snprintf(line + used, sizeof line - used, "%s%s %.2f/%.2f", p ? " " : "",
					cc_perf_phase_name((cc_perf_phase_t)p), (double)(pw.avg_us[p] / 1000.0f),
					(double)(pw.max_us[p] / 1000.0f));
				if (n < 0)
					break;
				used += (size_t)n;
			}
			CC_LOGI("perf", "phases ms avg/max over %u frames: %s; %u region-wrap frames", (unsigned)pw.frames, line,
				(unsigned)wrap_frames);
			last_missed = ps.missed;
			cpu_sum_us = cpu_max_us = draw_max_us = 0;
			cpu_frames = 0;
		}
	}

	cc_midi_udp_close();
	cc_peer_shutdown();
	cc_storage_shutdown();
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
