#include "sim/plume.h"

static float clamp01(float v)
{
	if (v < 0.0f) return 0.0f;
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
