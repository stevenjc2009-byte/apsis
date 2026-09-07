// APSIS host tests — sim/node (Phase 6.5a): manoeuvre nodes.
//
// The basis test matters most here: it is the one that would go red if someone
// "simplified" nodeBurnBasis by swapping the perpendicular-of-velocity axis for
// r-hat directly, which node.h explains is the exact bug this file exists to avoid.
// Everything computed against a closed form is computed IN THIS FILE at runtime from
// the same inputs the function under test received, not typed in as a magic number —
// so a test failure points at the code, not at a transcription error.

#include <math.h>

#include "test.h"

#include "sim/node.h"
#include "sim/orbit.h"

void test_node(void);

// Not M_PI, for the same reason node.c avoids it — see node.c.
static const double TEST_PI = 3.14159265358979323846;

// Wrap an angle difference into [-PI, PI], for comparing true anomalies that may
// have come back through a different multiple of a full turn.
static double wrapPi(double a)
{
	double w = fmod(a + TEST_PI, 2.0 * TEST_PI);
	if (w < 0.0)
		w += 2.0 * TEST_PI;
	return w - TEST_PI;
}

void test_node(void)
{
	printf("\n-- 6.5 manoeuvre nodes --\n");

	const double MU = 3.986004418e14; // Earth-mass primary, m^3 s^-2
	const double R_CIRC = 7.0e6;      // a circular reference orbit, metres
	const double A_ECC = 1.0e7;
	const double E_ECC = 0.5;
	const double ARGP_ECC = 0.4;

	const Orbit o_circ = { .mu = MU, .a = R_CIRC, .e = 0.0, .argp = 0.0, .t0 = 0.0, .dir = 1 };
	const Orbit o_ecc  = { .mu = MU, .a = A_ECC,  .e = E_ECC, .argp = ARGP_ECC, .t0 = 0.0, .dir = 1 };

	printf("\n-- node: nodeClear / nodePlace --\n");
	{
		ManoeuvreNode n = { .active = true, .t = 999.0, .dv_pro = 12.0, .dv_norm = -34.0 };
		nodeClear(&n);
		CHECK_TRUE("nodeClear marks the node inactive", n.active == false);
		CHECK_NEAR_D("nodeClear zeroes t", n.t, 0.0, 0.0);
		CHECK_NEAR_D("nodeClear zeroes dv_pro", n.dv_pro, 0.0, 0.0);
		CHECK_NEAR_D("nodeClear zeroes dv_norm", n.dv_norm, 0.0, 0.0);
	}
	{
		ManoeuvreNode n;
		nodeClear(&n);
		nodePlace(&n, 42.0);
		CHECK_TRUE("nodePlace marks the node active", n.active == true);
		CHECK_NEAR_D("nodePlace sets t", n.t, 42.0, 0.0);
		CHECK_NEAR_D("nodePlace starts at zero prograde dv", n.dv_pro, 0.0, 0.0);
		CHECK_NEAR_D("nodePlace starts at zero normal dv", n.dv_norm, 0.0, 0.0);
	}

	printf("\n-- node: burn basis is orthonormal, and differs from r-hat/v-hat --\n");
	{
		// A point well clear of both apsides on an eccentric orbit, where r-hat and
		// v-hat are visibly not perpendicular — periapsis and apoapsis are the only
		// two points on any orbit where they would be, so anywhere else proves the
		// point.
		const double t_test = 0.2 * orbitPeriod(&o_ecc);

		wvec2 r, v;
		orbitStateAt(&o_ecc, t_test, &r, &v);
		const wvec2 r_hat = wvNorm(r);
		const wvec2 v_hat = wvNorm(v);

		CHECK_TRUE("sanity: r-hat and v-hat are NOT perpendicular on this eccentric orbit "
		           "(otherwise this test couldn't tell norm from r-hat)",
		           fabs(wvDot(r_hat, v_hat)) > 0.05);

		wvec2 pro, norm;
		CHECK_TRUE("nodeBurnBasis succeeds on a healthy eccentric orbit",
		           nodeBurnBasis(&o_ecc, t_test, &pro, &norm));

		CHECK_NEAR_D("pro is unit length", wvLen(pro), 1.0, 1e-12);
		CHECK_NEAR_D("norm is unit length", wvLen(norm), 1.0, 1e-12);
		CHECK_NEAR_D("pro and norm are perpendicular", wvDot(pro, norm), 0.0, 1e-12);
		CHECK_NEAR_D("pro is the velocity direction, not r-hat", wvDot(pro, v_hat), 1.0, 1e-12);
	}

	printf("\n-- node: norm always points away from the primary --\n");
	{
		const double period = orbitPeriod(&o_ecc);
		const double fracs[4] = { 0.0, 0.15, 0.5, 0.83 };
		for (int i = 0; i < 4; i++) {
			const double t_test = fracs[i] * period;
			wvec2 r, v;
			orbitStateAt(&o_ecc, t_test, &r, &v);
			wvec2 pro, norm;
			CHECK_TRUE("nodeBurnBasis succeeds at this point on the orbit",
			           nodeBurnBasis(&o_ecc, t_test, &pro, &norm));
			CHECK_TRUE("norm points away from the primary",
			           wvDot(norm, wvNorm(r)) > 0.0);
		}
	}

	printf("\n-- node: nodeBurnBasis on a near-purely-radial state (Claim 2) --\n");
	{
		// r-hat and v-hat are parallel only in the limit r -> infinity on an OPEN
		// orbit: vt = k(1 + e cos nu) is bounded away from 0 for every closed orbit
		// (e < 1 keeps 1 + e cos nu in [1-e, 1+e], never 0), so a bound ellipse can
		// never be purely radial anywhere on it — only a hyperbola approaching its
		// asymptote true anomaly gets there. Evaluate a hair short of that asymptote,
		// where the transverse velocity is driven down to floating-point noise and
		// r-hat/v-hat are numerically parallel: exactly the state nodeBurnBasis's
		// wvDot(norm, r_hat) < 0.0 sign test cannot disambiguate, because the dot
		// product it is testing is itself noise at that point.
		const Orbit o_open = { .mu = MU, .a = -1.0e7, .e = 1.5, .argp = 0.0, .t0 = 0.0, .dir = 1 };
		const double nu_inf = orbitTrueAnomalyInfinity(&o_open);
		const double nu_near_asymptote = nu_inf * (1.0 - 1e-14);

		double t_test;
		CHECK_TRUE("setup: nodeTimeAtTrue locates the near-asymptote point (not the claim under test)",
		           nodeTimeAtTrue(&o_open, nu_near_asymptote, 0.0, &t_test));

		wvec2 r, v;
		orbitStateAt(&o_open, t_test, &r, &v);
		const double cross = fabs(wvCross(wvNorm(r), wvNorm(v)));
		CHECK_TRUE("sanity: this really is near-degenerate (r-hat almost parallel to v-hat)",
		           cross < 1e-9);

		wvec2 pro, norm;
		CHECK_TRUE("nodeBurnBasis returns false on a near-zero-angular-momentum state "
		           "instead of an arbitrary sign",
		           !nodeBurnBasis(&o_open, t_test, &pro, &norm));
	}

	printf("\n-- node: periapsis and apoapsis are NOT degenerate (Claim 2's second half) --\n");
	{
		// The review also claimed periapsis/apoapsis are fine, and they are: radial
		// speed is zero at a radius extremum, so r-hat and v-hat are perpendicular
		// there, giving the dot-product sign test an unambiguous +-1 to read instead
		// of noise.
		const double fracs[2] = { 0.0, 0.5 }; // periapsis, apoapsis
		for (int i = 0; i < 2; i++) {
			const double t_test = fracs[i] * orbitPeriod(&o_ecc);
			wvec2 r, v;
			orbitStateAt(&o_ecc, t_test, &r, &v);
			const double cross = wvCross(wvNorm(r), wvNorm(v));
			CHECK_TRUE("periapsis/apoapsis: r-hat and v-hat are (numerically) perpendicular, "
			           "not near-parallel", fabs(fabs(cross) - 1.0) < 1e-9);

			wvec2 pro, norm;
			CHECK_TRUE("nodeBurnBasis still succeeds at periapsis/apoapsis",
			           nodeBurnBasis(&o_ecc, t_test, &pro, &norm));
		}
	}

	printf("\n-- node: a zero-delta-v node reproduces the original orbit --\n");
	{
		ManoeuvreNode n;
		nodeClear(&n);
		nodePlace(&n, 0.37 * orbitPeriod(&o_ecc));
		// dv_pro and dv_norm are already zero from nodePlace.

		Orbit result;
		CHECK_TRUE("nodeResultOrbit succeeds for a zero-dv node",
		           nodeResultOrbit(&o_ecc, &n, &result));

		CHECK_NEAR_D("zero-dv: semi-major axis preserved", result.a, o_ecc.a, 1.0);
		CHECK_NEAR_D("zero-dv: eccentricity preserved", result.e, o_ecc.e, 1e-9);
		CHECK_NEAR_D("zero-dv: argument of periapsis preserved", result.argp, o_ecc.argp, 1e-9);
	}

	printf("\n-- node: prograde burn at periapsis raises apoapsis, leaves periapsis alone --\n");
	{
		wvec2 r0v, v0v;
		orbitStateAt(&o_circ, 0.0, &r0v, &v0v);
		const double r0 = wvLen(r0v);
		const double v0 = wvLen(v0v);

		ManoeuvreNode n;
		nodeClear(&n);
		nodePlace(&n, 0.0);
		n.dv_pro = 500.0; // prograde

		Orbit result;
		CHECK_TRUE("nodeResultOrbit succeeds for a modest prograde burn",
		           nodeResultOrbit(&o_circ, &n, &result));

		// Closed-form vis-viva, computed from the SAME r0/v0 the function under test
		// used, not typed in separately.
		const double v_new = v0 + n.dv_pro;
		const double energy_expected = v_new * v_new / 2.0 - MU / r0;
		const double a_expected = -MU / (2.0 * energy_expected);
		const double apo_expected = 2.0 * a_expected - r0; // r0 remains periapsis

		CHECK_NEAR_D("periapsis is unchanged by a prograde burn at periapsis",
		             orbitPeriapsis(&result), r0, 1.0);
		CHECK_NEAR_D("apoapsis matches the closed-form vis-viva answer",
		             orbitApoapsis(&result), apo_expected, fabs(apo_expected) * 1e-6);
		CHECK_TRUE("apoapsis actually rose", orbitApoapsis(&result) > orbitApoapsis(&o_circ));
	}

	printf("\n-- node: retrograde burn lowers apoapsis; a big one goes hyperbolic --\n");
	{
		// Modest retrograde burn at the periapsis of an ALREADY eccentric orbit.
		// Periapsis speed there exceeds the local circular speed by a wide margin
		// (sqrt((1+e)/(1-e)) = sqrt(3) for e=0.5), so trimming 5% off it still leaves
		// this point as periapsis of the new orbit — only apoapsis moves.
		wvec2 rpv, vpv;
		orbitStateAt(&o_ecc, 0.0, &rpv, &vpv);
		const double rp = wvLen(rpv);
		const double vp = wvLen(vpv);

		ManoeuvreNode n;
		nodeClear(&n);
		nodePlace(&n, 0.0);
		n.dv_pro = -0.05 * vp;

		Orbit result;
		CHECK_TRUE("nodeResultOrbit succeeds for a modest retrograde burn",
		           nodeResultOrbit(&o_ecc, &n, &result));

		const double v_new = vp + n.dv_pro;
		const double energy_expected = v_new * v_new / 2.0 - MU / rp;
		const double a_expected = -MU / (2.0 * energy_expected);
		const double apo_expected = 2.0 * a_expected - rp;

		CHECK_NEAR_D("periapsis is unchanged by a modest retrograde burn at periapsis",
		             orbitPeriapsis(&result), rp, 1.0);
		CHECK_NEAR_D("apoapsis matches the closed-form vis-viva answer",
		             orbitApoapsis(&result), apo_expected, fabs(apo_expected) * 1e-6);
		CHECK_TRUE("apoapsis actually dropped", orbitApoapsis(&result) < orbitApoapsis(&o_ecc));
	}
	{
		// A big enough retrograde burn on the circular orbit exceeds escape speed.
		wvec2 rv, vv;
		orbitStateAt(&o_circ, 0.0, &rv, &vv);
		const double r_ = wvLen(rv);
		const double v_ = wvLen(vv);
		const double v_esc = sqrt(2.0 * MU / r_);

		ManoeuvreNode n;
		nodeClear(&n);
		nodePlace(&n, 0.0);
		n.dv_pro = -(v_ + 1.5 * v_esc); // resulting speed = 1.5x escape, direction reversed

		Orbit result;
		CHECK_TRUE("nodeResultOrbit succeeds for an escape-magnitude burn",
		           nodeResultOrbit(&o_circ, &n, &result));
		CHECK_TRUE("a big enough retrograde burn makes the orbit hyperbolic (e >= 1)",
		           result.e >= 1.0);
		CHECK_TRUE("a hyperbolic orbit has a < 0", result.a < 0.0);
	}

	printf("\n-- node: post-burn specific energy matches v_new^2/2 - mu/r --\n");
	{
		const double t_test = 0.3 * orbitPeriod(&o_ecc);
		wvec2 r, v;
		orbitStateAt(&o_ecc, t_test, &r, &v);
		const double r_len = wvLen(r);
		const double v_len = wvLen(v);

		ManoeuvreNode n;
		nodeClear(&n);
		nodePlace(&n, t_test);
		n.dv_pro = 120.0;
		n.dv_norm = -75.0;

		Orbit result;
		CHECK_TRUE("nodeResultOrbit succeeds for a combined pro+norm burn",
		           nodeResultOrbit(&o_ecc, &n, &result));

		// pro and norm are orthonormal, so the new speed is a straightforward
		// Pythagorean combination of (v_len + dv_pro) and dv_norm.
		const double v_new = hypot(v_len + n.dv_pro, n.dv_norm);
		const double energy_expected = v_new * v_new / 2.0 - MU / r_len;

		CHECK_NEAR_D("orbitEnergy on the result matches the hand-derived energy",
		             orbitEnergy(&result), energy_expected, fabs(energy_expected) * 1e-6);
	}

	printf("\n-- node: a purely normal burn raises speed (Pythagoras), not leaves it alone --\n");
	{
		wvec2 r0v, v0v;
		orbitStateAt(&o_circ, 0.0, &r0v, &v0v);
		const double r0 = wvLen(r0v);
		const double v0 = wvLen(v0v);
		const double energy_before = orbitEnergy(&o_circ);

		ManoeuvreNode n;
		nodeClear(&n);
		nodePlace(&n, 0.0);
		n.dv_norm = 250.0; // purely normal, dv_pro left at 0

		Orbit result;
		CHECK_TRUE("nodeResultOrbit succeeds for a purely normal burn",
		           nodeResultOrbit(&o_circ, &n, &result));

		wvec2 v_after;
		orbitStateAt(&result, 0.0, NULL, &v_after);
		const double v_new_expected = hypot(v0, n.dv_norm);

		CHECK_NEAR_D("new speed is hypot(v0, dv_norm), NOT v0 unchanged",
		             wvLen(v_after), v_new_expected, fabs(v_new_expected) * 1e-6);

		const double energy_expected = v_new_expected * v_new_expected / 2.0 - MU / r0;
		CHECK_NEAR_D("energy matches the Pythagorean speed, not the old speed",
		             orbitEnergy(&result), energy_expected, fabs(energy_expected) * 1e-6);
		CHECK_TRUE("energy rose relative to the original circular orbit",
		           orbitEnergy(&result) > energy_before);
	}

	printf("\n-- node: nodeTimeAtTrue on a closed orbit advances by whole periods --\n");
	{
		const double period = orbitPeriod(&o_ecc);
		const double after = 3.7 * period; // several periods out, to exercise the jump
		const double nu_target = 1.234;    // an arbitrary true anomaly, radians

		double t = -1.0;
		CHECK_TRUE("nodeTimeAtTrue succeeds on a closed orbit",
		           nodeTimeAtTrue(&o_ecc, nu_target, after, &t));
		CHECK_TRUE("the returned time is at or after 'after'", t >= after);

		const double nu_actual = orbitTrueAnomalyAt(&o_ecc, t);
		CHECK_NEAR_D("orbit is actually at the requested true anomaly at that time",
		             wrapPi(nu_actual - nu_target), 0.0, 1e-9);
	}

	printf("\n-- node: nodeTimeAtTrue on a retrograde (dir = -1) closed orbit (Claim 1) --\n");
	{
		// Same eccentric orbit as o_ecc, reversed direction. orbit.h's file comment
		// says mean/eccentric/true anomaly are ALL measured in the direction of travel
		// throughout orbit.c, and dir is applied in exactly one place: orbitStateAtTrue,
		// converting an anomaly to a physical angle for the state vector. nodeTimeAtTrue
		// never converts to a physical angle — it stays in the M/E/nu chain the whole
		// way — so if that reading of the code is right, dir should never need to be
		// touched here, and this round-trip should hold on a dir = -1 orbit exactly
		// the same way it does on dir = +1 above.
		const Orbit o_retro = { .mu = MU, .a = A_ECC, .e = E_ECC, .argp = ARGP_ECC,
		                         .t0 = 0.0, .dir = -1 };
		const double period = orbitPeriod(&o_retro);
		const double after = 3.7 * period;
		const double nu_target = 1.234;

		double t = -1.0;
		CHECK_TRUE("nodeTimeAtTrue succeeds on a retrograde closed orbit",
		           nodeTimeAtTrue(&o_retro, nu_target, after, &t));
		CHECK_TRUE("the returned time is at or after 'after' (retrograde)", t >= after);

		const double nu_actual = orbitTrueAnomalyAt(&o_retro, t);
		CHECK_NEAR_D("retrograde orbit is actually at the requested true anomaly at that time",
		             wrapPi(nu_actual - nu_target), 0.0, 1e-9);
	}

	printf("\n-- node: nodeTimeAtTrue refuses a period jump that overflows (P24) --\n");
	{
		// Every INPUT to nodeTimeAtTrue is finite here, and the function still used to
		// hand back an infinity. The whole-period jump computes k = ceil((after - t) /
		// period) and then t += k * period; with t0 near the bottom of the double range
		// and `after` near the top, the SUBTRACTION `after - t` is what overflows, k
		// comes out infinite, and t follows. The `while (t < after)` mop-up then does
		// nothing, because infinity is not less than anything, and the infinity leaves
		// through *out_t with the function returning true — a manoeuvre node scheduled
		// at the end of time that the caller has no reason to distrust.
		//
		// t0 is the reachable half of that: it is a simulation timestamp, and the sim
		// clock is a double the player moves under time warp.
		const Orbit o_far = { .mu = MU, .a = A_ECC, .e = E_ECC, .argp = ARGP_ECC,
		                       .t0 = -1.0e308, .dir = 1 };

		double t = -1.0;
		const bool ok = nodeTimeAtTrue(&o_far, 1.234, 1.0e308, &t);
		CHECK_TRUE("an overflowing period jump is refused rather than returned",
		           !ok || isfinite(t));
	}

	printf("\n-- node: nodeTimeAtTrue on a hyperbolic orbit --\n");
	{
		const Orbit o_hyp = { .mu = MU, .a = -1.0e7, .e = 1.5, .argp = 0.0, .t0 = 0.0, .dir = 1 };

		// The one and only time this orbit is at periapsis (nu = 0) is t0 = 0. Asking
		// for it at or after t = 1000 has no answer: there is no later occurrence on
		// an open orbit.
		double t = -1.0;
		CHECK_TRUE("nodeTimeAtTrue returns false when the only occurrence is in the past",
		           !nodeTimeAtTrue(&o_hyp, 0.0, 1000.0, &t));
	}

	printf("\n-- node: nodeTimeAtTrue succeeds on an open orbit when the occurrence "
	       "is still ahead of 'after' --\n");
	{
		// The success path the false-return test above doesn't cover: a true anomaly
		// inside the asymptotes, with 'after' early enough that the single occurrence
		// an open orbit ever has of it is still in the future.
		const Orbit o_hyp2 = { .mu = MU, .a = -1.0e7, .e = 1.5, .argp = 0.0, .t0 = 0.0, .dir = 1 };
		const double nu_inf = orbitTrueAnomalyInfinity(&o_hyp2);
		const double nu_target = 0.5 * nu_inf; // well inside the asymptotes

		double t = -1.0;
		CHECK_TRUE("nodeTimeAtTrue succeeds when the one occurrence is still ahead of 'after'",
		           nodeTimeAtTrue(&o_hyp2, nu_target, -1.0e6, &t));
		CHECK_TRUE("the returned time is at or after 'after'", t >= -1.0e6);

		const double nu_actual = orbitTrueAnomalyAt(&o_hyp2, t);
		CHECK_NEAR_D("open orbit is actually at the requested true anomaly at that time",
		             wrapPi(nu_actual - nu_target), 0.0, 1e-9);
	}

	printf("\n-- node: nodeDeltaV / nodeTimeUntil --\n");
	{
		ManoeuvreNode n;
		nodeClear(&n);
		CHECK_NEAR_D("nodeDeltaV is 0 for an inactive node", nodeDeltaV(&n), 0.0, 0.0);
		CHECK_NEAR_D("nodeTimeUntil is 0 for an inactive node", nodeTimeUntil(&n, 40.0), 0.0, 0.0);

		nodePlace(&n, 100.0);
		n.dv_pro = 3.0;
		n.dv_norm = 4.0;
		CHECK_NEAR_D("nodeDeltaV is the 3-4-5 magnitude", nodeDeltaV(&n), 5.0, 1e-12);
		CHECK_NEAR_D("nodeTimeUntil is positive before the burn", nodeTimeUntil(&n, 40.0), 60.0, 1e-12);
		CHECK_NEAR_D("nodeTimeUntil goes negative after the burn time has passed",
		             nodeTimeUntil(&n, 150.0), -50.0, 1e-12);
	}

	printf("\n-- node: nodeAdjust clamps magnitude, preserves direction --\n");
	{
		ManoeuvreNode n;
		nodeClear(&n);
		nodePlace(&n, 0.0);

		nodeAdjust(&n, 300.0, 400.0, 100.0); // magnitude 500, well past the 100 cap

		CHECK_NEAR_D("clamped magnitude equals max_dv exactly",
		             hypot(n.dv_pro, n.dv_norm), 100.0, 1e-9);
		CHECK_NEAR_D("clamped direction (dv_pro/dv_norm ratio) is unchanged",
		             n.dv_pro / n.dv_norm, 300.0 / 400.0, 1e-9);
	}

	printf("\n-- node: degenerate guards --\n");
	{
		ManoeuvreNode n;
		nodeClear(&n); // inactive

		Orbit out = { .mu = 1.0, .a = 12345.0, .e = 6.0, .argp = 7.0, .t0 = 8.0, .dir = -1 };
		const Orbit sentinel = out;

		CHECK_TRUE("nodeResultOrbit fails on an inactive node",
		           !nodeResultOrbit(&o_circ, &n, &out));
		CHECK_TRUE("nodeResultOrbit left *out untouched on failure",
		           out.a == sentinel.a && out.e == sentinel.e &&
		           out.argp == sentinel.argp && out.t0 == sentinel.t0 &&
		           out.dir == sentinel.dir);
	}
}
