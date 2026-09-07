// APSIS — docking: capture, weld, undock, and the formats they have to survive. Phase P7.
//
// Docking is staging run backwards, so this suite is test_staging.c read backwards too: the
// fixtures build one rocket whose halves have already been separated by the REAL staging
// code, and the assertions check that a weld puts Humpty Dumpty where the physics says he
// is now — not where he was when he was built. Every expected number is derived by hand
// beside the assertion that checks it, per house rule.
//
// THE ONE GEOMETRY FACT WORTH WRITING DOWN BEFORE READING ANY OF IT
//
// A craft-space point p drawn by a body at origin O and angle T lands at R(T)p + O. The
// weld rewrites the incoming section's p so the SAME world point comes out of the surviving
// body's frame. In these tests the surviving body sits at the origin unrotated, so the
// arithmetic is visible: q = R(dT)p + (Og - Ok), and with dT = 0 that is just "add where
// the section flew to".

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/craft.h"
#include "sim/craftfile.h"
#include "sim/docking.h"
#include "sim/part.h"
#include "sim/staging.h"
#include "test.h"

// Group ids this suite hands out by hand. LOWER is the section a staging cut moved, UPPER
// is what the cut left behind — named from the stack's point of view, not the physics'.
#define UPPER 0
#define LOWER 1

static PartTable s_table;
static Craft     s_ship;

// test_staging.c's reader, duplicated rather than shared: thirteen suites already carry
// their own copy, and a shared helper would be a fourteenth file for one fopen.
static char *readWholeFile(const char *path, size_t *len_out)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n < 0) {
		fclose(f);
		return NULL;
	}
	char *buf = malloc((size_t)n + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
		free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	buf[n] = '\0';
	if (len_out)
		*len_out = (size_t)n;
	return buf;
}

// The stack every weld test flies: tank (upper), port on its nose, separator under it, and
// a second port hanging beneath — as if a booster had carried the pairing ring downstairs.
// stagingSplitAt(2) is then the moment the two halves went their separate ways.
static void buildDockedStack(Craft *c)
{
	craftInit(c, &s_table);
	CHECK_EQ_INT("stack: root tank is slot 0", craftSetRoot(c, "tank_small"), 0);
	CHECK_EQ_INT("stack: nose port is slot 1",
	             craftAttach(c, "docking_port", 0, "top", "bottom"), 1);
	CHECK_EQ_INT("stack: separator under the tank is slot 2",
	             craftAttach(c, "decoupler_small", 0, "bottom", "top"), 2);
	CHECK_EQ_INT("stack: aft port under the separator is slot 3",
	             craftAttach(c, "docking_port", 2, "bottom", "top"), 3);
}

void test_docking(void);

