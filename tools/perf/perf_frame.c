// Host timing harness: the CPU half of a frame, phase by phase, for the heaviest screens, overlays
// and transitions, with a Xenon estimate.
//   make perf BUILD=build/test            (PERF_FRAMES=n frames a shot; ./perf_frame n name filters)
//
// Phases match the console's perf log and HUD (src/ui/perf_hud.h):
//   input    cc_blades_input with an idle pad
//   update   cc_theme_update + cc_blades_update with a playing transport's meter (of which "data":
//            the UI data and peers snapshots)
//   fill     cc_storage_ui_fill: what cc_storage_tick's UI refresh costs every frame (storage owns it)
//   backdrop / tabs / page / footer / overlay   tessellation inside cc_blades_draw
//   text     of the draw phases: string layout and glyph quads
//   gpu      of the draw phases: the copy of every flushed vertex and index into a buffer standing in
//            for write-combined GPU memory (replaced in the estimate by the console's copy rate)
//
// Xenon estimate: the console's PPE thread runs this kind of scalar float code roughly 6-10x slower
// than a modern x86 core (in-order, ~0.3-0.5 IPC here, load-hit-store stalls on float->int), so the
// host CPU time (less the host copy) counts 8x; the copy into write-combined memory counts at a
// conservative 1.4 GB/s (xsdk measured 5.5 GB/s for its memcpy from L2, 1.5 GB/s from memory:
// docs/HARDWARE.md, "Copies into write-combined and cached memory"), and every draw ~4 us of packets
// and state. Treat it as a floor: the console's real frame can be 2-3x it, which is why the target
// is a worst estimate under 5 ms.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "storage/storage.h"
#include "ui/blades.h"
#include "ui/perf_hud.h"
#include "ui/renderer.h"
#include "ui/theme.h"
#include "ui/ui_data.h"

static unsigned char *g_sink;
static size_t g_sink_used;
static size_t g_bytes;
static unsigned long g_max_flush;

static void on_batch(const cc_vertex_t *v, uint32_t count, const uint16_t *idx, uint32_t index_count)
{
	const size_t vb = (size_t)count * sizeof *v, ib = (size_t)((index_count + 1u) & ~1u) * 2u;
	if (g_sink_used + vb + ib <= 64u << 20) {
		memcpy(g_sink + g_sink_used, v, vb);
		memcpy(g_sink + g_sink_used + vb, idx, ib);
		g_sink_used += vb + ib;
	}
	g_bytes += vb + ib;
	if (index_count > g_max_flush)
		g_max_flush = index_count;
}

static double now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1e3 + (double)t.tv_nsec * 1e-6;
}

typedef struct {
	const char *name;
	cc_view_t view;
	int overlay;
} shot_t;

static const shot_t k_shots[] = {
	{ "sequencer", CC_VIEW_SEQUENCER, 0 },
	{ "crate_digger", CC_VIEW_CRATE_DIGGER, 0 },
	{ "song_player", CC_VIEW_SONG_PLAYER, 0 },
	{ "drum_synths", CC_VIEW_DRUM_SYNTHS, 0 },
	{ "synth_rack", CC_VIEW_SYNTH_RACK, 0 },
	{ "arranger", CC_VIEW_ARRANGER, 0 },
	{ "community", CC_VIEW_COMMUNITY, 0 },
	{ "community_hub", CC_VIEW_COMMUNITY_HUB, 0 },
	{ "quick_menu", CC_VIEW_SEQUENCER, 1 },
	{ "media_vault", CC_VIEW_SEQUENCER, 2 },
	{ "rb_slide", CC_VIEW_SEQUENCER, 3 },
	{ "lb_sweep", CC_VIEW_SEQUENCER, 4 },
	{ "qm_pop", CC_VIEW_SEQUENCER, 5 },
	{ "vault_swing", CC_VIEW_SEQUENCER, 6 },
	{ "seq_flash_all", CC_VIEW_SEQUENCER, 7 },
	{ "perf_hud", CC_VIEW_SEQUENCER, 8 },
	// The QA worst case: all-steps flash + RB slide + vault swing + a two-line status toast.
	{ "worst_combo", CC_VIEW_SEQUENCER, 9 },
	{ "exit_dialog", CC_VIEW_SEQUENCER, 10 },
};

