// APSIS — the rails transition. Phase 6.1. See rails.h for why this exists.

#include "sim/rails.h"

bool railsWanted(const RailsPolicy *p, bool on_rails, double alt, bool thrusting)
{
	// Thrust wins over everything, in both directions and with no hysteresis. A burn has to
	// be integrated, and a craft that is already on rails must come off the instant an
	// engine lights rather than one frame later — one frame of a 200 kN burn that the
	// trajectory never saw is a real velocity error, not a rounding one.
	if (thrusting)
		return false;

	if (on_rails)
		return alt >= p->atmo_top - p->margin;

	return alt > p->atmo_top + p->margin;
}

bool railsCapture(RailsState *rs, wvec2 r, wvec2 v, double mu, double t,
                  float rot, float spin)
{
	rs->on = false;

	const Orbit o = orbitFromState(r, v, mu, t);

	// Prove the conversion before committing to it. See rails.h for the degeneracy this
	// exists to catch and why the test is the round trip itself rather than a threshold on
	// the state.
	wvec2 r2, v2;
	orbitStateAt(&o, t, &r2, &v2);

	// Written as `!(d <= tol)` and not `d > tol` DELIBERATELY. The failure being caught
	// produces NaN, and every comparison against a NaN is false — `d > tol` would wave the
	// broken conic through and put NaN on the screen, which is the exact bug this function
	// was added for.
	if (!(wvDist(r2, r) <= RAILS_MAX_POS_ERR))
		return false;
	if (!(wvDist(v2, v) <= RAILS_MAX_VEL_ERR))
		return false;

	rs->orbit = o;
	rs->rot   = rot;
	rs->spin  = spin;
	rs->t_cap = t;
	rs->on    = true;
	return true;
}

void railsEval(const RailsState *rs, double t, wvec2 *r, wvec2 *v, float *rot)
{
	orbitStateAt(&rs->orbit, t, r, v);

	if (rot) {
		// Torque-free planar rotation is exactly linear in time, so this is the whole
		// integration. The subtraction is done in double and only the product is narrowed:
		// t is seconds since launch and will reach six figures under 6.4's time warp, at
		// which point a float has lost the fractional part entirely.
		*rot = rs->rot + (float)((double)rs->spin * (t - rs->t_cap));
	}
}
