// APSIS host tests — the rails transition (Phase 6.1, C14).
//
// Two separable things are graded here and they fail in completely different ways.
//
// THE POLICY (`railsWanted`) is a hysteresis, so its bugs are not wrong answers, they are
// wrong answers ONLY at the boundary: a version with the two thresholds collapsed onto each
// other passes every test that samples a round number of kilometres and then chatters sixty
// times a second in the one place a real craft actually sits. Every case below is written
// relative to the boundary — `H`, `H + m`, `H - m`, and the exact points themselves —
// because that is the only region where the code is doing anything at all.
//
// THE TRANSITION (`railsCapture` / `railsEval`) has one claim to prove, and it is PLAN.md's
// stated verify for 6.1: NO POSITION OR VELOCITY DISCONTINUITY. That is a round trip —
// capture a state vector, evaluate at the same instant, and get it back. The tolerances are
// deliberately tight (millimetres, micrometres per second) because the failure mode this is
// guarding is not noise, it is a mangled conversion, and a mangled conversion is wrong by
// kilometres, not by millimetres.
//
// The planet is the one scene/world.c flies over: R = 318,550 m and mu = 9.81 * R^2, which
// makes a circular orbit at the surface 1768 m/s. Every altitude and speed below is a real
// number for that planet, so a reader can sanity-check them against the HUD.

#include "sim/rails.h"

#include <math.h>

#include "test.h"

#define PLANET_R 318550.0
#define PLANET_MU (9.81 * PLANET_R * PLANET_R)
#define ATMO_H 50000.0
#define MARGIN 500.0