enum { P_INPUT, P_UPDATE, P_DATA, P_FILL, P_BACKDROP, P_TABS, P_PAGE, P_FOOTER, P_OVERLAY, P_TEXT, P_GPU, P_DRAW, P_N };
static const char *const k_pnames[P_N] = { "input", "update", "data", "fill", "backdrop", "tabs", "page", "footer",
	"overlay", "text", "gpu", "draw" };

static void setup(cc_ui_t *ui, const shot_t *s)
{
	cc_theme_init(CC_THEME_DARK);
	cc_blades_init(ui);
	cc_blades_demo_state(ui);
	cc_blades_show(ui, s->view);
	ui->demo = 0; // live state: cursor, meters and playhead animate as on the console
	ui->cursor_idle = 0.0f;
	cc_ui_data_extraction_reset(true, 0.68f);
	switch (s->overlay) {
	case 1: ui->qm_open = true; ui->qm_t = 1.0f; ui->toast_t = 1.0f; break;
	case 2: ui->vault_open = true; ui->vault_t = 1.0f; break;
	case 3:
		ui->prev_view = CC_VIEW_SONG_PLAYER; ui->transition = CC_TRANS_SLIDE; ui->trans_t = CC_BLADE_T_HALF; break;
	case 4:
		ui->prev_view = CC_VIEW_DRUM_SYNTHS; ui->transition = CC_TRANS_SWEEP; ui->trans_t = CC_BLADE_T_HALF; break;
	case 5: ui->qm_open = true; ui->qm_t = 0.35f; ui->toast_t = 0.5f; break;
	case 6: ui->vault_open = true; ui->vault_t = 0.35f; break;
	case 7:
		for (uint32_t t = 0; t < CC_TRACKS; t++)
			for (uint32_t k = 0; k < CC_STEPS_MAX; k++)
				ui->step_flash[t][k] = 0.7f;
		break;
	case 9:
		for (uint32_t t = 0; t < CC_TRACKS; t++)
			for (uint32_t k = 0; k < CC_STEPS_MAX; k++)
				ui->step_flash[t][k] = 0.7f;
		ui->prev_view = CC_VIEW_SONG_PLAYER; ui->transition = CC_TRANS_SLIDE; ui->trans_t = CC_BLADE_T_HALF;
		ui->vault_open = true; ui->vault_t = 0.35f;
		cc_blades_status(ui, "Rip finished: Halo 3 [Xbox 360 Disc] saved to HDD1:\\Samples\\Ripped\\Halo 3 - "
			"the folder shows in the Media Vault and the Crate Digger once the scan is done");
		ui->status_t = ui->status_dur * 0.5f;
		break;
	case 10:
		ui->quit_open = true;
		break;
	default: break;
	}
}

