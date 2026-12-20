// ColdChromeBox360 - reactive 3D visualizer (ui_blades). See visualizer.h.
#include "visualizer.h"

#include <math.h>

#include "ui_internal.h"

bool cc_visualizer_init(void)
{
	return true;
}

static float vhash(uint32_t a)
{
	a ^= a >> 16;
	a *= 0x7FEB352Du;
	a ^= a >> 15;
	a *= 0x846CA68Bu;
	a ^= a >> 16;
	return (float)(a & 0xFFFFFF) / 16777216.0f;
}

// Bar colour along the stage: cyan on the left to green on the right (the render's palette).
static cc_color_t stage_col(float u)
{
	return cc_color_lerp(rgb(0x3FE0F0), rgb(0x6CF07A), u);
}

// An extruded bar: front face, lit top, darker side (vanishing toward the stage centre).
static void bar3d(float x, float base, float w, float h, float depth, float vx, cc_color_t c)
{
	const float side = (x + w * 0.5f < vx ? 1.0f : -1.0f) * depth;
	const float top = base - h;
	cc_r_glow(x - 2, top, w + 4, h, 2, 8.0f, cc_color_alpha(c, 0.25f));
	// Side face.
	const float sx = side > 0 ? x + w : x;
	const float sq[8] = { sx, top, sx + side, top - depth * 0.6f, sx + side, base - depth * 0.6f, sx, base };
	const cc_color_t sc[4] = { cc_color_alpha(cc_color_shade(c, -0.35f), 0.85f), cc_color_alpha(cc_color_shade(c, -0.45f), 0.85f),
		cc_color_alpha(cc_color_shade(c, -0.6f), 0.7f), cc_color_alpha(cc_color_shade(c, -0.5f), 0.7f) };
	cc_r_quad(sq, sc);
	// Front face: translucent glass column brighter at the top.
	cc_r_rect_vgrad(x, top, w, h, cc_color_alpha(cc_color_shade(c, 0.35f), 0.92f), cc_color_alpha(c, 0.55f));
	cc_r_rect(x, top, 1.2f, h, cc_color_alpha(rgb(0xFFFFFF), 0.5f));
	// Top face.
	const float tq[8] = { x, top, x + w, top, x + w + side, top - depth * 0.6f, x + side, top - depth * 0.6f };
	const cc_color_t tc[4] = { cc_color_shade(c, 0.6f), cc_color_shade(c, 0.6f), cc_color_shade(c, 0.4f), cc_color_shade(c, 0.4f) };
	cc_r_quad(tq, tc);
}

