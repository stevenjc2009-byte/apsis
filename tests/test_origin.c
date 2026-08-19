// APSIS host tests — the precision split and the floating origin (Phase 2.1).
//
// PLAN.md 2.1 states the two things that must be true:
//   "a craft at maximum system distance still resolves position to sub-centimetre"
//   "physics near the origin never sees a value over ~1e4"
// Both are asserted below, against the real maximum distance the game will ever use.
//
// The third test is the important one and is easy to leave out: it proves the naive
// implementation FAILS these assertions. A precision test that passes whether or not
// the precision work was done is not a test, and this one would otherwise be exactly
// that — 123 metres is a perfectly ordinary number and every assertion here would sail
// through in pure float right up until the craft left Earth's neighbourhood.

#include "test.h"

#include "sim/origin.h"

// Mars aphelion is 2.4923e11 m; PLAN.md 8.1 puts the system at 1:20 scale, and Mars is
// the outermost body in it. This is therefore the largest coordinate the game can
// legitimately produce, not a round number picked to be comfortable.
#define MARS_APHELION_M   2.4923e11
#define SYSTEM_SCALE      20.0
#define MAX_SYSTEM_DIST   (MARS_APHELION_M / SYSTEM_SCALE)   // 1.24615e10 m

#define SUB_CM 0.01

void test_origin(void);

void test_origin(void)
{
	printf("\n-- 2.1 precision split / floating origin --\n");

	// ---------------------------------------------------------------------------
	// 1. Round trip at maximum system distance.
	// ---------------------------------------------------------------------------
	{
		Origin o;
		originInit(&o, wv(MAX_SYSTEM_DIST, -MAX_SYSTEM_DIST * 0.5), ORIGIN_REBASE_M);

		// An awkward offset on purpose: not a round number, not a power of two, and
		// with sub-millimetre digits that a float at this magnitude could not hold.
		const wvec2 truth = wvAdd(o.world, wv(123.4567, -987.6543));

		const vec2  local = originToLocal(&o, truth);
		const wvec2 back  = originToWorld(&o, local);

		CHECK_NEAR_D("round trip at Mars distance resolves to sub-centimetre",
		             wvDist(back, truth), 0.0, SUB_CM);

		// And the local value the solver sees is small, which is the whole point.
		CHECK_TRUE("local coordinate stays small at Mars distance",
		           v2Len(local) < 1.0e4f);
	}

	// ---------------------------------------------------------------------------
	// 2. The control: the naive version must FAIL the same assertion.
	// ---------------------------------------------------------------------------
	{
		// What a float-everywhere implementation would compute: narrow the world
		// coordinates first, then subtract.
		const float naive_origin = (float)MAX_SYSTEM_DIST;
		const float naive_truth  = (float)(MAX_SYSTEM_DIST + 123.4567);
		const float naive_local  = naive_truth - naive_origin;

		const double naive_err = fabs((double)naive_local - 123.4567);

		// Float spacing at 1.25e10 is 1024 m, so both operands quantise to the same
		// value and the offset vanishes entirely. Asserting the error is LARGE is what
		// proves the sub-centimetre pass above was earned rather than trivially true.
		CHECK_TRUE("naive float-first subtraction loses the offset completely",
		           naive_err > 1.0);

		TEST_LOG("      (naive float error at Mars distance: %.3f m)\n", naive_err);
	}

	// ---------------------------------------------------------------------------
	// 3. Rebasing keeps the local frame bounded over a long flight.
	// ---------------------------------------------------------------------------
	{
		Origin o;
		originInit(&o, wv(MAX_SYSTEM_DIST, 0.0), ORIGIN_REBASE_M);

		// A craft crossing 2000 km in 28 m steps — one frame of 1:20-scale orbital
		// velocity per step, which is the real per-frame travel the threshold was
		// sized against.
		const double step = 28.0;
		const int    steps = 71429;

		wvec2 craft = o.world;
		double worst_local = 0.0;
		double worst_err   = 0.0;

		for (int i = 0; i < steps; i++) {
			craft = wvAdd(craft, wv(step * 0.6, step * 0.8));

			if (originNeedsRebase(&o, craft))
				originRebase(&o, craft);

			const vec2 local = originToLocal(&o, craft);
			const double l = (double)v2Len(local);
			if (l > worst_local)
				worst_local = l;

			const double err = wvDist(originToWorld(&o, local), craft);
			if (err > worst_err)
				worst_err = err;
		}

		CHECK_TRUE("local frame never exceeds 1e4 m over a 2000 km flight",
		           worst_local < 1.0e4);
		CHECK_NEAR_D("world position stays sub-centimetre across every rebase",
		             worst_err, 0.0, SUB_CM);
		CHECK_TRUE("rebasing actually happened", o.rebases > 0);

		TEST_LOG("      (worst local %.1f m, worst error %.6f m, %u rebases)\n",
		         worst_local, worst_err, o.rebases);
	}

	// ---------------------------------------------------------------------------
	// 4. The rebase shift keeps OTHER bodies where they were.
	// ---------------------------------------------------------------------------
	{
		// This is the part a caller can silently get wrong: originRebase moves the
		// frame, and every body already in the solver has to be translated by the
		// returned shift or the whole world jumps relative to the craft.
		Origin o;
		originInit(&o, wv(MAX_SYSTEM_DIST, 0.0), ORIGIN_REBASE_M);

		const wvec2 craft_start = o.world;
		const wvec2 debris      = wvAdd(craft_start, wv(40.0, -25.0));

		vec2 debris_local = originToLocal(&o, debris);

		// Fly the craft out past the threshold and rebase.
		const wvec2 craft_now = wvAdd(craft_start, wv(6000.0, 3000.0));
		CHECK_TRUE("craft past threshold triggers a rebase",
		           originNeedsRebase(&o, craft_now));

		const vec2 shift = originRebase(&o, craft_now);

		// Apply the shift, exactly as the solver would to every body it owns.
		debris_local = v2Add(debris_local, shift);

		CHECK_NEAR_D("debris keeps its world position across the rebase",
		             wvDist(originToWorld(&o, debris_local), debris), 0.0, SUB_CM);

		// And the control: NOT applying the shift must be visibly wrong, otherwise
		// this test would pass even if originRebase returned a zero vector.
		const vec2 unshifted = originToLocal(&o, debris);
		CHECK_TRUE("skipping the shift would move the debris (shift is non-zero)",
		           v2Len(v2Sub(debris_local, unshifted)) < 0.01f &&
		           v2Len(shift) > 1.0f);
	}
}
