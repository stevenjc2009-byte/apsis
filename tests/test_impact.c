// APSIS — P17. The impact speed gate: bump, break, destroy.
//
// This is the module that answers steve's "if it's just a little bump, don't explode them.
// But if I'm actually crashing into it, then, yes, explode the vehicle." Everything here is
// a boundary test, because a threshold module has nothing else worth testing: the interesting
// behaviour of `impactVerdict` is entirely in what it does AT 4.0, AT 12.0 and AT 45.0, and a
// suite that only checked 2, 8 and 30 would pass against an implementation with all three
// comparisons the wrong way round by one.
//
// The expected values are written as literals rather than as the IMPACT_* macros wherever the
// macro is the thing under test. Writing CHECK_EQ_INT(..., impactVerdict(IMPACT_BUMP_MPS), ...)
// against a bound derived from the same macro is a test that agrees with itself; the point of
// the numbers below is that changing a threshold in the header must turn this file red.

#include "sim/impact.h"
#include "test.h"

#include <math.h>

void test_impact(void);

void test_impact(void)
{
	printf("\n-- impact speed gate, P17 --\n");

	// ---- the thresholds are the ones the header promises ------------------------------
	//
	// Pinned as literals. If someone retunes the gate these three go red first and say so
	// in one line, instead of the retune silently invalidating every expectation below.
	CHECK_NEAR_F("bump threshold is 4 m/s",     IMPACT_BUMP_MPS,     4.0f,  0.0f);
	CHECK_NEAR_F("destroy threshold is 12 m/s", IMPACT_DESTROY_MPS, 12.0f, 0.0f);
	CHECK_NEAR_F("full severity at 45 m/s",     IMPACT_FULL_MPS,    45.0f, 0.0f);

	// ---- NOTHING happens below the bump threshold --------------------------------------
	//
	// The whole first half of steve's sentence. A craft setting down, a leg compressing, a
	// booster nudging the pad: none of it is a crash and none of it may produce a verdict.
	CHECK_EQ_INT("a dead-still frame is nothing",      impactVerdict(0.0f),  IMPACT_NONE);
	CHECK_EQ_INT("a 1 m/s touchdown is nothing",       impactVerdict(1.0f),  IMPACT_NONE);
	CHECK_EQ_INT("a 3.9 m/s set-down is nothing",      impactVerdict(3.9f),  IMPACT_NONE);
	CHECK_EQ_INT("4.0 m/s exactly is still nothing",   impactVerdict(4.0f),  IMPACT_NONE);

	// ---- between the two: the OLD behaviour, deliberately kept -------------------------
	//
	// 5.3's join-shedding is still the right answer for a hard-but-survivable arrival, and
	// this band is where it keeps happening. A gate that jumped straight from NONE to
	// DESTROY would have thrown away the heavy landing, which steve did not ask for.
	CHECK_EQ_INT("4.1 m/s is a break, not a bang",     impactVerdict(4.1f),  IMPACT_BREAK);
	CHECK_EQ_INT("8 m/s is a break",                   impactVerdict(8.0f),  IMPACT_BREAK);
	CHECK_EQ_INT("11.9 m/s is still a break",          impactVerdict(11.9f), IMPACT_BREAK);

	// ---- and at the top, the fireball ---------------------------------------------------
	CHECK_EQ_INT("12.0 m/s exactly destroys",          impactVerdict(12.0f), IMPACT_DESTROY);
	CHECK_EQ_INT("30 m/s destroys",                    impactVerdict(30.0f), IMPACT_DESTROY);
	CHECK_EQ_INT("200 m/s destroys",                   impactVerdict(200.0f), IMPACT_DESTROY);

	// ---- impactDestroys agrees with impactVerdict, at the boundary ----------------------
	//
	// Two entry points onto one decision is two chances to get the comparison wrong. The
	// caller in scene/world.c uses the bool one and never sees the enum, so a bool that
	// disagreed by one comparison would be invisible everywhere except here.
	CHECK_TRUE("11.999 does not destroy", !impactDestroys(11.999f));
	CHECK_TRUE("12.0 destroys",            impactDestroys(12.0f));
	CHECK_TRUE("0 does not destroy",      !impactDestroys(0.0f));

	// ---- severity ------------------------------------------------------------------------
	//
	// Zero below the destroy threshold (there is no fireball to size), zero AT it, and one
	// from IMPACT_FULL_MPS upward. The midpoint is checked by hand: halfway between 12 and 45
	// is 28.5, and a severity that was not linear in dv would miss it while still hitting
	// both ends, which is exactly the bug a two-point test cannot see.
	CHECK_NEAR_F("severity below the gate is zero",  impactSeverity(5.0f),   0.0f, 0.0f);
	CHECK_NEAR_F("severity at the gate is zero",     impactSeverity(12.0f),  0.0f, 0.0f);
	CHECK_NEAR_F("severity is linear at the midpoint",
	             impactSeverity(28.5f), 0.5f, 0.001f);
	CHECK_NEAR_F("severity saturates at 45",         impactSeverity(45.0f),  1.0f, 0.0f);
	CHECK_NEAR_F("severity stays saturated above it",
	             impactSeverity(9000.0f), 1.0f, 0.0f);

	// Monotone across the whole live range, sampled. A severity that wobbled would give a
	// harder crash a smaller fireball, and nothing above would catch it.
	{
		int   monotone = 1;
		float prev     = -1.0f;
		for (float dv = 0.0f; dv <= 60.0f; dv += 0.25f) {
			const float s = impactSeverity(dv);
			if (s < prev)
				monotone = 0;
			prev = s;
		}
		CHECK_TRUE("severity never decreases as the hit gets harder", monotone);
	}

	// ---- NaN and negatives cannot produce a fireball ---------------------------------------
	//
	// dv arrives from a Box2D-derived subtraction. A NaN there must not become an explosion:
	// every comparison in the module is written so that NaN falls to the safe answer, and this
	// is the check that would go red if one of them were ever flipped to the natural-reading
	// form (dv <= X) that NaN passes.
	CHECK_EQ_INT("a negative dv is nothing", impactVerdict(-5.0f), IMPACT_NONE);
	CHECK_EQ_INT("a NaN dv is nothing",      impactVerdict((float)NAN), IMPACT_NONE);
	CHECK_TRUE("a NaN dv does not destroy", !impactDestroys((float)NAN));
	CHECK_NEAR_F("a NaN dv has no severity", impactSeverity((float)NAN), 0.0f, 0.0f);
}
