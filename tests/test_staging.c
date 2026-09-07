// APSIS — Phase 5.2. Staging: per-group geometry, and cutting a stack in two.
//
// Same discipline as test_aero.c and test_engine.c: every expected number below is worked
// out by hand from data/parts.txt and written here as a constant, never recomputed by
// calling the code under test a second way. A geometry function that filters by the wrong
// field still returns a plausible rectangle, so a test that asks the code what the answer
// is would agree with it.
//
// THE TEST STACK, top to bottom, and why it is this one:
//
//   slot 0  tank_small       centre y  0.00   spans  -2.00 .. +2.00   (the root)
//   slot 1  decoupler_small  centre y -2.25   spans  -2.50 .. -2.00
//   slot 2  tank_small       centre y -4.50   spans  -6.50 .. -2.50
//   slot 3  engine_small     centre y -7.25   spans  -8.00 .. -6.50
//
// Craft space has its origin at the ROOT part's centre (craft.h), so those are absolute
// craft-space figures and the whole stack hangs BELOW the origin. Splitting at slot 2 —
// everything from the lower tank down — gives two groups that are each contiguous, share
// an edge at y = -2.50, and have different lengths, which is what makes a filter that
// silently matches everything visible in the numbers.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/aero.h"
#include "sim/craft.h"
#include "sim/fuel.h"
#include "sim/part.h"
#include "sim/staging.h"
#include "test.h"

static char *readWholeFile(const char *path, size_t *out_len)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	const long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *buf = (char *)malloc((size_t)n + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	const size_t got = fread(buf, 1, (size_t)n, f);
	fclose(f);
	buf[got] = '\0';
	*out_len = got;
	return buf;
}

static PartTable s_table;
static Craft     s_ship;
static Craft     s_multi;   // the three-stage stack the 5.2c section builds
static Craft     s_ceil;    // P24: the eight-decoupler stack that runs the group ids out

// The group the lower stage is moved into. Any id but CRAFT_GROUP_ROOT would do; 1 is what
// sim/staging.c hands out first.
#define LOWER 1

void test_staging(void);

