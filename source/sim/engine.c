#include "sim/engine.h"

static inline float clamp01(float v)
{
	// P24, wave 7. `v < 0.0f` and `v > 1.0f` are both false for a NaN v — every comparison
	// against NaN is false — so a NaN throttle or density_norm used to fall through this
	// clamp unchanged and poison whatever multiplied it next (engineThrust, engineIsp).
	// Flipped to `!(v > 0.0f)` / `!(v < 1.0f)`, which catch NaN the same way they catch an
	// out-of-range value, and land it on 0 — inert, the same substitute heating.c and
	// electric.c use for input with no sane physical meaning. Every finite in-range v still
	// clamps exactly as before.
	if (!(v > 0.0f)) return 0.0f;
	if (!(v < 1.0f)) return 1.0f;
	return v;
}

bool engineIsEngine(const Part *p)
{
	return p->thrust_vac > 0.0f;
}

float engineIsp(const Part *p, float density_norm)
{
	const float d = clamp01(density_norm);
	return p->isp_vac + (p->isp_sl - p->isp_vac) * d;
}

float engineMassFlowMax(const Part *p)
{
	if (!engineIsEngine(p) || p->isp_vac <= 0.0f)
		return 0.0f;
	return p->thrust_vac / (p->isp_vac * ENGINE_G0);
}

float engineThrust(const Part *p, float throttle, float density_norm)
{
	// mdot * Isp * g0, written out rather than folded into thrust_vac * Isp/Isp_vac so that
	// the mass flow — the thing that is actually constant, and the thing 4.4's fuel burn
	// takes out of the tank — is visible in both places.
	return clamp01(throttle) * engineMassFlowMax(p) * engineIsp(p, density_norm) * ENGINE_G0;
}
