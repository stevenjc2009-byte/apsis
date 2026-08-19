#include "daynight.h"

#include <math.h>

// Everything here is computed in double and cast to float exactly once, at the return.
// Both Makefiles build with -Wdouble-promotion, so a float that wanders into a double
// expression is a warning; keeping the arithmetic in one type until the boundary avoids
// scattering casts through the ramp.

void dayNightInit(DayNight *d, double sun_angle, double twilight, float ambient)
{
	d->ambient = ambient;

	// A negative half-width would invert the ramp and light the night side. Clamped to a
	// hard terminator rather than rejected, because a hard terminator is a legitimate
	// configuration and the tests use it.
	if (twilight < 0.0)
		twilight = 0.0;

	// Beyond a quarter turn the "band" would wrap past the sub-solar point and past the
	// antipode, and sin() would start folding back on itself — 0.5 * pi is the widest
	// half-width that still means what it says.
	if (twilight > 1.5707963267948966)
		twilight = 1.5707963267948966;

	d->cos_halfwidth = sin(twilight);

	dayNightSetSunAngle(d, sun_angle);
}

void dayNightSetSunAngle(DayNight *d, double sun_angle)
{
	d->sun_angle = sun_angle;
	d->sun_x     = cos(sun_angle);
	d->sun_y     = sin(sun_angle);
}

double dayNightSunAngle(const DayNight *d)
{
	return d->sun_angle;
}

float dayNightLightFromCos(const DayNight *d, double cos_psi)
{
	const double amb = (double)d->ambient;
	const double t   = d->cos_halfwidth;

	// Full day and full night are the common cases — most of the visible strip is one or
	// the other — so they are the first two branches and neither pays for the smoothstep.
	if (cos_psi >= t)
		return 1.0f;
	if (cos_psi <= -t)
		return d->ambient;

	// t == 0 is the hard terminator: both tests above cover the whole line, so nothing
	// reaches here and the divide is unreachable rather than merely unlikely.
	const double s = (cos_psi + t) / (2.0 * t);
	const double f = s * s * (3.0 - 2.0 * s);

	return (float)(amb + (1.0 - amb) * f);
}

float dayNightLightAtPoint(const DayNight *d, double px, double py)
{
	const double r2 = px * px + py * py;

	// The planet centre has no direction. Returning the night level is the safe answer:
	// the only geometry that reaches the exact centre is the terrain skirt's inner fan
	// when fully zoomed out, and a dark fill under the terrain is what that wants anyway.
	if (r2 <= 0.0)
		return d->ambient;

	return dayNightLightFromCos(d, (px * d->sun_x + py * d->sun_y) / sqrt(r2));
}

float dayNightLightAtAngle(const DayNight *d, double angle)
{
	return dayNightLightFromCos(d, cos(angle - d->sun_angle));
}
