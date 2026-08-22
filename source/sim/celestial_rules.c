// APSIS — the celestial rules. Phase P8. See celestial_rules.h.

#include "celestial_rules.h"

CelestDeath celestialRule(const BodyDef *b, double r)
{
	if (!b)
		return CELEST_DEATH_NONE;

	// `kill_radius` of 0 or less means the body has no kill zone at all, whatever its
	// class says — the same "zero means absent" convention atmo_height uses. A star
	// is checked before a gas giant because no row is both, but if one ever were,
	// burning is the more specific answer and wins the tie.
	if (b->star && b->kill_radius > 0.0 && r < b->kill_radius)
		return CELEST_DEATH_SOLAR;

	if (b->gas && b->kill_radius > 0.0 && r < b->kill_radius)
		return CELEST_DEATH_CRUSH;

	return CELEST_DEATH_NONE;
}

bool celestialInGasCloud(const BodyDef *b, double r)
{
	if (!b || !b->gas || !(b->kill_radius > 0.0) || !(b->cloud_top > 0.0))
		return false;

	// Between the cloud tops and the crush depth. `cloud_top` is an ALTITUDE above
	// the surface — atmo_height's convention, which a gas row's atmosphere has to
	// reach at least that far down for the drag to be real — so it converts to a
	// radius from the centre here, once, where both callers would otherwise have to.
	// The lower bound is the kill rule itself: below it celestialRule already answers
	// CRUSH, and this zone claiming the craft as well would let a caller that asks
	// both questions act on both.
	const double tops = b->radius + b->cloud_top;
	return r >= b->kill_radius && r < tops;
}

const char *celestialDeathText(CelestDeath d)
{
	switch (d) {
	case CELEST_DEATH_SOLAR: return "SOLAR HEAT";
	case CELEST_DEATH_CRUSH: return "CRUSHED IN THE ATMOSPHERE";
	default:                 return "?";
	}
}