void w_visualizer3d(float x, float y, float w, float h, const cc_ui_t *ui)
{
	const float t = ui->time;
	const float cx = x + w * 0.5f, cy = y + h * 0.43f;
	const float pulse = ui->beat_pulse;
	cc_r_push_clip(x, y, w, h);
	// Stage: deep teal with a lighter haze at the horizon.
	cc_r_rect_vgrad(x, y, w, h * 0.55f, rgb(0x0B1C24), rgb(0x123440));
	cc_r_rect_vgrad(x, y + h * 0.55f, w, h * 0.45f, rgb(0x123440), rgb(0x08141A));
	cc_r_glow_disc(cx, cy, w * 0.32f, rgba(0x2A8098, 0.35f));
	// Floor grid receding to the horizon.
	const float hy = y + h * 0.62f;
	for (int i = -14; i <= 14; i++) {
		const float bx = cx + (float)i * w * 0.07f;
		cc_r_line(cx + (float)i * 18.0f, hy, bx, y + h + 4, 1.0f, rgba(0x58C8E0, 0.16f));
	}
	for (int j = 0; j < 7; j++) {
		const float v = (float)j / 6.0f;
		const float gy = hy + (y + h - hy) * v * v;
		cc_r_rect(x, gy, w, 1, rgba(0x58C8E0, 0.10f + 0.1f * v));
	}
	// Left cluster: tall extruded bars from the spectrum.
	for (int i = 0; i < 12; i++) {
		const float u = (float)i / 11.0f;
		const float v = cc_clamp01(ui->spectrum[(i * 2) % CC_SPECTRUM_BARS] * 1.2f + 0.05f);
		const float bx = x + 20 + (float)i * 21.0f;
		const float base = y + h - 30 + 12.0f * vhash((uint32_t)i * 7u) - (float)(i % 3) * 6.0f;
		bar3d(bx, base, 15.0f, 20.0f + v * h * 0.6f, 6.0f, cx, stage_col(u * 0.6f));
	}
	// Right cluster: shorter blocks, scattered.
	for (int i = 0; i < 12; i++) {
		const float u = (float)i / 11.0f;
		const float v = cc_clamp01(ui->spectrum[(10 + i) % CC_SPECTRUM_BARS] * 0.9f + 0.04f);
		const float bx = x + w * 0.57f + (float)i * 26.0f;
		const float base = y + h - 22 - 30.0f * vhash((uint32_t)i * 13u + 5u);
		bar3d(bx, base, 13.0f, 8.0f + v * h * 0.25f, 5.0f, cx, stage_col(0.5f + u * 0.5f));
	}
	// Sine ribbons, modulated by the scope.
	for (int k = 0; k < 4; k++) {
		float pts[2 * 64];
		const float ph = t * (0.6f + 0.25f * (float)k) + (float)k * 1.7f;
		const float amp = h * (0.10f + 0.05f * (float)k) * (1.0f + 0.4f * pulse);
		for (int i = 0; i < 64; i++) {
			const float u = (float)i / 63.0f;
			const float s = ui->scope[(i * 2) % CC_SCOPE_POINTS];
			pts[2 * i] = x + u * w;
			pts[2 * i + 1] = cy + 10 + sinf(u * 6.2831853f * (1.0f + 0.25f * (float)k) + ph) * amp * (0.4f + 0.6f * sinf(u * 3.14159f)) + s * 8.0f;
		}
		const cc_color_t c = k & 1 ? rgb(0x7CF59A) : rgb(0x5CE0F4);
		cc_r_polyline(pts, 64, 5.0f, cc_color_alpha(c, 0.12f));
		cc_r_polyline(pts, 64, 1.6f, cc_color_alpha(c, 0.85f));
	}
	// Spiky peak trace on the right (the render's green transient spikes).
	{
		float pts[2 * 48];
		for (int i = 0; i < 48; i++) {
			const float u = (float)i / 47.0f;
			const float spike = (i == 12 || i == 33) ? 1.0f : (i == 11 || i == 13 || i == 32 || i == 34) ? 0.45f : 0.06f * vhash((uint32_t)i);
			pts[2 * i] = x + w * 0.55f + u * w * 0.38f;
			pts[2 * i + 1] = cy + 24 - spike * h * 0.48f * (0.75f + 0.25f * sinf(t * 2.0f + (float)i)) - fabsf(ui->scope[i]) * 10.0f;
		}
		cc_r_polyline(pts, 48, 4.0f, rgba(0x7CF59A, 0.2f));
		cc_r_polyline(pts, 48, 1.5f, rgb(0x9CFFB0));
	}
	// Speaker ring with orbiting ellipses.
	const float rr = h * 0.26f * (1.0f + 0.05f * pulse);
	cc_r_glow_disc(cx, cy, rr * 1.6f, rgba(0x44E0F0, 0.25f + 0.2f * pulse));
	for (int k = 0; k < 4; k++) {
		const float r0 = rr * (0.35f + 0.2f * (float)k);
		const float a0 = t * (0.8f - 0.3f * (float)k) + (float)k;
		cc_r_arc(cx, cy, r0, r0 + 3.0f, a0, a0 + 4.6f, rgba(0x9CF4FF, 0.85f - 0.12f * (float)k));
	}
	cc_r_ring(cx, cy, rr, rr + 2.0f, 0, 6.2831853f, rgba(0xC8FCFF, 0.9f));
	for (int e = 0; e < 2; e++) {
		float pts[2 * 49];
		const float rot = (e ? -0.35f : 0.3f) + 0.05f * sinf(t * 0.5f);
		const float ex = rr * (2.3f + 0.3f * (float)e), ey = rr * (0.85f - 0.2f * (float)e);
		for (int i = 0; i < 49; i++) {
			const float a = (float)i / 48.0f * 6.2831853f;
			const float px = cosf(a) * ex, py = sinf(a) * ey;
			pts[2 * i] = cx + px * cosf(rot) - py * sinf(rot);
			pts[2 * i + 1] = cy + px * sinf(rot) + py * cosf(rot);
		}
		cc_r_polyline(pts, 49, 4.0f, rgba(0x6CF0B0, 0.15f));
		cc_r_polyline(pts, 49, 1.5f, rgba(0x9CF8D0, 0.85f));
	}
	// Particles drifting up.
	for (int i = 0; i < 40; i++) {
		const float px = x + w * vhash((uint32_t)i * 31u);
		const float py = y + h - fmodf(vhash((uint32_t)i * 17u) * h + t * (8.0f + 10.0f * vhash((uint32_t)i)), h);
		cc_r_glow_disc(px, py, 2.5f + 2.0f * vhash((uint32_t)i * 3u), rgba(0xB8FCF0, 0.55f));
	}
	// Vignette.
	cc_r_rect_hgrad(x, y, 60, h, rgba(0x000000, 0.45f), rgba(0x000000, 0.0f));
	cc_r_rect_hgrad(x + w - 60, y, 60, h, rgba(0x000000, 0.0f), rgba(0x000000, 0.45f));
	cc_r_pop_clip();
}