void test_staging(void)
{
	printf("\n-- staging (5.2) --\n");

	// ---- build the stack ----------------------------------------------------------------
	{
		size_t len = 0;
		char *src = readWholeFile("data/parts.txt", &len);
		if (!src) {
			CHECK_TRUE("data/parts.txt is readable", 0);
			return;
		}
		PartParseError err = {0, {0}};
		const bool ok = partTableParse(&s_table, src, len, &err);
		free(src);
		CHECK_TRUE("data/parts.txt parses", ok);
		if (!ok) {
			printf("      line %d: %s\n", err.line, err.msg);
			return;
		}
	}

	craftInit(&s_ship, &s_table);
	CHECK_EQ_INT("root tank is slot 0", craftSetRoot(&s_ship, "tank_small"), 0);
	CHECK_EQ_INT("decoupler under it is slot 1",
	             craftAttach(&s_ship, "decoupler_small", 0, "bottom", "top"), 1);
	CHECK_EQ_INT("lower tank is slot 2",
	             craftAttach(&s_ship, "tank_small", 1, "bottom", "top"), 2);
	CHECK_EQ_INT("engine is slot 3",
	             craftAttach(&s_ship, "engine_small", 2, "bottom", "top"), 3);

	// The offsets the rest of the file's expected numbers are derived from. If a node
	// position in data/parts.txt changes, THESE fail first and say so, instead of every
	// bounds assertion below failing with an unexplained metre of drift.
	CHECK_NEAR_F("decoupler sits at -2.25", s_ship.part[1].offset.y, -2.25f, 1e-4f);
	CHECK_NEAR_F("lower tank sits at -4.50", s_ship.part[2].offset.y, -4.50f, 1e-4f);
	CHECK_NEAR_F("engine sits at -7.25", s_ship.part[3].offset.y, -7.25f, 1e-4f);

	// ---- 5.2b: CRAFT_GROUP_ALL is the whole craft ---------------------------------------
	//
	// While there is one group this is trivially true, and it is checked FIRST and again
	// after the split precisely because it is the property the refactor could have broken
	// silently: craftBounds/craftRadius/aeroCrossSection are now one-line wrappers, so if
	// the wrapper passed the wrong sentinel every caller in the game would quietly start
	// measuring an empty craft.
	{
		vec2 lo, hi, glo, ghi;
		craftBounds(&s_ship, &lo, &hi);
		craftGroupBounds(&s_ship, CRAFT_GROUP_ALL, &glo, &ghi);
		CHECK_NEAR_F("whole-craft bounds lo.y is the engine's skirt", lo.y, -8.0f, 1e-4f);
		CHECK_NEAR_F("whole-craft bounds hi.y is the root tank's top", hi.y, 2.0f, 1e-4f);
		CHECK_NEAR_F("CRAFT_GROUP_ALL bounds match exactly (lo.y)", glo.y, lo.y, 0.0f);
		CHECK_NEAR_F("CRAFT_GROUP_ALL bounds match exactly (hi.y)", ghi.y, hi.y, 0.0f);
		CHECK_NEAR_F("CRAFT_GROUP_ALL bounds match exactly (lo.x)", glo.x, lo.x, 0.0f);
		CHECK_NEAR_F("CRAFT_GROUP_ALL bounds match exactly (hi.x)", ghi.x, hi.x, 0.0f);

		// sqrt(1^2 + 8^2) = sqrt(65) = 8.06226. The engine's bottom hull corner.
		CHECK_NEAR_F("whole-craft radius reaches the engine's bottom corner",
		             craftRadius(&s_ship), 8.06226f, 1e-3f);
		CHECK_NEAR_F("CRAFT_GROUP_ALL radius matches exactly",
		             craftGroupRadius(&s_ship, CRAFT_GROUP_ALL), craftRadius(&s_ship), 0.0f);

		CrossSection cs, gcs;
		aeroCrossSection(&s_ship, &cs);
		aeroGroupCrossSection(&s_ship, CRAFT_GROUP_ALL, &gcs);
		// Every part is 2.0 m wide and centred on x = 0, so the union of the x spans is
		// one part's width — the thing aero.h's "union, not a sum" note is about.
		CHECK_NEAR_F("whole-craft axial width is one part wide", cs.axial, 2.0f, 1e-4f);
		// 4.00 + 0.50 + 4.00 + 1.50 = 10.00 m of contiguous stack, no gaps to close.
		CHECK_NEAR_F("whole-craft lateral width is the whole stack", cs.lateral, 10.0f, 1e-4f);
		// (2*0.30 + 2*0.30 + 2*0.30 + 2*0.40) / 8.00 = 2.60 / 8.00.
		CHECK_NEAR_F("whole-craft axial cd is span-weighted", cs.cd_axial, 0.325f, 1e-4f);
		// (4.00*0.30 + 0.50*0.30 + 4.00*0.30 + 1.50*0.40) / 10.00 = 3.15 / 10.00.
		CHECK_NEAR_F("whole-craft lateral cd is span-weighted", cs.cd_lateral, 0.315f, 1e-4f);
		CHECK_NEAR_F("CRAFT_GROUP_ALL axial matches exactly", gcs.axial, cs.axial, 0.0f);
		CHECK_NEAR_F("CRAFT_GROUP_ALL lateral matches exactly", gcs.lateral, cs.lateral, 0.0f);
		CHECK_NEAR_F("CRAFT_GROUP_ALL axial cd matches exactly", gcs.cd_axial, cs.cd_axial, 0.0f);
		CHECK_NEAR_F("CRAFT_GROUP_ALL lateral cd matches exactly",
		             gcs.cd_lateral, cs.cd_lateral, 0.0f);
	}

	// ---- 5.2b: two groups, two silhouettes ----------------------------------------------
	//
	// Cut at slot 2: the lower tank and the engine become group 1, the root tank and the
	// decoupler stay in group 0. This is done by hand here rather than through
	// sim/staging.h so that the geometry is tested against a split whose membership is
	// stated in this file — a bug in stagingFire would otherwise be able to hide a bug in
	// craftGroupBounds by moving the parts the geometry expected anyway.
	{
		const int moved = craftGroupAssignSubtree(&s_ship, 2, LOWER);
		CHECK_EQ_INT("the lower tank and the engine move together", moved, 2);
		CHECK_EQ_INT("two parts stay with the root", craftGroupCount(&s_ship, CRAFT_GROUP_ROOT), 2);
		CHECK_EQ_INT("two parts go below", craftGroupCount(&s_ship, LOWER), 2);
		CHECK_TRUE("the upper group is connected", craftGroupConnected(&s_ship, CRAFT_GROUP_ROOT));
		CHECK_TRUE("the lower group is connected", craftGroupConnected(&s_ship, LOWER));

		vec2 ulo, uhi, llo, lhi;
		craftGroupBounds(&s_ship, CRAFT_GROUP_ROOT, &ulo, &uhi);
		craftGroupBounds(&s_ship, LOWER, &llo, &lhi);

		// The upper group keeps the top and loses the bottom; the lower one the reverse.
		// This is the assertion a filter-that-does-nothing fails: without it both would
		// read -8.00 .. +2.00.
		CHECK_NEAR_F("upper group's top is still the root tank's top", uhi.y, 2.0f, 1e-4f);
		CHECK_NEAR_F("upper group's bottom is the decoupler's, not the engine's",
		             ulo.y, -2.5f, 1e-4f);
		CHECK_NEAR_F("lower group's top is the tank it kept", lhi.y, -2.5f, 1e-4f);
		CHECK_NEAR_F("lower group's bottom is the engine's skirt", llo.y, -8.0f, 1e-4f);

		// Both are still measured in CRAFT space, not re-centred on the group — craft.h
		// says why, and phys/craftbody.c depends on it to keep a split a change of group
		// id rather than a change of coordinates.
		CHECK_TRUE("the lower group is entirely below the origin", lhi.y < 0.0f);

		// The two halves tile the whole exactly: no part counted twice, none dropped.
		CHECK_NEAR_F("the two halves' spans add up to the whole stack",
		             (uhi.y - ulo.y) + (lhi.y - llo.y), 10.0f, 1e-4f);

		// Radius is still from the CRAFT origin, so the lower group — which owns the
		// furthest vertex — keeps the whole craft's figure, and the upper group does not.
		// sqrt(1 + 2.5^2) = sqrt(7.25) = 2.69258 for the decoupler's bottom corner.
		CHECK_NEAR_F("upper group's radius is its own, much smaller",
		             craftGroupRadius(&s_ship, CRAFT_GROUP_ROOT), 2.69258f, 1e-3f);
		CHECK_NEAR_F("lower group still owns the furthest vertex",
		             craftGroupRadius(&s_ship, LOWER), 8.06226f, 1e-3f);
		CHECK_TRUE("...and neither exceeds the whole craft's",
		           craftGroupRadius(&s_ship, CRAFT_GROUP_ROOT) <= craftRadius(&s_ship) &&
		           craftGroupRadius(&s_ship, LOWER) <= craftRadius(&s_ship));

		CrossSection ucs, lcs;
		aeroGroupCrossSection(&s_ship, CRAFT_GROUP_ROOT, &ucs);
		aeroGroupCrossSection(&s_ship, LOWER, &lcs);

		// Both stages are still one part wide head-on — a stack does not get narrower by
		// being cut in half, and this is the number that would have been right by accident
		// if the filter were missing.
		CHECK_NEAR_F("upper group is still one part wide", ucs.axial, 2.0f, 1e-4f);
		CHECK_NEAR_F("lower group is still one part wide", lcs.axial, 2.0f, 1e-4f);

		// Broadside is where a missing filter shows: 4.50 and 5.50, not 10.00 twice.
		CHECK_NEAR_F("upper group is 4.50 m broadside", ucs.lateral, 4.5f, 1e-4f);
		CHECK_NEAR_F("lower group is 5.50 m broadside", lcs.lateral, 5.5f, 1e-4f);
		CHECK_NEAR_F("and the two add back to the whole", ucs.lateral + lcs.lateral,
		             10.0f, 1e-4f);

		// The coefficients re-weight too, because the engine's 0.40 left the upper group
		// entirely. (4.00*0.30 + 0.50*0.30) / 4.50 = 1.35 / 4.50 = 0.30 exactly.
		CHECK_NEAR_F("upper group's lateral cd is pure tank-and-decoupler",
		             ucs.cd_lateral, 0.30f, 1e-4f);
		// (4.00*0.30 + 1.50*0.40) / 5.50 = 1.80 / 5.50 = 0.327273.
		CHECK_NEAR_F("lower group's lateral cd carries the engine",
		             lcs.cd_lateral, 0.327273f, 1e-4f);
		// (2*0.30 + 2*0.30) / 4.00 and (2*0.30 + 2*0.40) / 4.00.
		CHECK_NEAR_F("upper group's axial cd", ucs.cd_axial, 0.30f, 1e-4f);
		CHECK_NEAR_F("lower group's axial cd", lcs.cd_axial, 0.35f, 1e-4f);
	}

	// ---- 5.2b: a group nothing is in ----------------------------------------------------
	//
	// craftBodyInit would ask for these if a stage were built from an id that no part
	// carries. Zero and the origin, not garbage off the stack — the failure mode being
	// refused is a body with an uninitialised terrain window.
	{
		vec2 lo = {9.0f, 9.0f}, hi = {-9.0f, -9.0f};
		craftGroupBounds(&s_ship, 7, &lo, &hi);
		CHECK_NEAR_F("an empty group's bounds are the origin (lo)", lo.y, 0.0f, 0.0f);
		CHECK_NEAR_F("an empty group's bounds are the origin (hi)", hi.y, 0.0f, 0.0f);
		CHECK_NEAR_F("an empty group has no radius", craftGroupRadius(&s_ship, 7), 0.0f, 0.0f);

		CrossSection cs;
		aeroGroupCrossSection(&s_ship, 7, &cs);
		CHECK_NEAR_F("an empty group presents nothing axially", cs.axial, 0.0f, 0.0f);
		CHECK_NEAR_F("an empty group presents nothing broadside", cs.lateral, 0.0f, 0.0f);
		CHECK_NEAR_F("...and has no drag coefficient to apply", cs.cd_lateral, 0.0f, 0.0f);
	}

	// ---- 5.2c: firing decouplers --------------------------------------------------------
	//
	// A THREE-STAGE stack, because two stages cannot tell "the deepest decoupler" apart from
	// "the only decoupler" and that is the whole of the ordering rule:
	//
	//   slot 0  tank_small       the payload, and the craft's root
	//   slot 1  decoupler_small  D1 — holds the second stage on
	//   slot 2  tank_small       second stage
	//   slot 3  decoupler_small  D2 — holds the first stage on
	//   slot 4  tank_small       first stage
	//   slot 5  engine_small     the engine, at the very bottom
	//
	// D2 is deeper than D1, so D2 fires first: the bottom stage goes before the one above
	// it, which is the order every rocket stages in and the order a player will press for.
	{
		craftInit(&s_multi, &s_table);
		CHECK_EQ_INT("payload tank is slot 0", craftSetRoot(&s_multi, "tank_small"), 0);
		CHECK_EQ_INT("D1 is slot 1",
		             craftAttach(&s_multi, "decoupler_small", 0, "bottom", "top"), 1);
		CHECK_EQ_INT("second-stage tank is slot 2",
		             craftAttach(&s_multi, "tank_small", 1, "bottom", "top"), 2);
		CHECK_EQ_INT("D2 is slot 3",
		             craftAttach(&s_multi, "decoupler_small", 2, "bottom", "top"), 3);
		CHECK_EQ_INT("first-stage tank is slot 4",
		             craftAttach(&s_multi, "tank_small", 3, "bottom", "top"), 4);
		CHECK_EQ_INT("engine is slot 5",
		             craftAttach(&s_multi, "engine_small", 4, "bottom", "top"), 5);

		// ---- what fires next, before anything has fired ----
		CHECK_EQ_INT("the deepest decoupler goes first, not the first one found",
		             stagingNext(&s_multi, CRAFT_GROUP_ROOT), 3);
		CHECK_TRUE("...so the stack can stage", stagingCanFire(&s_multi, CRAFT_GROUP_ROOT));

		// ---- everything that must be refused, checked BEFORE the state changes ----
		//
		// Each of these returns -1 AND leaves the craft alone. The second half matters more
		// than the first: a refusal that had already moved half a subtree would leave a
		// group Box2D welds across empty space, and the return value nobody checked would
		// be the only sign.
		CHECK_EQ_INT("a slot that does not exist cannot be fired",
		             stagingFire(&s_multi, 99), -1);
		CHECK_EQ_INT("a negative slot cannot be fired", stagingFire(&s_multi, -1), -1);
		CHECK_EQ_INT("a tank is not a decoupler", stagingFire(&s_multi, 0), -1);
		CHECK_EQ_INT("neither is an engine", stagingFire(&s_multi, 5), -1);
		CHECK_EQ_INT("nothing moved while all that was refused",
		             craftGroupCount(&s_multi, CRAFT_GROUP_ROOT), 6);

		// ---- fire D2: the bottom stage leaves ----
		const int g1 = stagingFire(&s_multi, 3);
		CHECK_EQ_INT("firing D2 makes group 1", g1, 1);
		CHECK_EQ_INT("D2 leaves with the stage it discards", craftGroupOf(&s_multi, 3), 1);
		CHECK_EQ_INT("the first-stage tank goes with it", craftGroupOf(&s_multi, 4), 1);
		CHECK_EQ_INT("and so does the engine", craftGroupOf(&s_multi, 5), 1);
		CHECK_EQ_INT("the payload stays put", craftGroupOf(&s_multi, 0), CRAFT_GROUP_ROOT);
		CHECK_EQ_INT("D1 stays put", craftGroupOf(&s_multi, 1), CRAFT_GROUP_ROOT);
		CHECK_EQ_INT("the second-stage tank stays put", craftGroupOf(&s_multi, 2),
		             CRAFT_GROUP_ROOT);

		// The property staging exists to preserve. Two islands sharing one id is the only
		// way this can go wrong and it is silent until Box2D welds them.
		CHECK_TRUE("what is left is still one connected craft",
		           craftGroupConnected(&s_multi, CRAFT_GROUP_ROOT));
		CHECK_TRUE("and so is what left it", craftGroupConnected(&s_multi, g1));
		CHECK_EQ_INT("no part was lost or duplicated between them",
		             craftGroupCount(&s_multi, CRAFT_GROUP_ROOT) +
		             craftGroupCount(&s_multi, g1), 6);

		// ---- a spent decoupler cannot fire again, with no `fired` flag anywhere ----
		CHECK_EQ_INT("the spent decoupler is now its group's root",
		             craftGroupRoot(&s_multi, g1), 3);
		CHECK_EQ_INT("firing it a second time is refused", stagingFire(&s_multi, 3), -1);
		CHECK_EQ_INT("the discarded stage has nothing left to stage",
		             stagingNext(&s_multi, g1), -1);
		CHECK_TRUE("...which is what stagingCanFire says too",
		           !stagingCanFire(&s_multi, g1));

		// ---- fire D1: the second stage leaves, and the id is NOT recycled ----
		CHECK_EQ_INT("D1 is what fires next", stagingNext(&s_multi, CRAFT_GROUP_ROOT), 1);
		const int g2 = stagingFire(&s_multi, 1);
		CHECK_EQ_INT("firing D1 makes group 2, not group 1 again", g2, 2);
		CHECK_EQ_INT("D1 leaves with the second stage", craftGroupOf(&s_multi, 1), 2);
		CHECK_EQ_INT("...and takes its tank", craftGroupOf(&s_multi, 2), 2);
		CHECK_EQ_INT("the payload is alone now",
		             craftGroupCount(&s_multi, CRAFT_GROUP_ROOT), 1);
		CHECK_TRUE("a one-part group is connected",
		           craftGroupConnected(&s_multi, CRAFT_GROUP_ROOT));

		// THE STAGE THAT ALREADY LEFT IS NOT TOUCHED. Slots 3, 4 and 5 are still in the
		// subtree of D1 in the parent tree and always will be — separating does not rewrite
		// the rocket's design — so an unfiltered subtree move reaches down and drags the
		// booster that left first into the group being created now. Measured before the fix:
		// group 1 held 0 parts and group 2 held 5, while the CraftBody flying group 1 was
		// still stepping a body whose parts had joined another rocket.
		CHECK_EQ_INT("the first booster keeps all three of its parts",
		             craftGroupCount(&s_multi, 1), 3);
		CHECK_EQ_INT("...and exactly two are in the second", craftGroupCount(&s_multi, 2), 2);
		CHECK_EQ_INT("the first booster's engine did not change hands",
		             craftGroupOf(&s_multi, 5), 1);
		CHECK_TRUE("the first booster is still connected",
		           craftGroupConnected(&s_multi, 1));
		CHECK_TRUE("and so is the second", craftGroupConnected(&s_multi, 2));

		// ---- and then there is nothing left to stage ----
		CHECK_EQ_INT("a craft with no decoupler left has nothing to fire",
		             stagingNext(&s_multi, CRAFT_GROUP_ROOT), -1);
		CHECK_TRUE("...which the button-greying predicate agrees with",
		           !stagingCanFire(&s_multi, CRAFT_GROUP_ROOT));
		CHECK_EQ_INT("an id nothing is in has nothing to fire either",
		             stagingNext(&s_multi, 7), -1);
		CHECK_EQ_INT("all three stages still account for all six parts",
		             craftGroupCount(&s_multi, CRAFT_GROUP_ROOT) +
		             craftGroupCount(&s_multi, 1) + craftGroupCount(&s_multi, 2), 6);
	}

	// ---- 5.2d: fuel, mass and thrust per group ------------------------------------------
	//
	// s_multi is now three groups: the payload tank alone (0), D2 + tank + engine (1), and
	// D1 + tank (2). phys/craftbody.c cannot be tested on the host — it is a device
	// translation unit and holds the Box2D handle — but everything it now asks sim/fuel.c
	// for CAN be, and these are the numbers that decide what a separated stage weighs and
	// what it is allowed to burn.
	//
	// From data/parts.txt: tank 400 kg dry + 3600 kg propellant, decoupler 100 kg, engine
	// 300 kg. Every figure below is that arithmetic, written out.
	{
		CraftFuel fuel;
		craftFuelInit(&fuel, &s_multi);

		// --- capacity and mass, full ---
		CHECK_NEAR_F("the whole craft holds three tanks of propellant",
		             craftFuelCapacity(&s_multi), 10800.0f, 0.5f);
		CHECK_NEAR_F("each group holds exactly one tank's worth",
		             craftGroupFuelCapacity(&s_multi, CRAFT_GROUP_ROOT), 3600.0f, 0.5f);
		CHECK_NEAR_F("...group 1 too", craftGroupFuelCapacity(&s_multi, 1), 3600.0f, 0.5f);
		CHECK_NEAR_F("...and group 2", craftGroupFuelCapacity(&s_multi, 2), 3600.0f, 0.5f);

		// 400 + 3600 = 4000 for the bare payload tank; +100 for D1; +100 +300 for D2 and the
		// engine. This is the number gravity and drag are computed from in craftbody.c.
		CHECK_NEAR_F("the payload alone weighs one full tank",
		             craftGroupMassNow(&s_multi, &fuel, CRAFT_GROUP_ROOT), 4000.0f, 0.5f);
		CHECK_NEAR_F("group 1 carries the engine and a separator too",
		             craftGroupMassNow(&s_multi, &fuel, 1), 4400.0f, 0.5f);
		CHECK_NEAR_F("group 2 carries a separator", craftGroupMassNow(&s_multi, &fuel, 2),
		             4100.0f, 0.5f);
		CHECK_NEAR_F("and the three of them are the whole stack",
		             craftGroupMassNow(&s_multi, &fuel, CRAFT_GROUP_ROOT) +
		             craftGroupMassNow(&s_multi, &fuel, 1) +
		             craftGroupMassNow(&s_multi, &fuel, 2), 12500.0f, 0.5f);
		CHECK_NEAR_F("which is what the un-grouped call says as well",
		             craftMassNow(&s_multi, &fuel), 12500.0f, 0.5f);

		// --- burning out of one group does not touch the others ---
		//
		// This is the assertion 5.2 exists for. Before the group filter, an upper stage at
		// full throttle drained the booster it had already dropped, and the booster arrived
		// at the ground with empty tanks it had never burned.
		const float burned = craftGroupFuelBurn(&fuel, &s_multi, 1, 600.0f);
		CHECK_NEAR_F("600 kg came out of group 1", burned, 600.0f, 0.5f);
		CHECK_NEAR_F("group 1 is 600 kg lighter",
		             craftGroupMassNow(&s_multi, &fuel, 1), 3800.0f, 0.5f);
		CHECK_NEAR_F("the payload's tank was not touched",
		             craftGroupFuelRemaining(&fuel, &s_multi, CRAFT_GROUP_ROOT),
		             3600.0f, 0.5f);
		CHECK_NEAR_F("nor was group 2's",
		             craftGroupFuelRemaining(&fuel, &s_multi, 2), 3600.0f, 0.5f);
		CHECK_NEAR_F("group 1 has 3000 kg left",
		             craftGroupFuelRemaining(&fuel, &s_multi, 1), 3000.0f, 0.5f);
		// 3000 / 3600. The HUD gauge reads its own stage, not the sum of everything ever
		// launched — before 5.2 a separated craft's gauge jumped the moment it staged.
		CHECK_NEAR_F("group 1's gauge reads its own tank",
		             craftGroupFuelFraction(&fuel, &s_multi, 1), 0.833333f, 1e-4f);
		CHECK_NEAR_F("the payload's gauge still reads full",
		             craftGroupFuelFraction(&fuel, &s_multi, CRAFT_GROUP_ROOT), 1.0f, 1e-4f);

		// --- asking for more than a group has empties that group and nothing else ---
		const float rest = craftGroupFuelBurn(&fuel, &s_multi, 1, 99999.0f);
		CHECK_NEAR_F("it gives back only what was really there", rest, 3000.0f, 0.5f);
		CHECK_TRUE("group 1 is dry", !craftGroupHasFuel(&fuel, &s_multi, 1));
		CHECK_TRUE("group 2 still has all of its own",
		           craftGroupHasFuel(&fuel, &s_multi, 2));
		CHECK_NEAR_F("group 1 is down to its dry mass",
		             craftGroupMassNow(&s_multi, &fuel, 1), 800.0f, 0.5f);

		// --- engines belong to a group too ---
		//
		// mdot = thrust_vac / (Isp_vac * g0) = 120000 / (285 * 9.80665) = 42.9354 kg/s. Only
		// group 1 has an engine at all, so the other two demand nothing however hard the
		// player pushes the throttle.
		CHECK_NEAR_F("only group 1 has an engine to feed",
		             craftGroupMassFlow(&s_multi, 1, 1.0f), 42.9354f, 1e-3f);
		CHECK_NEAR_F("the payload demands nothing at full throttle",
		             craftGroupMassFlow(&s_multi, CRAFT_GROUP_ROOT, 1.0f), 0.0f, 0.0f);
		CHECK_NEAR_F("neither does group 2",
		             craftGroupMassFlow(&s_multi, 2, 1.0f), 0.0f, 0.0f);

		// An engine with dry tanks makes no thrust — and "dry" now means ITS OWN group's
		// tanks. Group 1 was just emptied; groups 0 and 2 are still full and have no engine,
		// so all three read zero, each for a different and correct reason.
		CHECK_NEAR_F("a dry stage makes no thrust however full the rest of the craft is",
		             craftGroupThrust(&s_multi, &fuel, 1, 1.0f, 0.0f), 0.0f, 0.0f);
		CHECK_NEAR_F("a full stage with no engine makes none either",
		             craftGroupThrust(&s_multi, &fuel, 2, 1.0f, 0.0f), 0.0f, 0.0f);
	}

	// ---- P24: THE GROUP-ID CEILING, on the one path that never had one -------------------
	//
	// `stagingSplitAt` mints "one past the highest id in use" and, until P24, handed it back
	// without ever comparing it to CRAFT_GROUP_MAX. Every other site that mints an id does
	// compare — sim/placement.c does it twice, sim/craftfile.c does it on load, and
	// craftfile.c's own comment lists the sites that guard the ceiling and does not mention
	// this one. That omission is the bug.
	//
	// Ids are never RECYCLED (staging.h says so on purpose), so the eighth separation of a
	// flight computes 8 whether or not the earlier boosters have long since been evicted.
	// Nothing crashed: scene/world.c builds bodies with `for (g = 1; g < CRAFT_GROUP_MAX)`,
	// so the parts simply moved into an id no body is ever built for. A stage the player
	// watched fire, and then never saw again, drawn by nothing and simulated by nothing,
	// with no message anywhere.
	//
	// EIGHT decouplers, because seven cuts is exactly the number of ids CRAFT_GROUP_MAX
	// allows beside the root's — so the eighth is the first one that must be refused, and a
	// stack of seven would pass whether the guard exists or not.
	{
		craftInit(&s_ceil, &s_table);
		CHECK_EQ_INT("the ceiling stack's root is slot 0",
		             craftSetRoot(&s_ceil, "tank_small"), 0);

		int parent = 0, built = 0;
		for (int i = 0; i < CRAFT_GROUP_MAX; i++) {
			const int d = craftAttach(&s_ceil, "decoupler_small", parent, "bottom", "top");
			if (d < 0)
				break;
			parent = craftAttach(&s_ceil, "tank_small", d, "bottom", "top");
			if (parent < 0)
				break;
			built++;
		}
		CHECK_EQ_INT("eight decouplers, one more than there are ids for", built,
		             CRAFT_GROUP_MAX);

		// Seven cuts, seven ids: 1 through CRAFT_GROUP_MAX-1. Each one asserted by VALUE, so
		// a guard that refuses too early fails here rather than quietly passing the case
		// below for the wrong reason.
		for (int want = 1; want < CRAFT_GROUP_MAX; want++) {
			const int slot = stagingNext(&s_ceil, CRAFT_GROUP_ROOT);
			CHECK_TRUE("there is still a decoupler left to fire", slot > 0);
			CHECK_EQ_INT("each cut mints the next id up", stagingFire(&s_ceil, slot), want);
		}

		const int slot = stagingNext(&s_ceil, CRAFT_GROUP_ROOT);
		CHECK_TRUE("the eighth decoupler is still there to be fired", slot > 0);

		const int before = craftGroupCount(&s_ceil, CRAFT_GROUP_ROOT);
		CHECK_EQ_INT("the cut that would mint CRAFT_GROUP_MAX is REFUSED",
		             stagingFire(&s_ceil, slot), -1);
		CHECK_EQ_INT("...and nothing moved while it was refused",
		             craftGroupCount(&s_ceil, CRAFT_GROUP_ROOT), before);

		// The payoff, counted rather than asserted part by part: not one part may be filed
		// under an id scene/world.c's body loop will never look at. This is the check that
		// goes red on the bug itself rather than on the return value that reported it.
		int over = 0;
		for (int i = 0; i < s_ceil.count; i++)
			if (s_ceil.part[i].group >= CRAFT_GROUP_MAX)
				over++;
		CHECK_EQ_INT("no part is filed under an id no body is ever built for", over, 0);

		// And the refusal is not a latch: the stack is still flyable, still connected, and
		// still says it has something to stage. A player who runs out of ids gets a
		// decoupler that does nothing, not a rocket that has come apart.
		CHECK_TRUE("what is left is still one connected craft",
		           craftGroupConnected(&s_ceil, CRAFT_GROUP_ROOT));
		CHECK_TRUE("...and still believes it can stage",
		           stagingCanFire(&s_ceil, CRAFT_GROUP_ROOT));
	}
}
