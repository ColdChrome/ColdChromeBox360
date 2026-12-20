// Host preview: draws one Blades frame per (blade, theme) and dumps the triangles and text the
// renderer would send to Xenos, for tools/preview/render_preview.py to turn into PNGs.
//   make preview   ->   build/preview/*.png
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui/blades.h"
#include "ui/renderer.h"
#include "ui/theme.h"

static FILE *g_out;

static void on_triangles(const cc_vertex_t *v, uint32_t count)
{
	for (uint32_t i = 0; i + 2 < count; i += 3)
		fprintf(g_out, "T %.3f %.3f %.3f %.3f %.3f %.3f %.4f %.4f %.4f %.4f\n", v[i].x, v[i].y, v[i + 1].x,
			v[i + 1].y, v[i + 2].x, v[i + 2].y, (v[i].r + v[i + 1].r + v[i + 2].r) / 3,
			(v[i].g + v[i + 1].g + v[i + 2].g) / 3, (v[i].b + v[i + 1].b + v[i + 2].b) / 3,
			(v[i].a + v[i + 1].a + v[i + 2].a) / 3);
}

static void on_text(float x, float y, uint32_t scale, cc_color_t c, const char *utf8)
{
	fprintf(g_out, "S %.1f %.1f %u %.4f %.4f %.4f %.4f ", x, y, scale, c.r, c.g, c.b, c.a);
	for (const char *p = utf8; *p; p++)
		fputc(*p == '\n' ? '\x1f' : *p, g_out);
	fputc('\n', g_out);
}

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : ".";
	cc_r_host_hook.triangles = on_triangles;
	cc_r_host_hook.text = on_text;
	static cc_ui_t ui;
	for (int theme = 0; theme < 2; theme++) {
		for (int blade = 0; blade < CC_BLADE_COUNT; blade++) {
			cc_theme_init(theme ? CC_THEME_DARK : CC_THEME_LIGHT);
			cc_blades_init(&ui);
			ui.current = ui.previous = (cc_blade_id_t)blade;
			ui.cursor_track = 2;
			ui.cursor_step = 5;
			ui.vu_l = 0.62f;
			ui.vu_r = 0.55f;
			ui.peak_hold_l = 0.8f;
			ui.peak_hold_r = 0.74f;
			ui.dsp_load = 0.04f;
			ui.active_voices = 3;
			char path[512];
			snprintf(path, sizeof path, "%s/%s_%d.txt", dir, theme ? "dark" : "light", blade);
			g_out = fopen(path, "w");
			if (!g_out)
				return 1;
			cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
			cc_blades_draw(&ui);
			cc_r_end_frame();
			fclose(g_out);
		}
	}
	return 0;
}
