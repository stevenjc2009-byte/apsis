// APSIS — landing detection and surface persistence. Phase 8.3. See landing.h.

#include "landing.h"

#include <math.h>

LandingEvent landingUpdate(const LandingPolicy *p, LandingState *ls,
                           float clearance, float speed, float spin,
                           bool commanded, float dt)
{
	if (ls->landed) {
		// The ONLY live input a parked craft has. See landing.h: everything else is a
		// frozen reading from a body that is not being stepped.
		if (commanded) {
			ls->landed = false;
			ls->dwell  = 0.0f;
			return LANDING_LIFTOFF;
		}
		return LANDING_NONE;
	}

	// Commanding thrust does not merely fail to count toward the dwell, it CLEARS it. A
	// craft being flown along a few centimetres off the ground is not settling, and letting
	// its dwell accumulate would park it the instant the player let go of the throttle.
	const bool quiet = !commanded
	                && clearance <= p->touch_clear
	                && fabsf(speed) <= p->land_speed
	                && fabsf(spin)  <= p->land_spin;

	if (!quiet) {
		ls->dwell = 0.0f;
		return LANDING_NONE;
	}

	ls->dwell += dt;
	if (ls->dwell < p->dwell)
		return LANDING_NONE;

	ls->landed = true;
	ls->dwell  = 0.0f;
	return LANDING_TOUCHDOWN;
}

void surfaceFixCapture(SurfaceFix *fx, wvec2 com, float rot)
{
	fx->radius = wvLen(com);
	fx->angle  = (fx->radius > 0.0) ? atan2(com.y, com.x) : 0.0;
	fx->rot    = rot;
}

void surfaceFixEval(const SurfaceFix *fx, wvec2 *com, wvec2 *v, float *rot)
{
	if (com)
		*com = wv(fx->radius * cos(fx->angle), fx->radius * sin(fx->angle));
	if (v)
		*v = wv(0.0, 0.0);
	if (rot)
		*rot = fx->rot;
}
