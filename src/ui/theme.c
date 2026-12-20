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

cc_color_t cc_color_shade(cc_color_t c, float amount)
{
	const float t = amount < 0.0f ? -amount : amount;
	const float target = amount < 0.0f ? 0.0f : 1.0f;
	c.r = cc_lerpf(c.r, target, t);
	c.g = cc_lerpf(c.g, target, t);
	c.b = cc_lerpf(c.b, target, t);
	return c;
}

uint32_t cc_color_argb(cc_color_t c)
{
	return to_byte(c.a) << 24 | to_byte(c.r) << 16 | to_byte(c.g) << 8 | to_byte(c.b);
}

#define HEX(rgb, a) { (float)(((rgb) >> 16) & 0xFF) / 255.0f, (float)(((rgb) >> 8) & 0xFF) / 255.0f, \
		(float)((rgb) & 0xFF) / 255.0f, (a) }

// Light: "Vista Crystal Chrome" (ui_concepts/01-06, 08, 09, 12), sampled from the renders.
static const cc_theme_t k_light = {
	.bg_top = HEX(0xC4D2D9, 1.0f),
	.bg_bottom = HEX(0x93A4AE, 1.0f),
	.bg_glow = HEX(0xF4F8FA, 0.70f),
	.bg_edge = HEX(0x6C808B, 0.55f),
	.bg_streak = HEX(0xFFFFFF, 0.30f),
	.glass_top = HEX(0xF2F6F8, 0.86f),
	.glass_bottom = HEX(0xC8D4DB, 0.80f),
	.glass_border = HEX(0xFFFFFF, 0.90f),
	.glass_specular = HEX(0xFFFFFF, 0.85f),
	.glass_inner_shadow = HEX(0x30414D, 0.30f),
	.glass_rim_hi = HEX(0xFFFFFF, 0.85f),
	.title_top = HEX(0xF6F9FA, 0.95f),
	.title_bottom = HEX(0xD3DCE2, 0.95f),
	.inset_top = HEX(0xE6ECEF, 0.92f),
	.inset_bottom = HEX(0xD4DCE1, 0.92f),
	.divider = HEX(0x9AA8B1, 0.55f),
	.chrome_top = HEX(0xF7FAFB, 0.92f),
	.chrome_bottom = HEX(0xBFCBD2, 0.88f),
	.chrome_specular = HEX(0xFFFFFF, 0.80f),
	.plate_hi = HEX(0xEEF3F5, 0.92f),
	.logo_hi = HEX(0xF6FBFD, 1.0f),
	.logo_mid = HEX(0xB6CAD6, 1.0f),
	.logo_lo = HEX(0xC6D7E1, 1.0f),
	.logo_rim = HEX(0x34444F, 0.95f),
	.logo_halo = HEX(0xFFFFFF, 0.70f),
	.logo_lime_hi = HEX(0xD8F59A, 1.0f),
	.logo_lime_lo = HEX(0x6FB51C, 1.0f),
	.logo_blue_hi = HEX(0xD9F2FA, 1.0f),
	.logo_blue_lo = HEX(0x5FA3C4, 1.0f),
	.text_primary = HEX(0x18222B, 1.0f),
	.text_secondary = HEX(0x45525C, 1.0f),
	.text_on_accent = HEX(0xFFFFFF, 1.0f),
	.text_shadow = HEX(0xFFFFFF, 0.55f),
	.text_on_dark = HEX(0xF4F7F9, 1.0f),
	.text_on_dark_dim = HEX(0xB9C5CC, 1.0f),
	.accent_lime = HEX(0x7CC818, 1.0f),
	.accent_cyan = HEX(0x2CD4E8, 1.0f),
	.accent_amber = HEX(0xF2A12A, 1.0f),
	.accent_red = HEX(0xD8392B, 1.0f),
	.lime_hi = HEX(0xE4FF9A, 1.0f),
	.cyan_hi = HEX(0xC8FAFF, 1.0f),
	.amber_hi = HEX(0xFFE2A8, 1.0f),
	.row_top = HEX(0x5E6D77, 0.94f),
	.row_bottom = HEX(0x4C5963, 0.94f),
	.row_border = HEX(0x9FB0BA, 0.55f),
	.step_off_top = HEX(0x76858F, 1.0f),
	.step_off_bottom = HEX(0x52606A, 1.0f),
	.step_border = HEX(0x1F2529, 0.95f),
	.playhead = HEX(0x5FF2FF, 0.95f),
	.display_top = HEX(0x252C32, 0.97f),
	.display_bottom = HEX(0x0D1114, 0.97f),
	.display_rim = HEX(0x8796A0, 1.0f),
	.display_grid = HEX(0x6FA0B8, 0.16f),
	.knob_top = HEX(0x5A646B, 1.0f),
	.knob_bottom = HEX(0x161A1D, 1.0f),
	.knob_rim = HEX(0xC9D3D8, 1.0f),
	.knob_track = HEX(0x2A3237, 0.85f),
	.knob_mark = HEX(0xE8F4F8, 1.0f),
	.select_top = HEX(0xF3FAEA, 0.97f),
	.select_bottom = HEX(0xD9E9C8, 0.97f),
	.select_rim = HEX(0x8CCB3C, 1.0f),
	.select_glow = HEX(0x9BE03A, 0.55f),
	.button_top = HEX(0xF7F9FA, 0.97f),
	.button_bottom = HEX(0xCDD6DC, 0.97f),
	.button_rim = HEX(0x8E9BA4, 0.9f),
	.button_text = HEX(0x18222B, 1.0f),
	.blade = {
		HEX(0xC8CED6, 1.0f), // Song Player - silver
		HEX(0x8DC63F, 1.0f), // Sequencer - lime
		HEX(0x2FA39A, 1.0f), // Drum Synths - teal
		HEX(0x2386A8, 1.0f), // Crate Digger - ocean blue
		HEX(0x2D6E86, 1.0f), // Arranger - deep teal
		HEX(0xF0891E, 1.0f), // Community - orange
	},
	.blade_inactive = HEX(0xDDE2E8, 1.0f),
	.tab_neutral = HEX(0xB8C2CA, 0.0f),
	.tab_label = HEX(0xFFFFFF, 1.0f),
	.tab_label_halo = HEX(0x1C2830, 0.55f),
	.tab_label_active = HEX(0xFFFFFF, 1.0f),
	.tab_label_active_halo = HEX(0x10202A, 0.65f),
	.footer_top = HEX(0xDCE3E8, 0.80f),
	.footer_bottom = HEX(0xC3CDD4, 0.80f),
	.footer_line = HEX(0xFFFFFF, 0.85f),
	.footer_text = HEX(0x1C2630, 1.0f),
	.btn_a = HEX(0x5CB82E, 1.0f),
	.btn_b = HEX(0xD8392B, 1.0f),
	.btn_x = HEX(0x2F6FD0, 1.0f),
	.btn_y = HEX(0xE8B81E, 1.0f),
	.glyph_plate_top = HEX(0xF4F6F8, 1.0f),
	.glyph_plate_bottom = HEX(0xBCC5CC, 1.0f),
	.glyph_plate_text = HEX(0x3A444C, 1.0f),
	.dim = HEX(0x0A1218, 0.28f),
	.menu_top = HEX(0xEEF3F6, 0.80f),
	.menu_bottom = HEX(0xBFCCD4, 0.80f),
	.menu_rim = HEX(0xFFFFFF, 0.95f),
	.toast_top = HEX(0xF5F8FA, 0.92f),
	.toast_bottom = HEX(0xD0DAE0, 0.92f),
};

