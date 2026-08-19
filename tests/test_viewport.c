// APSIS — Phase 4.7. The screen-rect reject (C1).
//
// The nine off-screen assertions here were written at 4.6 against `plumeOnScreen` and
// moved with the predicate when 4.7 pulled it into sim/viewport.h for the part path to
// share. The radius assertions below them are new.
//
// Why a cull is worth testing at all when its output is "nothing was drawn": a cull that
// is a little too tight pops sprites out at the screen edge, and that is a bug the player
// sees but the frame counter does not. The only way to catch it is to assert on the
// boundary itself, which is exactly what the first four of these do.

#include <math.h>
#include <stdio.h>

#include "sim/viewport.h"
#include "test.h"

void test_viewport(void);

void test_viewport(void)
{
	printf("\n-- viewport reject (4.7) --\n");

	// ---- viewportAccepts ---------------------------------------------------------------
	// Camera pixels: origin at the SCREEN CENTRE, +y up. The top screen is 400x240, so
	// the visible band is x in [-200, 200] and y in [-120, 120].
	CHECK_TRUE("dead centre is on screen", viewportAccepts(v2(0.0f, 0.0f), 10.0f, 400, 240));
	CHECK_TRUE("the exact right edge is on screen",
	           viewportAccepts(v2(200.0f, 0.0f), 0.0f, 400, 240));
	CHECK_TRUE("a quad just past the edge is kept by its own radius",
	           viewportAccepts(v2(210.0f, 0.0f), 20.0f, 400, 240));
	CHECK_TRUE("a point-sized quad past the edge is rejected",
	           !viewportAccepts(v2(210.0f, 0.0f), 0.0f, 400, 240));
	CHECK_TRUE("far off the left is rejected",
	           !viewportAccepts(v2(-5000.0f, 0.0f), 40.0f, 400, 240));
	CHECK_TRUE("far above is rejected",
	           !viewportAccepts(v2(0.0f, 5000.0f), 40.0f, 400, 240));
	CHECK_TRUE("far below is rejected",
	           !viewportAccepts(v2(0.0f, -5000.0f), 40.0f, 400, 240));

	// The bottom screen is narrower. The same centre must be judged against whichever
	// screen it is being drawn to, which is why the size is an argument and not a
	// constant — a shared predicate that hard-coded 400 would silently over-draw the
	// 320-wide bottom screen the first time Phase 6 puts a map on it.
	CHECK_TRUE("x=180 is on the top screen", viewportAccepts(v2(180.0f, 0.0f), 0.0f, 400, 240));
	CHECK_TRUE("...and off the bottom one", !viewportAccepts(v2(180.0f, 0.0f), 0.0f, 320, 240));

	// A craft in orbit, drawn at 12,000 m/px: an 8 m flame is 0.00067 px. It is still ON
	// screen if the rocket is, and the cull must not throw it away for being small —
	// that is C3 and belongs to Phase 6, with the icon promotion that has to come with it.
	CHECK_TRUE("a sub-pixel quad at the centre is still on screen",
	           viewportAccepts(v2(0.0f, 0.0f), 0.0007f, 400, 240));

	// A negative radius must not INVERT the test into rejecting the screen centre.
	CHECK_TRUE("a negative radius is clamped, not subtracted",
	           viewportAccepts(v2(0.0f, 0.0f), -100.0f, 400, 240));

	// ---- viewportRadius ------------------------------------------------------------------
	// An axis-aligned 20 x 10 px quad: half-axes (10,0) and (0,5).
	CHECK_NEAR_F("axis-aligned radius is the sum of the half-axes",
	             viewportRadius(v2(10.0f, 0.0f), v2(0.0f, 5.0f)), 15.0f, 1e-4f);

	// Rotated 45 degrees, the SAME quad. |ax| and |ay| are rotation-invariant, so the
	// radius must not change with the craft's attitude — a cull whose reach depended on
	// the rocket's angle would pop the rocket at the screen edge only while it was
	// pitching, which is the hardest kind of glitch to catch by looking.
	const float s = 0.70710678f;
	CHECK_NEAR_F("a rotated quad has the same radius",
	             viewportRadius(v2(10.0f * s, 10.0f * s), v2(-5.0f * s, 5.0f * s)),
	             15.0f, 1e-3f);

	// It must BOUND the true circumscribed radius, never undercut it. For the axis-aligned
	// case above the true corner distance is sqrt(10^2 + 5^2) = 11.18, and 15 >= 11.18.
	CHECK_TRUE("the bound is never tighter than the real corner",
	           viewportRadius(v2(10.0f, 0.0f), v2(0.0f, 5.0f)) >= sqrtf(125.0f));
	// Degenerate: a zero-size quad is a point, not a NaN.
	CHECK_NEAR_F("a degenerate quad has zero radius",
	             viewportRadius(v2(0.0f, 0.0f), v2(0.0f, 0.0f)), 0.0f, 1e-6f);

	// The two together, at the size the game actually draws. engine_small is 2.0 x 1.5 m
	// at the landed zoom of 0.25 m/px, so its half-axes are 4 and 3 px and its radius is
	// 7 px. Sitting 210 px right of centre it is off the 400-wide screen by 10 px and must
	// be rejected; at 203 px it overhangs the edge and must be kept.
	const float r = viewportRadius(v2(4.0f, 0.0f), v2(0.0f, 3.0f));
	CHECK_NEAR_F("a landed engine's radius is 7 px", r, 7.0f, 1e-4f);
	CHECK_TRUE("...rejected 10 px past the edge", !viewportAccepts(v2(210.0f, 0.0f), r, 400, 240));
	CHECK_TRUE("...kept while it overhangs", viewportAccepts(v2(203.0f, 0.0f), r, 400, 240));
}
