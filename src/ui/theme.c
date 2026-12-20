#include "theme.h"

#include "../core/cc_platform.h"
#include "easing.h"

cc_color_t cc_rgb_hex(uint32_t rgb, float alpha)
{
	const cc_color_t c = {
		(float)((rgb >> 16) & 0xFF) / 255.0f,
		(float)((rgb >> 8) & 0xFF) / 255.0f,
		(float)(rgb & 0xFF) / 255.0f,
		alpha,
	};
	return c;
}

cc_color_t cc_color_lerp(cc_color_t a, cc_color_t b, float t)
{
	const cc_color_t c = { cc_lerpf(a.r, b.r, t), cc_lerpf(a.g, b.g, t), cc_lerpf(a.b, b.b, t), cc_lerpf(a.a, b.a, t) };
	return c;
}

cc_color_t cc_color_alpha(cc_color_t c, float alpha_mul)
{
	c.a *= alpha_mul;
	return c;
}

static uint32_t to_byte(float v)
{
	v = cc_clamp01(v);
	return (uint32_t)(v * 255.0f + 0.5f);
}

uint32_t cc_color_argb(cc_color_t c)
{
	return to_byte(c.a) << 24 | to_byte(c.r) << 16 | to_byte(c.g) << 8 | to_byte(c.b);
}

#define HEX(rgb, a) { (float)(((rgb) >> 16) & 0xFF) / 255.0f, (float)(((rgb) >> 8) & 0xFF) / 255.0f, \
		(float)((rgb) & 0xFF) / 255.0f, (a) }

// Light: "Vista Crystal Chrome" (ui_concepts/01, 02, 04, 05, 06, 12).
static const cc_theme_t k_light = {
	.bg_top = HEX(0xE4EAF0, 1.0f),
	.bg_bottom = HEX(0xA9B4C0, 1.0f),
	.bg_glow = HEX(0xFFFFFF, 0.55f),
	.glass_top = HEX(0xF4F8FC, 0.78f),
	.glass_bottom = HEX(0xC9D5E2, 0.70f),
	.glass_border = HEX(0xFFFFFF, 0.90f),
	.glass_specular = HEX(0xFFFFFF, 0.65f),
	.glass_inner_shadow = HEX(0x5C6B7C, 0.25f),
	.chrome_top = HEX(0xFBFCFD, 1.0f),
	.chrome_bottom = HEX(0xB7C0CA, 1.0f),
	.chrome_specular = HEX(0xFFFFFF, 0.85f),
	.text_primary = HEX(0x1E2A36, 1.0f),
	.text_secondary = HEX(0x4A5866, 1.0f),
	.text_on_accent = HEX(0xFFFFFF, 1.0f),
	.accent_lime = HEX(0x7CC818, 1.0f),
	.accent_cyan = HEX(0x2CD4E8, 1.0f),
	.accent_amber = HEX(0xF2A12A, 1.0f),
	.accent_red = HEX(0xD8392B, 1.0f),
	.step_off_top = HEX(0x9AA4AF, 1.0f),
	.step_off_bottom = HEX(0x5D6774, 1.0f),
	.step_border = HEX(0x2F3843, 0.85f),
	.playhead = HEX(0x2CD4E8, 0.85f),
	.blade = {
		HEX(0xC8CED6, 1.0f), // Song Player - silver
		HEX(0x8DC63F, 1.0f), // Sequencer - lime
		HEX(0x2FA39A, 1.0f), // Drum Synths - teal
		HEX(0x2386A8, 1.0f), // Crate Digger - ocean blue
		HEX(0x2D6E86, 1.0f), // Arranger - deep teal
		HEX(0xF0891E, 1.0f), // Community - orange
	},
	.blade_inactive = HEX(0xDDE2E8, 1.0f),
	.footer_top = HEX(0xD8DEE5, 1.0f),
	.footer_bottom = HEX(0xBAC3CD, 1.0f),
	.btn_a = HEX(0x5CB82E, 1.0f),
	.btn_b = HEX(0xD8392B, 1.0f),
	.btn_x = HEX(0x2F6FD0, 1.0f),
	.btn_y = HEX(0xE8B81E, 1.0f),
};

