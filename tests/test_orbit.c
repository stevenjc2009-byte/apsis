// APSIS host tests — Kepler and trajectory sampling (Phase 2.3 and 2.5).
//
// PLAN.md 2.3 asks for exactly two things:
//   "a circular orbit returns to its start after one period to within tolerance"
//   "an ellipse conserves specific orbital energy over 10,000 steps"
// and 2.5 for:
//   "200-point prediction under 0.2 ms, measured"
//
// A note on how the energy test is written, because the obvious version is worthless:
// specific energy can be had from the elements as -mu/2a, which is CONSTANT BY
// CONSTRUCTION and would pass with a completely broken Kepler solver. The test below
// recomputes energy from the STATE VECTOR (v^2/2 - mu/r) at every step, so it is
// actually exercising solve -> anomaly -> position -> velocity each time.

#include <stdio.h>
#include <time.h>

#include "test.h"

#include "sim/orbit.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Real Earth, 1:1. These tests are about the mathematics, not about the game's 1:20
// world scale — using true constants means the numbers can be sanity-checked against
// any orbital mechanics reference.
#define EARTH_MU 3.986004418e14
#define LEO_R    7.0e6

void test_orbit(void);

// Specific orbital energy straight from a state vector. Deliberately not using
// orbitEnergy(), which reads the elements and would make the conservation test
// circular.
static double energyFromState(wvec2 r, wvec2 v, double mu)
{
	return wvLen2(v) * 0.5 - mu / wvLen(r);
}