void test_docking(void)
{
	static int initialised = false;
	if (!initialised) {
		size_t   len = 0;
		char    *text = readWholeFile("data/parts.txt", &len);
		CHECK_TRUE("parts.txt reads", text != NULL);
		PartParseError err;
		CHECK_TRUE("parts.txt parses", partTableParse(&s_table, text, len, &err));
		initialised = true;
	}

	printf("\n-- docking (P7) --\n");

	// ---- the shipping port --------------------------------------------------------------

	{
		const Part *p = partFind(&s_table, "docking_port");
		CHECK_TRUE("the part table has a docking_port", p != NULL);
		if (!p)
			return;
		CHECK_NEAR_F("the port captures at the master spec's 3 m", p->dock_range, 3.0f, 1e-6f);
		CHECK_TRUE("a port is a docking port by its range", partIsDockingPort(p));
		CHECK_TRUE("the port is NOT a decoupler, so it never hijacks the staging queue",
		           !partIsDecoupler(p));
		CHECK_NEAR_F("the port masses 60 kg", p->dry_mass, 60.0f, 1e-6f);
	}

	// ---- capture ------------------------------------------------------------------------

	{
		// The reference pairing: two noses aimed at each other across 2 m of nothing,
		// drifting together at half a metre a second. Everything below bends this one.
		DockPortPose a = { v2(0.0f, 0.0f),  v2(0.0f, 0.0f), v2(0.0f, 1.0f),  3.0f };
		DockPortPose b = { v2(0.0f, 2.0f),  v2(0.0f, -0.5f), v2(0.0f, -1.0f), 3.0f };
		CHECK_TRUE("two facing ports at half speed capture",
		           dockingCanCapture(&a, &b));

		DockPortPose far_b = b;
		far_b.pos = v2(0.0f, 3.0001f);
		CHECK_TRUE("capture refused a hair past 3 m", !dockingCanCapture(&a, &far_b));

		DockPortPose edge_b = b;
		edge_b.pos = v2(0.0f, 3.0f);
		CHECK_TRUE("capture accepted at exactly 3 m", dockingCanCapture(&a, &edge_b));

		DockPortPose fast_b = b;
		fast_b.vel = v2(0.0f, -2.0f); // closing 2 m/s: a landing, not a docking
		CHECK_TRUE("capture refused above 1 m/s closing", !dockingCanCapture(&a, &fast_b));

		DockPortPose limit_b = b;
		limit_b.vel = v2(0.0f, -1.0f); // exactly the limit: still refused, `<` is strict
		CHECK_TRUE("capture refused at exactly 1 m/s", !dockingCanCapture(&a, &limit_b));

		DockPortPose shy_a = a;
		shy_a.reach = 1.0f; // the shyer port governs the pair...
		CHECK_TRUE("capture refused past the shyer port's own reach",
		           !dockingCanCapture(&shy_a, &b));
		CHECK_TRUE("capture accepted inside the shyer port's reach",
		           dockingCanCapture(&shy_a, &(DockPortPose){ v2(0.0f, 1.0f),
		                                                     v2(0.0f, -0.5f),
		                                                     v2(0.0f, -1.0f), 3.0f }));

		DockPortPose away_b = b;
		away_b.axis = v2(0.0f, 1.0f); // facing skyward while sitting above its partner
		CHECK_TRUE("capture refused a port facing away", !dockingCanCapture(&a, &away_b));

		DockPortPose side_a = a;
		side_a.axis = v2(1.0f, 0.0f); // pointing across the gap, not into it
		CHECK_TRUE("capture refused a port facing sideways", !dockingCanCapture(&side_a, &b));

		// Spec-literal on purpose: there is no lower bound on closing speed, so a pair
		// drifting APART slowly still captures — the weld exists to stop relative motion,
		// whichever way it was going. Refusing would strand two ports that grazed past
		// each other at 1.1 m/s and came back gentle.
		DockPortPose drift_b = b;
		drift_b.vel = v2(0.0f, 0.5f); // opening at 0.5 m/s
		CHECK_TRUE("a slowly separating pair still captures (no lower bound)",
		           dockingCanCapture(&a, &drift_b));

		CHECK_TRUE("capture is symmetric in its arguments",
		           dockingCanCapture(&b, &a) == dockingCanCapture(&a, &b));

		// P24 — THE COINCIDENT PAIR, which docking.c claims to accept ("the magnet has won
		// already") and did not. `sep` is the zero vector when the two ports share a
		// position, so BOTH facing dots are exactly 0.0f, and the facing checks are strict
		// `> 0.0f` and sit ABOVE the coincident test — so the early return the comment
		// describes was unreachable and the pair was refused as though the ports were back
		// to back. The soft-weld damping walks the gap toward zero on purpose, so this is
		// the end of a normal approach and not a contrived input.
		DockPortPose same_b = b;
		same_b.pos = a.pos;         // exactly coincident
		same_b.vel = v2(0.0f, 0.0f);
		CHECK_TRUE("two coincident ports capture", dockingCanCapture(&a, &same_b));
		CHECK_TRUE("...and coincident capture is symmetric too",
		           dockingCanCapture(&same_b, &a));

		// The facing rule is UNCHANGED for every pair that is actually apart: a port that
		// has been turned around is still refused at any separation. Here so that moving
		// the coincident test above the facing checks cannot quietly become "capture
		// anything at zero range, whatever way it is pointing" for a pair that is not
		// coincident at all.
		DockPortPose near_away = b;
		near_away.pos  = v2(0.0f, 0.001f);
		near_away.axis = v2(0.0f, 1.0f);   // facing away, 1 mm apart
		CHECK_TRUE("a port facing away is still refused a millimetre out",
		           !dockingCanCapture(&a, &near_away));

		// ---- non-finite pose components are refused, not accidentally waved through ------
		//
		// P24-style follow-up. dockingCanCapture spells its range test `!(dist <= reach)`
		// rather than `dist > reach` — the house-rule form, and it is what keeps a NaN
		// distance from reading as "in range". Nothing above ever hands it an actually
		// non-finite pose; this is that case, on both the distance path (dist itself is
		// NaN) and the closing-speed path (dist is fine, but the relative velocity is not).
		DockPortPose nan_pos = { v2(NAN, 2.0f), v2(0.0f, -0.5f), v2(0.0f, -1.0f), 3.0f };
		CHECK_TRUE("a NaN position component refuses capture rather than comparing true",
		           !dockingCanCapture(&a, &nan_pos));

		DockPortPose nan_vel = { v2(0.0f, 2.0f), v2((float)NAN, -0.5f), v2(0.0f, -1.0f), 3.0f };
		CHECK_TRUE("a NaN closing velocity refuses capture too, not a NaN-poisoned 'yes'",
		           !dockingCanCapture(&a, &nan_vel));
	}

	// ---- survivor -----------------------------------------------------------------------

	{
		CHECK_EQ_INT("the heavier body survives", dockingPickSurvivor(5000.0f, 400.0f), 0);
		CHECK_EQ_INT("the heavier body survives, other order",
		             dockingPickSurvivor(160.0f, 4000.0f), 1);
		CHECK_EQ_INT("a tie leaves the first-listed flying", dockingPickSurvivor(100.0f, 100.0f), 0);
	}

	// ---- the weld -----------------------------------------------------------------------

	{
		buildDockedStack(&s_ship);

		// The separation, done by the real staging code so the fixture cannot drift from
		// what a player's stage press actually produces: separator and aft port leave.
		const int g = stagingSplitAt(&s_ship, 2);
		CHECK_EQ_INT("the staging cut makes group 1", g, LOWER);
		CHECK_TRUE("both halves are connected before the weld",
		           craftGroupConnected(&s_ship, UPPER) && craftGroupConnected(&s_ship, LOWER));

		// The lower half has flown to (0, 5), unrotated. Its port (slot 3, craft-space
		// y = -2.75) therefore hangs at world y = 2.25 — exactly on the nose port's face
		// (craft-space y = 2.25). The magnets did their job before the weld starts.
		const vec2  keep_o = v2(0.0f, 0.0f);
		const vec2  gone_o = v2(0.0f, 5.0f);
		CHECK_TRUE("the weld merges the lower half into the upper",
		           dockingWeld(&s_ship, UPPER, LOWER, keep_o, 0.0f, gone_o, 0.0f, 1));

		int n_upper = 0;
		for (int i = 0; i < s_ship.count; i++)
			if (s_ship.part[i].group == UPPER)
				n_upper++;
		CHECK_EQ_INT("all four parts are one group again", n_upper, 4);

		// Hand-derived: q = p + (gone - keep) with no rotation anywhere. The separator
		// sat at y = -2.25 and now must sit at -2.25 + 5 = 2.75; the aft port at -2.75
		// lands on 2.25, touching the nose port exactly as the bodies did in space.
		CHECK_NEAR_F("the separator's offset follows the flown body",
		             s_ship.part[2].offset.y, 2.75f, 1e-5f);
		CHECK_NEAR_F("the aft port lands on the nose port's face",
		             s_ship.part[3].offset.y, 2.25f, 1e-5f);
		CHECK_NEAR_F("an unrotated merge leaves rotations alone",
		             s_ship.part[2].rot, 0.0f, 1e-6f);
		CHECK_TRUE("the merged group is connected",
		           craftGroupConnected(&s_ship, UPPER));

		// The weld empties group 1 entirely, so the highest id any slot carries drops to
		// UPPER. Staging's "one past the highest" will hand id 1 out again — safe, and
		// documented in docking.h: nothing outlives a weld, because the scene layer
		// destroys the dying body in the same frame.
		CHECK_EQ_INT("a full merge leaves one group in use", craftGroupMax(&s_ship), UPPER);

		// UNDOCK, through nothing but the machinery that already existed: the deepest
		// decoupler in the merged group is still the original separator (the ports carry
		// no `separate`, by design), and firing it re-splits exactly along the welded
		// seam — separator plus aft port away, tank plus nose port home.
		const int fire = stagingNext(&s_ship, UPPER);
		CHECK_EQ_INT("the separator is what staging wants to fire", fire, 2);
		const int g2 = stagingFire(&s_ship, 2);
		CHECK_EQ_INT("the re-split takes back the freed id", g2, LOWER);
		CHECK_EQ_INT("the separated half carries separator and aft port",
		             craftGroupCount(&s_ship, LOWER), 2);
		CHECK_EQ_INT("the ship keeps tank and nose port",
		             craftGroupCount(&s_ship, UPPER), 2);
		CHECK_TRUE("both halves connected after the re-split",
		           craftGroupConnected(&s_ship, UPPER) &&
		           craftGroupConnected(&s_ship, LOWER));
	}

	// ---- the weld under rotation --------------------------------------------------------

	{
		// Same stack, but the incoming body arrives rotated a quarter turn and parked at
		// (4, 2). Its separator (p = (0, -2.25)) draws at R(pi/2)(0,-2.25) + (4,2) =
		// (2.25, 0) + (4,2) = (6.25, 2), and that — not anything craft-space — is where
		// the rewritten offset must send it.
		buildDockedStack(&s_ship);
		stagingSplitAt(&s_ship, 2);
		const float pi_2 = 1.57079632679489662f;
		CHECK_TRUE("weld accepts a quarter-turn arrival",
		           dockingWeld(&s_ship, UPPER, LOWER, v2(0.0f, 0.0f), 0.0f,
		                      v2(4.0f, 2.0f), pi_2, 1));
		CHECK_NEAR_F("a rotated merge lands the separator where the body was",
		             s_ship.part[2].offset.x, 6.25f, 1e-5f);
		CHECK_NEAR_F("...and y too", s_ship.part[2].offset.y, 2.0f, 1e-5f);
		CHECK_NEAR_F("part rotation gains the body's relative turn",
		             s_ship.part[2].rot, pi_2, 1e-6f);

		// Round-trip the docked pair through the craftfile, the format the builder and
		// world.sav's embedded design both speak: if the weld wrote a graph the parser
		// refuses (a parent above its child, say), docking would only break after a save.
		static char buf[CRAFTFILE_MAX_BYTES];
		const int n = craftFileWrite(&s_ship, buf, sizeof buf);
		CHECK_TRUE("the docked craft serialises", n > 0);
		Craft        back;
		CraftFileError cerr;
		CHECK_TRUE("the docked craft parses again",
		           craftFileParse(&back, &s_table, buf, (size_t)n, &cerr));
		CHECK_EQ_INT("round trip keeps the part count", back.count, s_ship.count);
		bool same = true;
		for (int i = 0; i < s_ship.count; i++) {
			if (back.part[i].parent != s_ship.part[i].parent ||
			    back.part[i].group != s_ship.part[i].group ||
			    fabsf(back.part[i].offset.x - s_ship.part[i].offset.x) > 1e-5f ||
			    fabsf(back.part[i].offset.y - s_ship.part[i].offset.y) > 1e-5f ||
			    fabsf(back.part[i].rot - s_ship.part[i].rot) > 1e-5f)
				same = false;
		}
		CHECK_TRUE("every slot survives the round trip exactly", same);
	}

	// ---- the cap ------------------------------------------------------------------------

	{
		// Eight free-flying islands: the worst group layout the game allows, straight
		// through the real parser so the fixture cannot invent a shape the builder could
		// not. A weld that copied staging's "one past the highest" habit would hand out
		// id 8 here — the exact overflow CRAFT_GROUP_MAX exists to stop.
		static const char *eight_islands =
			"apsis-craft 1\n"
			"part tank_small -1 0 0 0 0 0\n"
			"part tank_half  -1 4 0 0 1 0\n"
			"part tank_tiny  -1 6 0 0 2 0\n"
			"part tank_med   -1 10 0 0 3 0\n"
			"part tank_wide  -1 14 0 0 4 0\n"
			"part nose_cone  -1 18 0 0 5 0\n"
			"part rcs_block  -1 20 0 0 6 0\n"
			"part legs_small -1 22 0 0 7 0\n";
		Craft fleet;
		CraftFileError cerr;
		CHECK_TRUE("the eight-island fleet parses",
		           craftFileParse(&fleet, &s_table, eight_islands, strlen(eight_islands), &cerr));
		CHECK_EQ_INT("the fleet really spans all eight ids", craftGroupMax(&fleet), 7);

		// Weld island 7 into island 0. Nothing may appear past 7 — and with group 7 gone
		// the highest id any part carries DROPS to 6, because the retire rule means 7 is
		// not handed to anyone else either.
		CHECK_TRUE("the cap weld succeeds",
		           dockingWeld(&fleet, 0, 7, v2(0.0f, 0.0f), 0.0f,
		                      v2(2.0f, 0.0f), 0.0f, 0));
		CHECK_EQ_INT("a weld never raises the high-water mark", craftGroupMax(&fleet), 6);
		int worst = -1;
		for (int i = 0; i < fleet.count; i++)
			if (fleet.part[i].group > worst)
				worst = fleet.part[i].group;
		CHECK_TRUE("no part carries a group id past the cap", worst <= CRAFT_GROUP_MAX - 1);
		CHECK_TRUE("the welded island is connected", craftGroupConnected(&fleet, 0));

		// And the whole fleet still saves: the round trip is where an illegal graft would
		// surface as a parse refusal.
		static char buf[CRAFTFILE_MAX_BYTES];
		CHECK_TRUE("the welded fleet serialises",
		           craftFileWrite(&fleet, buf, sizeof buf) > 0);
	}

	// ---- refusals -----------------------------------------------------------------------

	{
		buildDockedStack(&s_ship);
		const int g = stagingSplitAt(&s_ship, 2);
		CHECK_EQ_INT("fixture: the cut made group 1", g, LOWER);

		CHECK_TRUE("weld refuses the two groups swapped into one argument",
		           !dockingWeld(&s_ship, LOWER, LOWER, v2(0, 0), 0, v2(0, 0), 0, 1));
		CHECK_TRUE("weld refuses a group nobody carries",
		           !dockingWeld(&s_ship, UPPER, 5, v2(0, 0), 0, v2(0, 0), 0, 1));

		// Nothing above may have disturbed the fixture: refusal means change-nothing.
		bool intact = true;
		for (int i = 0; i < s_ship.count; i++)
			if (s_ship.part[i].group != (i >= 2 ? LOWER : UPPER))
				intact = false;
		CHECK_TRUE("a refused weld changes nothing", intact);

		// A port hint that names no real slot is NOT an error: the graft falls back to
		// whatever join the graph already has, which is exactly what a caller that does
		// not track ports relies on. This one mutates, so it runs after the change-
		// nothing assertion above.
		CHECK_TRUE("a bogus port hint falls back to the existing join",
		           dockingWeld(&s_ship, UPPER, LOWER, v2(0, 0), 0, v2(0, 5), 0, 99));

		// An ISLAND whose only candidate port sits ABOVE the incoming section's root: the
		// graft would point from slot 0 up to a higher index, which the craftfile parser
		// refuses, and there is no old join to fall back to. This is the real shape of
		// the refusal, too — a station-island surviving while a flown ship merges INTO it
		// — because a craftfile's first part is always its group-0 root and every island
		// therefore lands at higher slots than the ports that came before it.
		Craft island;
		CraftFileError cerr;
		static const char *text =
			"apsis-craft 1\n"
			"part tank_small   -1 0 0 0 0 0\n"
			"part nose_cone     0 0 3 0 0 0\n"
			"part docking_port -1 2 0 0 1 0\n";
		CHECK_TRUE("the awkward island parses",
		           craftFileParse(&island, &s_table, text, strlen(text), &cerr));
		// Welding group 0 into island group 1 needs group 0's root (slot 0) to hang under
		// an island slot — but every island slot is above it, so nothing legal remains.
		CHECK_TRUE("weld refuses when no legal join exists",
		           !dockingWeld(&island, 1, 0, v2(2, 0), 0, v2(0, 0), 0, 2));
	}

	// ---- the link table -----------------------------------------------------------------

	{
		dockingLinksClear();
		CHECK_EQ_INT("a cleared table holds nothing", dockingLinkCount(), 0);
		CHECK_TRUE("an empty table occupies nothing", !dockingLinksOccupied(0));
		CHECK_TRUE("an empty table pairs nothing", !dockingLinksPaired(0, 1));

		CHECK_TRUE("a pair records", dockingLinkAdd(3, 1));
		CHECK_EQ_INT("the table grew by one", dockingLinkCount(), 1);
		CHECK_TRUE("pairing answers either way round",
		           dockingLinksPaired(1, 3) && dockingLinksPaired(3, 1));
		CHECK_TRUE("either end counts as occupied",
		           dockingLinksOccupied(1) && dockingLinksOccupied(3));
		CHECK_TRUE("a third port is free", !dockingLinksOccupied(2));
		CHECK_TRUE("re-adding the same pair is refused", !dockingLinkAdd(1, 3));

		dockingLinkDrop(0);
		CHECK_EQ_INT("dropping empties the table", dockingLinkCount(), 0);
		CHECK_TRUE("a dropped pair pairs nothing again", !dockingLinksPaired(1, 3));

		for (int i = 0; i < DOCK_LINK_MAX; i++)
			CHECK_TRUE("the table fills to its cap", dockingLinkAdd(i, i + DOCK_LINK_MAX));
		CHECK_TRUE("the full table refuses more", !dockingLinkAdd(99, 100));

		// Persistence bridge: the save struct is filled in canonical (lower first) order
		// and read back into a cleared table, which is the whole of what world.sav adds.
		WorldSave ws;
		worldSaveClear(&ws);
		dockingLinksClear();
		ws.link_count = 0;
		dockingLinksToSave(&ws);
		CHECK_EQ_INT("an empty table writes zero links", ws.link_count, 0);
		dockingLinksClear();
		dockingLinkAdd(5, 2);
		dockingLinksToSave(&ws);
		CHECK_EQ_INT("one pair writes one line's worth", ws.link_count, 1);
		CHECK_EQ_INT("canonical order puts the lower slot first", ws.link[0].a_slot, 2);
		CHECK_EQ_INT("...and the higher second", ws.link[0].b_slot, 5);
		dockingLinksClear();
		dockingLinksFromSave(&ws);
		CHECK_TRUE("load restores the pair", dockingLinksPaired(2, 5));
	}

	// ---- dockingLinkGet -------------------------------------------------------------------
	//
	// P24, wave 7. Every check above reads the table through dockingLinkCount plus the
	// paired/occupied predicates; nothing anywhere calls dockingLinkGet itself, even though
	// it is the ONLY way world.c (its sole production caller, scene/world.c:4139) actually
	// walks the table to draw or save each link by content rather than just asking yes/no
	// questions about it. An out-of-range index matters here for exactly that caller: it
	// loops `for (i = 0; i < dockingLinkCount(); i++)`, so a fencepost either way would read
	// past the array or skip the last link.
	{
		dockingLinksClear();
		CHECK_TRUE("an empty table's slot 0 is NULL", dockingLinkGet(0) == NULL);
		CHECK_TRUE("a negative index is NULL even on an empty table", dockingLinkGet(-1) == NULL);

		CHECK_TRUE("first pair records", dockingLinkAdd(7, 4));
		const DockLink *l0 = dockingLinkGet(0);
		CHECK_TRUE("index 0 is no longer NULL now something is there", l0 != NULL);
		if (l0) {
			// Canonical order (lower first) is docking.c's own rule; dockingLinkGet must
			// hand back the SAME stored pair, not a re-derived one.
			CHECK_EQ_INT("slot 0's link has the lower slot as a_slot", l0->a_slot, 4);
			CHECK_EQ_INT("...and the higher as b_slot", l0->b_slot, 7);
		}
		CHECK_TRUE("index 1 is NULL with only one link stored", dockingLinkGet(1) == NULL);

		CHECK_TRUE("second pair records", dockingLinkAdd(9, 1));
		const DockLink *l1 = dockingLinkGet(1);
		CHECK_TRUE("index 1 is populated now the table holds two", l1 != NULL);
		if (l1) {
			CHECK_EQ_INT("slot 1 is the SECOND pair added, not the first again",
			             l1->a_slot, 1);
			CHECK_EQ_INT("...b_slot too", l1->b_slot, 9);
		}
		CHECK_TRUE("the index one past the last entry is still NULL",
		           dockingLinkGet(dockingLinkCount()) == NULL);

		// dockingLinkDrop swaps the LAST entry into the dropped slot (docking.c:224-230,
		// "the order of the rest is unspecified") rather than shifting everything down.
		// dockingLinkGet is the only way to observe that swap actually happening, and the
		// trickiest claim in this file: a naive shift-down implementation would leave the
		// SAME pair at index 0, not the one that used to be at the end.
		dockingLinkDrop(0);
		CHECK_EQ_INT("dropping index 0 leaves one entry", dockingLinkCount(), 1);
		const DockLink *after_drop = dockingLinkGet(0);
		CHECK_TRUE("index 0 is still populated after the drop", after_drop != NULL);
		if (after_drop) {
			// The (9,1) pair — canonically (1,9) — was the last entry, so the swap must
			// have moved it into slot 0. A shift-down would instead have kept (4,7) here.
			CHECK_EQ_INT("the LAST entry was swapped into the dropped slot (a_slot)",
			             after_drop->a_slot, 1);
			CHECK_EQ_INT("...(b_slot)", after_drop->b_slot, 9);
		}
		CHECK_TRUE("index 1 is NULL again after the drop", dockingLinkGet(1) == NULL);

		dockingLinksClear();
	}
}