void test_rails(void)
{
	printf("\n-- sim/rails (6.1) --\n");

	const RailsPolicy pol = { .atmo_top = ATMO_H, .margin = MARGIN };

	// -- the policy: thrust overrides everything ------------------------------------
	//
	// First, because it is the rule that is unconditional. A craft burning at 400 km is
	// still off rails; a craft burning on the pad is still off rails. There is no altitude
	// at which `thrusting` loses.
	{
		CHECK_TRUE("thrusting on the pad is not on rails",
		           !railsWanted(&pol, false, 0.0, true));
		CHECK_TRUE("thrusting at 400 km is not on rails",
		           !railsWanted(&pol, false, 400000.0, true));
		CHECK_TRUE("thrusting DROPS a craft already on rails",
		           !railsWanted(&pol, true, 400000.0, true));
		CHECK_TRUE("thrusting drops it even far above the band",
		           !railsWanted(&pol, true, 1.0e7, true));
	}

	// -- the policy: capture, coasting upward ---------------------------------------
	//
	// Coming from below, the craft must clear atmo_top by the whole margin. The case that
	// matters is `exactly at atmo_top`: a naive `alt > atmo_top` captures there, and then
	// the release test on the very next frame is `alt < atmo_top` — one metre of descent
	// and it is rebuilding a Box2D body every frame.
	{
		CHECK_TRUE("coasting at 0 m does not capture",
		           !railsWanted(&pol, false, 0.0, false));
		CHECK_TRUE("coasting at 49,000 m does not capture",
		           !railsWanted(&pol, false, ATMO_H - 1000.0, false));
		CHECK_TRUE("coasting EXACTLY at atmo_top does not capture",
		           !railsWanted(&pol, false, ATMO_H, false));
		CHECK_TRUE("coasting exactly at atmo_top + margin does not capture",
		           !railsWanted(&pol, false, ATMO_H + MARGIN, false));
		CHECK_TRUE("one metre past the band captures",
		           railsWanted(&pol, false, ATMO_H + MARGIN + 1.0, false));
		CHECK_TRUE("well clear of the band captures",
		           railsWanted(&pol, false, 200000.0, false));
	}

	// -- the policy: release, coasting downward -------------------------------------
	//
	// And the mirror image. A craft on rails keeps them until it is a full margin BELOW
	// atmo_top, so the two decisions are 1 km apart in altitude and cannot alternate.
	{
		CHECK_TRUE("on rails at 200 km stays on rails",
		           railsWanted(&pol, true, 200000.0, false));
		CHECK_TRUE("on rails exactly at atmo_top stays on rails",
		           railsWanted(&pol, true, ATMO_H, false));
		CHECK_TRUE("on rails exactly at atmo_top - margin stays on rails",
		           railsWanted(&pol, true, ATMO_H - MARGIN, false));
		CHECK_TRUE("one metre below the band releases",
		           !railsWanted(&pol, true, ATMO_H - MARGIN - 1.0, false));
		CHECK_TRUE("on rails at ground level releases",
		           !railsWanted(&pol, true, 0.0, false));
	}

	// -- the policy: the whole point of the hysteresis -------------------------------
	//
	// The band itself. Every altitude strictly inside it must answer "whatever you already
	// were" — that IS the hysteresis, and a version with margin = 0 fails every line here.
	// Stepped in 50 m so it samples the interior rather than just the two ends.
	{
		int held = 0, flipped = 0;
		for (double a = ATMO_H - MARGIN; a <= ATMO_H + MARGIN; a += 50.0) {
			if (railsWanted(&pol, true, a, false) && !railsWanted(&pol, false, a, false))
				held++;
			else
				flipped++;
		}
		CHECK_EQ_INT("every altitude inside the band keeps the current state", flipped, 0);
		CHECK_TRUE("and the band was actually sampled", held >= 20);
	}

	// -- the transition: the round trip, PLAN.md's verify ---------------------------
	//
	// A craft 100 km up doing 1700 m/s horizontally — a real suborbital state for this
	// planet. Capture it, evaluate at the SAME instant, and the state vector must come
	// back. This is the assertion that says the transition is invisible.
	{
		const double alt = 100000.0;
		const wvec2 r = { PLANET_R + alt, 0.0 };
		const wvec2 v = { 0.0, 1700.0 };
		const double t = 123.75;

		RailsState rs;
		CHECK_TRUE("a real orbital state captures", railsCapture(&rs, r, v, PLANET_MU, t,
		                                                         0.25f, 0.0f));
		CHECK_TRUE("capture turns rails on", rs.on);

		wvec2 r2, v2;
		float rot2 = -1.0f;
		railsEval(&rs, t, &r2, &v2, &rot2);

		CHECK_NEAR_D("round trip: position x", r2.x, r.x, 1.0e-3);
		CHECK_NEAR_D("round trip: position y", r2.y, r.y, 1.0e-3);
		CHECK_NEAR_D("round trip: velocity x", v2.x, v.x, 1.0e-6);
		CHECK_NEAR_D("round trip: velocity y", v2.y, v.y, 1.0e-6);
		CHECK_NEAR_F("round trip: rotation", rot2, 0.25f, 1.0e-6f);
	}

	// -- the transition: the round trip is not a fluke of one state ------------------
	//
	// The same assertion over a spread of real states: straight up, straight down, one
	// retrograde, one eccentric, one on a hyperbola. A conversion that is right only for a
	// circular prograde orbit at zero true anomaly is a conversion that has hard-coded
	// something, and one case cannot see that.
	{
		const struct { const char *what; wvec2 r, v; } cases[] = {
			{ "circular",   { PLANET_R + 200000.0, 0.0 }, { 0.0, 1442.0 } },
			{ "retrograde", { PLANET_R + 200000.0, 0.0 }, { 0.0, -1442.0 } },
			{ "eccentric",  { PLANET_R + 200000.0, 0.0 }, { 0.0, 1900.0 } },
			{ "steep",      { 0.0, PLANET_R + 300000.0 }, { 60.0, 400.0 } },
			{ "falling",    { -(PLANET_R + 80000.0), 0.0 }, { 900.0, -300.0 } },
			{ "hyperbolic", { PLANET_R + 120000.0, 0.0 }, { 0.0, 3000.0 } },
			{ "off axis",   { 210000.0, 260000.0 }, { -1100.0, 900.0 } },
		};
		const double t = 9000.5;

		for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
			RailsState rs;
			CHECK_TRUE(cases[i].what,
			           railsCapture(&rs, cases[i].r, cases[i].v, PLANET_MU, t, 0.0f, 0.0f));

			wvec2 r2, v2;
			railsEval(&rs, t, &r2, &v2, NULL);

			// Relative tolerance: 1 part in 1e9 of the radius is 0.3 mm at this scale, and
			// an absolute millimetre would be asking double arithmetic for more than it
			// has after a state -> elements -> state trip through two transcendentals.
			const double rtol = wvLen(cases[i].r) * 1.0e-9;
			const double vtol = wvLen(cases[i].v) * 1.0e-9;
			CHECK_NEAR_D(cases[i].what, wvDist(r2, cases[i].r), 0.0, rtol);
			CHECK_NEAR_D(cases[i].what, wvDist(v2, cases[i].v), 0.0, vtol);
		}
	}

	// -- the transition: position is continuous THROUGH the transition, not just at it --
	//
	// The round trip above proves the seam. This proves the two sides agree on either side
	// of it: evaluate the rails a small step before and after the capture instant, and the
	// motion must be smooth — the midpoint of the two must sit on the arc, to the accuracy
	// of a second-order chord. A capture that silently reset t0 to zero would pass the
	// round trip at t and be a full orbit out one second later.
	{
		const wvec2 r = { PLANET_R + 150000.0, 0.0 };
		const wvec2 v = { 0.0, 1550.0 };
		const double t = 500.0, h = 0.5;

		RailsState rs;
		CHECK_TRUE("seam case captures", railsCapture(&rs, r, v, PLANET_MU, t, 0.0f, 0.0f));

		wvec2 before, after;
		railsEval(&rs, t - h, &before, NULL, NULL);
		railsEval(&rs, t + h, &after, NULL, NULL);

		// Finite-difference velocity across the capture instant must equal the velocity the
		// craft was captured with. Curvature over one second at this radius is under a
		// millimetre, so 1 mm/s is a real tolerance and not a rounded-up one.
		const wvec2 fd = wvScale(wvSub(after, before), 1.0 / (2.0 * h));
		CHECK_NEAR_D("velocity across the seam: x", fd.x, v.x, 1.0e-3);
		CHECK_NEAR_D("velocity across the seam: y", fd.y, v.y, 1.0e-3);

		// And the craft has actually MOVED — a stub that returned the capture position for
		// every t would pass every assertion above this one.
		CHECK_TRUE("the craft moves on rails", wvDist(before, after) > 1000.0);
	}

	// -- attitude is carried, not frozen --------------------------------------------
	{
		RailsState rs;
		const wvec2 r = { PLANET_R + 90000.0, 0.0 };
		const wvec2 v = { 0.0, 1600.0 };
		CHECK_TRUE("spin case captures", railsCapture(&rs, r, v, PLANET_MU, 10.0, 1.5f, 0.25f));

		float rot = 0.0f;
		railsEval(&rs, 10.0, NULL, NULL, &rot);
		CHECK_NEAR_F("rotation at the capture instant is the capture rotation",
		             rot, 1.5f, 1.0e-6f);

		railsEval(&rs, 14.0, NULL, NULL, &rot);
		CHECK_NEAR_F("rotation four seconds later has advanced by spin*dt",
		             rot, 1.5f + 4.0f * 0.25f, 1.0e-5f);

		// A craft with no residual spin must hold its attitude exactly — not drift by a
		// rounding error that becomes visible after an hour of time warp.
		CHECK_TRUE("zero-spin case captures", railsCapture(&rs, r, v, PLANET_MU, 10.0, -0.75f, 0.0f));
		railsEval(&rs, 100000.0, NULL, NULL, &rot);
		CHECK_NEAR_F("zero spin holds attitude exactly, even 100,000 s later",
		             rot, -0.75f, 0.0f);
	}

	// -- the refusal: a radial state has no conic, and must not be captured ---------
	//
	// The bug this guards is not hypothetical and it is not rare: it is the trajectory the
	// default APSIS ascent flies. Straight up, no horizontal velocity, coasting through the
	// atmosphere top. sim/orbit.c returns `a = -0, e = 1.000001, n = inf` for it and every
	// state vector after that is NaN.
	//
	// Two things are graded. First that the capture REFUSES rather than returning NaN — and
	// note that a naive `if (err > tol) reject` does NOT refuse, because NaN compares false
	// against everything, so this case is specifically able to catch that mistake. Second
	// that `on` is left clear, because scene/world.c reads that flag and would otherwise
	// draw the craft at a NaN position.
	{
		RailsState rs = { .on = true };
		const bool ok = railsCapture(&rs, wv(0.0, PLANET_R + 300000.0), wv(0.0, 400.0),
		                             PLANET_MU, 9000.5, 0.0f, 0.0f);
		CHECK_TRUE("a purely radial state is REFUSED", !ok);
		CHECK_TRUE("  and rails are left off", !rs.on);

		// Straight down is the same degeneracy on the way back.
		CHECK_TRUE("a purely radial DESCENT is refused",
		           !railsCapture(&rs, wv(0.0, PLANET_R + 300000.0), wv(0.0, -400.0),
		                         PLANET_MU, 9000.5, 0.0f, 0.0f));

		// And a state with no velocity at all, which is the same thing with h = 0 for a
		// different reason.
		CHECK_TRUE("a motionless craft is refused",
		           !railsCapture(&rs, wv(0.0, PLANET_R + 300000.0), wv(0.0, 0.0),
		                         PLANET_MU, 9000.5, 0.0f, 0.0f));
	}

	// -- the refusal: the threshold is in the gap, not on the edge of it ------------
	//
	// Sweep the horizontal velocity of a near-vertical coast from 0 up to 200 m/s. Every
	// capture must either be REFUSED or be ACCURATE — there must be no velocity at which it
	// is accepted and wrong, because that is the only outcome the player would ever see.
	//
	// The measured behaviour (scratchpad sweep, same planet and altitude) is a cliff, not a
	// ramp: at vx = 1.0 m/s the round trip is out by 2.5e+5 m and at vx = 1.5 m/s it is out
	// by 2.5e-5 m. The cliff is sim/orbit.c's parabolic-band clamp firing. This loop is what
	// says the refusal lands inside that gap rather than beside it.
	{
		int refused = 0, accepted = 0, accepted_and_wrong = 0;
		const double t = 4242.0;

		for (double vx = 0.0; vx <= 200.0; vx += 0.25) {
			const wvec2 r = { 0.0, PLANET_R + 300000.0 };
			const wvec2 v = { vx, 400.0 };

			RailsState rs;
			if (!railsCapture(&rs, r, v, PLANET_MU, t, 0.0f, 0.0f)) {
				refused++;
				continue;
			}
			accepted++;

			wvec2 r2, v2;
			railsEval(&rs, t, &r2, &v2, NULL);
			// One metre and one metre per second: a hundred times looser than the capture's
			// own threshold, so this is grading "is it in the right population", not
			// re-testing the threshold against itself.
			if (!(wvDist(r2, r) <= 1.0) || !(wvDist(v2, v) <= 1.0))
				accepted_and_wrong++;
		}

		CHECK_EQ_INT("no near-radial state is accepted AND wrong", accepted_and_wrong, 0);
		CHECK_TRUE("the degenerate end of the sweep was refused", refused > 0);
		CHECK_TRUE("and the ordinary end was accepted", accepted > 700);
	}

	// -- degenerate: every output pointer optional, and independently so ------------
	{
		RailsState rs;
		// Nonzero rot and spin: at zero either would still read as zero after ANY
		// (or no) update, which would let a broken rot pass by accident below.
		const bool captured = railsCapture(&rs, wv(PLANET_R + 60000.0, 0.0),
		                                    wv(0.0, 1700.0), PLANET_MU, 0.0, 0.5f, 0.3f);
		CHECK_TRUE("the reference state for this block captures", captured);

		// All-NULL genuinely cannot be made falsifiable by a smarter literal — the
		// one failure mode is a crash, and a crash ends the process before this
		// CHECK_TRUE would ever run (see the module's other NULL smoke tests for the
		// full reasoning). What CAN be checked, and is checked below, is that the
		// outputs are not just individually safe to omit but INDEPENDENT: asking for
		// one alone must equal asking for all three together, not some shortcut value
		// that only comes out right when its neighbours are also requested.
		railsEval(&rs, 1.0, NULL, NULL, NULL);
		CHECK_TRUE("railsEval with no outputs does not crash", true);

		wvec2 r_full, v_full;
		float rot_full;
		railsEval(&rs, 1.0, &r_full, &v_full, &rot_full);

		wvec2 r_only;
		railsEval(&rs, 1.0, &r_only, NULL, NULL);
		CHECK_TRUE("r-only output matches the r from a full call",
		           wvDist(r_only, r_full) <= 1e-9);

		wvec2 v_only;
		railsEval(&rs, 1.0, NULL, &v_only, NULL);
		CHECK_TRUE("v-only output matches the v from a full call",
		           wvDist(v_only, v_full) <= 1e-9);

		float rot_only;
		railsEval(&rs, 1.0, NULL, NULL, &rot_only);
		CHECK_NEAR_F("rot-only output matches the rot from a full call",
		             rot_only, rot_full, 1e-6f);

		// And rot is actually moving, so the check above is not just re-reading a
		// constant that would look the same whether or not `t` was ever used.
		CHECK_TRUE("rot actually advanced from the captured value",
		           fabsf(rot_full - rs.rot) > 0.01f);
	}
}
