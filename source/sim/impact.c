#include "sim/impact.h"

ImpactVerdict impactVerdict(float dv)
{
	// NaN fails every comparison, so the `!(dv > x)` spellings below send it to IMPACT_NONE
	// without a separate isnan call — and NONE is the answer that fails safe (see the header).
	// Written as a negated greater-than rather than a less-than-or-equal for exactly that
	// reason: `dv <= x` would also be false for NaN and would fall THROUGH to the next band.
	if (!(dv > IMPACT_BUMP_MPS))
		return IMPACT_NONE;
	if (!(dv >= IMPACT_DESTROY_MPS))
		return IMPACT_BREAK;
	return IMPACT_DESTROY;
}

bool impactDestroys(float dv)
{
	return impactVerdict(dv) == IMPACT_DESTROY;
}

float impactSeverity(float dv)
{
	// Below the crash line there is no fireball to size. Same NaN-safe spelling as above.
	if (!(dv >= IMPACT_DESTROY_MPS))
		return 0.0f;

	const float span = IMPACT_FULL_MPS - IMPACT_DESTROY_MPS;
	const float f    = (dv - IMPACT_DESTROY_MPS) / span;
	return f > 1.0f ? 1.0f : f;
}
