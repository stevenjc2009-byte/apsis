// APSIS host tests — landing detection and surface persistence (Phase 8.3).
//
// Two separable things, failing in completely different ways.
//
// THE POLICY (`landingUpdate`) is a latch with a timer, so its bugs are not wrong answers
// on obvious inputs — a broken version happily reports "landed" for a rocket sitting still
// on the pad AND for one three metres up mid-bounce. The cases below are therefore written
// around the two things that actually distinguish those: the DWELL (does a condition that
// holds for less than `dwell` seconds latch? does an interruption reset it, or merely pause
// it?) and the ASYMMETRY (once landed, do the frozen measurements still get a vote?).
//
// THE FIX (`surfaceFixCapture` / `surfaceFixEval`) has one claim: a parked craft is put back
// EXACTLY where it stopped, no matter how much time passed. That is a round trip, and the
// tolerances are tight for the same reason rails' are — the failure being guarded is a
// mangled conversion, which is wrong by kilometres and not by millimetres. The stronger
// test is the one that round-trips a full circle of angles, because an atan2/cos/sin pair
// with a sign or a swap in it is exact at 0 and at pi/2 and wrong everywhere else.
//
// The planet is the one scene/world.c flies over: R = 318,550 m, so the radii below are
// real numbers a reader can check against the HUD.

#include "sim/landing.h"

#include <math.h>

#include "test.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define PLANET_R 318550.0

// The policy scene/world.c uses. Kept here as literals rather than included from world.c,
// which is device-only — if the two ever drift apart these tests stop describing the game,
// so world.c's LANDING_POLICY names this file in a comment.
static const LandingPolicy POL = {
	.touch_clear = 0.50f,
	.land_speed  = 0.50f,
	.land_spin   = 0.10f,
	.dwell       = 0.50f,
};

#define DT (1.0f / 60.0f)

// Feed `n` frames of one steady condition and return the last event seen.
static LandingEvent run(LandingState *ls, int n,
                        float clear, float speed, float spin, bool cmd)
{
	LandingEvent last = LANDING_NONE;
	for (int i = 0; i < n; i++) {
		const LandingEvent e = landingUpdate(&POL, ls, clear, speed, spin, cmd, DT);
		if (e != LANDING_NONE)
			last = e;
	}
	return last;
}

