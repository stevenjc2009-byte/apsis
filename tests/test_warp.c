// APSIS host tests — sim/warp (Phase 6.4 step a): the time-warp ceiling.
//
// The two rules that matter most here are the ones with a real consequence if they
// are ever loosened: rule 3 is the only thing that makes 100,000x reachable at all,
// and rule 4 is the only thing standing between a warped frame and a craft skipping
// straight through its own reentry. Both get a worked-number test, not just a
// pass/fail one, so a later reader can check the expected answer without re-deriving
// it from the ladder.

#include <math.h>

#include "test.h"

#include "sim/warp.h"

void test_warp(void);

void test_warp(void)
{
	printf("\n-- warp: the ladder --\n");

	CHECK_NEAR_D("level 0 is exactly 1x", warpRate(0), 1.0, 0.0);
	CHECK_NEAR_D("the top level is exactly 100000x", warpRate(WARP_LEVELS - 1), 100000.0, 0.0);

	{
		int strictly_increasing = 1;
		for (int i = 1; i < WARP_LEVELS; i++) {
			if (!(warpRate(i) > warpRate(i - 1)))
				strictly_increasing = 0;
		}
		CHECK_TRUE("the ladder is strictly increasing end to end", strictly_increasing);
	}

	CHECK_NEAR_D("a too-low index clamps to level 0 instead of reading out of bounds",
	             warpRate(-5), warpRate(0), 0.0);
	CHECK_NEAR_D("a too-high index clamps to the top level instead of reading out of bounds",
	             warpRate(99), warpRate(WARP_LEVELS - 1), 0.0);

	printf("\n-- warp: rule 1 (a timestep that can't be trusted holds the clock) --\n");

	// A baseline the world would otherwise happily warp at: every body on rails,
	// nothing commanded, a real elliptical orbit that dips into the atmosphere so
	// rule 3 doesn't short-circuit the case rule 1 is meant to isolate.
	WarpLimit base = {
		.all_on_rails = true,
		.commanded    = false,
		.period       = 5400.0,
		.periapsis_r  = 5.0e5,
		.safe_r       = 6.0e5,
		.dt           = 1.0 / 60.0,
	};

	{
		WarpLimit l = base;
		l.dt = NAN;
		CHECK_EQ_INT("a NaN dt holds the clock at level 0", warpMaxLevel(&l), 0);
	}
	{
		WarpLimit l = base;
		l.dt = 0.0;
		CHECK_EQ_INT("a zero dt holds the clock at level 0", warpMaxLevel(&l), 0);
	}
	{
		WarpLimit l = base;
		l.dt = -1.0;
		CHECK_EQ_INT("a negative dt holds the clock at level 0", warpMaxLevel(&l), 0);
	}
	CHECK_EQ_INT("a NULL limit holds the clock at level 0", warpMaxLevel(NULL), 0);

	printf("\n-- warp: rule 2 (the whole world has to be ready, not just the craft) --\n");

	{
		WarpLimit l = base;
		l.commanded = true; // still on rails, but the player is flying it right now
		CHECK_EQ_INT("on rails but commanded holds the clock at level 0", warpMaxLevel(&l), 0);
	}
	{
		WarpLimit l = base;
		l.all_on_rails = false; // some body is still being integrated by Box2D
		l.commanded    = false;
		CHECK_EQ_INT("not on rails and not commanded still holds the clock at level 0",
		             warpMaxLevel(&l), 0);
	}

	printf("\n-- warp: 8.3's parked rule (a craft on the ground has no conic) --\n");

	{
		// `base` is deliberately a conic that DIPS into the air, so rule 4 would budget
		// it down hard — 5400/256 = 21.09 s against a 1/60 s frame is level 6. If the
		// parked flag is being ignored this case comes back 6, not 8, which is what
		// makes it a real check rather than a restatement of rule 3.
		WarpLimit l = base;
		CHECK_TRUE("the baseline conic really is budgeted down", warpMaxLevel(&l) < WARP_LEVELS - 1);

		l.parked = true;
		CHECK_EQ_INT("a parked craft reaches the top level despite a conic that dips into the air",
		             warpMaxLevel(&l), WARP_LEVELS - 1);
	}
	{
		// The fields rule 3 and rule 4 read are MEANINGLESS while parked — landing.h
		// says so — so garbage in them must not change the answer.
		WarpLimit l = base;
		l.parked      = true;
		l.period      = NAN;
		l.periapsis_r = NAN;
		l.safe_r      = NAN;
		CHECK_EQ_INT("a parked craft ignores the conic fields entirely",
		             warpMaxLevel(&l), WARP_LEVELS - 1);
	}
	{
		// AND IT DOES NOT OUTRANK RULE 2. The frame the player throttles up on a landed
		// rocket is the frame the clock has to come back to real time; a parked flag
		// tested before `commanded` would skip the first frame of every launch.
		WarpLimit l = base;
		l.parked    = true;
		l.commanded = true;
		CHECK_EQ_INT("commanding thrust while parked still holds the clock at level 0",
		             warpMaxLevel(&l), 0);
	}
	{
		WarpLimit l = base;
		l.parked       = true;
		l.all_on_rails = false;   // some OTHER body is still in Box2D
		CHECK_EQ_INT("a parked craft cannot warp while anything else is still integrating",
		             warpMaxLevel(&l), 0);
	}
	{
		WarpLimit l = base;
		l.parked = true;
		l.dt     = NAN;
		CHECK_EQ_INT("a parked craft with an untrustworthy dt is still level 0",
		             warpMaxLevel(&l), 0);
	}

	printf("\n-- warp: rule 3 (clear of the atmosphere is unbudgeted) --\n");

	{
		WarpLimit l = base;
		l.period      = 1000.0; // short period on purpose: rule 3 must win regardless
		l.periapsis_r = 7.0e5;
		l.safe_r      = 6.0e5; // periapsis is ABOVE safe_r: never dips into the air
		CHECK_EQ_INT("a circular orbit clear of the atmosphere reaches the top level, even with a short period",
		             warpMaxLevel(&l), WARP_LEVELS - 1);
	}
	{
		// The boundary rule 3 is strict about: periapsis EXACTLY AT safe_r has not
		// cleared the atmosphere, it has only just touched it, so rule 3 must NOT
		// fire here — this has to fall through to rule 4's budgeted answer instead.
		// (`>`, not `>=`.) Worked: period 1000 s, dt 1/60 -> budget = 1000/256 =
		// 3.90625 s -> rate <= 234.375 -> highest ladder entry clearing that is 100
		// (index 5), well short of the top level.
		WarpLimit l = base;
		l.period      = 1000.0;
		l.periapsis_r = 6.0e5;
		l.safe_r      = 6.0e5; // exactly equal, not strictly above
		CHECK_EQ_INT("periapsis exactly at safe_r is still 'in the air' — rule 3 needs strict >, not >=",
		             warpMaxLevel(&l), 5);
	}

	printf("\n-- warp: rule 4 (budgeted advance through the air) --\n");

	{
		// dt = 1/60 s, period = 5400 s, periapsis BELOW safe_r so the conic dips into
		// the air and the per-orbit budget applies.
		//
		//   budget = period / WARP_ORBIT_STEPS = 5400 / 256 = 21.09375 s
		//
		// The allowed rate is the largest ladder entry with rate/60 <= 21.09375, i.e.
		// rate <= 21.09375 * 60 = 1265.625. Walking the ladder (1, 2, 5, 10, 50, 100,
		// 1000, 10000, 100000): 1000 <= 1265.625 but 10000 does not, so the answer is
		// the ladder entry 1000, which is index 6.
		WarpLimit l = base; // period 5400, periapsis 5e5 < safe_r 6e5, dt 1/60
		CHECK_EQ_INT("dipping into the air at dt=1/60, period=5400s budgets to level 6 (1000x)",
		             warpMaxLevel(&l), 6);
	}
	{
		// Same dt, but an open conic (period <= 0) falls back to the flat
		// WARP_OPEN_MAX_S = 600 s ceiling instead of period / WARP_ORBIT_STEPS.
		//
		//   rate <= 600 * 60 = 36000
		//
		// Walking the ladder: 10000 <= 36000 but 100000 does not, so the answer is
		// the ladder entry 10000, index 7.
		WarpLimit l = base;
		l.period = 0.0;
		CHECK_EQ_INT("an open conic (period = 0) at dt=1/60 budgets to level 7 (10000x)",
		             warpMaxLevel(&l), 7);
	}
	{
		// Same again with period = +infinity, the other spelling of "no period".
		WarpLimit l = base;
		l.period = INFINITY;
		CHECK_EQ_INT("an open conic (period = infinity) at dt=1/60 budgets to level 7 (10000x)",
		             warpMaxLevel(&l), 7);
	}

	printf("\n-- warp: clamp and step never wrap --\n");

	{
		// max here is level 6 (1000x) by the same rule-4 arithmetic as above.
		WarpLimit l = base;
		CHECK_EQ_INT("warpClamp pulls a too-high level down to the current max",
		             warpClamp(WARP_LEVELS - 1, &l), 6);
		CHECK_TRUE("warpClamp never returns a negative level",
		           warpClamp(-100, &l) >= 0);
		CHECK_EQ_INT("warpClamp on a deeply negative level lands exactly on 0",
		             warpClamp(-100, &l), 0);
	}
	{
		// An "all clear" limit so max is the top of the ladder, to check the
		// step-past-the-top boundary without rule 4 getting in the way.
		WarpLimit clear = base;
		clear.periapsis_r = 7.0e5;
		clear.safe_r      = 6.0e5; // clear of the atmosphere -> rule 3 -> top level

		CHECK_EQ_INT("stepping +1 from the top level does not wrap to 0",
		             warpStep(WARP_LEVELS - 1, 1, &clear), WARP_LEVELS - 1);
		CHECK_EQ_INT("stepping -1 from level 0 does not wrap to the top",
		             warpStep(0, -1, &clear), 0);
	}

	printf("\n-- warp: advancing simulated time --\n");

	CHECK_NEAR_D("warpAdvance at level 0 returns dt exactly",
	             warpAdvance(0, 0.5), 0.5, 0.0);
	CHECK_NEAR_D("warpAdvance at the top level scales by 100000x",
	             warpAdvance(WARP_LEVELS - 1, 0.5), 50000.0, 1e-9);
}
