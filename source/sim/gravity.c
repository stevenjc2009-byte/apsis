#include "sim/gravity.h"

double gravityMu(double surface_g, double radius)
{
	return surface_g * radius * radius;
}

double gravityAccel(double mu, double r)
{
	// P24, wave 7: `r <= 0.0` is false for a NaN r, which is exactly the case gravity.h's own
	// comment on this guard describes — "a bad r... turning into a NaN that propagates
	// silently through Box2D". The old spelling caught zero and negative fine but let a NaN
	// r straight through to `mu / (r * r)`, which is `mu / NaN`, i.e. NaN — the very failure
	// mode the guard exists to stop.
	if (!(r > 0.0))
		return 0.0;
	return mu / (r * r);
}
