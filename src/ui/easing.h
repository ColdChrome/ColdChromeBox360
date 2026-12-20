// ColdChromeBox360 - easing curves (ui_blades).
//
// The spec's motion reference (video_refs/) uses a fast-out, soft-landing curve for every blade
// slide, menu pop-out and theme fade. The Mega Prompt names it "cubic-out" and gives the formula
// t * (2 - t). Strictly that formula is the quadratic ease-out; true cubic-out is 1 - (1 - t)^3.
// We expose both: cc_ease_out() is the spec's t * (2 - t) and is the default for blades and the
// theme fade; cc_ease_out_cubic() is the steeper curve used for the Quick Menu pop-out and toasts,
// which in the reference videos land noticeably harder.
#ifndef CC_EASING_H
#define CC_EASING_H

static inline float cc_clamp01(float t)
{
	return t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
}

// Spec formula: t * (2 - t).
static inline float cc_ease_out(float t)
{
	t = cc_clamp01(t);
	return t * (2.0f - t);
}

static inline float cc_ease_out_cubic(float t)
{
	t = cc_clamp01(t);
	const float u = 1.0f - t;
	return 1.0f - u * u * u;
}

static inline float cc_ease_in_out(float t)
{
	t = cc_clamp01(t);
	return t < 0.5f ? 2.0f * t * t : 1.0f - 2.0f * (1.0f - t) * (1.0f - t);
}

static inline float cc_lerpf(float a, float b, float t)
{
	return a + (b - a) * t;
}

// Frame-rate independent exponential approach (for meters and glows): moves `current` toward
// `target` covering ~63% of the gap every `tau` seconds.
static inline float cc_approach(float current, float target, float dt, float tau)
{
	if (tau <= 0.0f)
		return target;
	const float k = dt / (tau + dt);
	return current + (target - current) * k;
}

#endif