// Dark: "Obsidian Chrome / Studio Night" (ui_concepts/08, 11 and the spec's hex values).
static const cc_theme_t k_dark = {
	.bg_top = HEX(0x1A2029, 1.0f),
	.bg_bottom = HEX(0x07090C, 1.0f),
	.bg_glow = HEX(0x1F6E7A, 0.30f),
	.glass_top = HEX(0x1E242E, 0.82f),
	.glass_bottom = HEX(0x14181F, 0.82f),
	.glass_border = HEX(0x3A424F, 1.0f),
	.glass_specular = HEX(0xC8D6E6, 0.22f),
	.glass_inner_shadow = HEX(0x000000, 0.45f),
	.chrome_top = HEX(0x4A5361, 1.0f),
	.chrome_bottom = HEX(0x252B34, 1.0f),
	.chrome_specular = HEX(0xDDE6F0, 0.55f),
	.text_primary = HEX(0xE6EDF5, 1.0f),
	.text_secondary = HEX(0x93A0AE, 1.0f),
	.text_on_accent = HEX(0x0B0E12, 1.0f),
	.accent_lime = HEX(0x8EFF1A, 1.0f),
	.accent_cyan = HEX(0x00F0FF, 1.0f),
	.accent_amber = HEX(0xFFA826, 1.0f),
	.accent_red = HEX(0xFF4A3A, 1.0f),
	.step_off_top = HEX(0x2C333D, 1.0f),
	.step_off_bottom = HEX(0x161A20, 1.0f),
	.step_border = HEX(0x4A5361, 0.9f),
	.playhead = HEX(0x8EFF1A, 0.85f),
	.blade = {
		HEX(0x5A626E, 1.0f),
		HEX(0x6FCF1A, 1.0f),
		HEX(0x1C8C84, 1.0f),
		HEX(0x1A6F8E, 1.0f),
		HEX(0x24566A, 1.0f),
		HEX(0xD9741A, 1.0f),
	},
	.blade_inactive = HEX(0x3A424F, 1.0f),
	.footer_top = HEX(0x1E242E, 1.0f),
	.footer_bottom = HEX(0x0E1116, 1.0f),
	.btn_a = HEX(0x5CB82E, 1.0f),
	.btn_b = HEX(0xD8392B, 1.0f),
	.btn_x = HEX(0x2F6FD0, 1.0f),
	.btn_y = HEX(0xE8B81E, 1.0f),
};

CC_STATIC_ASSERT(sizeof(cc_theme_t) % sizeof(cc_color_t) == 0, "theme must be a flat array of colors");

static cc_theme_t g_live;
static float g_blend;  // 0 light .. 1 dark (linear time)
static cc_theme_id_t g_target;

static void rebuild(void)
{
	const float t = cc_ease_out(g_blend);
	const cc_color_t *a = (const cc_color_t *)&k_light;
	const cc_color_t *b = (const cc_color_t *)&k_dark;
	cc_color_t *out = (cc_color_t *)&g_live;
	const uint32_t n = sizeof(cc_theme_t) / sizeof(cc_color_t);
	for (uint32_t i = 0; i < n; i++)
		out[i] = cc_color_lerp(a[i], b[i], t);
}

void cc_theme_init(cc_theme_id_t initial)
{
	g_target = initial;
	g_blend = initial == CC_THEME_DARK ? 1.0f : 0.0f;
	rebuild();
}

void cc_theme_set(cc_theme_id_t target)
{
	g_target = target;
}

void cc_theme_toggle(void)
{
	g_target = g_target == CC_THEME_DARK ? CC_THEME_LIGHT : CC_THEME_DARK;
}

void cc_theme_update(float dt)
{
	const float goal = g_target == CC_THEME_DARK ? 1.0f : 0.0f;
	if (g_blend == goal)
		return;
	const float step = dt / CC_THEME_FADE_SECONDS;
	if (g_blend < goal)
		g_blend = g_blend + step > goal ? goal : g_blend + step;
	else
		g_blend = g_blend - step < goal ? goal : g_blend - step;
	rebuild();
}

const cc_theme_t *cc_theme(void)
{
	return &g_live;
}

cc_theme_id_t cc_theme_target(void)
{
	return g_target;
}

float cc_theme_blend(void)
{
	return g_blend;
}

const char *cc_theme_name(cc_theme_id_t id)
{
	return id == CC_THEME_DARK ? "Obsidian Chrome / Studio Night" : "Vista Crystal Chrome";
}

const cc_theme_t *cc_theme_palette(cc_theme_id_t id)
{
	return id == CC_THEME_DARK ? &k_dark : &k_light;
}
