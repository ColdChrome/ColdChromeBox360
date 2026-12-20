// Host timing harness (integration test): how long the CPU half of a frame takes for the heaviest
// screens and transitions - cc_blades_draw (layout + tessellation into the staging batch) plus a copy
// of every flushed vertex into a separate buffer standing in for write-combined GPU memory.
//   make perf BUILD=build/test
// Xenon estimate: the console's PPE thread runs this kind of scalar float code roughly 6-10x slower
// than a modern x86 core (in-order, no SIMD here, load-hit-store stalls on float->int), and its
// copies into write-combined memory run at ~0.5-1.5 GB/s from memory (xsdk docs/HARDWARE.md,
// "Copies into write-combined and cached memory").
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ui/blades.h"
#include "ui/renderer.h"
#include "ui/theme.h"
#include "ui/ui_data.h"

static unsigned char *g_sink;
static size_t g_sink_used;
static unsigned long g_flushes, g_max_flush;

static int g_copy = 1; // 0: time the CPU work alone (the copy is estimated from the byte count)

static void on_triangles(const cc_vertex_t *v, uint32_t count, const float clip[4])
{
	(void)clip;
	if (!g_copy) {
		g_flushes++;
		if (count > g_max_flush)
			g_max_flush = count;
		return;
	}
	const size_t bytes = (size_t)count * sizeof *v;
	if (g_sink_used + bytes <= 64u << 20) {
		memcpy(g_sink + g_sink_used, v, bytes);
		g_sink_used += bytes;
	}
	g_flushes++;
	if (count > g_max_flush)
		g_max_flush = count;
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
};

int main(int argc, char **argv)
{
	const int frames = argc > 1 ? atoi(argv[1]) : 60;
	g_sink = malloc(64u << 20);
	cc_r_host_hook.triangles = on_triangles;
	static cc_ui_t ui;
	double worst = 0.0;
	printf("%-14s %8s %6s %9s %9s %9s\n", "shot", "verts", "draws", "MB/frame", "cpu ms", "xenon~ms");
	for (size_t i = 0; i < sizeof k_shots / sizeof k_shots[0]; i++) {
		const shot_t *s = &k_shots[i];
		if (argc > 2 && !strstr(s->name, argv[2]))
			continue;
		cc_theme_init(CC_THEME_DARK);
		cc_blades_init(&ui);
		cc_blades_demo_state(&ui);
		cc_blades_show(&ui, s->view);
		cc_ui_data_extraction_reset(true, 0.68f);
		switch (s->overlay) {
		case 1: ui.qm_open = true; ui.qm_t = 1.0f; ui.toast_t = 1.0f; break;
		case 2: ui.vault_open = true; ui.vault_t = 1.0f; break;
		case 3:
			ui.prev_view = CC_VIEW_SONG_PLAYER; ui.transition = CC_TRANS_SLIDE; ui.trans_t = 0.5f; break;
		case 4:
			ui.prev_view = CC_VIEW_DRUM_SYNTHS; ui.transition = CC_TRANS_SWEEP; ui.trans_t = 0.5f; break;
		case 5: ui.qm_open = true; ui.qm_t = 0.35f; ui.toast_t = 0.5f; break;
		case 6: ui.vault_open = true; ui.vault_t = 0.35f; break;
		default: break;
		}
		uint32_t verts = 0, draws = 0;
		g_copy = 0;
		const double t0 = now_ms();
		for (int f = 0; f < frames; f++) {
			g_sink_used = 0;
			cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
			cc_blades_draw(&ui);
			cc_r_end_frame();
			verts = cc_r_stats()->vertices;
			draws = cc_r_stats()->draws;
		}
		const double ms = (now_ms() - t0) / frames;
		// Xenon: ~8x the host's compute (in-order PPE, no SIMD here, ~0.3-0.5 IPC on this code),
		// plus the copy into write-combined memory at a conservative 1.4 GB/s (xsdk measured 5.5 GB/s
		// for its memcpy from L2, 1.5 GB/s from memory).
		const double mb = (double)verts * sizeof(cc_vertex_t) / 1e6;
		const double xenon = ms * 8.0 + mb / 1.4;
		worst = xenon > worst ? xenon : worst;
		printf("%-14s %8u %6u %9.2f %9.3f %9.2f%s\n", s->name, verts, draws, mb, ms, xenon,
			cc_r_stats()->overflows ? " OVERFLOW" : "");
	}
	printf("largest flush: %lu vertices (xsdk_gpu_draw takes at most 65535)\n", g_max_flush);
	printf("worst estimated Xenon CPU frame: %.2f ms of 16.67\n", worst);
	return 0;
}
