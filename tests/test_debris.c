// APSIS host tests — the debris budget (Phase 5.4, C16).
//
// C16 says two things and this file grades both of them separately: what expires on its own
// (off screen AND above the atmosphere) and what gets evicted when the budget is full
// (the oldest loose body). The interesting cases are all NEGATIVE ones — a body that is off
// screen but still in the air must NOT go, and the body the player is flying must never go
// whatever its altitude — because a despawn policy that is too eager deletes the rocket, and
// that is a bug the tests have to be able to see before a handheld does.
//
// ATMO_TOP is 50000 m, matching the atmosphere scene/world.c builds. Every altitude below is
// written relative to it on purpose, so a reader can tell at a glance which side of the line
// a case is meant to be on.

#include "sim/debris.h"

#include "test.h"

#define ATMO_TOP 50000.0f

// Canary value written past the end of every `out` array. If a cap is off by one it lands
// here, and the check that it is still -99 is the only thing that would notice.
#define CANARY (-99)

void test_debris(void)
{
	printf("\n-- sim/debris (5.4) --\n");

	// -- debrisExpired: nothing to report ------------------------------------------
	{
		int out[4] = { CANARY, CANARY, CANARY, CANARY };

		// The pad craft: one body, and it is the one being flown.
		DebrisInfo one[1] = {
			{ .age = 0, .on_screen = true, .active = true, .altitude = 0.0f },
		};
		CHECK_EQ_INT("lone active body expires nothing",
		             debrisExpired(one, 1, ATMO_TOP, out, 4), 0);
		CHECK_EQ_INT("  and writes nothing", out[0], CANARY);

		// The active body in orbit, far off the visible area. This is the case that would
		// delete the player's rocket if `active` were not checked first.
		DebrisInfo orbit[1] = {
			{ .age = 7, .on_screen = false, .active = true, .altitude = 400000.0f },
		};
		CHECK_EQ_INT("active body off screen and in space is never expired",
		             debrisExpired(orbit, 1, ATMO_TOP, out, 4), 0);

		CHECK_EQ_INT("zero bodies", debrisExpired(orbit, 0, ATMO_TOP, out, 4), 0);
		CHECK_EQ_INT("negative count", debrisExpired(orbit, -3, ATMO_TOP, out, 4), 0);
		CHECK_EQ_INT("NULL bodies", debrisExpired(NULL, 2, ATMO_TOP, out, 4), 0);
		CHECK_EQ_INT("NULL out", debrisExpired(orbit, 1, ATMO_TOP, NULL, 4), 0);
		CHECK_EQ_INT("max_out 0", debrisExpired(orbit, 1, ATMO_TOP, out, 0), 0);
		CHECK_EQ_INT("  out untouched by every degenerate call", out[0], CANARY);
	}

	// -- debrisExpired: one condition at a time ------------------------------------
	//
	// Four loose boosters, each failing exactly one half of the rule, plus one that fails
	// neither. Only the last may be reported.
	{
		int out[4] = { CANARY, CANARY, CANARY, CANARY };

		DebrisInfo d[4] = {
			// on screen, in space — visible, so it stays
			{ .age = 1, .on_screen = true,  .active = false, .altitude = 90000.0f },
			// off screen, in the air — still going to hit the ground, so it stays
			{ .age = 2, .on_screen = false, .active = false, .altitude = 49999.0f },
			// on screen, in the air — stays twice over
			{ .age = 3, .on_screen = true,  .active = false, .altitude = 1000.0f },
			// off screen, in space — GOES
			{ .age = 4, .on_screen = false, .active = false, .altitude = 50001.0f },
		};

		CHECK_EQ_INT("exactly one of four has left both", debrisExpired(d, 4, ATMO_TOP, out, 4), 1);
		CHECK_EQ_INT("  and it is the off-screen one in space", out[0], 3);
		CHECK_EQ_INT("  nothing written past it", out[1], CANARY);
	}

	// -- the boundary is exclusive, and it is the atmosphere top --------------------
	//
	// EXACTLY at the top of atmosphere the body stays. An inclusive test here would mean a
	// booster hovering on the line flickers between simulated and deleted, which is not a
	// thing a player could ever be shown an explanation for.
	{
		int out[2] = { CANARY, CANARY };

		DebrisInfo at[1] = {
			{ .age = 1, .on_screen = false, .active = false, .altitude = ATMO_TOP },
		};
		CHECK_EQ_INT("exactly at the atmosphere top stays", debrisExpired(at, 1, ATMO_TOP, out, 2), 0);

		DebrisInfo just_over[1] = {
			{ .age = 1, .on_screen = false, .active = false, .altitude = ATMO_TOP + 1.0f },
		};
		CHECK_EQ_INT("one metre above it goes", debrisExpired(just_over, 1, ATMO_TOP, out, 2), 1);
		CHECK_EQ_INT("  index 0", out[0], 0);

		// Below the datum — a body that has somehow ended up under the reference radius, which
		// a deep valley makes possible. Negative is very much not "outside the atmosphere".
		DebrisInfo under[1] = {
			{ .age = 1, .on_screen = false, .active = false, .altitude = -120.0f },
		};
		CHECK_EQ_INT("below the datum stays", debrisExpired(under, 1, ATMO_TOP, out, 2), 0);
	}

	// -- oldest first, regardless of array order -----------------------------------
	{
		int out[4] = { CANARY, CANARY, CANARY, CANARY };

		// Ages deliberately out of order in the array, and with a gap, because the array index
		// is a slot number and slots get reused by the caller's swap-remove.
		DebrisInfo d[5] = {
			{ .age = 40, .on_screen = false, .active = false, .altitude = 60000.0f },
			{ .age = 12, .on_screen = false, .active = false, .altitude = 80000.0f },
			{ .age =  3, .on_screen = true,  .active = true,  .altitude = 70000.0f },   // flown
			{ .age =  9, .on_screen = false, .active = false, .altitude = 55000.0f },
			{ .age = 31, .on_screen = false, .active = false, .altitude = 99000.0f },
		};

		CHECK_EQ_INT("four loose bodies expire, the flown one does not",
		             debrisExpired(d, 5, ATMO_TOP, out, 4), 4);
		CHECK_EQ_INT("  oldest (age 9) first",  out[0], 3);
		CHECK_EQ_INT("  then age 12",           out[1], 1);
		CHECK_EQ_INT("  then age 31",           out[2], 4);
		CHECK_EQ_INT("  youngest (age 40) last", out[3], 0);
	}

	// -- the cap keeps the OLDEST, not the first found ------------------------------
	//
	// This is the case a naive "stop when full" loop gets wrong: the youngest body is at
	// index 0, so a loop that fills up in array order would keep it and drop the two that
	// have been gone longest.
	{
		DebrisInfo d[3] = {
			{ .age = 90, .on_screen = false, .active = false, .altitude = 60000.0f },
			{ .age = 20, .on_screen = false, .active = false, .altitude = 60000.0f },
			{ .age = 55, .on_screen = false, .active = false, .altitude = 60000.0f },
		};

		int one[2] = { CANARY, CANARY };
		CHECK_EQ_INT("capped at one", debrisExpired(d, 3, ATMO_TOP, one, 1), 1);
		CHECK_EQ_INT("  and it is the oldest (age 20)", one[0], 1);
		CHECK_EQ_INT("  nothing written at out[1]", one[1], CANARY);

		int two[3] = { CANARY, CANARY, CANARY };
		CHECK_EQ_INT("capped at two", debrisExpired(d, 3, ATMO_TOP, two, 2), 2);
		CHECK_EQ_INT("  age 20 first", two[0], 1);
		CHECK_EQ_INT("  age 55 second", two[1], 2);
		CHECK_EQ_INT("  nothing written at out[2]", two[2], CANARY);
	}

	// -- debrisOldest: the eviction ------------------------------------------------
	{
		// The pad: one body, and it is the flown one. Nothing may be evicted for it, which is
		// what stops a full budget from deleting the rocket to make room for its own debris.
		DebrisInfo pad[1] = {
			{ .age = 0, .on_screen = true, .active = true, .altitude = 0.0f },
		};
		CHECK_EQ_INT("nothing to evict when only the flown body exists",
		             debrisOldest(pad, 1), -1);

		CHECK_EQ_INT("no bodies at all", debrisOldest(pad, 0), -1);
		CHECK_EQ_INT("NULL bodies", debrisOldest(NULL, 3), -1);

		// A full budget mid-flight: the flown stage plus three boosters, ages out of order,
		// and one of the boosters is ON SCREEN and INSIDE the atmosphere. The eviction rule
		// does not care — a hard cap is a hard cap, and something has to go.
		DebrisInfo full[4] = {
			{ .age = 17, .on_screen = false, .active = false, .altitude = 70000.0f },
			{ .age =  2, .on_screen = true,  .active = false, .altitude =  3000.0f },
			{ .age = 31, .on_screen = true,  .active = true,  .altitude = 82000.0f },
			{ .age =  8, .on_screen = false, .active = false, .altitude = 40000.0f },
		};
		CHECK_EQ_INT("oldest loose body is evicted even though it is on screen",
		             debrisOldest(full, 4), 1);

		// Same array, without the on-screen one: the next oldest wins.
		DebrisInfo three[3] = {
			{ .age = 17, .on_screen = false, .active = false, .altitude = 70000.0f },
			{ .age = 31, .on_screen = true,  .active = true,  .altitude = 82000.0f },
			{ .age =  8, .on_screen = false, .active = false, .altitude = 40000.0f },
		};
		CHECK_EQ_INT("next oldest once it is gone", debrisOldest(three, 3), 2);

		// Every body flagged active. Not reachable from scene/world.c, which has exactly one
		// active index — but a -1 here is the difference between "no eviction" and an
		// out-of-range slot being freed.
		DebrisInfo all_active[2] = {
			{ .age = 1, .on_screen = true, .active = true, .altitude = 0.0f },
			{ .age = 2, .on_screen = true, .active = true, .altitude = 0.0f },
		};
		CHECK_EQ_INT("all active evicts nothing", debrisOldest(all_active, 2), -1);
	}
}
