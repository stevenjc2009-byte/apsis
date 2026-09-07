#include "sim/plume.h"

#include <math.h>

// P24 — WRITTEN SO NaN LANDS ON 0, which is what `!(v > 0.0f)` buys over `v < 0.0f`. Every
// comparison against NaN is false, so the old spelling failed BOTH tests and handed the NaN
// straight back — and then plumeShape's `th < PLUME_MIN_THROTTLE` cull failed for the same
// reason, so the shape came out with NaN length and width and `visible = true`. That reaches
// gfx/plumedraw.c as a quad to build, and a cast of NaN is undefined behaviour on hardware.
//
// plume.h says in as many words that a throttle of 1.2 "should give the longest flame, not a
// NaN". sim/sepfx.c's clampf is already spelled this way for exactly this reason; this is the
// one clamp in the pair that was not.
static float clamp01(float v)
{
	if (!(v > 0.0f)) return 0.0f;   // NaN included, deliberately
	if (v > 1.0f) return 1.0f;
	return v;
}

PlumeShape plumeShape(float nozzle_width, float throttle, float density_norm)
{
	PlumeShape s = { 0.0f, 0.0f, 0.0f, false };

	const float th = clamp01(throttle);
	if (th < PLUME_MIN_THROTTLE || nozzle_width <= 0.0f)
		return s;   // C12's throttle cull, before any arithmetic that could be wasted

	// 0 at the reference radius, 1 above the atmosphere. The plume grows with this, not
	// with altitude — altitude is not what expands an exhaust, the absence of air is.
	const float vac = 1.0f - clamp01(density_norm);

	// Length is LINEAR in throttle, because mass flow is (sim/engine.h:
	// `thrust = throttle * mdot_max * isp * g0`), and a flame's reach is what the mass
	// flow buys. Half throttle is half the flame, which is the reading a player will
	// make from the picture and the one that happens to be right.
	const float reach = PLUME_LEN_SL + (PLUME_LEN_VAC - PLUME_LEN_SL) * vac;
	s.length = nozzle_width * reach * th;

	// Width does NOT collapse with throttle the way length does — a throttled engine
	// still fills its own nozzle, so the flame narrows a little and no more. 60% of full
	// width at the threshold, 100% at full.
	s.width = nozzle_width * (1.0f + (PLUME_WIDE_VAC - 1.0f) * vac)
	                       * (0.6f + 0.4f * th);

	// The texture already carries a `(1-d)^2` falloff, so this is a brightness on top of
	// a shape, not the shape itself. A floor of 0.35 rather than 0 keeps an idling engine
	// visible: a flame that fades to invisible before the throttle cull cuts in would
	// make the cull threshold look like a rendering bug.
	s.alpha   = 0.35f + 0.65f * th;
	s.visible = true;
	return s;
}

// How far past a fade-in threshold a value is, as 0..1. Used by both of the shock-diamond
// gates so neither of them can pop: at the threshold itself this is 0, which is an alpha
// of zero, which is invisible — the same picture as not drawing it, reached continuously.
static float rampFrom(float v, float threshold)
{
	if (threshold >= 1.0f)
		return 0.0f;
	return clamp01((v - threshold) / (1.0f - threshold));
}

// The breathing factor, 1.0 +/- about 9% at the extremes. Two detuned sines, offset per
// engine by `phase`; the second is given a constant offset of its own so the two do not
// share a zero crossing at t = 0 and a flame therefore never starts life at exactly its
// nominal size.
static float plumeFlicker(float t, float phase)
{
	const float u = t + phase;
	return 1.0f + PLUME_FLICKER_A * sinf(u * PLUME_FLICKER_HZ_A)
	            + PLUME_FLICKER_B * sinf(u * PLUME_FLICKER_HZ_B + 1.7f);
}

PlumeFlame plumeFlameShape(float nozzle_width, float throttle, float density_norm,
                           float t, float phase)
{
	const PlumeShape none = { 0.0f, 0.0f, 0.0f, false };
	PlumeFlame f = { none, none, none, 0.0f, 0.0f, 0 };

	f.outer = plumeShape(nozzle_width, throttle, density_norm);
	if (!f.outer.visible)
		return f;   // both of C12's culls have already fired; nothing else is drawn

	// Length up, width down by the same factor, so the lit AREA barely changes and the
	// flame reads as breathing rather than as the throttle moving. `2 - k` rather than
	// `1 / k` because they agree to within a tenth of a percent over this range and one
	// of them is a subtract.
	const float k = plumeFlicker(t, phase);
	f.outer.length *= k;
	f.outer.width  *= (2.0f - k);

	// The core is a scaled copy of the flare and NOT a second law: two laws would drift
	// apart the first time somebody tuned PLUME_LEN_VAC, and a core that outgrew its own
	// flare is exactly the kind of bug that only shows up in vacuum at full throttle.
	f.core        = f.outer;
	f.core.length = f.outer.length * PLUME_CORE_LEN;
	f.core.width  = f.outer.width  * PLUME_CORE_WIDE;
	f.core.alpha  = f.outer.alpha  * PLUME_CORE_ALPHA;

	// Shock diamonds need air to compress against and mass flow to do the compressing.
	// Both gates fade rather than switch — see PLUME_DISK_DENSITY's note.
	const float air  = rampFrom(clamp01(density_norm), PLUME_DISK_DENSITY);
	const float flow = rampFrom(clamp01(throttle),     PLUME_DISK_THROTTLE);
	if (air > 0.0f && flow > 0.0f) {
		f.disk         = f.outer;
		f.disk.length  = f.outer.length * PLUME_DISK_LEN;
		// Off the NOZZLE, not off the flare: a diamond is the jet's own core pinching in
		// and out, and the jet is the width of the throat that made it however far the
		// surrounding glow happens to have spread.
		f.disk.width   = nozzle_width * PLUME_DISK_WIDE;
		f.disk.alpha   = f.outer.alpha * air * flow;
		f.disk.visible = true;

		f.disk_at    = PLUME_DISK_AT;
		f.disk_step  = PLUME_DISK_STEP;
		f.disk_count = PLUME_DISK_COUNT;
	}

	return f;
}
