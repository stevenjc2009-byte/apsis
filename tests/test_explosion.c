// APSIS — P17. The fireball pool: spawning, ageing, eviction, and what a sample looks like.
//
// The pool is the drawn half of steve's "explode and be destroyed". Nothing here checks that
// it looks good — that is a screenshot's job — but everything here checks the properties the
// draw path relies on and cannot verify for itself:
//
//   * a sample is only ever handed out for a LIVE slot, so the emitter can loop 0..MAX and
//     trust the bool instead of tracking a count of its own;
//   * the pool never REFUSES, because a refusal is a crash with no explosion, which reads on
//     screen as the destruction being broken rather than as a budget being spent;
//   * radius only ever grows and alpha only ever falls, because a fireball that got brighter
//     or smaller halfway through would look like a rendering fault.
//
// The last two are swept rather than spot-checked. A curve is exactly the kind of thing a
// three-point test agrees with while it is quietly non-monotone in between.

#include "sim/explosion.h"
#include "test.h"

#include <math.h>

void test_explosion(void);

// A distinct position per spawn, so the eviction tests can tell the survivors apart by
// something other than their order.
static wvec2 at(double x) { return wv(x, 0.0); }

void test_explosion(void)
{
	printf("\n-- explosion pool, P17 --\n");

	ExplosionPool p;
	explosionInit(&p);

	// ---- a fresh pool is empty and unreadable -------------------------------------------
	CHECK_EQ_INT("a fresh pool has nothing live", explosionLive(&p), 0);
	CHECK_TRUE("slot 0 of an empty pool refuses to sample",
	           !explosionSample(&p, 0, NULL, NULL, NULL, NULL, NULL, NULL));

	// Out-of-range indices refuse rather than reading off the end. The emitter loops to
	// EXPLOSION_MAX, so this is defensive — but the pool is also the thing that would be
	// asked for slot 6 if EXPLOSION_MAX and BOOM_MAX_VERTS ever drifted apart.
	CHECK_TRUE("a negative index refuses",
	           !explosionSample(&p, -1, NULL, NULL, NULL, NULL, NULL, NULL));
	CHECK_TRUE("an index past the end refuses",
	           !explosionSample(&p, EXPLOSION_MAX, NULL, NULL, NULL, NULL, NULL, NULL));

	// ---- one explosion, from spawn to gone ------------------------------------------------
	{
		const int s = explosionSpawn(&p, at(100.0), 0.5f);
		CHECK_TRUE("a spawn into an empty pool succeeds", s >= 0);
		CHECK_EQ_INT("one live after one spawn", explosionLive(&p), 1);

		wvec2 pos;
		float rm, r, g, b, a;
		CHECK_TRUE("a live slot samples",
		           explosionSample(&p, s, &pos, &rm, &r, &g, &b, &a));
		CHECK_NEAR_D("the sample is at the position it was spawned at", pos.x, 100.0, 0.0);

		// At age zero the ball is EXPLOSION_R0 and white-hot and fully solid. Written as
		// literals from the header's own first ramp stop, not read back out of the module.
		CHECK_NEAR_F("a new fireball starts at R0", rm, EXPLOSION_R0, 0.001f);
		CHECK_NEAR_F("a new fireball is white-hot (r)", r, 1.000f, 0.001f);
		CHECK_NEAR_F("a new fireball is white-hot (g)", g, 0.980f, 0.001f);
		CHECK_NEAR_F("a new fireball is white-hot (b)", b, 0.900f, 0.001f);
		CHECK_NEAR_F("a new fireball is opaque", a, 1.0f, 0.0f);

		// Stepping past its life retires it. EXPLOSION_LIFE exactly, in one step: the
		// boundary, because ">= LIFE" and "> LIFE" differ only here and only one of them
		// leaves a sample readable at t = 1.
		explosionStep(&p, EXPLOSION_LIFE);
		CHECK_EQ_INT("a fireball that has run its life is gone", explosionLive(&p), 0);
		CHECK_TRUE("and cannot be sampled any more",
		           !explosionSample(&p, s, NULL, NULL, NULL, NULL, NULL, NULL));
	}

	// ---- a zero or negative step does nothing ----------------------------------------------
	//
	// The caller steps with the frame's dt, and a paused frame is a dt of zero. A pool that
	// aged on a paused frame would put the fireball out while the game was stopped.
	{
		explosionInit(&p);
		explosionSpawn(&p, at(0.0), 1.0f);

		float a0, a1;
		explosionSample(&p, 0, NULL, NULL, NULL, NULL, NULL, &a0);
		explosionStep(&p, 0.0f);
		explosionStep(&p, -1.0f);
		explosionSample(&p, 0, NULL, NULL, NULL, NULL, NULL, &a1);

		CHECK_NEAR_F("a zero/negative step does not age a fireball", a1, a0, 0.0f);
		CHECK_EQ_INT("and does not retire it", explosionLive(&p), 1);
	}

	// ---- the pool fills, and then EVICTS rather than refusing ---------------------------------
	//
	// This is the property the crash path depends on. A refusal here is a crash with no
	// fireball, and on screen that is indistinguishable from the destruction never having
	// fired at all.
	{
		explosionInit(&p);
		for (int i = 0; i < EXPLOSION_MAX; i++) {
			CHECK_TRUE("filling the pool succeeds",
			           explosionSpawn(&p, at((double)i), 0.5f) >= 0);
			// Staggered ages, so "oldest" below is a real ordering and not a tie.
			explosionStep(&p, 0.05f);
		}
		CHECK_EQ_INT("the pool is full", explosionLive(&p), EXPLOSION_MAX);

		// Slot 0 was spawned first and has therefore been stepped the most times: it is the
		// oldest, and it is the one that must be reused.
		const int s = explosionSpawn(&p, at(-999.0), 1.0f);
		CHECK_TRUE("a spawn into a FULL pool still succeeds", s >= 0);
		CHECK_EQ_INT("the oldest slot is the one reused", s, 0);
		CHECK_EQ_INT("the pool is still full, not overfull",
		             explosionLive(&p), EXPLOSION_MAX);

		wvec2 pos;
		float a;
		CHECK_TRUE("the reused slot samples", explosionSample(&p, s, &pos, NULL,
		                                                      NULL, NULL, NULL, &a));
		CHECK_NEAR_D("the reused slot holds the NEW position", pos.x, -999.0, 0.0);
		CHECK_NEAR_F("and starts fresh at full alpha", a, 1.0f, 0.0f);
	}

	// ---- severity is clamped, including NaN ---------------------------------------------------
	//
	// impactSeverity already returns 0..1, but the pool takes the number from a caller and a
	// NaN reaching sqrtf here would put a NaN radius into a vertex and take the quad to the
	// far corner of the screen.
	{
		explosionInit(&p);
		explosionSpawn(&p, at(0.0), (float)NAN);
		float rm_nan;
		explosionSample(&p, 0, NULL, &rm_nan, NULL, NULL, NULL, NULL);
		CHECK_TRUE("a NaN severity does not produce a NaN radius", !isnan(rm_nan));

		explosionInit(&p);
		explosionSpawn(&p, at(0.0), 1.0f);
		float rm_one;
		explosionSample(&p, 0, NULL, &rm_one, NULL, NULL, NULL, NULL);

		explosionInit(&p);
		explosionSpawn(&p, at(0.0), 50.0f);
		float rm_big;
		explosionSample(&p, 0, NULL, &rm_big, NULL, NULL, NULL, NULL);
		CHECK_NEAR_F("severity above 1 is clamped to 1", rm_big, rm_one, 0.0f);
	}

	// ---- a bigger crash gets a bigger fireball -------------------------------------------------
	//
	// The one thing steve asked for that is about the SHAPE of the response rather than its
	// existence: "depending on the speed". Sampled at the same age, so the only variable is
	// severity.
	{
		explosionInit(&p);
		explosionSpawn(&p, at(0.0), 0.0f);
		explosionStep(&p, 0.5f);
		float small;
		explosionSample(&p, 0, NULL, &small, NULL, NULL, NULL, NULL);

		explosionInit(&p);
		explosionSpawn(&p, at(0.0), 1.0f);
		explosionStep(&p, 0.5f);
		float big;
		explosionSample(&p, 0, NULL, &big, NULL, NULL, NULL, NULL);

		CHECK_TRUE("a max-severity fireball is bigger than a min-severity one", big > small);
		CHECK_TRUE("and by a visible margin, not a rounding one", big > small * 2.0f);
	}

	// ---- the curves: radius up, alpha down, all the way through ----------------------------------
	//
	// Swept at 1/120 s, the substep rate, so this walks every value the device will actually
	// produce rather than three convenient ones.
	{
		explosionInit(&p);
		explosionSpawn(&p, at(0.0), 0.7f);

		int   r_grows = 1, a_falls = 1, all_finite = 1;
		float prev_r = -1.0f, prev_a = 2.0f;
		int   samples = 0;

		for (int i = 0; i < 400; i++) {
			float rm, cr, cg, cb, ca;
			if (!explosionSample(&p, 0, NULL, &rm, &cr, &cg, &cb, &ca))
				break;
			samples++;

			if (isnan(rm) || isnan(cr) || isnan(cg) || isnan(cb) || isnan(ca))
				all_finite = 0;
			if (ca < 0.0f || ca > 1.0f)
				a_falls = 0;
			if (rm < prev_r) r_grows = 0;
			if (ca > prev_a) a_falls = 0;
			prev_r = rm;
			prev_a = ca;

			explosionStep(&p, 1.0f / 120.0f);
		}

		CHECK_TRUE("the sweep actually sampled a whole life", samples > 100);
		CHECK_TRUE("radius never shrinks", r_grows);
		CHECK_TRUE("alpha never rises and stays in 0..1", a_falls);
		CHECK_TRUE("nothing in a sample is ever NaN", all_finite);
		CHECK_TRUE("the fireball is gone by the end of the sweep", explosionLive(&p) == 0);
	}
}
