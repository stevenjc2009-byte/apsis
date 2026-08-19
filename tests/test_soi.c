// APSIS host tests — patched conics and SOI hand-off (Phase 2.4).
//
// PLAN.md 2.4 asks for: "a craft on a free-return trajectory enters and exits the
// Moon's SOI with continuous position and velocity across the patch."
//
// Building that encounter is most of the work here. A craft dropped on a random
// Earth ellipse will not meet the Moon; the transfer has to be phased. The approach
// below is the standard one:
//   1. Put the craft on an Earth ellipse whose apoapsis clears the Moon's orbit.
//   2. Solve the conic for the exact time the craft crosses the Moon's orbital radius.
//   3. Place the Moon so that it is 30,000 km away at that moment — comfortably inside
//      its own 66,000 km sphere of influence, so an encounter is guaranteed.
// That is a real flyby, not a contrived one, and it exercises both patch directions.
//
// The assertion that matters is continuity. Re-parenting is a CHANGE OF REFERENCE
// FRAME, so the craft's inertial position and velocity must be bit-for-bit unchanged
// across it. If they are not, the craft visibly jumps at the SOI boundary — the classic
// symptom of a patched-conic implementation that has mixed up which frame a velocity
// was expressed in.

#include <stdio.h>

#include "test.h"

#include "sim/soi.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define EARTH_MU     3.986004418e14
#define EARTH_RADIUS 6.371e6
#define MOON_MU      4.9048695e12
#define MOON_RADIUS  1.7374e6
#define MOON_A       3.844e8

void test_soi(void);

