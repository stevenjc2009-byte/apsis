// APSIS — the astronaut outside the rocket. See sim/eva.h for what this is and why it is
// a longitude rather than a physics body.

#include "sim/eva.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Shortest signed representative of an angle, in (-pi, pi]. Local rather than shared for the
// same reason orbit.c and terrain.c each keep their own: it is four lines, and a shared one
// would be a header dependency for nothing.
static double wrapPi(double a)
{
	while (a >  M_PI) a -= 2.0 * M_PI;
	while (a < -M_PI) a += 2.0 * M_PI;
	return a;
}

// A radius that cannot divide by zero. Every conversion below turns metres of ground into
// radians, which is a division by the planet's radius; a caller who hands over a zero — a
// world that has not adopted a primary yet, on the very first frame — would otherwise get an
// infinity into `theta` and the astronaut would vanish permanently rather than for one frame.
static double safeR(double primary_r)
{
	return (primary_r > 1.0) ? primary_r : 1.0;
}

void evaReset(Eva *e)
{
	if (!e)
		return;
	e->on     = false;
	e->theta  = 0.0;
	e->facing = 1.0f;
	e->step   = 0.0f;
}

void evaExit(Eva *e, double craft_theta, double primary_r)
{
	if (!e || e->on)
		return;   // see the header: re-exiting must not drag a walker back to the ship

	// Screen-right is DECREASING theta, so stepping out to the right SUBTRACTS the offset.
	e->on     = true;
	e->theta  = craft_theta - (double)EVA_EXIT_M / safeR(primary_r);
	e->facing = 1.0f;
	e->step   = 0.0f;
}

bool evaBoard(Eva *e, double craft_theta, double primary_r)
{
	if (!e || !e->on)
		return false;
	if (evaArcToCraft(e, craft_theta, primary_r) > (double)EVA_BOARD_M)
		return false;

	e->on   = false;
	e->step = 0.0f;   // so the next hatch opening starts on a clean stride, not mid-swing
	return true;
}

void evaWalk(Eva *e, float stick, float dt, double primary_r)
{
	if (!e || !e->on || dt <= 0.0f)
		return;

	if (stick > 1.0f)  stick =  1.0f;
	if (stick < -1.0f) stick = -1.0f;
	if (stick == 0.0f)
		return;   // a standing astronaut keeps its facing AND its stride phase

	// Metres of ground this frame, signed screen-right.
	const double metres = (double)stick * (double)EVA_WALK_MPS * (double)dt;

	// The one place the sign convention is applied. Right is -theta.
	e->theta -= metres / safeR(primary_r);

	e->facing = (stick > 0.0f) ? 1.0f : -1.0f;

	// Phase by DISTANCE, so the legs swing at the speed the astronaut is actually moving.
	// fmodf rather than a subtract-loop because `metres` is bounded by one frame of walking
	// and the loop would be indistinguishable, but fmodf cannot be wrong for a big dt.
	e->step = fmodf(e->step + (float)fabs(metres) / EVA_STRIDE_M, 1.0f);
	if (e->step < 0.0f)
		e->step += 1.0f;
}

double evaArcToCraft(const Eva *e, double craft_theta, double primary_r)
{
	if (!e)
		return 0.0;
	return fabs(wrapPi(e->theta - craft_theta)) * safeR(primary_r);
}