void test_orbit(void)
{
	printf("\n-- 2.3 Kepler --\n");

	// ---------------------------------------------------------------------------
	// 1. A circular orbit returns to its start after exactly one period.
	// ---------------------------------------------------------------------------
	{
		const wvec2 r0 = wv(LEO_R, 0.0);
		const wvec2 v0 = wv(0.0, sqrt(EARTH_MU / LEO_R));

		const Orbit o = orbitFromState(r0, v0, EARTH_MU, 0.0);
		const double T = orbitPeriod(&o);

		CHECK_NEAR_D("circular orbit has e = 0", o.e, 0.0, 1e-12);
		CHECK_NEAR_D("circular orbit semi-major axis equals its radius",
		             o.a, LEO_R, 1e-3);

		// Textbook LEO period at 7000 km is about 5828 s. Asserting a real number
		// rather than just self-consistency is what catches a units error.
		CHECK_NEAR_D("period matches the closed-form value", T,
		             2.0 * M_PI * sqrt(LEO_R * LEO_R * LEO_R / EARTH_MU), 1e-6);

		wvec2 r1, v1;
		orbitStateAt(&o, T, &r1, &v1);

		// One millimetre after a full revolution of seven thousand kilometres.
		CHECK_NEAR_D("position returns to start after one period",
		             wvDist(r1, r0), 0.0, 1e-3);
		CHECK_NEAR_D("velocity returns to start after one period",
		             wvLen(wvSub(v1, v0)), 0.0, 1e-6);

		TEST_LOG("      (period %.3f s, closing error %.6f m)\n", T, wvDist(r1, r0));
	}

	// ---------------------------------------------------------------------------
	// 2. An ellipse conserves specific orbital energy over 10,000 steps.
	// ---------------------------------------------------------------------------
	{
		// e = 0.6 — eccentric enough that periapsis and apoapsis speeds differ by a
		// factor of four, so a solver that is subtly wrong cannot hide.
		const double a = 1.2e7;
		const double e = 0.6;
		const double rp = a * (1.0 - e);
		const double vp = sqrt(EARTH_MU * (1.0 + e) / rp);

		const Orbit o = orbitFromState(wv(rp, 0.0), wv(0.0, vp), EARTH_MU, 0.0);

		CHECK_NEAR_D("ellipse recovers its eccentricity", o.e, e, 1e-12);
		CHECK_NEAR_D("ellipse recovers its semi-major axis", o.a, a, 1e-3);

		const double e0 = energyFromState(wv(rp, 0.0), wv(0.0, vp), EARTH_MU);

		// 10,000 steps spread over ~13 revolutions, so the solver is exercised across
		// the whole anomaly range many times rather than creeping around once.
		const int    steps = 10000;
		const double dt    = orbitPeriod(&o) * 13.0 / (double)steps;

		double worst_rel = 0.0;
		for (int i = 0; i <= steps; i++) {
			wvec2 r, v;
			orbitStateAt(&o, dt * (double)i, &r, &v);

			const double en  = energyFromState(r, v, EARTH_MU);
			const double rel = fabs((en - e0) / e0);
			if (rel > worst_rel)
				worst_rel = rel;
		}

		CHECK_TRUE("ellipse conserves specific energy over 10,000 steps",
		           worst_rel < 1e-12);
		TEST_LOG("      (worst relative energy drift over %d steps: %.3e)\n",
		         steps, worst_rel);
	}

	// ---------------------------------------------------------------------------
	// 3. State -> elements -> state round trips, across every conic type.
	// ---------------------------------------------------------------------------
	{
		struct {
			const char *name;
			wvec2 r, v;
		} cases[] = {
			{ "circular prograde",
			  { LEO_R, 0.0 }, { 0.0, sqrt(EARTH_MU / LEO_R) } },
			{ "circular retrograde",
			  { LEO_R, 0.0 }, { 0.0, -sqrt(EARTH_MU / LEO_R) } },
			{ "eccentric, periapsis rotated",
			  { -3.0e6, 6.0e6 }, { -6.0e3, -2.0e3 } },
			{ "highly eccentric",
			  { 4.0e7, 1.0e6 }, { 200.0, 900.0 } },
			{ "hyperbolic escape",
			  { LEO_R, 0.0 }, { 1.0e3, 1.4e4 } },
			{ "hyperbolic retrograde",
			  { LEO_R, 0.0 }, { 1.0e3, -1.4e4 } },
		};

		for (unsigned c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
			const double t = 1234.5;
			const Orbit o = orbitFromState(cases[c].r, cases[c].v, EARTH_MU, t);

			wvec2 r1, v1;
			orbitStateAt(&o, t, &r1, &v1);

			char name[128];

			snprintf(name, sizeof name, "round trip position: %s", cases[c].name);
			// Relative tolerance: these span 7e6 m to 4e7 m, so a fixed metre
			// tolerance would be far stricter on one case than another.
			CHECK_TRUE(name, wvDist(r1, cases[c].r) / wvLen(cases[c].r) < 1e-11);

			snprintf(name, sizeof name, "round trip velocity: %s", cases[c].name);
			CHECK_TRUE(name,
			           wvLen(wvSub(v1, cases[c].v)) / wvLen(cases[c].v) < 1e-11);

			snprintf(name, sizeof name, "direction preserved: %s", cases[c].name);
			CHECK_EQ_INT(name, o.dir,
			             wvCross(cases[c].r, cases[c].v) < 0.0 ? -1 : 1);
		}
	}

	// ---------------------------------------------------------------------------
	// 4. Kepler's equation is actually solved, not approximated.
	// ---------------------------------------------------------------------------
	{
		// Substituting the solution back into the equation is the only check that
		// does not depend on any of the surrounding conversion code being right.
		double worst_ell = 0.0, worst_hyp = 0.0;

		for (int ei = 0; ei < 10; ei++) {
			const double e = (double)ei * 0.099;         // 0 .. 0.891
			for (int mi = -180; mi <= 180; mi += 3) {
				const double M = (double)mi * M_PI / 180.0;
				const double E = orbitSolveKepler(M, e);

				// The residual is compared MODULO 2 PI, because mean anomaly is
				// periodic and the solver wraps its input. At M = +PI exactly the
				// wrap lands on -PI and the solver correctly returns E = -PI — the
				// same physical point, one revolution away. Comparing unwrapped
				// makes that read as a 2*PI error, which is how this test first
				// failed: worst residual came out at exactly 6.283.
				double resid = fmod((E - e * sin(E)) - M, 2.0 * M_PI);
				if (resid >  M_PI) resid -= 2.0 * M_PI;
				if (resid < -M_PI) resid += 2.0 * M_PI;
				resid = fabs(resid);

				if (resid > worst_ell)
					worst_ell = resid;
			}
		}

		for (int ei = 1; ei <= 10; ei++) {
			const double e = 1.0 + (double)ei * 0.4;     // 1.4 .. 5.0
			for (int mi = -50; mi <= 50; mi++) {
				const double M = (double)mi * 0.7;
				const double H = orbitSolveKepler(M, e);
				const double resid = fabs((e * sinh(H) - H) - M);
				if (resid > worst_hyp)
					worst_hyp = resid;
			}
		}

		CHECK_TRUE("elliptic Kepler residual is at machine precision",
		           worst_ell < 1e-10);
		CHECK_TRUE("hyperbolic Kepler residual is at machine precision",
		           worst_hyp < 1e-9);
		TEST_LOG("      (worst residual: elliptic %.3e, hyperbolic %.3e)\n",
		         worst_ell, worst_hyp);
	}

	// ---------------------------------------------------------------------------
	// 5. Periapsis and apoapsis agree with a brute-force sweep of the orbit.
	// ---------------------------------------------------------------------------
	{
		const Orbit o = orbitFromState(wv(-3.0e6, 6.0e6), wv(-6.0e3, -2.0e3),
		                               EARTH_MU, 0.0);

		double rmin = 1e30, rmax = 0.0;
		const double T = orbitPeriod(&o);
		for (int i = 0; i < 20000; i++) {
			wvec2 r;
			orbitStateAt(&o, T * (double)i / 20000.0, &r, NULL);
			const double m = wvLen(r);
			if (m < rmin) rmin = m;
			if (m > rmax) rmax = m;
		}

		// Loose relative tolerance because a 20,000-point sweep only lands NEAR the
		// true extremes; this is checking the closed form is right, not the sweep.
		CHECK_TRUE("periapsis matches a brute-force sweep",
		           fabs(orbitPeriapsis(&o) - rmin) / rmin < 1e-6);
		CHECK_TRUE("apoapsis matches a brute-force sweep",
		           fabs(orbitApoapsis(&o) - rmax) / rmax < 1e-6);
	}

	// ---------------------------------------------------------------------------
	// 2.5 — trajectory sampling
	// ---------------------------------------------------------------------------
	printf("\n-- 2.5 trajectory sampling --\n");

	{
		const Orbit o = orbitFromState(wv(-3.0e6, 6.0e6), wv(-6.0e3, -2.0e3),
		                               EARTH_MU, 0.0);

		enum { N = 200 };
		wvec2 pts[N];
		orbitSampleTrajectory(&o, pts, N, 1.0);

		// Correctness first: the fast path must agree with the exact path. Every
		// sampled point should sit on the conic, at the radius the shape equation
		// gives for its own true anomaly.
		double worst = 0.0;
		for (int i = 0; i < N; i++) {
			const double nu = -M_PI + 2.0 * M_PI * (double)i / (double)(N - 1);
			const double expect_r = orbitRadiusAtTrue(&o, nu);
			const double got_r    = wvLen(pts[i]);
			const double rel = fabs(got_r - expect_r) / expect_r;
			if (rel > worst)
				worst = rel;
		}
		CHECK_TRUE("sampled points lie on the conic", worst < 1e-12);

		// The strip must close, or the drawn ellipse has a visible gap in it.
		CHECK_NEAR_D("closed orbit's last sample meets its first",
		             wvDist(pts[0], pts[N - 1]), 0.0, 1e-6);

		// And the samples must agree with the expensive Kepler path, which is the
		// claim that actually justifies using the cheap one.
		{
			const double nu_test = 0.7;
			wvec2 exact;
			orbitStateAtTrue(&o, nu_test, &exact, NULL);
			const double t_at = o.t0 +
			    (orbitEccentricFromTrue(nu_test, o.e) -
			     o.e * sin(orbitEccentricFromTrue(nu_test, o.e))) /
			    orbitMeanMotion(&o);
			wvec2 viaKepler;
			orbitStateAt(&o, t_at, &viaKepler, NULL);
			CHECK_TRUE("true-anomaly path agrees with the Kepler path",
			           wvDist(exact, viaKepler) / wvLen(exact) < 1e-10);
		}

		// -----------------------------------------------------------------------
		// The 0.2 ms budget.
		//
		// HOST NUMBER, NOT A HARDWARE NUMBER. This machine is far faster than a
		// 268 MHz ARM11 with VFPv2, so passing here does not prove the budget is
		// met on a 3DS — it proves the algorithm is not accidentally quadratic and
		// gives a floor. The hardware figure is logged in HARDWARE-TESTS.md.
		// -----------------------------------------------------------------------
		{
			const int reps = 2000;
			clock_t c0 = clock();
			for (int i = 0; i < reps; i++) {
				orbitSampleTrajectory(&o, pts, N, 1.0);
			}
			clock_t c1 = clock();

			const double ms_total = 1000.0 * (double)(c1 - c0) / (double)CLOCKS_PER_SEC;
			const double ms_each  = ms_total / (double)reps;

			CHECK_TRUE("200-point sample is under 0.2 ms on the host",
			           ms_each < 0.2);
			TEST_LOG("      (host: %.4f ms per 200-point sample, %d reps)\n",
			         ms_each, reps);

			// A stronger, machine-independent claim: no Kepler iteration per point.
			// Sampling must not cost meaningfully more than the raw transcendentals
			// it is built from, which is what "never re-solve Kepler per point" means
			// in practice. Compare against 200 direct Kepler solves.
			c0 = clock();
			volatile double sink = 0.0;
			for (int i = 0; i < reps; i++) {
				for (int j = 0; j < N; j++)
					sink += orbitSolveKepler((double)j * 0.031, o.e);
			}
			c1 = clock();
			const double naive_each =
			    1000.0 * (double)(c1 - c0) / (double)CLOCKS_PER_SEC / (double)reps;
			(void)sink;

			CHECK_TRUE("sampling by true anomaly beats 200 Kepler solves",
			           ms_each < naive_each);
			TEST_LOG("      (naive per-point Kepler would be %.4f ms, %.1fx slower)\n",
			         naive_each, naive_each / ms_each);
		}
	}

	// Open conics must be trimmed, not sampled to infinity.
	{
		const Orbit h = orbitFromState(wv(LEO_R, 0.0), wv(1.0e3, 1.4e4),
		                               EARTH_MU, 0.0);
		CHECK_TRUE("escape trajectory is hyperbolic", !orbitIsClosed(&h));

		enum { N = 200 };
		wvec2 pts[N];
		orbitSampleTrajectory(&h, pts, N, 0.9);

		int finite = 1;
		double rmax = 0.0;
		for (int i = 0; i < N; i++) {
			if (!isfinite(pts[i].x) || !isfinite(pts[i].y))
				finite = 0;
			const double m = wvLen(pts[i]);
			if (m > rmax)
				rmax = m;
		}
		CHECK_TRUE("hyperbolic samples are all finite", finite);
		CHECK_TRUE("hyperbolic samples are trimmed short of infinity", rmax < 1e12);

		// Periapsis must be the closest point on a trimmed symmetric sample.
		//
		// The tolerance is 1e-4, not machine precision, and the reason is worth
		// recording: 200 samples across a symmetric range is an EVEN count, so no
		// sample lands exactly on nu = 0. Periapsis is straddled by half a step
		// (~0.009 rad here), and the conic equation puts the nearest samples about
		// 2.9e-5 above the true periapsis. That is real, expected, and — at ~200 m on
		// a 6975 km periapsis — far below one pixel at any zoom the game offers, so
		// it is a tolerance question and not a reason to force an odd sample count.
		//
		// The second assertion is the one that would actually catch a bug: no sample
		// may fall BELOW periapsis, because nothing on the conic does.
		double rmin = 1e30;
		for (int i = 0; i < N; i++) {
			const double m = wvLen(pts[i]);
			if (m < rmin)
				rmin = m;
		}
		const double rp = orbitPeriapsis(&h);
		CHECK_TRUE("hyperbolic sample reaches periapsis",
		           fabs(rmin - rp) / rp < 1e-4);
		CHECK_TRUE("no sample falls inside periapsis", rmin >= rp * (1.0 - 1e-12));
		TEST_LOG("      (closest sample overshoots periapsis by %.2e relative)\n",
		         (rmin - rp) / rp);

		TEST_LOG("      (hyperbolic: e %.4f, periapsis %.1f km, trimmed at %.1f km)\n",
		         h.e, orbitPeriapsis(&h) / 1000.0, rmax / 1000.0);
	}
}
