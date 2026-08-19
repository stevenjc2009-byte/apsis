// APSIS host tests — the first-flight tutorial (Phase 10.7).
//
// The tutorial has no numbers worth checking; what it has is ORDER and TIMING, and both
// are the kind of thing that works in the author's head and not on the device. So the
// cases here are mostly NEGATIVE ones: the step that must NOT advance because the dwell
// has not expired, the step that must NOT advance because the player satisfied a
// different step's condition, and the finished tutorial that must NOT come back.
//
// dt is 1/60 everywhere because that is the frame this game runs at, and a dwell measured
// in whole seconds while the code counts in frames is exactly the kind of mismatch a test
// written in convenient round numbers would step straight over.

#include "sim/tutorial.h"

#include "test.h"

#define DT (1.0f / 60.0f)

// Nothing pressed, on the pad, engine off. Every case starts from this and changes the
// one field it is about, so a case's diff from silence IS the case.
static TutorialInput idle(void)
{
	TutorialInput in = { 0 };
	in.throttle   = 0.0f;
	in.altitude   = 0.0f;
	in.steered    = false;
	in.staged     = false;
	in.zoomed_out = false;
	return in;
}

// Run `secs` of frames with the same input, returning how many times the step changed.
static int run(Tutorial *t, const TutorialInput *in, float secs)
{
	int changes = 0;
	const int frames = (int)(secs / DT + 0.5f);
	for (int i = 0; i < frames; i++) {
		if (tutorialUpdate(t, in, DT))
			changes++;
	}
	return changes;
}

