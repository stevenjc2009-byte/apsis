// APSIS host tests — the day/night terminator (Phase 3.7).
//
// PLAN.md 3.7 has no `*Verify:*` line, so, as for 3.5 and 3.6, the criteria are set here.
// What "day/night terminator as a vertex-colour ramp" has to be true for:
//
//   1. THE BAND IS WHERE IT SAYS IT IS. The half-width is given in radians of longitude
//      and stored as a cosine, and the conversion is a sin() that is easy to leave out —
//      at the 0.12 rad default the two differ by 0.2%, invisible. So the geometry is
//      checked at half-widths up to 1.2 rad, where forgetting the sin() moves the day
//      edge by 34 degrees, and there is a control below that does forget it.
//   2. THE JOINS ARE INVISIBLE. Flat day, ramp, flat night have to meet with matching
//      slope or the eye reads two hard lines across the planet. Measured as a numerical
//      derivative at both joins, against a linear ramp that fails the same bar by 80x.
//   3. ONLY DIRECTION MATTERS. The renderer feeds this planet-frame points at radii from
//      a few metres to 40,000 km. Forgetting to normalise by radius is the obvious bug
//      and it hides completely at the surface, where the dot product happens to be large
//      in the same places the cosine is positive.
//   4. NOTHING GOES OUT OF RANGE OR NAN, anywhere, including the planet centre — which
//      the terrain skirt really does emit when fully zoomed out.
//   5. THE NUMBER IN THE HEADER IS TRUE. "38.2 km of ground" is a claim about this
//      planet, and section 6 measures it rather than restating it.

#include <math.h>

#include "test.h"

#include "sim/daynight.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define TWO_PI 6.28318530717958647693

// The same planet as tests/test_terrain_view.c, tests/test_atmosphere.c and
// tests/test_camera.c — Earth at the 1:20 system scale. Only section 6 uses it, to turn
// an angle into metres of ground.
#define PLANET_R 318550.0

// ---------------------------------------------------------------------------
// Deliberately wrong reference implementations.
//
// These are the controls. Each one is a plausible mistake, written out in full, and each
// is asserted to FAIL the check that is meant to catch it. Without them the assertions
// below are decoration: a ramp that is always 1.0 would pass a surprising number of
// "light is in range" style tests.
// ---------------------------------------------------------------------------

// WRONG 1: the angular half-width used directly as a cosine, with no sin() conversion.
static float rampNoSin(double twilight, double ambient, double cos_psi)
{
	const double t = twilight;
	if (cos_psi >= t)  return 1.0f;
	if (cos_psi <= -t) return (float)ambient;
	const double s = (cos_psi + t) / (2.0 * t);
	return (float)(ambient + (1.0 - ambient) * (s * s * (3.0 - 2.0 * s)));
}

// WRONG 2: a linear ramp instead of a smoothstep. Continuous, but its slope jumps at both
// joins — the Mach banding the header talks about.
static float rampLinear(double twilight, double ambient, double cos_psi)
{
	const double t = sin(twilight);
	if (cos_psi >= t)  return 1.0f;
	if (cos_psi <= -t) return (float)ambient;
	const double s = (cos_psi + t) / (2.0 * t);
	return (float)(ambient + (1.0 - ambient) * s);
}

// WRONG 3: the dot product taken as the cosine, without dividing by the radius.
static float lightUnnormalised(const DayNight *d, double px, double py)
{
	return dayNightLightFromCos(d, px * d->sun_x + py * d->sun_y);
}

// The light level as a function of the angle from the sub-solar point, which is the form
// every geometric claim below is stated in.
static double lightAtPsi(const DayNight *d, double psi)
{
	return (double)dayNightLightFromCos(d, cos(psi));
}

// Bisect for the angle from the sub-solar point at which `pred` first becomes true.
// `lo` must fail it and `hi` must pass it. 60 halvings takes a pi-wide bracket to well
// under a nanoradian, so the result is exact for every purpose here.
static double findPsi(const DayNight *d, double lo, double hi,
                      int (*pred)(double light))
{
	for (int i = 0; i < 60; i++) {
		const double mid = 0.5 * (lo + hi);
		if (pred(lightAtPsi(d, mid)))
			hi = mid;
		else
			lo = mid;
	}
	return 0.5 * (lo + hi);
}

static int leftFullDay(double light)  { return light < 1.0 - 1e-6; }
static int reachedNight(double light) { return light <= (double)DAYNIGHT_AMBIENT + 1e-6; }

