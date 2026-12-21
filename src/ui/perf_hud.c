#include "perf_hud.h"

#include <stdio.h>
#include <string.h>

#include "font.h"
#include "renderer.h"
#include "theme.h"

static const char *const k_names[CC_PERF_PHASES] = {
	"input", "storage", "net", "update", "data", "backdrop", "tabs", "page", "footer", "overlay", "text", "gpu",
	"present", "frame",
};

enum { HUD_WINDOW = 60 }; // frames in the HUD's rolling window

static uint64_t g_frame[CC_PERF_PHASES];     // ticks this frame
static uint64_t g_sum[CC_PERF_PHASES];       // log window
static uint64_t g_max[CC_PERF_PHASES];
static uint32_t g_frames;
static uint64_t g_hud_sum[CC_PERF_PHASES];   // HUD window (refreshed once a second)
static uint64_t g_hud_max[CC_PERF_PHASES];
static uint32_t g_hud_frames;
static float g_hud_avg_us[CC_PERF_PHASES], g_hud_max_us[CC_PERF_PHASES];
static bool g_hud_on;
static cc_perf_hud_info_t g_info;

void cc_perf_add(cc_perf_phase_t phase, uint64_t ticks)
{
	if ((unsigned)phase < CC_PERF_PHASES)
		g_frame[phase] += ticks;
}

float cc_perf_frame_us(cc_perf_phase_t phase)
{
	return (unsigned)phase < CC_PERF_PHASES ? (float)g_frame[phase] / CC_PERF_TICKS_PER_US : 0.0f;
}

void cc_perf_frame_end(void)
{
	for (uint32_t i = 0; i < CC_PERF_PHASES; i++) {
		const uint64_t t = g_frame[i];
		g_sum[i] += t;
		g_max[i] = t > g_max[i] ? t : g_max[i];
		g_hud_sum[i] += t;
		g_hud_max[i] = t > g_hud_max[i] ? t : g_hud_max[i];
		g_frame[i] = 0;
	}
	g_frames++;
	if (++g_hud_frames >= HUD_WINDOW) {
		for (uint32_t i = 0; i < CC_PERF_PHASES; i++) {
			g_hud_avg_us[i] = (float)g_hud_sum[i] / (float)g_hud_frames / CC_PERF_TICKS_PER_US;
			g_hud_max_us[i] = (float)g_hud_max[i] / CC_PERF_TICKS_PER_US;
			g_hud_sum[i] = g_hud_max[i] = 0;
		}
		g_hud_frames = 0;
	}
}

void cc_perf_window(cc_perf_window_t *out, bool reset)
{
	out->frames = g_frames;
	for (uint32_t i = 0; i < CC_PERF_PHASES; i++) {
		out->avg_us[i] = g_frames ? (float)g_sum[i] / (float)g_frames / CC_PERF_TICKS_PER_US : 0.0f;
		out->max_us[i] = (float)g_max[i] / CC_PERF_TICKS_PER_US;
	}
	if (reset) {
		memset(g_sum, 0, sizeof g_sum);
		memset(g_max, 0, sizeof g_max);
		g_frames = 0;
	}
}

const char *cc_perf_phase_name(cc_perf_phase_t phase)
{
	return (unsigned)phase < CC_PERF_PHASES ? k_names[phase] : "?";
}

void cc_perf_hud_set_info(const cc_perf_hud_info_t *info)
{
	g_info = *info;
}

bool cc_perf_hud_visible(void)
{
	return g_hud_on;
}

void cc_perf_hud_toggle(void)
{
	g_hud_on = !g_hud_on;
}

void cc_perf_hud_draw(void)
{
	if (!g_hud_on)
		return;
	const float x = 1000.0f, y = 14.0f, w = 266.0f, line = 15.0f;
	const float h = 30.0f + line * (float)(CC_PERF_PHASES + 2);
	cc_r_rrect(x, y, w, h, 6.0f, cc_rgb_hex(0x05080A, 0.82f), cc_rgb_hex(0x05080A, 0.82f));
	const cc_color_t head = cc_rgb_hex(0x9CFF3A, 1.0f), body = cc_rgb_hex(0xE8F0F4, 1.0f);
	const cc_color_t warn = cc_rgb_hex(0xFFB020, 1.0f), bad = cc_rgb_hex(0xFF4A3A, 1.0f);
	char buf[96];
	const float frame_ms = g_hud_avg_us[CC_PERF_FRAME] / 1000.0f, worst_ms = g_hud_max_us[CC_PERF_FRAME] / 1000.0f;
	snprintf(buf, sizeof buf, "CPU %5.2f ms  worst %5.2f", (double)frame_ms, (double)worst_ms);
	cc_txt(CC_FONT_M12, x + 10, y + 8, worst_ms > 16.0f ? bad : worst_ms > 11.0f ? warn : head, buf);
	float ly = y + 8 + line + 4;
	cc_txt(CC_FONT_M11, x + 10, ly, cc_rgb_hex(0x8FA4B0, 1.0f), "phase          avg ms   max ms");
	ly += line;
	for (uint32_t i = 0; i < CC_PERF_FRAME; i++) {
		const bool part = i == CC_PERF_DATA || i == CC_PERF_TEXT || i == CC_PERF_GPU;
		snprintf(buf, sizeof buf, "%s%-12s %6.2f   %6.2f", part ? "  " : "", k_names[i],
			(double)(g_hud_avg_us[i] / 1000.0f), (double)(g_hud_max_us[i] / 1000.0f));
		cc_txt(CC_FONT_M11, x + 10, ly, body, buf);
		ly += line;
	}
	snprintf(buf, sizeof buf, "%u verts %u idx %u draws", (unsigned)g_info.vertices, (unsigned)g_info.indices,
		(unsigned)g_info.draws);
	cc_txt(CC_FONT_M11, x + 10, ly, body, buf);
	ly += line;
	snprintf(buf, sizeof buf, "missed vblanks %u  overflow %u", (unsigned)g_info.missed_vblanks,
		(unsigned)g_info.overflow_frames);
	cc_txt(CC_FONT_M11, x + 10, ly, g_info.missed_vblanks ? warn : body, buf);
}
