// APSIS host tests — sim/gravity (Phase 4.5): the field a body actually falls in.
//
// Three lines of arithmetic, and no suite existed for them before this wave — gravity.c's own
// header explains why the r <= 0 guard exists at all: to stop a bad radius "turning into a
// NaN that propagates silently through Box2D" three frames later. This file is the check that
// the guard actually does that, for every non-finite radius the header worries about, not just
// the literal zero its spelling happens to catch.

#include <math.h>
#include <stdio.h>

#include "sim/gravity.h"
#include "test.h"

void test_gravity(void);

void test_gravity(void)
{
	printf("\n-- sim/gravity (4.5) --\n");

	// ---- gravityMu: the derivation PLAN.md and gravity.h both quote -------------------
	// 9.81 * 318550^2 = 9.81 * 101,474,102,500 = 995,460,945,525.
	CHECK_NEAR_D("mu = g * R^2 at Earth's placeholder surface gravity",
	             gravityMu(9.81, 318550.0), 9.9546094e11, 5.0e4);

	// ---- gravityAccel: the ordinary case ------------------------------------------------
	{
		const double mu = gravityMu(9.81, 318550.0);
		CHECK_NEAR_D("accel at the surface is the surface gravity",
		             gravityAccel(mu, 318550.0), 9.81, 1.0e-6);
		CHECK_TRUE("accel falls off with distance",
		           gravityAccel(mu, 2.0 * 318550.0) < gravityAccel(mu, 318550.0));
	}

	// ---- gravityAccel: the r <= 0 guard, and what it must ALSO catch --------------------
	//
	// The header is explicit: this guard exists so a re-anchor bug that put a craft at the
	// planet's centre cannot turn into an infinity Box2D steps on the next substep. `r <= 0.0`
	// catches the literal zero and every negative radius fine — those fail the comparison
	// honestly. A NaN radius does not: `NaN <= 0.0` is false, so the old guard fell through to
	// `mu / (r * r)`, which is `mu / NaN`, which is NaN — silently, with no error anywhere,
	// exactly the failure mode the header's own comment describes.
	{
		const double mu = gravityMu(9.81, 318550.0);

		CHECK_NEAR_D("r == 0 returns 0, not an infinity", gravityAccel(mu, 0.0), 0.0, 0.0);
		CHECK_NEAR_D("a negative r returns 0", gravityAccel(mu, -1.0), 0.0, 0.0);
		CHECK_TRUE("a NaN r returns 0, not a NaN",
		           gravityAccel(mu, (double)NAN) == 0.0);
		CHECK_TRUE("a +inf r returns 0 (well-behaved rather than merely finite)",
		           gravityAccel(mu, (double)INFINITY) == 0.0);
	}
}