int main(int argc, char **argv)
{
	const int frames = argc > 1 && atoi(argv[1]) > 0 ? atoi(argv[1]) : 60;
	g_sink = malloc(64u << 20);
	cc_r_host_hook.batch = on_batch;
	static cc_ui_t ui, saved;
	static cc_ui_data_t fill_data;
	static cc_audio_meter_t meter;
	memset(&meter, 0, sizeof meter);
	meter.transport.playing = 1;
	meter.peak_l = 0.7f;
	meter.peak_r = 0.6f;
	for (uint32_t i = 0; i < CC_TRACKS; i++)
		meter.track_peak[i] = 0.1f * (float)(i + 1);
	for (uint32_t i = 0; i < CC_AUDIO_SPECTRUM_BANDS; i++)
		meter.spectrum[i] = 0.5f;
	cc_pad_state_t pad;
	memset(&pad, 0, sizeof pad);
	pad.connected = true;

	double worst = 0.0, worst_before_copy = 0.0;
	const char *worst_name = "";
	printf("%-14s %6s %6s %5s %7s |", "shot", "verts", "idx", "draws", "KB");
	for (int p = 0; p < P_N; p++)
		printf(" %8s", k_pnames[p]);
	printf(" | %8s %8s\n", "cpu ms", "xenon~ms");
	double sum[P_N];
	for (size_t i = 0; i < sizeof k_shots / sizeof k_shots[0]; i++) {
		const shot_t *s = &k_shots[i];
		if (argc > 2 && !strstr(s->name, argv[2]))
			continue;
		setup(&ui, s);
		if (s->overlay == 8 && !cc_perf_hud_visible())
			cc_perf_hud_toggle();
		memset(sum, 0, sizeof sum);
		uint32_t verts = 0, idx = 0, draws = 0;
		size_t bytes = 0;
		for (int f = -3; f < frames; f++) {
			const float dt = 1.0f / 60.0f;
			meter.transport.step = (uint32_t)(f + 3) / 8u % 16u;
			// Input and update run on a copy so the shot stays where it was set up.
			memcpy(&saved, &ui, sizeof ui);
			double t0 = now_ms();
			cc_blades_input(&ui, &pad);
			const double t_in = now_ms() - t0;
			t0 = now_ms();
			cc_theme_update(dt);
			cc_blades_update(&ui, dt, &meter);
			const double t_up = now_ms() - t0;
			const double t_data = cc_perf_frame_us(CC_PERF_DATA) / 1000.0;
			memcpy(&ui, &saved, sizeof ui);
			t0 = now_ms();
			cc_storage_ui_fill(&fill_data);
			const double t_fill = now_ms() - t0;
			g_sink_used = 0;
			g_bytes = 0;
			t0 = now_ms();
			cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
			cc_blades_draw(&ui);
			cc_r_end_frame();
			const double t_draw = now_ms() - t0;
			const double ph[P_N] = { t_in, t_up, t_data, t_fill, cc_perf_frame_us(CC_PERF_BACKDROP) / 1000.0,
				cc_perf_frame_us(CC_PERF_TABS) / 1000.0, cc_perf_frame_us(CC_PERF_PAGE) / 1000.0,
				cc_perf_frame_us(CC_PERF_FOOTER) / 1000.0, cc_perf_frame_us(CC_PERF_OVERLAY) / 1000.0,
				cc_perf_frame_us(CC_PERF_TEXT) / 1000.0, cc_perf_frame_us(CC_PERF_GPU) / 1000.0, t_draw };
			cc_perf_frame_end();
			if (f >= 0)
				for (int p = 0; p < P_N; p++)
					sum[p] += ph[p];
			verts = cc_r_stats()->vertices;
			idx = cc_r_stats()->indices;
			draws = cc_r_stats()->draws;
			bytes = g_bytes;
		}
		if (s->overlay == 8 && cc_perf_hud_visible())
			cc_perf_hud_toggle();
		for (int p = 0; p < P_N; p++)
			sum[p] /= frames;
		const double cpu = sum[P_INPUT] + sum[P_UPDATE] + sum[P_FILL] + sum[P_DRAW];
		const double compute = cpu - sum[P_GPU];
		const double copy_ms = (double)bytes / 1.4e6;
		const double xenon = compute * 8.0 + copy_ms + draws * 0.004;
		if (xenon > worst) {
			worst = xenon;
			worst_before_copy = compute * 8.0;
			worst_name = s->name;
		}
		printf("%-14s %6u %6u %5u %7.0f |", s->name, verts, idx, draws, (double)bytes / 1024.0);
		for (int p = 0; p < P_N; p++)
			printf(" %8.4f", sum[p]);
		printf(" | %8.3f %8.2f%s\n", cpu, xenon, cc_r_stats()->overflows ? " OVERFLOW" : "");
	}
	printf("largest flush: %lu indices (xsdk_gpu_draw_indexed takes at most 65535)\n", g_max_flush);
	printf("worst estimated Xenon CPU frame: %.2f ms of 16.67 (%s: %.2f compute + copy and draws)\n", worst,
		worst_name, worst_before_copy);
	return 0;
}
