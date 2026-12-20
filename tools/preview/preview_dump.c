// Host preview (ui_blades): runs the real Blades UI code on a PC and rasterises exactly the triangles
// it would send to Xenos (tools/preview/raster.c: same atlas, same pixel centres, same blending),
// one frame per screen and theme, plus the overlays and mid-transition frames.
//   make preview   ->   $(BUILD)/preview/*.png  (render_preview.py converts the PPMs and builds
//                        side-by-side sheets against ui_concepts/)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "raster.h"
#include "ui/blades.h"
#include "ui/renderer.h"
#include "ui/theme.h"
#include "ui/ui_data.h"

static void on_triangles(const cc_vertex_t *v, uint32_t count, const float clip[4])
{
	raster_triangles(v, count, clip);
}

typedef struct {
	const char *name;
	cc_view_t view;
	int overlay; // 0 none, 1 quick menu, 2 media vault, 3 RB slide mid-way, 4 LB sweep mid-way,
	             // 5 quick menu popping (35%), 6 vault door mid-swing (35%)
} shot_t;

static const shot_t k_shots[] = {
	{ "01_sequencer", CC_VIEW_SEQUENCER, 0 },
	{ "02_crate_digger", CC_VIEW_CRATE_DIGGER, 0 },
	{ "03_song_player", CC_VIEW_SONG_PLAYER, 0 },
	{ "04_drum_synths", CC_VIEW_DRUM_SYNTHS, 0 },
	{ "05_arranger", CC_VIEW_ARRANGER, 0 },
	{ "06_community_hub", CC_VIEW_COMMUNITY_HUB, 0 },
	{ "08_synth_rack", CC_VIEW_SYNTH_RACK, 0 },
	{ "09_community", CC_VIEW_COMMUNITY, 0 },
	{ "11_quick_menu", CC_VIEW_SEQUENCER, 1 },
	{ "12_media_vault", CC_VIEW_SEQUENCER, 2 },
	{ "motion_rb_slide", CC_VIEW_SEQUENCER, 3 },
	{ "motion_lb_sweep", CC_VIEW_SEQUENCER, 4 },
	{ "motion_qm_pop", CC_VIEW_SEQUENCER, 5 },
	{ "motion_vault_swing", CC_VIEW_SEQUENCER, 6 },
};

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : ".";
	const char *only = argc > 2 ? argv[2] : NULL;
	cc_r_host_hook.triangles = on_triangles;
	static cc_ui_t ui;
	for (int theme = 0; theme < 2; theme++) {
		for (size_t i = 0; i < sizeof k_shots / sizeof k_shots[0]; i++) {
			const shot_t *s = &k_shots[i];
			if (only && !strstr(s->name, only))
				continue;
			cc_theme_init(theme ? CC_THEME_DARK : CC_THEME_LIGHT);
			cc_blades_init(&ui);
			cc_blades_demo_state(&ui);
			cc_blades_show(&ui, s->view);
			switch (s->overlay) {
			case 1:
				// 10 (light) shows no rip and the history card; 11 (dark) the extraction at 68%.
				cc_ui_data_extraction_reset(theme != 0, 0.68f);
				ui.qm_open = true;
				ui.qm_t = 1.0f;
				ui.toast_t = 1.0f;
				break;
			case 2:
				cc_ui_data_extraction_reset(true, 0.74f);
				ui.vault_open = true;
				ui.vault_t = 1.0f;
				ui.toast_t = 1.0f;
				break;
			case 5:
				cc_ui_data_extraction_reset(true, 0.68f);
				ui.qm_open = true;
				ui.qm_t = 0.35f;
				ui.toast_t = 0.5f;
				break;
			case 6:
				cc_ui_data_extraction_reset(true, 0.74f);
				ui.vault_open = true;
				ui.vault_t = 0.35f;
				break;
			case 3:
				cc_blades_show(&ui, CC_VIEW_SONG_PLAYER);
				ui.prev_view = CC_VIEW_SONG_PLAYER;
				ui.view = CC_VIEW_SEQUENCER;
				ui.transition = CC_TRANS_SLIDE;
				ui.trans_t = 0.5f;
				break;
			case 4:
				cc_blades_show(&ui, CC_VIEW_DRUM_SYNTHS);
				ui.prev_view = CC_VIEW_DRUM_SYNTHS;
				ui.view = CC_VIEW_SEQUENCER;
				ui.transition = CC_TRANS_SWEEP;
				ui.trans_t = 0.5f;
				break;
			default:
				cc_ui_data_extraction_reset(true, 0.68f);
				break;
			}
			if (s->overlay != 1 && s->overlay != 2)
				cc_ui_data_extraction_reset(true, 0.68f);
			raster_clear(0xFF000000u);
			cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
			cc_blades_draw(&ui);
			cc_r_end_frame();
			const cc_r_stats_t *st = cc_r_stats();
			char path[512];
			snprintf(path, sizeof path, "%s/%s_%s.ppm", dir, s->name, theme ? "dark" : "light");
			if (raster_write_ppm(path) != 0)
				return 1;
			printf("%s: %u vertices, %u draws%s\n", path, (unsigned)st->vertices, (unsigned)st->draws,
				st->overflows ? " (OVERFLOW)" : "");
		}
	}
	return 0;
}