void test_soi(void)
{
	printf("\n-- 2.4 patched conics / SOI --\n");

	// ---------------------------------------------------------------------------
	// 1. The SOI radius formula against the textbook value.
	// ---------------------------------------------------------------------------
	{
		const double r = soiRadius(MOON_A, MOON_MU, EARTH_MU);

		// The Moon's SOI is a published number: about 66,100 km. Checking against it
		// rather than against our own formula's output is what makes this a test.
		CHECK_TRUE("Moon SOI matches the textbook 66,100 km within 2%",
		           fabs(r - 6.61e7) / 6.61e7 < 0.02);
		TEST_LOG("      (computed Moon SOI: %.1f km)\n", r / 1000.0);
	}

	// ---------------------------------------------------------------------------
	// 2. Build the Earth-Moon system and a phased lunar encounter.
	// ---------------------------------------------------------------------------
	System sys;
	systemInit(&sys);
	const int earth = systemAddRoot(&sys, "Earth", EARTH_MU, EARTH_RADIUS);

	// The craft's transfer ellipse: periapsis in low Earth orbit, apoapsis past the
	// Moon so it actually crosses the Moon's orbital radius.
	const double rp = 6.6e6;
	const double ra = 4.2e8;
	// No semi-major axis here on purpose: the state vector below is built from the
	// periapsis radius and the periapsis SPEED, so `a` was only ever a comment with a type
	// and -Wunused-variable said so. It is (rp + ra) / 2 if a later reader wants it.
	const double e  = (ra - rp) / (ra + rp);
	const double vp = sqrt(EARTH_MU * (1.0 + e) / rp);

	SoiCraft craft;
	craft.primary = earth;
	craft.orbit   = orbitFromState(wv(rp, 0.0), wv(0.0, vp), EARTH_MU, 0.0);

	// Solve the conic for the true anomaly at which the craft's radius equals the
	// Moon's orbital radius: r = p / (1 + e cos nu)  ->  cos nu = (p/r - 1) / e.
	const double p_semi = orbitSemiLatus(&craft.orbit);
	const double cos_nu = (p_semi / MOON_A - 1.0) / craft.orbit.e;
	CHECK_TRUE("transfer ellipse actually reaches the Moon's orbital radius",
	           cos_nu >= -1.0 && cos_nu <= 1.0);

	const double nu_enc = acos(cos_nu);

	// ... and convert that anomaly to a time, through the standard chain.
	const double E_enc = orbitEccentricFromTrue(nu_enc, craft.orbit.e);
	const double M_enc = E_enc - craft.orbit.e * sin(E_enc);
	const double t_enc = craft.orbit.t0 + M_enc / orbitMeanMotion(&craft.orbit);

	CHECK_TRUE("encounter time is in the future", t_enc > 0.0);

	// Place the Moon 30,000 km ahead of where the craft will be — well inside its
	// 66,000 km SOI, so the encounter cannot be missed.
	const double theta_c   = craft.orbit.argp + nu_enc;
	const double lead      = 3.0e7 / MOON_A;              // radians
	const double theta_m   = theta_c + lead;
	const double moon_v    = sqrt(EARTH_MU / MOON_A);

	const int moon = systemAddBody(&sys, "Moon", earth, MOON_MU, MOON_RADIUS,
	                               wv(MOON_A * cos(theta_m), MOON_A * sin(theta_m)),
	                               wv(-moon_v * sin(theta_m), moon_v * cos(theta_m)),
	                               t_enc);

	CHECK_EQ_INT("system has two bodies", sys.count, 2);

	// The Moon was constructed from a circular state vector, so its derived elements
	// must come back circular at the Moon's own orbital radius. This checks the
	// construction above did what it meant to — if the Moon is on a slightly wrong
	// orbit, the encounter test downstream would fail for an unrelated reason.
	CHECK_NEAR_D("Moon orbit came back circular", sys.bodies[moon].orbit.e, 0.0, 1e-12);
	CHECK_NEAR_D("Moon orbit radius is correct", sys.bodies[moon].orbit.a, MOON_A, 1.0);
	CHECK_TRUE("Moon SOI was derived, not left at zero", sys.bodies[moon].soi > 6.0e7);

	// ---------------------------------------------------------------------------
	// 3. Fly it, and check every patch for continuity.
	// ---------------------------------------------------------------------------
	{
		const double dt = 60.0;
		const int steps = (int)((t_enc * 2.5) / dt);

		int enters = 0, exits = 0;
		double worst_pos_jump = 0.0;
		double worst_vel_jump = 0.0;
		double closest_approach = 1e30;

		for (int i = 0; i <= steps; i++) {
			const double t = dt * (double)i;

			SoiEvent ev;
			do {
				// Absolute state BEFORE the patch.
				wvec2 r_before, v_before;
				craftStateAbs(&sys, &craft, t, &r_before, &v_before);

				ev = craftUpdateSOI(&sys, &craft, t);
				if (ev == SOI_NONE)
					break;

				// Absolute state AFTER the patch. Re-parenting is a change of frame,
				// so these must agree.
				wvec2 r_after, v_after;
				craftStateAbs(&sys, &craft, t, &r_after, &v_after);

				const double dpos = wvDist(r_after, r_before);
				const double dvel = wvLen(wvSub(v_after, v_before));
				if (dpos > worst_pos_jump) worst_pos_jump = dpos;
				if (dvel > worst_vel_jump) worst_vel_jump = dvel;

				if (ev == SOI_ENTER) enters++;
				else                 exits++;
			} while (ev != SOI_NONE);

			// Track how close the craft got to the Moon, to confirm it was a real
			// flyby rather than a graze of the SOI boundary.
			wvec2 rc, rm;
			craftStateAbs(&sys, &craft, t, &rc, NULL);
			systemBodyState(&sys, moon, t, &rm, NULL);
			const double d = wvDist(rc, rm);
			if (d < closest_approach)
				closest_approach = d;
		}

		CHECK_TRUE("craft entered the Moon's SOI", enters >= 1);
		CHECK_TRUE("craft left the Moon's SOI again", exits >= 1);

		// One millimetre and one micrometre per second, on a quarter-million-kilometre
		// trajectory. These are frame conversions, so the only error is rounding.
		CHECK_NEAR_D("position is continuous across every patch",
		             worst_pos_jump, 0.0, 1e-3);
		CHECK_NEAR_D("velocity is continuous across every patch",
		             worst_vel_jump, 0.0, 1e-6);

		CHECK_TRUE("the encounter was a genuine flyby, not an SOI graze",
		           closest_approach < 6.0e7);

		TEST_LOG("      (%d entries, %d exits, closest approach %.1f km)\n",
		         enters, exits, closest_approach / 1000.0);
		// Scientific notation on purpose: fixed-point printed these as "0.000000",
		// which is indistinguishable from a test that never ran.
		TEST_LOG("      (worst jump: %.3e m, %.3e m/s)\n",
		         worst_pos_jump, worst_vel_jump);
	}

	// ---------------------------------------------------------------------------
	// 4. 8.2 — soiTransition, the same boundary test asked of a bare position.
	//
	// 8.2 needs to ask "has this crossed a sphere" of a craft that has no conic:
	// below the atmosphere or under thrust a craft is a rigid body in Box2D, and the
	// capture burn that puts a rocket into lunar orbit happens inside the Moon's
	// sphere, under power, off rails. So the boundary arithmetic was lifted out of
	// craftUpdateSOI, which is now a wrapper around it.
	//
	// The test that matters is therefore not "does soiTransition work" but "is it the
	// SAME test": the flyby above is flown a second time, driven by soiTransition and
	// craftReparent by hand, and the two craft must agree exactly.
	// ---------------------------------------------------------------------------
	{
		// --- the unit behaviour, on positions chosen by hand ---------------------
		//
		// Time zero, where the Moon was NOT placed — the encounter was phased for
		// t_enc — so a position at the Moon's orbital radius here is empty space and
		// must produce no event. That is the point of using it: an "enter" firing at a
		// place the Moon is not would be the refactor reading the wrong body's orbit.
		wvec2 rm0;
		systemBodyState(&sys, moon, 0.0, &rm0, NULL);

		int    next = -999;
		SoiEvent ev = soiTransition(&sys, earth, wv(7.0e6, 0.0), 0.0, &next);
		CHECK_EQ_INT("low Earth orbit is not a transition", (int)ev, (int)SOI_NONE);
		CHECK_EQ_INT("SOI_NONE leaves the caller's primary untouched", next, -999);

		// The root has no outer boundary, so nothing can ever exit it — HUGE_VAL is
		// what makes that true rather than a large number that a far enough craft
		// could exceed. A Sun-frame craft a light-year out is still the Sun's.
		ev = soiTransition(&sys, earth, wv(1.0e16, 0.0), 0.0, &next);
		CHECK_EQ_INT("the root body cannot be exited, however far out the craft is",
		             (int)ev, (int)SOI_NONE);

		// Sitting on the Moon's centre at the encounter time must be an entry, and it
		// must name the Moon.
		wvec2 rm;
		systemBodyState(&sys, moon, t_enc, &rm, NULL);
		ev = soiTransition(&sys, earth, rm, t_enc, &next);
		CHECK_EQ_INT("the Moon's own centre is inside the Moon's sphere",
		             (int)ev, (int)SOI_ENTER);
		CHECK_EQ_INT("...and the new primary named is the Moon", next, moon);

		// Just outside it must not be. 1.001 x the SOI radius, along the Earth-Moon
		// line and away from the Earth, so the offset cannot accidentally land back
		// inside on the other side.
		const double soi_m = sys.bodies[moon].soi;
		const wvec2  out   = wvAdd(rm, wvScale(rm, 1.001 * soi_m / wvLen(rm)));
		ev = soiTransition(&sys, earth, out, t_enc, &next);
		CHECK_EQ_INT("a thousandth outside the sphere is not inside it",
		             (int)ev, (int)SOI_NONE);

		// From the Moon's frame, a craft beyond the Moon's sphere is an EXIT, and the
		// body it is handed to is the Moon's parent.
		ev = soiTransition(&sys, moon, wv(soi_m * 1.001, 0.0), t_enc, &next);
		CHECK_EQ_INT("outside the Moon's sphere, in the Moon's frame, is an exit",
		             (int)ev, (int)SOI_EXIT);
		CHECK_EQ_INT("...and it hands the craft up to the Moon's parent", next, earth);

		// A NULL out-pointer is legal — a caller that only wants to know whether
		// anything happened should not have to provide somewhere to put the answer.
		ev = soiTransition(&sys, moon, wv(soi_m * 1.001, 0.0), t_enc, NULL);
		CHECK_EQ_INT("a NULL new_primary is accepted", (int)ev, (int)SOI_EXIT);

		// --- and the whole flyby again, driven the 8.2 way -----------------------
		SoiCraft manual;
		manual.primary = earth;
		manual.orbit   = orbitFromState(wv(rp, 0.0), wv(0.0, vp), EARTH_MU, 0.0);

		const double dt = 60.0;
		const int steps = (int)((t_enc * 2.5) / dt);
		int enters = 0, exits = 0;

		for (int i = 0; i <= steps; i++) {
			const double t = dt * (double)i;

			// The loop the header asks for. Under warp a single step can cross two
			// boundaries, so one call is not enough — and this is the shape scene/
			// world.c has to use too.
			for (;;) {
				wvec2 r;
				orbitStateAt(&manual.orbit, t, &r, NULL);

				int to = manual.primary;
				const SoiEvent e2 = soiTransition(&sys, manual.primary, r, t, &to);
				if (e2 == SOI_NONE)
					break;

				craftReparent(&sys, &manual, to, t);
				if (e2 == SOI_ENTER) enters++;
				else                 exits++;
			}
		}

		// `craft` above was flown by craftUpdateSOI over exactly this sweep. If the
		// refactor changed any decision anywhere, these disagree.
		CHECK_EQ_INT("soiTransition ends the flyby at the same primary craftUpdateSOI did",
		             manual.primary, craft.primary);
		CHECK_TRUE("...having taken at least one entry and one exit to get there",
		           enters >= 1 && exits >= 1);

		wvec2 r_ref, v_ref, r_man, v_man;
		const double t_end = dt * (double)steps;
		craftStateAbs(&sys, &craft,  t_end, &r_ref, &v_ref);
		craftStateAbs(&sys, &manual, t_end, &r_man, &v_man);

		// Not "close to": the two drivers run the same arithmetic in the same order on
		// the same doubles, so the only honest tolerance is rounding. A metre on a
		// 420,000 km trajectory is 2.4 parts per billion, and a real disagreement in a
		// patch decision moves the craft by tens of thousands of kilometres.
		CHECK_NEAR_D("the two drivers put the craft in the same place at the end",
		             wvDist(r_ref, r_man), 0.0, 1.0);
		CHECK_NEAR_D("...and moving at the same velocity",
		             wvLen(wvSub(v_ref, v_man)), 0.0, 1e-3);

		TEST_LOG("      (soiTransition flyby: %d entries, %d exits, end primary %s;"
		         " agreement %.3e m, %.3e m/s)\n",
		         enters, exits, sys.bodies[manual.primary].name,
		         wvDist(r_ref, r_man), wvLen(wvSub(v_ref, v_man)));
	}
}