void test_tutorial(void)
{
	printf("\n-- sim/tutorial (10.7) --\n");

	// -- the opening state ---------------------------------------------------------
	{
		Tutorial t;
		tutorialReset(&t);
		CHECK_EQ_INT("reset starts at the throttle step", (int)t.step, (int)TUT_THROTTLE);
		CHECK_TRUE("reset is not done", !tutorialDone(&t));
		CHECK_TRUE("reset has a line to show", tutorialText(&t) != NULL);

		// Ten seconds of a player doing nothing at all. The tutorial must sit there.
		TutorialInput in = idle();
		CHECK_EQ_INT("idle for 10 s advances nothing", run(&t, &in, 10.0f), 0);
		CHECK_EQ_INT("  and is still on step one", (int)t.step, (int)TUT_THROTTLE);
	}

	// -- the dwell ------------------------------------------------------------------
	//
	// This is the case the whole `shown` field exists for. The condition is true from the
	// very first frame, so without a dwell the step would clear in one frame and the
	// player would never read it.
	{
		Tutorial t;
		tutorialReset(&t);
		TutorialInput in = idle();
		in.throttle = 1.0f;

		// Just under the dwell. TUT_MIN_SHOW_S is 0.75 s = 45 frames; 44 frames is
		// 0.7333 s, still short.
		CHECK_EQ_INT("throttle held for 44 frames does not advance", run(&t, &in, 44 * DT), 0);
		CHECK_EQ_INT("  still on the throttle step", (int)t.step, (int)TUT_THROTTLE);

		// The 45th frame lands ON the boundary in exact arithmetic and does NOT advance,
		// which is measured rather than assumed: 45 additions of the float 1/60 sum to
		// 0.74999994, not 0.75, so `shown < TUT_MIN_SHOW_S` is still true. The test was
		// written asserting the opposite and the suite said so.
		//
		// Left as it is rather than "fixed", because being one frame — 17 ms — late to
		// change a line of tutorial text is not a defect, and the alternatives (an epsilon
		// on the comparison, or counting frames instead of seconds) both add a moving part
		// to buy nothing a player could perceive. What matters is the property below: the
		// step does not advance early, and it does advance.
		CHECK_TRUE("the 45th frame is still inside the dwell", !tutorialUpdate(&t, &in, DT));
		CHECK_EQ_INT("  still on the throttle step", (int)t.step, (int)TUT_THROTTLE);

		CHECK_TRUE("the 46th advances it", tutorialUpdate(&t, &in, DT));
		CHECK_EQ_INT("  now on the lift-off step", (int)t.step, (int)TUT_LIFTOFF);
		CHECK_NEAR_F("  and the dwell clock restarted", t.shown, 0.0f, 1e-6f);
	}

	// -- a light touch on the throttle is not "throttle up" -------------------------
	{
		Tutorial t;
		tutorialReset(&t);
		TutorialInput in = idle();
		in.throttle = TUT_THROTTLE_MIN * 0.5f;
		CHECK_EQ_INT("half the threshold, 5 s, no advance", run(&t, &in, 5.0f), 0);

		in.throttle = TUT_THROTTLE_MIN;
		CHECK_TRUE("exactly the threshold advances", tutorialUpdate(&t, &in, DT));
	}

	// -- steps cannot be satisfied out of order -------------------------------------
	//
	// The player mashes A, waggles the D-pad and pulls the zoom out, all while still on
	// step one. None of it counts. This is the ordering decision in tutorial.h, and it is
	// the one a future change is most likely to break by accident.
	{
		Tutorial t;
		tutorialReset(&t);
		TutorialInput in = idle();
		in.staged     = true;
		in.steered    = true;
		in.zoomed_out = true;
		in.altitude   = 400000.0f;   // in orbit, even
		CHECK_EQ_INT("every LATER condition true for 5 s advances nothing",
		             run(&t, &in, 5.0f), 0);
		CHECK_EQ_INT("  still waiting for the throttle", (int)t.step, (int)TUT_THROTTLE);
	}

	// -- the whole sequence, in order ----------------------------------------------
	{
		Tutorial t;
		tutorialReset(&t);

		TutorialInput in = idle();
		in.throttle = 0.8f;
		CHECK_EQ_INT("1 s of throttle clears step one", run(&t, &in, 1.0f), 1);
		CHECK_EQ_INT("  -> lift-off", (int)t.step, (int)TUT_LIFTOFF);

		// Below the lift-off altitude the step holds, however long the burn runs.
		in.altitude = TUT_LIFTOFF_ALT_M - 1.0f;
		CHECK_EQ_INT("99 m does not count as lift-off", run(&t, &in, 5.0f), 0);

		in.altitude = TUT_LIFTOFF_ALT_M;
		CHECK_EQ_INT("100 m does", run(&t, &in, 1.0f), 1);
		CHECK_EQ_INT("  -> steer", (int)t.step, (int)TUT_STEER);

		// The steer step waits for a real press, not for altitude.
		in.altitude = 5000.0f;
		CHECK_EQ_INT("climbing alone does not clear the steer step", run(&t, &in, 5.0f), 0);

		in.steered = true;
		CHECK_EQ_INT("a press does", run(&t, &in, 1.0f), 1);
		CHECK_EQ_INT("  -> stage", (int)t.step, (int)TUT_STAGE);

		in.steered = false;
		in.staged  = true;
		CHECK_EQ_INT("staging clears the stage step", run(&t, &in, 1.0f), 1);
		CHECK_EQ_INT("  -> zoom", (int)t.step, (int)TUT_ZOOM);

		in.staged     = false;
		in.zoomed_out = true;
		CHECK_EQ_INT("zooming out clears the last step", run(&t, &in, 1.0f), 1);
		CHECK_TRUE("  and the tutorial is done", tutorialDone(&t));
		CHECK_TRUE("  with nothing left to show", tutorialText(&t) == NULL);
	}

	// -- done is final ---------------------------------------------------------------
	{
		Tutorial t;
		tutorialSkip(&t);
		CHECK_TRUE("skip finishes it immediately", tutorialDone(&t));
		CHECK_TRUE("skip leaves nothing to show", tutorialText(&t) == NULL);

		TutorialInput in = idle();
		in.throttle   = 1.0f;
		in.altitude   = 100000.0f;
		in.steered    = true;
		in.staged     = true;
		in.zoomed_out = true;
		CHECK_EQ_INT("a finished tutorial never fires again", run(&t, &in, 30.0f), 0);
		CHECK_EQ_INT("  and stays at DONE", (int)t.step, (int)TUT_DONE);
	}

	// -- every step has a line, and only DONE does not ------------------------------
	//
	// A missing string here would be a NULL dereference in world.c on exactly one step,
	// which is the sort of thing that reaches a handheld because it needs four minutes of
	// flying to reproduce.
	{
		Tutorial t;
		for (int s = 0; s < TUT_DONE; s++) {
			t.step  = (TutorialStep)s;
			t.shown = 0.0f;
			CHECK_TRUE("step has a line", tutorialText(&t) != NULL);
		}
		t.step = TUT_DONE;
		CHECK_TRUE("DONE has no line", tutorialText(&t) == NULL);
	}
}