static void test_policy(void)
{
	// --- the happy path, and the dwell that gates it -----------------------------
	{
		LandingState ls = { 0 };

		// 29 frames is 0.4833 s — under the 0.50 s dwell. Nothing may latch yet.
		CHECK_EQ_INT("29 quiet frames do not land",
		             (int)run(&ls, 29, 0.0f, 0.0f, 0.0f, false), (int)LANDING_NONE);
		CHECK_TRUE("still airborne after 29", !ls.landed);

		// The 30th crosses it.
		CHECK_EQ_INT("the 30th quiet frame lands",
		             (int)landingUpdate(&POL, &ls, 0.0f, 0.0f, 0.0f, false, DT),
		             (int)LANDING_TOUCHDOWN);
		CHECK_TRUE("landed", ls.landed);

		// And it is ONE event, not one per frame — a caller counting touchdowns must not
		// see sixty of them a second.
		CHECK_EQ_INT("no second touchdown",
		             (int)run(&ls, 120, 0.0f, 0.0f, 0.0f, false), (int)LANDING_NONE);
		CHECK_TRUE("still landed", ls.landed);
	}

	// --- each condition alone must be able to veto ------------------------------
	{
		LandingState ls = { 0 };
		CHECK_EQ_INT("too high never lands",
		             (int)run(&ls, 600, POL.touch_clear + 0.01f, 0.0f, 0.0f, false),
		             (int)LANDING_NONE);
	}
	{
		LandingState ls = { 0 };
		CHECK_EQ_INT("too fast never lands",
		             (int)run(&ls, 600, 0.0f, POL.land_speed + 0.01f, 0.0f, false),
		             (int)LANDING_NONE);
	}
	{
		LandingState ls = { 0 };
		CHECK_EQ_INT("spinning never lands",
		             (int)run(&ls, 600, 0.0f, 0.0f, POL.land_spin + 0.01f, false),
		             (int)LANDING_NONE);
	}
	{
		LandingState ls = { 0 };
		CHECK_EQ_INT("hovering under command never lands",
		             (int)run(&ls, 600, 0.0f, 0.0f, 0.0f, true), (int)LANDING_NONE);
	}

	// --- the boundaries are inclusive, and that is deliberate --------------------
	{
		LandingState ls = { 0 };
		CHECK_EQ_INT("exactly at every threshold still lands",
		             (int)run(&ls, 31, POL.touch_clear, POL.land_speed, POL.land_spin, false),
		             (int)LANDING_TOUCHDOWN);
	}

	// --- interpenetrating and reversed signs count as touching ------------------
	{
		LandingState ls = { 0 };
		CHECK_EQ_INT("sunk into the ground lands",
		             (int)run(&ls, 31, -2.0f, 0.0f, 0.0f, false), (int)LANDING_TOUCHDOWN);
	}
	{
		LandingState ls = { 0 };
		CHECK_EQ_INT("negative speed and spin are magnitudes",
		             (int)run(&ls, 31, 0.0f, -0.4f, -0.09f, false), (int)LANDING_TOUCHDOWN);
	}
	{
		LandingState ls = { 0 };
		CHECK_EQ_INT("negative speed over the limit still vetoes",
		             (int)run(&ls, 600, 0.0f, -0.9f, 0.0f, false), (int)LANDING_NONE);
	}

	// --- THE BOUNCE. This is the case the whole dwell exists for. ---------------
	//
	// A rocket touching down at 4 m/s bounces: quiet at the bottom of each hop, moving at
	// the top. Twenty hops of 20 quiet frames each is 400 quiet frames in total and 6.67 s
	// of wall time, and NONE of it may land, because the dwell counts CONTINUOUS time.
	// A version that accumulates instead of resetting lands on hop two.
	{
		LandingState ls = { 0 };
		for (int hop = 0; hop < 20; hop++) {
			run(&ls, 20, 0.0f, 0.0f, 0.0f, false);      // on the ground, momentarily still
			run(&ls,  8, 3.0f, 4.0f, 0.0f, false);      // back in the air
		}
		CHECK_TRUE("twenty bounces do not land", !ls.landed);

		// And the very next continuous half-second does.
		CHECK_EQ_INT("the hop that finally settles lands",
		             (int)run(&ls, 31, 0.0f, 0.0f, 0.0f, false), (int)LANDING_TOUCHDOWN);
	}

	// --- one interrupting frame is enough to reset ------------------------------
	{
		LandingState ls = { 0 };
		run(&ls, 29, 0.0f, 0.0f, 0.0f, false);          // 0.4833 s banked
		run(&ls,  1, 0.0f, 9.0f, 0.0f, false);          // one frame moving
		CHECK_NEAR_F("one bad frame zeroes the dwell", ls.dwell, 0.0f, 1e-9f);
		CHECK_EQ_INT("and the next 29 do not land",
		             (int)run(&ls, 29, 0.0f, 0.0f, 0.0f, false), (int)LANDING_NONE);
	}

	// --- LIFT-OFF is commanded, and ONLY commanded ------------------------------
	{
		LandingState ls = { 0 };
		run(&ls, 31, 0.0f, 0.0f, 0.0f, false);
		CHECK_TRUE("landed before the release tests", ls.landed);

		// Frozen readings from a body that is not being stepped. If any of these could
		// unpark the craft, a parked rocket on a slope would launch itself.
		CHECK_EQ_INT("a frozen high clearance does not lift off",
		             (int)run(&ls, 600, 5000.0f, 0.0f, 0.0f, false), (int)LANDING_NONE);
		CHECK_EQ_INT("a frozen speed does not lift off",
		             (int)run(&ls, 600, 0.0f, 800.0f, 0.0f, false), (int)LANDING_NONE);
		CHECK_EQ_INT("a frozen spin does not lift off",
		             (int)run(&ls, 600, 0.0f, 0.0f, 40.0f, false), (int)LANDING_NONE);
		CHECK_TRUE("still landed after all three", ls.landed);

		// The throttle does, on the very first frame — the player pressing a button and
		// nothing happening is the worst outcome here, same as rails.
		CHECK_EQ_INT("command lifts off immediately",
		             (int)landingUpdate(&POL, &ls, 0.0f, 0.0f, 0.0f, true, DT),
		             (int)LANDING_LIFTOFF);
		CHECK_TRUE("airborne", !ls.landed);
		CHECK_NEAR_F("dwell cleared on lift-off", ls.dwell, 0.0f, 1e-9f);

		// And exactly one lift-off, not one per frame.
		CHECK_EQ_INT("no second lift-off",
		             (int)run(&ls, 120, 0.0f, 0.0f, 0.0f, true), (int)LANDING_NONE);
	}

	// --- a craft that lands, lifts off and lands again ---------------------------
	{
		LandingState ls = { 0 };
		int downs = 0, ups = 0;
		for (int cycle = 0; cycle < 3; cycle++) {
			if (run(&ls, 40, 0.0f, 0.0f, 0.0f, false) == LANDING_TOUCHDOWN) downs++;
			if (run(&ls, 40, 0.0f, 0.0f, 0.0f, true)  == LANDING_LIFTOFF)   ups++;
		}
		CHECK_EQ_INT("three touchdowns", downs, 3);
		CHECK_EQ_INT("three lift-offs", ups, 3);
	}

	// --- dt is honoured, not assumed ---------------------------------------------
	//
	// A single frame carrying the whole dwell must land in one call. This is what would
	// break if the implementation counted FRAMES and called the field seconds.
	{
		LandingState ls = { 0 };
		CHECK_EQ_INT("one long frame satisfies the dwell",
		             (int)landingUpdate(&POL, &ls, 0.0f, 0.0f, 0.0f, false, 0.5f),
		             (int)LANDING_TOUCHDOWN);
	}
	{
		LandingState ls = { 0 };
		int frames = 0;
		while (!ls.landed && frames < 1000) {
			landingUpdate(&POL, &ls, 0.0f, 0.0f, 0.0f, false, 0.01f);
			frames++;
		}
		// The claim is about SECONDS, so it is asserted in seconds: the craft lands after
		// at least the dwell and at most one frame more. A version counting FRAMES rather
		// than seconds lands at 0.30 s here (30 frames, the count a 1/60 s frame needs) and
		// fails the lower bound; a version ignoring the dwell lands at 0.01 s.
		//
		// Not asserted as `frames == 50`, and the reason is measured rather than assumed:
		// 0.01f is really 0.00999999977648258, so fifty of them accumulate to 0.49999999
		// and the fiftieth frame is genuinely still short of half a second. Pinning the
		// count would be pinning a float rounding artefact and calling it a policy.
		const float elapsed = (float)frames * 0.01f;
		TEST_LOG("landing dwell: 0.50 s satisfied after %d frames of 0.01 s", frames);
		CHECK_TRUE("hundredth-second frames land at the dwell, not before",
		           elapsed >= POL.dwell - 1e-6f);
		CHECK_TRUE("and not more than one frame after it",
		           elapsed <= POL.dwell + 0.01f + 1e-6f);
	}
}