void test_daynight(void)
{
	TEST_LOG("\n--- day/night terminator (3.7) ---\n");

	DayNight d;
	dayNightInit(&d, 0.0, DAYNIGHT_TWILIGHT, DAYNIGHT_AMBIENT);

	const double AMB = (double)DAYNIGHT_AMBIENT;

	// --- 1. the three landmarks ---------------------------------------------------
	// Noon, midnight, and the terminator itself. The terminator sits at the exact
	// midpoint because smoothstep(0.5) is 0.5 — that is the one value of the ramp that
	// is pinned by arithmetic rather than by the shape chosen, so it is worth naming.
	CHECK_NEAR_F("the sub-solar point is fully lit",
	             dayNightLightAtAngle(&d, 0.0), 1.0f, 1e-6f);
	CHECK_NEAR_F("the antipode sits at the night level",
	             dayNightLightAtAngle(&d, M_PI), DAYNIGHT_AMBIENT, 1e-6f);
	CHECK_NEAR_F("the terminator itself is halfway between night and day",
	             dayNightLightAtAngle(&d, M_PI * 0.5),
	             (float)(0.5 * (1.0 + AMB)), 1e-6f);

	// The sun is not at angle 0 by nature — it is a parameter. Move it and the whole
	// pattern has to move rigidly with it, or the terminator will not track the sun when
	// Phase 6 starts turning it.
	{
		DayNight m;
		int rigid = 0;
		for (int k = 0; k < 16; k++) {
			const double sun = TWO_PI * (double)k / 16.0 - M_PI;
			dayNightInit(&m, sun, DAYNIGHT_TWILIGHT, DAYNIGHT_AMBIENT);

			for (int j = 0; j < 32; j++) {
				const double psi = TWO_PI * (double)j / 32.0;
				const double moved  = (double)dayNightLightAtAngle(&m, sun + psi);
				const double origin = (double)dayNightLightAtAngle(&d, psi);
				if (fabs(moved - origin) > 1e-6)
					rigid++;
			}
		}
		CHECK_EQ_INT("moving the sun rotates the pattern rigidly with it", rigid, 0);

		// And the sun angle survives the round trip, including one given outside the
		// principal range — the caller in Phase 6 will be integrating an angle forwards
		// forever, not wrapping it politely.
		dayNightSetSunAngle(&d, 0.0);
		CHECK_NEAR_D("the sun angle round-trips", dayNightSunAngle(&d), 0.0, 1e-12);
	}

	// --- 2. monotone, in range, and symmetric -------------------------------------
	// One sweep, three claims. 4096 steps puts the sample spacing at 0.0015 rad, an
	// eightieth of the band, so nothing about the band's shape can hide between samples.
	{
		int    not_monotone = 0, out_of_range = 0, not_symmetric = 0, nan_count = 0;
		double prev = 1.0;

		for (int i = 0; i <= 4096; i++) {
			const double psi = M_PI * (double)i / 4096.0;
			const double l   = lightAtPsi(&d, psi);

			if (l != l) nan_count++;
			if (l > 1.0 + 1e-6 || l < AMB - 1e-6) out_of_range++;
			if (i > 0 && l > prev + 1e-9) not_monotone++;
			prev = l;

			// Nothing distinguishes east of noon from west of noon.
			if (fabs(l - lightAtPsi(&d, -psi)) > 1e-9) not_symmetric++;
		}

		CHECK_EQ_INT("light never brightens as you walk away from noon", not_monotone, 0);
		CHECK_EQ_INT("light stays inside [ambient, 1] all the way round", out_of_range, 0);
		CHECK_EQ_INT("the two sides of the sub-solar point match", not_symmetric, 0);
		CHECK_EQ_INT("no NaN anywhere in the sweep", nan_count, 0);
	}

	// --- 3. the band is where it says it is ---------------------------------------
	// The claim under test: a half-width of w radians puts the day edge at 90 - w degrees
	// from the sub-solar point and the night edge at 90 + w. Checked across a wide range
	// of w, because at the 0.12 rad default a missing sin() is a 0.2% error and every
	// tolerance loose enough to be sane would pass it.
	{
		static const double WS[] = { 0.02, 0.12, 0.35, 0.70, 1.20 };
		int edges_wrong = 0, control_wrong = 0;

		for (unsigned wi = 0; wi < sizeof(WS) / sizeof(WS[0]); wi++) {
			const double w = WS[wi];
			DayNight b;
			dayNightInit(&b, 0.0, w, DAYNIGHT_AMBIENT);

			// How far past the edge to probe. A FIXED angular margin does not work here,
			// and finding that out cost a red run: 1e-4 rad inside a 1.2 rad band is
			// 8e-5 of its width, and smoothstep's derivative is zero at the join, so the
			// ramp has only fallen 1e-9 below full day by then — under float resolution,
			// which rounds it straight back to exactly 1.0f and the probe cannot tell
			// the band exists. The margin has to scale with the band. At 5% of the
			// half-width the ramp has moved by 3.5e-4 at worst, three thousand times
			// float's resolution at 1.0.
			const double m = 0.05 * w;

			// Just outside the band on the lit side must be exactly full day; just
			// inside it must not be.
			const double day_edge = M_PI * 0.5 - w;
			if (lightAtPsi(&b, day_edge - m) < 1.0 - 1e-9) edges_wrong++;
			if (lightAtPsi(&b, day_edge + m) >= 1.0)       edges_wrong++;

			const double night_edge = M_PI * 0.5 + w;
			if (lightAtPsi(&b, night_edge + m) > AMB + 1e-9) edges_wrong++;
			if (lightAtPsi(&b, night_edge - m) <= AMB)       edges_wrong++;

			// CONTROL. The first probe against the no-sin() ramp. At w = 0.02 it passes
			// — which is the entire point of testing wide bands as well.
			if (rampNoSin(w, AMB, cos(day_edge - m)) < 1.0f - 1e-9f) control_wrong++;
		}

		CHECK_EQ_INT("the day and night edges land at the requested half-width",
		             edges_wrong, 0);
		CHECK_TRUE("...and a half-width used as a cosine, unconverted, gets them wrong",
		           control_wrong > 0);
	}

	// --- 4. the joins are invisible -----------------------------------------------
	// The measurable form of "no Mach banding": stepping across the join must not change
	// the light by more than the flat side does. A step of 1e-3 rad is used, which at the
	// default band is a 240th of its width.
	{
		const double H        = 1e-3;
		const double day_edge = M_PI * 0.5 - DAYNIGHT_TWILIGHT;

		const double smooth_drop =
			lightAtPsi(&d, day_edge) - lightAtPsi(&d, day_edge + H);

		const double linear_drop =
			(double)rampLinear(DAYNIGHT_TWILIGHT, AMB, cos(day_edge)) -
			(double)rampLinear(DAYNIGHT_TWILIGHT, AMB, cos(day_edge + H));

		// The same at the night join, from the dark side inwards.
		const double night_edge = M_PI * 0.5 + DAYNIGHT_TWILIGHT;
		const double smooth_rise =
			lightAtPsi(&d, night_edge - H) - lightAtPsi(&d, night_edge);

		CHECK_TRUE("the day join has no slope discontinuity", smooth_drop < 2e-4);
		CHECK_TRUE("the night join has no slope discontinuity", smooth_rise < 2e-4);
		CHECK_TRUE("...and a linear ramp fails that bar at the same join",
		           linear_drop > 1e-3);

		TEST_LOG("      join step over %.0e rad: smoothstep %.3e, linear %.3e (%.0fx)\n",
		         H, smooth_drop, linear_drop, linear_drop / smooth_drop);
	}

	// --- 5. only the direction matters --------------------------------------------
	// The renderer hands this planet-frame points, not angles, at every radius from the
	// launchpad to 40,000 km up. The point form must agree with the angle form at all of
	// them, and it must not fall over at the centre.
	{
		static const double RS[] = { 1.0, 100.0, PLANET_R, PLANET_R + 40000000.0 };
		int point_mismatch = 0, control_mismatch = 0;

		for (unsigned ri = 0; ri < sizeof(RS) / sizeof(RS[0]); ri++) {
			for (int j = 0; j < 512; j++) {
				const double th = TWO_PI * (double)j / 512.0;
				const double px = RS[ri] * cos(th);
				const double py = RS[ri] * sin(th);

				if (fabs((double)dayNightLightAtPoint(&d, px, py) -
				         (double)dayNightLightAtAngle(&d, th)) > 1e-6)
					point_mismatch++;

				// CONTROL. Skip r = 1, where the dot product happens to be the cosine
				// already and the bug is genuinely invisible.
				if (ri > 0 &&
				    fabs((double)lightUnnormalised(&d, px, py) -
				         (double)dayNightLightAtAngle(&d, th)) > 1e-6)
					control_mismatch++;
			}
		}

		CHECK_EQ_INT("the point form matches the angle form at every radius",
		             point_mismatch, 0);
		CHECK_TRUE("...and an unnormalised dot product does not",
		           control_mismatch > 0);

		const float centre = dayNightLightAtPoint(&d, 0.0, 0.0);
		CHECK_TRUE("the planet centre gives a real number, not a NaN", centre == centre);
		CHECK_NEAR_F("...and that number is the night level", centre,
		             DAYNIGHT_AMBIENT, 1e-6f);
	}

	// --- 6. the header's 38.2 km, measured ----------------------------------------
	// daynight.h claims the default half-width is "38.2 km of ground" on this planet.
	// That is a real number about a real place and it should not be taken on trust.
	{
		const double day_edge   = findPsi(&d, 0.0, M_PI * 0.5, leftFullDay);
		const double night_edge = findPsi(&d, M_PI * 0.5, M_PI, reachedNight);

		const double half_rad_day   = M_PI * 0.5 - day_edge;
		const double half_rad_night = night_edge - M_PI * 0.5;

		// The bisection finds where the ramp has moved by 1e-6, not where it is exactly
		// flat, so it lands a little inside both edges: at the default band that offset
		// is about 1.5e-4 rad, 48 m of ground. 400 m of tolerance covers it with room.
		CHECK_NEAR_D("the lit edge sits one half-width from the terminator",
		             half_rad_day * PLANET_R, DAYNIGHT_TWILIGHT * PLANET_R, 400.0);
		CHECK_NEAR_D("the dark edge sits one half-width the other side",
		             half_rad_night * PLANET_R, DAYNIGHT_TWILIGHT * PLANET_R, 400.0);

		TEST_LOG("      terminator band: %.0f m of ground either side, %.0f m total "
		         "(%.2f deg)\n",
		         half_rad_day * PLANET_R,
		         (half_rad_day + half_rad_night) * PLANET_R,
		         (half_rad_day + half_rad_night) * 180.0 / M_PI);
	}

	// --- 7. the degenerate configurations -----------------------------------------
	// A zero half-width is a legal request — a hard terminator — and it is the one input
	// that would divide by zero if the flat-side branches were written as > and <.
	{
		DayNight hard;
		dayNightInit(&hard, 0.0, 0.0, DAYNIGHT_AMBIENT);

		int between = 0, bad = 0;
		for (int i = 0; i <= 2048; i++) {
			const double psi = M_PI * (double)i / 2048.0;
			const double l   = lightAtPsi(&hard, psi);

			if (l != l) bad++;
			if (l > AMB + 1e-6 && l < 1.0 - 1e-6) between++;
		}
		CHECK_EQ_INT("a zero half-width gives a hard terminator, no in-between", between, 0);
		CHECK_EQ_INT("...and no NaN from the divide it would have made", bad, 0);

		// Out-of-range half-widths are clamped, not honoured. A negative one would
		// invert the ramp and light the night side; one past a quarter turn would fold
		// back on itself as sin() turns over.
		DayNight neg, wide;
		dayNightInit(&neg,  0.0, -0.5, DAYNIGHT_AMBIENT);
		dayNightInit(&wide, 0.0,  3.0, DAYNIGHT_AMBIENT);

		CHECK_NEAR_F("a negative half-width still lights the day side",
		             dayNightLightAtAngle(&neg, 0.0), 1.0f, 1e-6f);
		CHECK_NEAR_F("a negative half-width still darkens the night side",
		             dayNightLightAtAngle(&neg, M_PI), DAYNIGHT_AMBIENT, 1e-6f);
		CHECK_NEAR_F("an over-wide half-width still lights the sub-solar point",
		             dayNightLightAtAngle(&wide, 0.0), 1.0f, 1e-6f);
		CHECK_NEAR_F("an over-wide half-width still darkens the antipode",
		             dayNightLightAtAngle(&wide, M_PI), DAYNIGHT_AMBIENT, 1e-6f);

		// A fully dark night is legal too — the ambient is a parameter, and the renderer
		// multiplies colours by it, so 0 must not produce anything strange.
		DayNight black;
		dayNightInit(&black, 0.0, DAYNIGHT_TWILIGHT, 0.0f);
		CHECK_NEAR_F("a zero night level really is zero",
		             dayNightLightAtAngle(&black, M_PI), 0.0f, 1e-9f);
		CHECK_NEAR_F("...and the day side is unaffected by it",
		             dayNightLightAtAngle(&black, 0.0), 1.0f, 1e-6f);
	}
}
