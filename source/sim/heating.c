// APSIS — reentry heating. Phase 8.4. See heating.h.

#include "heating.h"

#include <math.h>

HeatPolicy heatingDefaultPolicy(void)
{
	HeatPolicy p;
	p.into_craft = HEAT_INTO_CRAFT;
	p.skin_c     = HEAT_SKIN_C;
	p.cool       = HEAT_COOL;
	p.glow_t     = HEAT_GLOW_T;
	p.fail_t     = HEAT_FAIL_T;
	return p;
}

// The half of the update that both entry points share: apply `gain` kelvin of heating and
// `dt` seconds of cooling, then re-derive the latched flags and say what changed.
//
// The flags are recomputed from `temp` rather than tracked incrementally, so there is no way
// for them to drift out of agreement with the temperature they describe.
static HeatEvent settle(const HeatPolicy *p, HeatState *hs, float gain, float dt)
{
	const bool was_glowing = hs->glowing;

	// COOL FIRST, THEN HEAT, and the order is not arbitrary. Heating first makes the fixed
	// point of the discrete update rate*(1 - cool*dt)/cool rather than rate/cool, i.e. every
	// equilibrium in the game sits a fraction below the closed form heating.h publishes —
	// measured at 888.090 K against a documented 888.889 K on the reference entry before
	// this was swapped. Cooling the temperature the craft ARRIVED with and then adding this
	// frame's heat makes the discrete equilibrium exactly rate/cool, so the header's formula
	// is literally true rather than nearly true, and it costs nothing.
	hs->temp -= p->cool * hs->temp * dt;
	hs->temp += gain;

	// Cooling cannot take a temperature below ambient. It can only happen with a `cool * dt`
	// product above 1 — a frame longer than the cooling time constant, which the shipping
	// game never sees but a warped or debug step could — and a negative delta-temperature
	// would then read as a craft colder than the air around it, which nothing else in the
	// program is prepared for.
	if (!(hs->temp > 0.0f))
		hs->temp = 0.0f;

	if (hs->temp > hs->peak)
		hs->peak = hs->temp;

	hs->glowing = (hs->temp >= p->glow_t);

	// Ordered hottest-first. A frame violent enough to cross both thresholds at once is a
	// burn-up, not an ignition: the caller is about to destroy the craft, and telling it to
	// start drawing a glow first would be answering the less important question.
	if (hs->temp >= p->fail_t && !hs->failed) {
		hs->failed = true;
		return HEAT_BURNUP;
	}
	if (hs->glowing && !was_glowing)
		return HEAT_IGNITE;
	if (!hs->glowing && was_glowing)
		return HEAT_COOLED;
	return HEAT_NONE;
}

HeatEvent heatingUpdate(const HeatPolicy *p, HeatState *hs,
                        float drag, float speed, float mass, float dt)
{
	if (!isfinite(dt) || !(dt > 0.0f))
		return HEAT_NONE;

	// P = drag * speed watts, of which `into_craft` reaches the vehicle. See heating.h: this
	// is the rate the craft is dumping kinetic energy into the air, not a model of it.
	float gain = 0.0f;
	if (isfinite(drag) && isfinite(speed) && isfinite(mass) && mass > 0.0f) {
		const float power = fabsf(drag) * fabsf(speed);
		gain = p->into_craft * power / (mass * p->skin_c) * dt;
		if (!isfinite(gain))
			gain = 0.0f;   // an overflow to inf in the product, on a huge drag or speed
	}

	return settle(p, hs, gain, dt);
}

HeatEvent heatingCool(const HeatPolicy *p, HeatState *hs, float dt)
{
	if (!isfinite(dt) || !(dt > 0.0f))
		return HEAT_NONE;

	// Zero gain, so `settle` can only ever lower the temperature. It cannot return
	// HEAT_IGNITE or HEAT_BURNUP from here, which is the guarantee heating.h makes.
	return settle(p, hs, 0.0f, dt);
}

float heatingGlow(const HeatPolicy *p, const HeatState *hs)
{
	const float span = p->fail_t - p->glow_t;
	if (!(span > 0.0f))
		return (hs->temp >= p->glow_t) ? 1.0f : 0.0f;

	const float g = (hs->temp - p->glow_t) / span;
	if (!(g > 0.0f)) return 0.0f;
	if (g > 1.0f)    return 1.0f;
	return g;
}

// -- PLASMA (P9). See the stack's note in heating.h. --------------------------------

vec2 heatingPlasmaOffset(vec2 fwd, float radius, int k)
{
	if (k < 0)
		k = 0;
	if (k > HEAT_PLASMA_QUADS - 1)
		k = HEAT_PLASMA_QUADS - 1;

	// Pure negation of the travel direction, scaled by how far back the quad sits.
	// Nothing here knows about screens, cameras or zoom: the caller projects the result
	// the same way it projects every other metre in the scene, so a change to how pixels
	// are made can never silently bend the shock the physics drew.
	return v2Scale(fwd, -(float)k * HEAT_PLASMA_STEP * radius);
}

float heatingPlasmaAlpha(float glow, int k)
{
	// The same clamps heatingGlow applies, for the same reason: the caller hands this the
	// ramp it already computed, and a caller that ever hands it garbage should get a
	// quiet zero or a quiet peak, not a NaN that poisons the packed vertex colour.
	if (!(glow > 0.0f))
		return 0.0f;
	if (glow > 1.0f)
		glow = 1.0f;

	if (k < 0)
		k = 0;
	if (k > HEAT_PLASMA_QUADS - 1)
		k = HEAT_PLASMA_QUADS - 1;

	// Linear fade across the stack: 1 at the nose down to HEAT_PLASMA_TAIL on the last
	// quad. Written as an explicit lerp rather than a per-step multiply so the endpoints
	// are exact and a host test can pin all three values as literals.
	const float t = (HEAT_PLASMA_QUADS > 1)
	                    ? (float)k / (float)(HEAT_PLASMA_QUADS - 1)
	                    : 0.0f;
	const float fade = 1.0f + t * (HEAT_PLASMA_TAIL - 1.0f);

	return HEAT_PLASMA_ALPHA * glow * fade;
}