static void test_fix(void)
{
	// --- the round trip, on the pad ----------------------------------------------
	{
		const wvec2 com = wv(0.0, PLANET_R + 12.5);

		SurfaceFix fx;
		surfaceFixCapture(&fx, com, 0.25f);

		wvec2 back, v;
		float rot;
		surfaceFixEval(&fx, &back, &v, &rot);

		CHECK_NEAR_D("pad radius round-trips", wvLen(back), wvLen(com), 1e-6);
		CHECK_NEAR_D("pad position round-trips", wvDist(back, com), 0.0, 1e-6);
		CHECK_NEAR_F("rotation round-trips", rot, 0.25f, 1e-7f);
		CHECK_NEAR_D("a parked craft is not moving", wvLen(v), 0.0, 0.0);
	}

	// --- a full circle. A sign error or an x/y swap survives the pad case above. --
	{
		double worst_pos = 0.0;
		for (int i = 0; i < 360; i++) {
			const double a = (double)i * M_PI / 180.0;
			const double r = PLANET_R + 1000.0 + (double)i;
			const wvec2  com = wv(r * cos(a), r * sin(a));

			SurfaceFix fx;
			surfaceFixCapture(&fx, com, (float)i);

			wvec2 back;
			surfaceFixEval(&fx, &back, NULL, NULL);

			const double d = wvDist(back, com);
			if (d > worst_pos)
				worst_pos = d;
		}
		TEST_LOG("surface fix: worst round-trip over 360 bearings %.3e m", worst_pos);
		CHECK_TRUE("every bearing round-trips under a micrometre", worst_pos < 1e-6);
	}

	// --- TIME DOES NOT MOVE IT. This is the whole point of storing a fix at all. --
	//
	// There is no `t` in surfaceFixEval and there is deliberately no way to pass one, so
	// this test is asserting an API shape as much as a value: 100,000 evaluations of the
	// same fix — one per frame for half an hour, or one warped frame per 1,667 s for four
	// months — are bit-identical, because nothing accumulates.
	{
		const wvec2 com = wv(PLANET_R * 0.6, PLANET_R * 0.8);
		SurfaceFix fx;
		surfaceFixCapture(&fx, com, 1.5f);

		wvec2 first;
		surfaceFixEval(&fx, &first, NULL, NULL);

		double worst = 0.0;
		for (int i = 0; i < 100000; i++) {
			wvec2 now;
			surfaceFixEval(&fx, &now, NULL, NULL);
			const double d = wvDist(now, first);
			if (d > worst)
				worst = d;
		}
		CHECK_NEAR_D("100,000 evaluations do not drift by anything at all", worst, 0.0, 0.0);
	}

	// --- degenerate input has a defined answer, not a NaN ------------------------
	{
		SurfaceFix fx;
		surfaceFixCapture(&fx, wv(0.0, 0.0), 0.0f);

		wvec2 back;
		surfaceFixEval(&fx, &back, NULL, NULL);

		CHECK_TRUE("a zero COM gives a real angle", fx.angle == fx.angle);
		CHECK_NEAR_D("and a zero radius", fx.radius, 0.0, 0.0);
		CHECK_TRUE("and no NaN comes back", back.x == back.x && back.y == back.y);
	}
}

void test_landing(void)
{
	test_policy();
	test_fix();
}
