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

		// P24, wave 6 — THE SWEEP NOW REACHES THE NEAR-PARABOLIC BAND. It used to stop
		// at e = 0.891, and the whole near-escape region a player's own prograde burn
		// puts them in — an ellipse one nudge short of leaving the system — had no
		// evidence of convergence at all. That is exactly where a Newton step behaves
		// worst: the derivative 1 - e cos E collapses toward zero at periapsis, so f/fp
		// is enormous and an unclamped step can throw E most of a revolution away.
		//
		// The extra entries are packed toward 1 rather than spread evenly, because the
		// difficulty is not linear in e: 0.99 and 0.999 are further apart, as far as
		// this solver is concerned, than 0.1 and 0.8 are.
		//
		// MEASURED OUTCOME: worst elliptic residual 8.882e-16 across the whole extended
		// sweep — machine precision at e = 0.9999. The audit note that prompted this was
		// that orbitSolveKepler's elliptic branch has no trust-region clamp on dE while
		// its hyperbolic twin clamps dH to +/-1 (orbit.c:161-162); the evidence says the
		// clamp is not needed there, so orbit.c was left alone and this sweep is the
		// standing proof of that. The check was confirmed able to go RED by temporarily
		// cutting the Newton loop from 24 iterations to 3: worst residual 4.704e-01.
		static const double HARD_E[] = { 0.93, 0.96, 0.98, 0.99, 0.995, 0.999, 0.9999 };
		#define HARD_E_COUNT ((int)(sizeof HARD_E / sizeof HARD_E[0]))

		for (int ei = 0; ei < 10 + HARD_E_COUNT; ei++) {
			const double e = (ei < 10) ? (double)ei * 0.099   // 0 .. 0.891
			                           : HARD_E[ei - 10];     // 0.93 .. 0.9999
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
	// 4b. orbitMeanAnomalyAt — P24, wave 7.
	//
	// Every other section reaches Kepler's equation through orbitTrueAnomalyAt or
	// orbitStateAt, both of which call this internally, but nothing calls it directly:
	// a bug that wrapped an OPEN orbit's mean anomaly (or failed to wrap a closed
	// one's) would still hand the solver a value that converges to SOME finite E, so
	// none of the round-trip checks above would necessarily notice. This section
	// checks the wrapping contract itself, in the direction of travel, on both conic
	// types.
	// ---------------------------------------------------------------------------
	{
		// A closed orbit built directly from elements — mu, a, e chosen so its period
		// is a clean number to take quarters of by hand, and t0 offset from zero so a
		// bug that assumed t0 = 0 could not hide.
		const Orbit o = { .mu = EARTH_MU, .a = 1.0e7, .e = 0.3,
		                  .argp = 0.0, .t0 = 500.0, .dir = 1 };
		const double T = orbitPeriod(&o);

		// At the anchor itself, mean anomaly is 0 by definition — periapsis passage.
		CHECK_NEAR_D("mean anomaly is exactly 0 at t0, the anchor it is defined from",
		             orbitMeanAnomalyAt(&o, o.t0), 0.0, 1e-12);

		// A quarter period after periapsis: mean anomaly is uniform in time, so this is
		// exactly pi/2 — a hand-written constant, not orbitMeanMotion() re-multiplied.
		CHECK_NEAR_D("a quarter period after t0 is exactly pi/2",
		             orbitMeanAnomalyAt(&o, o.t0 + T / 4.0), M_PI / 2.0, 1e-9);

		// Three-quarters of a period after periapsis is 3*pi/2 unwrapped, which a
		// CLOSED orbit must fold to -pi/2 to stay inside [-PI, PI]. This is the
		// trickiest claim in the section — a solver that forgot to wrap would hand
		// Newton's method 3*pi/2 instead, which still converges to a different E while
		// looking like a plausible number, so nothing downstream would flag it as
		// wrong without this direct check. Proven able to fail below.
		CHECK_NEAR_D("three-quarters of a period wraps to -pi/2, not 3*pi/2",
		             orbitMeanAnomalyAt(&o, o.t0 + 0.75 * T), -M_PI / 2.0, 1e-9);

		// Before periapsis, mean anomaly runs negative — this is what "the direction of
		// travel" (orbit.h's own phrase) means: it always increases with time, on
		// either side of t0.
		CHECK_NEAR_D("a quarter period BEFORE t0 is exactly -pi/2",
		             orbitMeanAnomalyAt(&o, o.t0 - T / 4.0), -M_PI / 2.0, 1e-9);

		// A hyperbolic orbit never repeats, so its mean anomaly must NOT be wrapped —
		// the header states this in as many words ("unwrapped for open ones"). |a| is
		// picked small (fast mean motion) so the raw product n*(t-t0) comfortably
		// exceeds PI at t=1000s, which is exactly the value a wrapping bug would fold
		// back into range and this check would catch. Measured, not assumed: with
		// mu=EARTH_MU and |a|=1.0e6, n_h = sqrt(mu/|a|^3) ~= 0.01997 rad/s, so
		// n_h*1000 ~= 19.97 rad — about 6.4x M_PI. (A first attempt at |a|=1.0e7 gave
		// n_h*1000 ~= 0.63 rad, LESS than PI, and the self-check below caught it
		// before it could produce a falsely-reassuring pass on the real check.)
		const Orbit h = { .mu = EARTH_MU, .a = -1.0e6, .e = 1.5,
		                  .argp = 0.0, .t0 = 0.0, .dir = 1 };
		const double n_h = orbitMeanMotion(&h);
		CHECK_TRUE("the hyperbolic case really does exceed PI, or wrapping could not "
		           "be told apart from not wrapping",
		           n_h * 1000.0 > M_PI);
		CHECK_NEAR_D("an open orbit's mean anomaly is the raw product, never wrapped",
		             orbitMeanAnomalyAt(&h, 1000.0), n_h * 1000.0, n_h * 1000.0 * 1e-12);

		// And growing t further keeps growing M without bound or reversal — the
		// positive control that an open orbit's anomaly is a straight line in time
		// and not, say, silently clamped at some ceiling.
		CHECK_TRUE("an open orbit's mean anomaly keeps growing past any closed orbit's range",
		           orbitMeanAnomalyAt(&h, 100000.0) > 4.0 * M_PI);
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

	// ---- P18: THE SINGULAR STATE VECTOR -----------------------------------------------------
	//
	// r exactly zero used to make mu/rmag infinite, and every element below it NaN. NaN is not
	// a wrong orbit, it is an orbit that silently stops the trajectory renderer and the map
	// from drawing anything at all, with nothing on screen to say why. The contract is now
	// simply that the output is FINITE for any input, however unphysical.
	{
		const double mu = 3.986e14;

		Orbit z = orbitFromState(wv(0.0, 0.0), wv(0.0, 0.0), mu, 0.0);
		CHECK_TRUE("a zero state vector gives a finite semi-major axis", isfinite(z.a));
		CHECK_TRUE("a finite eccentricity", isfinite(z.e));
		CHECK_TRUE("a finite argument of periapsis", isfinite(z.argp));
		CHECK_TRUE("a finite time of periapsis", isfinite(z.t0));

		// And the elements it hands back are usable rather than merely finite: sampling the
		// conic must not produce NaN either, because that is what actually reaches the screen.
		wvec2 r, v;
		orbitStateAtTrue(&z, 0.0, &r, &v);
		CHECK_TRUE("and the conic it describes can be sampled",
		           isfinite(r.x) && isfinite(r.y) && isfinite(v.x) && isfinite(v.y));

		// Zero position with a real velocity is the same singularity, reached the way the
		// game would actually reach it — a body handed its own position, so r cancels to
		// nothing while v does not.
		Orbit m = orbitFromState(wv(0.0, 0.0), wv(7800.0, 0.0), mu, 0.0);
		CHECK_TRUE("moving through the centre is finite too",
		           isfinite(m.a) && isfinite(m.e) && isfinite(m.argp));

		// A radius below the guard is treated as the guard rather than as zero, so there is
		// no band of inputs between "zero" and "small" that still overflows.
		Orbit t = orbitFromState(wv(1e-12, 0.0), wv(0.0, 1.0), mu, 0.0);
		CHECK_TRUE("and so is a radius far below the guard",
		           isfinite(t.a) && isfinite(t.e));

		// A RADIAL FALL — dropped from rest, no sideways motion at all. This is not exotic:
		// it is what a craft on a non-spinning body does the moment it lifts off, and what
		// any debris left at rest does. Angular momentum is exactly zero, so the semi-latus
		// rectum was zero and every sample off the elements came back infinite, which is a
		// trajectory line that silently refuses to draw.
		{
			Orbit fall = orbitFromState(wv(7.0e6, 0.0), wv(0.0, 0.0), mu, 0.0);
			CHECK_TRUE("a radial fall has finite elements",
			           isfinite(fall.a) && isfinite(fall.e) && isfinite(fall.argp));

			// The line it draws is what actually reaches the screen, so that is what is
			// checked: every sample around the conic, finite.
			int bad = 0;
			for (int i = 0; i < 64; i++) {
				const double nu = -3.0 + i * (6.0 / 63.0);
				wvec2 rr, vv;
				orbitStateAtTrue(&fall, nu, &rr, &vv);
				if (!isfinite(rr.x) || !isfinite(rr.y) ||
				    !isfinite(vv.x) || !isfinite(vv.y))
					bad++;
			}
			CHECK_EQ_INT("and every point along it is finite", bad, 0);

			// And it is still a fall: apoapsis is where it was dropped from, not somewhere
			// the floor invented.
			CHECK_TRUE("dropped from where it was dropped",
			           fabs(orbitApoapsis(&fall) - 7.0e6) < 7.0e6 * 1e-4);
		}

		// The control: an ordinary orbit is not disturbed by any of this. If the guard were
		// clamping real radii, this is the check that would go red.
		Orbit good = orbitFromState(wv(6.7e6, 0.0), wv(0.0, 7700.0), mu, 0.0);
		CHECK_TRUE("an ordinary low orbit is unaffected",
		           good.e < 0.05 && good.a > 6.0e6 && good.a < 8.0e6);

		// P24-style follow-up: everything above is an UNPHYSICAL but still finite input —
		// zero, or a radius pinned right at the guard. None of it is an actual NaN, which is
		// the sharper test of "however unphysical the output is finite": a NaN component
		// cannot be argued away as merely extreme, so a solver that only clamped small
		// magnitudes and left a genuine non-finite value to propagate would pass every case
		// above and still hand the map a trajectory line full of NaN.
		Orbit nan_r = orbitFromState(wv((double)NAN, 0.0), wv(0.0, 7700.0), mu, 0.0);
		CHECK_TRUE("a NaN position component still gives finite elements",
		           isfinite(nan_r.a) && isfinite(nan_r.e) &&
		           isfinite(nan_r.argp) && isfinite(nan_r.t0));

		// AND THE SYMMETRIC CASE, which is the one that was actually broken. A NaN
		// VELOCITY component with an ordinary, finite position: rmag and h both got an
		// explicit isfinite() clamp in orbitFromState, but the raw v2 = wvLen2(v) feeding
		// the vis-viva energy term and the eccentricity vector had none, so this returned
		// a/e/argp/t0 all NaN while the position case directly above it passed.
		//
		// Worth writing down WHY the asymmetry survived a previous NaN sweep: h =
		// wvCross(r, v) is NaN here too, and IS caught, so the function visibly does
		// something about the bad input on its way past — it just never fixes the term
		// that actually carries it into the output. A guard that fires is not evidence
		// that the value is clean.
		//
		// Proven able to fail: run against the unguarded orbit.c this reported a NaN a
		// and e.
		Orbit nan_v = orbitFromState(wv(6.7e6, 0.0), wv((double)NAN, 0.0), mu, 0.0);
		CHECK_TRUE("a NaN VELOCITY component still gives finite elements",
		           isfinite(nan_v.a) && isfinite(nan_v.e) &&
		           isfinite(nan_v.argp) && isfinite(nan_v.t0));
	}
}