// Dark: "Obsidian Chrome / Studio Night" (ui_concepts/07, 10, 11 and the spec's hex values).
static const cc_theme_t k_dark = {
	.bg_top = HEX(0x1B262D, 1.0f),
	.bg_bottom = HEX(0x0A1014, 1.0f),
	.bg_glow = HEX(0x2D5A66, 0.40f),
	.bg_edge = HEX(0x05080A, 0.55f),
	.bg_streak = HEX(0x9FD8E8, 0.07f),
	.glass_top = HEX(0x1E242E, 0.82f),
	.glass_bottom = HEX(0x14181F, 0.82f),
	.glass_border = HEX(0x3A424F, 1.0f),
	.glass_specular = HEX(0xC8D6E6, 0.16f),
	.glass_inner_shadow = HEX(0x000000, 0.50f),
	.glass_rim_hi = HEX(0x8D9AA8, 0.55f),
	.title_top = HEX(0x2E3641, 0.92f),
	.title_bottom = HEX(0x1E242E, 0.92f),
	.inset_top = HEX(0x161B22, 0.90f),
	.inset_bottom = HEX(0x10141A, 0.90f),
	.divider = HEX(0x4A5563, 0.60f),
	.chrome_top = HEX(0x4A5361, 0.95f),
	.chrome_bottom = HEX(0x252B34, 0.95f),
	.chrome_specular = HEX(0xDDE6F0, 0.40f),
	.plate_hi = HEX(0xC8D6E6, 0.14f),
	.logo_hi = HEX(0xFFFFFF, 1.0f),
	.logo_mid = HEX(0x7F8C98, 1.0f),
	.logo_lo = HEX(0xC9D3DB, 1.0f),
	.logo_rim = HEX(0x05080A, 0.95f),
	.logo_halo = HEX(0x9AD8FF, 0.25f),
	.logo_lime_hi = HEX(0xDFFF9E, 1.0f),
	.logo_lime_lo = HEX(0x6ED40E, 1.0f),
	.logo_blue_hi = HEX(0xD4F8FF, 1.0f),
	.logo_blue_lo = HEX(0x2FA8D8, 1.0f),
	.text_primary = HEX(0xE6EDF5, 1.0f),
	.text_secondary = HEX(0x93A0AE, 1.0f),
	.text_on_accent = HEX(0x0B0E12, 1.0f),
	.text_shadow = HEX(0x000000, 0.60f),
	.text_on_dark = HEX(0xE6EDF5, 1.0f),
	.text_on_dark_dim = HEX(0x93A0AE, 1.0f),
	.accent_lime = HEX(0x8EFF1A, 1.0f),
	.accent_cyan = HEX(0x00F0FF, 1.0f),
	.accent_amber = HEX(0xFFA826, 1.0f),
	.accent_red = HEX(0xFF4A3A, 1.0f),
	.lime_hi = HEX(0xEFFFC4, 1.0f),
	.cyan_hi = HEX(0xD8FFFF, 1.0f),
	.amber_hi = HEX(0xFFEBC4, 1.0f),
	.row_top = HEX(0x1C232B, 0.90f),
	.row_bottom = HEX(0x141A20, 0.90f),
	.row_border = HEX(0x3A424F, 0.80f),
	.step_off_top = HEX(0x2E353E, 1.0f),
	.step_off_bottom = HEX(0x161B21, 1.0f),
	.step_border = HEX(0x05070A, 0.95f),
	.playhead = HEX(0xA6FF3A, 0.95f),
	.display_top = HEX(0x10151A, 0.97f),
	.display_bottom = HEX(0x06090B, 0.97f),
	.display_rim = HEX(0x3A424F, 1.0f),
	.display_grid = HEX(0x4FA8C8, 0.14f),
	.knob_top = HEX(0x4A525C, 1.0f),
	.knob_bottom = HEX(0x0C0F12, 1.0f),
	.knob_rim = HEX(0x6D7884, 1.0f),
	.knob_track = HEX(0x0A0D10, 0.90f),
	.knob_mark = HEX(0xF0F6FA, 1.0f),
	.select_top = HEX(0x9EE04A, 0.96f),
	.select_bottom = HEX(0x5FA81E, 0.96f),
	.select_rim = HEX(0xC8FF7A, 1.0f),
	.select_glow = HEX(0x8EFF1A, 0.50f),
	.button_top = HEX(0x343C47, 0.95f),
	.button_bottom = HEX(0x1E242E, 0.95f),
	.button_rim = HEX(0x5A6573, 0.9f),
	.button_text = HEX(0xE6EDF5, 1.0f),
	.blade = {
		HEX(0x5A626E, 1.0f),
		HEX(0x6FCF1A, 1.0f),
		HEX(0x1C8C84, 1.0f),
		HEX(0x1A6F8E, 1.0f),
		HEX(0x24566A, 1.0f),
		HEX(0xD9741A, 1.0f),
	},
	.blade_inactive = HEX(0x3A424F, 1.0f),
	.tab_neutral = HEX(0xAEB6BE, 0.82f),
	.tab_label = HEX(0x2A3138, 1.0f),
	.tab_label_halo = HEX(0xFFFFFF, 0.35f),
	.tab_label_active = HEX(0xFFFFFF, 1.0f),
	.tab_label_active_halo = HEX(0x0A1A05, 0.60f),
	.footer_top = HEX(0x161B22, 0.85f),
	.footer_bottom = HEX(0x0C1014, 0.85f),
	.footer_line = HEX(0x3A424F, 0.90f),
	.footer_text = HEX(0xD8E0E8, 1.0f),
	.btn_a = HEX(0x5CB82E, 1.0f),
	.btn_b = HEX(0xD8392B, 1.0f),
	.btn_x = HEX(0x2F6FD0, 1.0f),
	.btn_y = HEX(0xE8B81E, 1.0f),
	.glyph_plate_top = HEX(0x4A5361, 1.0f),
	.glyph_plate_bottom = HEX(0x252B34, 1.0f),
	.glyph_plate_text = HEX(0xE6EDF5, 1.0f),
	.dim = HEX(0x000000, 0.40f),
	.menu_top = HEX(0x2A323B, 0.88f),
	.menu_bottom = HEX(0x161B21, 0.88f),
	.menu_rim = HEX(0x6D7884, 0.85f),
	.toast_top = HEX(0x252C35, 0.92f),
	.toast_bottom = HEX(0x161B21, 0.92f),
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

float cc_theme_mix(void)
{
	return cc_ease_out(g_blend);
}

const char *cc_theme_name(cc_theme_id_t id)
{
	return id == CC_THEME_DARK ? "Obsidian Chrome / Studio Night" : "Vista Crystal Chrome";
}

const cc_theme_t *cc_theme_palette(cc_theme_id_t id)
{
	return id == CC_THEME_DARK ? &k_dark : &k_light;
}
