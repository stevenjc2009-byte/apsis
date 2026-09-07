// APSIS — the build editor's placement model (Phase 7.2). See source/sim/placement.h for
// what each function promises; this file checks the promise, not the implementation.
//
// Every craft here is built from the four real parts in data/parts.txt, by the same
// craftAttach/craftAttachAt path the flight code uses — never a hand-poked offset — so a
// wrong node position in the data file would show up here exactly as it would in the game.
// The one exception is the "two hulls overlap" case for editorHitTest, which pokes a
// CraftPart directly because the thing under test is pure geometry and does not care
// whether the overlap is one a real attachment could ever produce.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/craft.h"
#include "sim/placement.h"
#include "sim/part.h"
#include "test.h"

// Not M_PI, for the same reason source/sim/node.c avoids it: not every libm header ships
// it under a strict standard mode, and nothing here needs more than double precision's
// worth of it anyway.
static const float EDITOR_HALF_PI = 1.5707963267948966f;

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

// engine_small root (slot 0) -- tank_small (slot 1) -- decoupler_small (slot 3) --
// rcs_block (slot 4), with a SECOND decoupler_small (slot 2) hanging directly off the
// engine's other node as a sibling of the tank. Slot 2 exists specifically to be a valid
// re-attach target for slot 3's subtree: it has a lower index than slot 3 but is not an
// ancestor of it, which is exactly the case editorFindSnapFor/editorMove have to get right.
static void buildChain(Craft *c)
{
	craftInit(c, &s_table);
	craftSetRoot(c, "engine_small");                              // slot 0, (0,0)
	craftAttach(c, "tank_small", 0, "top", "bottom");              // slot 1, (0,2.75)
	craftAttach(c, "decoupler_small", 0, "bottom", "top");         // slot 2, (0,-1.0)
	craftAttach(c, "decoupler_small", 1, "top", "bottom");         // slot 3, (0,5.0)
	craftAttach(c, "rcs_block", 3, "top", "bottom");                // slot 4, (0,5.5)
}

void test_placement(void);

void test_placement(void)
{
	printf("\n-- build editor placement model (7.2) --\n");

	{
		size_t len = 0;
		char *text = readWholeFile("data/parts.txt", &len);
		CHECK_TRUE("data/parts.txt is readable", text != NULL);
		if (!text)
			return;
		PartParseError err;
		const bool ok = partTableParse(&s_table, text, len, &err);
		if (!ok)
			printf("      parse error, line %d: %s\n", err.line, err.msg);
		free(text);
		CHECK_TRUE("data/parts.txt parses", ok);
		if (!ok)
			return;
	}

	// ---- editorFindSnap: the tank near the engine's top node --------------------------
	// Hand-computed exactly as tests/test_craft.c does: the engine's `top` node is at
	// (0, 0.75) and the tank's `bottom` node is at (0, -2.0) in its own frame, so the two
	// coincide when the tank's centre is at (0, 0.75) - (0, -2.0) = (0, 2.75). The ghost is
	// dropped a little off that line so the search has to do real work to find it.
	{
		Craft c;
		craftInit(&c, &s_table);
		CHECK_EQ_INT("engine becomes slot 0", craftSetRoot(&c, "engine_small"), 0);

		EditorSnap snap;
		const bool found = editorFindSnap(&c, "tank_small", v2(0.1f, 2.6f), 0.0f, 1.0f, &snap);
		CHECK_TRUE("a snap is found for the tank near the engine's top node", found);
		if (found) {
			CHECK_EQ_INT("snap hosts on the engine (only slot)", snap.to_slot, 0);
			CHECK_EQ_INT("snap picks the engine's top node", snap.to_node, 0);
			CHECK_EQ_INT("snap picks the tank's bottom node", snap.my_node, 1);
			CHECK_NEAR_F("snap distance is the ghost-to-node gap", snap.dist,
			             0.18027756f, 1e-4f);
			CHECK_NEAR_F("snap centre is on the craft axis", snap.offset.x, 0.0f, 1e-4f);
			CHECK_NEAR_F("snap centre is 2.75 m up", snap.offset.y, 2.75f, 1e-4f);
		}

		// ---- radius boundary, either side of the real gap (0.1803 m) ------------------
		EditorSnap boundary;
		CHECK_TRUE("radius comfortably past the gap finds it",
		           editorFindSnap(&c, "tank_small", v2(0.1f, 2.6f), 0.0f, 0.2f, &boundary));
		CHECK_TRUE("radius short of the gap refuses it",
		           !editorFindSnap(&c, "tank_small", v2(0.1f, 2.6f), 0.0f, 0.15f, &boundary));

		// ---- no snap beyond radius, no snap for an unknown part ------------------------
		EditorSnap out;
		CHECK_TRUE("nothing in range refuses",
		           !editorFindSnap(&c, "tank_small", v2(1000.0f, 1000.0f), 0.0f, 5.0f, &out));
		CHECK_TRUE("an unknown part id refuses",
		           !editorFindSnap(&c, "does_not_exist", v2(0.0f, 0.75f), 0.0f, 10.0f, &out));

		// ---- determinism: the same drag twice gives the identical EditorSnap ----------
		EditorSnap first, second;
		const bool f1 = editorFindSnap(&c, "tank_small", v2(0.1f, 2.6f), 0.0f, 1.0f, &first);
		const bool f2 = editorFindSnap(&c, "tank_small", v2(0.1f, 2.6f), 0.0f, 1.0f, &second);
		CHECK_TRUE("repeated search #1 succeeds", f1);
		CHECK_TRUE("repeated search #2 succeeds", f2);
		CHECK_EQ_INT("repeated search: same to_slot", second.to_slot, first.to_slot);
		CHECK_EQ_INT("repeated search: same to_node", second.to_node, first.to_node);
		CHECK_EQ_INT("repeated search: same my_node", second.my_node, first.my_node);
		CHECK_NEAR_F("repeated search: same dist", second.dist, first.dist, 0.0f);
		CHECK_NEAR_F("repeated search: same offset.x", second.offset.x, first.offset.x, 0.0f);
		CHECK_NEAR_F("repeated search: same offset.y", second.offset.y, first.offset.y, 0.0f);
	}

	// ---- editorFindSnap: a genuine tie, to prove the tie-break rule and not just repeat
	// -able output.
	//
	// The tie has to be EXCLUSIVE to the two slots being discriminated, which the first
	// version of this test got wrong: it hung two decouplers off the root engine's two
	// nodes and dropped the ghost on the engine's own centre, where the ENGINE's nodes are
	// 0.5 m away too. That is a four-way tie, slot 0 is legitimately the lowest, and the
	// test failed asserting slot 1 — the rule was right and the fixture was not. Written
	// down because a tie-break test that ties against something it did not mean to is not a
	// tie-break test at all.
	//
	// So: a stack, with the two decouplers' facing nodes exactly COINCIDENT (dist 0) and
	// the root tank's nearest node a clear 0.5 m further off. Only slots 1 and 2 can win,
	// and the rule says the lower one does.
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");                                          // slot 0
		const int a = craftAttach(&c, "decoupler_small", 0, "top", "bottom");    // slot 1
		const int b = craftAttach(&c, "decoupler_small", 1, "top", "bottom");    // slot 2
		CHECK_EQ_INT("tie craft: decoupler A is slot 1", a, 1);
		CHECK_EQ_INT("tie craft: decoupler B is slot 2", b, 2);

		// A.top and B.bottom are the same point, (0, 2.5). An rcs_block centred at
		// (0, 2.75) puts its own `bottom` node exactly there — zero distance to a node on
		// each decoupler. The tank's nearest node is (0, 2.0), 0.5 m away.
		EditorSnap snap;
		const bool found = editorFindSnap(&c, "rcs_block", v2(0.0f, 2.75f), 0.0f, 1.0f, &snap);
		CHECK_TRUE("a tied search still finds a snap", found);
		if (found) {
			CHECK_EQ_INT("tie-break picks the LOWER to_slot", snap.to_slot, 1);
			CHECK_EQ_INT("tie-break: decoupler A's top node", snap.to_node, 0);
			CHECK_EQ_INT("tie-break: the rcs block's bottom node", snap.my_node, 1);
			CHECK_NEAR_F("tie-break distance is the true minimum", snap.dist, 0.0f, 1e-4f);
			CHECK_NEAR_F("tie-break centre x", snap.offset.x, 0.0f, 1e-4f);
			CHECK_NEAR_F("tie-break centre y", snap.offset.y, 2.75f, 1e-4f);
		}

		// The other half of the same claim: with the root's own node made the NEAREST, the
		// search must pick slot 0 — otherwise "lowest slot wins" could be passing above
		// only because it happens to be what the loop reaches first.
		EditorSnap low;
		CHECK_TRUE("a search nearest the root finds one",
		           editorFindSnap(&c, "rcs_block", v2(0.0f, -2.25f), 0.0f, 1.0f, &low));
		CHECK_EQ_INT("nearest-to-root picks slot 0", low.to_slot, 0);
		CHECK_EQ_INT("nearest-to-root picks the tank's bottom node", low.to_node, 1);
	}

	// ---- editorPlace: bad inputs first, so none of them can be masked by a mutation from
	// an earlier successful call --------------------------------------------------------
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "engine_small");

		EditorSnap snap;
		CHECK_TRUE("setup: snap found for the placement tests",
		           editorFindSnap(&c, "tank_small", v2(0.1f, 2.6f), 0.0f, 1.0f, &snap));

		CHECK_EQ_INT("editorPlace refuses a rot that does not match the snap",
		             editorPlace(&c, "tank_small", &snap, 0.3f), -1);
		CHECK_EQ_INT("editorPlace refuses a NULL snap",
		             editorPlace(&c, "tank_small", NULL, 0.0f), -1);
		CHECK_EQ_INT("editorPlace refuses an unknown part id even with a good snap",
		             editorPlace(&c, "does_not_exist", &snap, 0.0f), -1);

		EditorSnap bad_slot = snap;
		bad_slot.to_slot = 99;
		CHECK_EQ_INT("editorPlace refuses an out-of-range to_slot",
		             editorPlace(&c, "tank_small", &bad_slot, 0.0f), -1);

		CHECK_EQ_INT("none of the refused placements added a part", c.count, 1);

		// ---- now the real placement, and it lands exactly where the snap said ---------
		const int slot = editorPlace(&c, "tank_small", &snap, 0.0f);
		CHECK_TRUE("editorPlace with the matching rot succeeds", slot >= 0);
		CHECK_EQ_INT("the placed tank is slot 1", slot, 1);
		CHECK_EQ_INT("the craft now has two parts", c.count, 2);
		if (slot >= 0) {
			CHECK_NEAR_F("placed part's centre.x equals snap->offset.x",
			             c.part[slot].offset.x, snap.offset.x, 1e-4f);
			CHECK_NEAR_F("placed part's centre.y equals snap->offset.y",
			             c.part[slot].offset.y, snap.offset.y, 1e-4f);
		}
	}

	// ---- editorFindSnapFor: never a host at or inside the moving subtree --------------
	{
		Craft c;
		buildChain(&c);
		CHECK_EQ_INT("chain craft has 5 parts", c.count, 5);

		// Moving the tank (slot 1, subtree {1,3,4}): the only slot with a lower index is
		// the engine, so that is the only possible answer whatever the ghost says.
		EditorSnap snap1;
		const bool f1 = editorFindSnapFor(&c, 1, v2(0.0f, 0.75f), 0.0f, 100.0f, &snap1);
		CHECK_TRUE("snap-for-move finds a host for the tank", f1);
		if (f1) {
			CHECK_EQ_INT("the only eligible host for the tank is the engine",
			             snap1.to_slot, 0);
		}

		// Moving the decoupler at slot 3 (subtree {3,4}) toward slot 2's own bottom node:
		// exact coincidence, dist 0, and the unique minimum (checked by hand below).
		EditorSnap snap3;
		const bool f3 = editorFindSnapFor(&c, 3, v2(0.0f, -1.5f), 0.0f, 1.0f, &snap3);
		CHECK_TRUE("snap-for-move finds a host for the loose decoupler", f3);
		if (f3) {
			CHECK_EQ_INT("host is the sibling decoupler, not an ancestor", snap3.to_slot, 2);
			CHECK_EQ_INT("host node is the sibling's bottom", snap3.to_node, 1);
			CHECK_EQ_INT("my node is this decoupler's top", snap3.my_node, 0);
			CHECK_NEAR_F("the two nodes coincide exactly", snap3.dist, 0.0f, 1e-4f);
			CHECK_TRUE("host is never >= the moving slot", snap3.to_slot < 3);
			CHECK_TRUE("host is never inside the moving subtree",
			           !editorInSubtree(&c, 3, snap3.to_slot));
		}

		CHECK_TRUE("moving_slot -1 refuses",
           !editorFindSnapFor(&c, -1, v2(0.0f, 0.0f), 0.0f, 10.0f, &snap1));
		CHECK_TRUE("moving_slot == count refuses",
		           !editorFindSnapFor(&c, c.count, v2(0.0f, 0.0f), 0.0f, 10.0f, &snap1));
	}

	// ---- editorMove: bad inputs, none of which may touch the craft --------------------
	{
		Craft c;
		buildChain(&c);
		const vec2  slot3_before = c.part[3].offset;
		const float rot3_before  = c.part[3].rot;

		EditorSnap dummy = { 0, 0, 0, { 0.0f, 0.0f }, 0.0f };
		CHECK_EQ_INT("editorMove refuses the root", editorMove(&c, 0, &dummy, 0.0f), 0);
		CHECK_EQ_INT("editorMove refuses a negative slot", editorMove(&c, -1, &dummy, 0.0f), 0);
		CHECK_EQ_INT("editorMove refuses slot == count",
		             editorMove(&c, c.count, &dummy, 0.0f), 0);
		CHECK_EQ_INT("editorMove refuses a NULL snap", editorMove(&c, 3, NULL, 0.0f), 0);

		EditorSnap self_attach = { 3, 0, 0, { 0.0f, 0.0f }, 0.0f };
		CHECK_EQ_INT("editorMove refuses attaching a slot to itself",
		             editorMove(&c, 3, &self_attach, 0.0f), 0);

		EditorSnap into_own_child = { 4, 0, 0, { 0.0f, 0.0f }, 0.0f };
		CHECK_EQ_INT("editorMove refuses a to_slot inside the moving subtree",
		             editorMove(&c, 3, &into_own_child, 0.0f), 0);

		CHECK_NEAR_F("none of the refusals moved slot 3 (x)",
		             c.part[3].offset.x, slot3_before.x, 0.0f);
		CHECK_NEAR_F("none of the refusals moved slot 3 (y)",
		             c.part[3].offset.y, slot3_before.y, 0.0f);
		CHECK_NEAR_F("none of the refusals rotated slot 3",
		             c.part[3].rot, rot3_before, 0.0f);

		// ---- the real move: slot 3's subtree {3,4} re-attached to slot 2, rotated -----
		EditorSnap snap3;
		CHECK_TRUE("setup: snap found for the real move",
		           editorFindSnapFor(&c, 3, v2(0.0f, -1.5f), 0.0f, 1.0f, &snap3));

		const vec2  slot4_before = c.part[4].offset;
		const float pair_dist_before =
			v2Len(v2Sub(c.part[4].offset, c.part[3].offset));

		const float move_rot = 0.3f;
		const int moved = editorMove(&c, 3, &snap3, move_rot);
		CHECK_EQ_INT("editorMove carries exactly the 2-part subtree", moved, 2);
		CHECK_EQ_INT("slot 3's parent is now the new host", c.part[3].parent, 2);
		CHECK_EQ_INT("slot 3's group follows its new host's group",
		             c.part[3].group, c.part[2].group);
		CHECK_NEAR_F("slot 3's rot is exactly the requested rot",
		             c.part[3].rot, move_rot, 1e-6f);
		CHECK_NEAR_F("slot 4's rot carried the same delta as slot 3",
		             c.part[4].rot, rot3_before + move_rot, 1e-6f);

		// Rigid means the subtree's own shape does not change: the distance between the
		// two carried parts must survive the move exactly.
		const float pair_dist_after = v2Len(v2Sub(c.part[4].offset, c.part[3].offset));
		CHECK_NEAR_F("editorMove preserves the pairwise distance within the subtree",
		             pair_dist_after, pair_dist_before, 1e-4f);
		CHECK_TRUE("editorMove actually displaced slot 4",
		           v2Len(v2Sub(c.part[4].offset, slot4_before)) > 1e-3f);

		// And the join it was asked to make is the join it made: the host's `bottom` node
		// and the moved part's `top` node land on the same point in craft space.
		const Part *host   = &s_table.part[c.part[2].part];
		const Part *moving = &s_table.part[c.part[3].part];
		const vec2 host_node = v2Add(c.part[2].offset,
		                             v2Rot(host->node[snap3.to_node].pos, c.part[2].rot));
		const vec2 my_node   = v2Add(c.part[3].offset,
		                             v2Rot(moving->node[snap3.my_node].pos, c.part[3].rot));
		CHECK_NEAR_F("moved join coincides on x", my_node.x, host_node.x, 1e-4f);
		CHECK_NEAR_F("moved join coincides on y", my_node.y, host_node.y, 1e-4f);
	}

	// ---- editorRotate: a two-level subtree, +90 then -90 restores everything ----------
	{
		Craft c;
		buildChain(&c);

		const vec2 centre       = c.part[1].offset;   // tank, (0, 2.75) -- unchanged throughout
		const vec2 slot3_before = c.part[3].offset;    // (0, 5.0)
		const vec2 slot4_before = c.part[4].offset;    // (0, 5.5)

		const int moved_fwd = editorRotate(&c, 1, EDITOR_HALF_PI);
		CHECK_EQ_INT("rotating the tank carries all 3 parts of its subtree", moved_fwd, 3);
		CHECK_NEAR_F("rotate: slot 1's own centre does not move (x)",
		             c.part[1].offset.x, centre.x, 1e-4f);
		CHECK_NEAR_F("rotate: slot 1's own centre does not move (y)",
		             c.part[1].offset.y, centre.y, 1e-4f);
		CHECK_NEAR_F("rotate: slot 1's rot increased by +90 deg",
		             c.part[1].rot, EDITOR_HALF_PI, 1e-4f);

		// A +90 deg turn about (0, 2.75) sends a point 2.25 m straight above it to 2.25 m
		// to its LEFT: hand-computable because a vertical vector rotated 90 deg is exact.
		CHECK_NEAR_F("rotate +90: slot 3 swung to -2.25 (x)", c.part[3].offset.x, -2.25f, 1e-4f);
		CHECK_NEAR_F("rotate +90: slot 3 stayed level with the pivot (y)",
		             c.part[3].offset.y, 2.75f, 1e-4f);
		CHECK_NEAR_F("rotate +90: slot 4 swung to -2.75 (x)", c.part[4].offset.x, -2.75f, 1e-4f);
		CHECK_NEAR_F("rotate +90: slot 4 stayed level with the pivot (y)",
		             c.part[4].offset.y, 2.75f, 1e-4f);
		CHECK_NEAR_F("rotate +90: slot 3's own rot turned too",
		             c.part[3].rot, EDITOR_HALF_PI, 1e-4f);
		CHECK_NEAR_F("rotate +90: slot 4's own rot turned too",
		             c.part[4].rot, EDITOR_HALF_PI, 1e-4f);

		const int moved_back = editorRotate(&c, 1, -EDITOR_HALF_PI);
		CHECK_EQ_INT("rotating back also carries all 3 parts", moved_back, 3);
		CHECK_NEAR_F("rotate -90: slot 1's rot is back to 0", c.part[1].rot, 0.0f, 1e-4f);
		CHECK_NEAR_F("rotate -90: slot 3.x is restored", c.part[3].offset.x, slot3_before.x, 1e-4f);
		CHECK_NEAR_F("rotate -90: slot 3.y is restored", c.part[3].offset.y, slot3_before.y, 1e-4f);
		CHECK_NEAR_F("rotate -90: slot 4.x is restored", c.part[4].offset.x, slot4_before.x, 1e-4f);
		CHECK_NEAR_F("rotate -90: slot 4.y is restored", c.part[4].offset.y, slot4_before.y, 1e-4f);
		CHECK_NEAR_F("rotate -90: slot 3's rot is back to 0", c.part[3].rot, 0.0f, 1e-4f);
		CHECK_NEAR_F("rotate -90: slot 4's rot is back to 0", c.part[4].rot, 0.0f, 1e-4f);

		CHECK_EQ_INT("editorRotate refuses a negative slot", editorRotate(&c, -1, 1.0f), 0);
		CHECK_EQ_INT("editorRotate refuses slot == count", editorRotate(&c, c.count, 1.0f), 0);
		CHECK_EQ_INT("editorRotate refuses a NULL craft", editorRotate(NULL, 1, 1.0f), 0);
	}

	// ---- editorFindSnap composes an ALREADY-ROTATED host's own rot ---------------------
	// The header never says explicitly whether the search has to account for a host part
	// that was rotated by an earlier editorRotate/editorMove, but every other per-part
	// quantity in the codebase (craftBounds, craftRadius, craftGroupBounds) composes the
	// host's own rot before its offset, and a search that did not would send new parts to
	// where a node USED to be rather than where it is now. This proves the chosen
	// resolution: rotate the tank 90 deg, then confirm a new part snaps to where its top
	// node actually is post-rotation, not to its pre-rotation position.
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "engine_small");                    // slot 0, (0,0)
		craftAttach(&c, "tank_small", 0, "top", "bottom");   // slot 1, (0,2.75)
		CHECK_EQ_INT("setup: rotating the tank alone carries just it",
		             editorRotate(&c, 1, EDITOR_HALF_PI), 1);

		// The tank's `top` node was at (0, 2.0) local / (0, 4.75) craft space before the
		// turn; at +90 deg about its own centre (0, 2.75) it is now at (-2.0, 2.75).
		EditorSnap snap;
		const bool found = editorFindSnap(&c, "decoupler_small", v2(-2.0f, 3.0f), 0.0f,
		                                  1.0f, &snap);
		CHECK_TRUE("a snap is found against the rotated tank's CURRENT node position", found);
		if (found) {
			CHECK_EQ_INT("host is the rotated tank", snap.to_slot, 1);
			CHECK_EQ_INT("host node is the tank's top", snap.to_node, 0);
			CHECK_EQ_INT("my node is the decoupler's bottom", snap.my_node, 1);
			CHECK_NEAR_F("the two nodes coincide", snap.dist, 0.0f, 1e-3f);
			CHECK_NEAR_F("snap centre.x is off-axis, following the rotated node",
			             snap.offset.x, -2.0f, 1e-3f);
			CHECK_NEAR_F("snap centre.y", snap.offset.y, 3.0f, 1e-3f);
		}
	}

	// ---- editorMirror: twice is the identity, on a craft that would show a sign error --
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "engine_small");                                        // slot 0
		craftAttach(&c, "tank_small", 0, "top", "bottom");                       // slot 1
		// Attached at 90 deg, so its centre is off the craft's own axis (x = -0.25) and
		// its own rot is non-zero -- a craft symmetric about x, and about rot = 0, cannot
		// tell a sign error in either field from a no-op. This one can.
		const int rcs = craftAttachAt(&c, "rcs_block", 0, "top", "bottom", EDITOR_HALF_PI);
		CHECK_EQ_INT("asymmetric rcs block is slot 2", rcs, 2);
		CHECK_NEAR_F("setup: rcs centre.x is off-axis", c.part[2].offset.x, -0.25f, 1e-4f);
		CHECK_NEAR_F("setup: rcs rot is +90 deg", c.part[2].rot, EDITOR_HALF_PI, 1e-4f);

		const int moved_once = editorMirror(&c, 2);
		CHECK_EQ_INT("mirroring a leaf part moves exactly it", moved_once, 1);
		CHECK_NEAR_F("mirror #1: x flipped sign", c.part[2].offset.x, 0.25f, 1e-4f);
		CHECK_NEAR_F("mirror #1: rot flipped sign", c.part[2].rot, -EDITOR_HALF_PI, 1e-4f);

		const int moved_twice = editorMirror(&c, 2);
		CHECK_EQ_INT("mirroring back also moves exactly it", moved_twice, 1);
		CHECK_NEAR_F("mirror twice restores x", c.part[2].offset.x, -0.25f, 1e-4f);
		CHECK_NEAR_F("mirror twice restores rot", c.part[2].rot, EDITOR_HALF_PI, 1e-4f);

		CHECK_EQ_INT("editorMirror refuses a negative slot", editorMirror(&c, -1), 0);
		CHECK_EQ_INT("editorMirror refuses slot == count", editorMirror(&c, c.count), 0);
		CHECK_EQ_INT("editorMirror refuses a NULL craft", editorMirror(NULL, 2), 0);
	}

	// ---- editorHitTest ------------------------------------------------------------------
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "engine_small");                        // slot 0, (0,0)
		craftAttach(&c, "tank_small", 0, "top", "bottom");       // slot 1, (0,2.75)

		CHECK_EQ_INT("hit test at the engine's own centre finds the engine",
		             editorHitTest(&c, v2(0.0f, 0.0f)), 0);
		CHECK_EQ_INT("hit test at the tank's own centre finds the tank",
		             editorHitTest(&c, v2(0.0f, 2.75f)), 1);
		CHECK_EQ_INT("hit test far from everything finds nothing",
		             editorHitTest(&c, v2(1000.0f, 1000.0f)), -1);
		CHECK_EQ_INT("hit test on a NULL craft finds nothing",
             editorHitTest(NULL, v2(0.0f, 0.0f)), -1);

		Craft empty;
		craftInit(&empty, &s_table);
		CHECK_EQ_INT("hit test on an empty craft finds nothing",
		             editorHitTest(&empty, v2(0.0f, 0.0f)), -1);

		// Two hulls placed to overlap deliberately -- this is testing draw-order priority,
		// which has nothing to do with how a part gets attached, so the second slot is
		// poked in directly rather than manufactured through a real (and here impossible,
		// gap-free) attachment.
		Craft overlap;
		craftInit(&overlap, &s_table);
		craftSetRoot(&overlap, "engine_small");                  // slot 0, (0,0)
		overlap.part[1].part   = overlap.part[0].part;           // another engine_small
		overlap.part[1].offset = v2(0.0f, 0.0f);                 // exactly on top of slot 0
		overlap.part[1].rot    = 0.0f;
		overlap.part[1].parent = 0;
		overlap.part[1].group  = CRAFT_GROUP_ROOT;
		overlap.count = 2;
		CHECK_EQ_INT("overlapping hulls: the LATER slot wins",
		             editorHitTest(&overlap, v2(0.0f, 0.0f)), 1);
	}

	// ---- editorInSubtree ------------------------------------------------------------------
	{
		Craft c;
		buildChain(&c);

		CHECK_TRUE("a slot is in its own subtree", editorInSubtree(&c, 1, 1));
		CHECK_TRUE("a direct child is in the subtree", editorInSubtree(&c, 1, 3));
		CHECK_TRUE("a grandchild is in the subtree", editorInSubtree(&c, 1, 4));
		CHECK_TRUE("a sibling is not in the subtree", !editorInSubtree(&c, 1, 2));
		CHECK_TRUE("the root is not in slot 1's subtree", !editorInSubtree(&c, 1, 0));
		CHECK_TRUE("an ancestor is not in ITS CHILD's subtree", !editorInSubtree(&c, 3, 1));

		CHECK_TRUE("editorInSubtree refuses a negative slot", !editorInSubtree(&c, -1, 0));
		CHECK_TRUE("editorInSubtree refuses an out-of-range descendant",
		           !editorInSubtree(&c, 0, 99));
		CHECK_TRUE("editorInSubtree refuses a NULL craft", !editorInSubtree(NULL, 0, 0));
	}

	// ---- THE DEVICE CASE, reproduced exactly ------------------------------------------------
	//
	// Azahar run shots72b: a tank_small root, then a tap at bottom-screen (162,118), which
	// scene/editor.c maps to craft (0.1667, 4.1667) with SNAP_RADIUS_M 0.6. The screenshot
	// t016_T162;118.png showed the cyan ghost drawn exactly on top of the root's top node,
	// proving editorFindSnap had succeeded and s_snap.offset was (0,4) -- and yet nothing was
	// placed on release. Either the model refuses a snap it has just produced, or the scene
	// loses the state between the two frames. This pins the model half down so that the other
	// half is the only place left to look.
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");

		EditorSnap snap;
		CHECK_TRUE("device case: the drop point finds a snap",
		           editorFindSnap(&c, "tank_small", v2(0.1666667f, 4.1666667f), 0.0f, 0.6f,
		                          &snap));
		CHECK_EQ_INT("device case: onto the root", snap.to_slot, 0);
		CHECK_EQ_INT("device case: the root's TOP node", snap.to_node, 0);
		CHECK_EQ_INT("device case: the new tank's BOTTOM node", snap.my_node, 1);
		CHECK_NEAR_F("device case: centre x", snap.offset.x, 0.0f, 1e-4f);
		CHECK_NEAR_F("device case: centre y", snap.offset.y, 4.0f, 1e-4f);

		// The snap goes straight back into editorPlace with the same rot, which is exactly
		// what scene/editor.c does on the pen-up frame.
		const int slot = editorPlace(&c, "tank_small", &snap, 0.0f);
		CHECK_EQ_INT("device case: editorPlace accepts its own snap", slot, 1);
		CHECK_EQ_INT("device case: the craft grew", c.count, 2);
		if (slot == 1) {
			CHECK_NEAR_F("device case: placed centre y", c.part[1].offset.y, 4.0f, 1e-4f);
			CHECK_EQ_INT("device case: parented to the root", c.part[1].parent, 0);
		}
	}

	// ---- FREE PLACEMENT: parts that attach to nothing --------------------------------------
	//
	// SFS-style: the pen lets go wherever it wants and the part goes there, connected or
	// not. A disconnected part is an ISLAND — its own welded group — so flight already
	// knows what to do with it: one body per group, and an island spawns beside the rocket
	// and falls under gravity exactly like a separated booster.
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");

		const int isl = editorPlaceFree(&c, "engine_small", v2(6.0f, -3.0f), 0.25f);
		CHECK_TRUE("free placement succeeds", isl >= 0);
		CHECK_EQ_INT("free placement appends a slot", isl, c.count - 1);
		if (isl >= 0) {
			CHECK_NEAR_F("island centre x is where the pen let go",
			             c.part[isl].offset.x, 6.0f, 1e-4f);
			CHECK_NEAR_F("island centre y is where the pen let go",
			             c.part[isl].offset.y, -3.0f, 1e-4f);
			CHECK_NEAR_F("free placement keeps the drag angle",
			             c.part[isl].rot, 0.25f, 1e-4f);
			CHECK_TRUE("the island is NOT in the main tree's group",
			           c.part[isl].group != c.part[0].group);
			CHECK_TRUE("the island is one connected group",
			           craftGroupConnected(&c, c.part[isl].group));
			CHECK_EQ_INT("the island is one part", craftGroupCount(&c, c.part[isl].group), 1);
			CHECK_EQ_INT("the main tree is untouched in group 0",
			             c.part[0].group, CRAFT_GROUP_ROOT);
		}

		// A second island gets the next id, and carries its own rotation.
		const int isl2 = editorPlaceFree(&c, "tank_half", v2(-5.0f, 2.0f), 0.5f);
		CHECK_TRUE("a second island places", isl2 >= 0);
		if (isl2 >= 0) {
			CHECK_TRUE("the second island has its own group id",
			           c.part[isl2].group != c.part[0].group &&
			           c.part[isl2].group != c.part[isl].group);
		}

		// Refusals: unknown id, NULL craft, and an empty craft — the FIRST part is still
		// the root at the origin, because craft space is defined by the root.
		CHECK_EQ_INT("free placement refuses an unknown part id",
		             editorPlaceFree(&c, "does_not_exist", v2(0.0f, 0.0f), 0.0f), -1);
		CHECK_EQ_INT("free placement refuses a NULL craft",
		             editorPlaceFree(NULL, "tank_small", v2(0.0f, 0.0f), 0.0f), -1);

		{
			Craft e;
			craftInit(&e, &s_table);
			CHECK_EQ_INT("free placement refuses an empty craft — set a root first",
			             editorPlaceFree(&e, "tank_small", v2(1.0f, 1.0f), 0.0f), -1);
		}

		// THE CAP. Flight builds one body per group and WORLD_BODY_MAX bounds how many
		// exist, so the editor refuses to make more groups than flight can fly. Fill the
		// rest of the ids and the next island is refused rather than silently unflown.
		{
			int made = 0;
			while (editorPlaceFree(&c, "rcs_block", v2((float)made, 8.0f + (float)made),
			                       0.0f) >= 0)
				made++;
			CHECK_TRUE("the cap stopped making islands", made > 0);
			CHECK_TRUE("the cap is the group budget minus the main tree",
			           craftGroupMax(&c) == CRAFT_GROUP_MAX - 1);
			CHECK_EQ_INT("the refused island added nothing", c.count, 3 + made);
		}
	}

	// ---- DETACH AND RE-ATTACH: moving a subtree to empty space and back ---------------------
	{
		Craft c;
		buildChain(&c);   // 0 engine (0,0) · 1 tank (0,2.75) · 2 decoupler (0,-1)
		                  // 3 decoupler (0,5) · 4 rcs (0,5.5)

		// Drag the top decoupler (slot 3, subtree {3,4}) into empty space.
		const int moved = editorDetach(&c, 3, v2(4.0f, 4.0f));
		CHECK_EQ_INT("detach moves the whole subtree", moved, 2);
		CHECK_NEAR_F("detached root lands where the pen let go, x",
		             c.part[3].offset.x, 4.0f, 1e-4f);
		CHECK_NEAR_F("detached root lands where the pen let go, y",
		             c.part[3].offset.y, 4.0f, 1e-4f);
		CHECK_NEAR_F("the subtree is carried rigidly, x",
		             c.part[4].offset.x, 4.0f, 1e-4f);
		CHECK_NEAR_F("the subtree is carried rigidly, y",
		             c.part[4].offset.y, 4.5f, 1e-4f);
		CHECK_TRUE("the detached pair are their own group",
		           c.part[3].group == c.part[4].group &&
		           c.part[3].group != CRAFT_GROUP_ROOT);
		CHECK_EQ_INT("the tree behind is untouched", c.part[1].group, CRAFT_GROUP_ROOT);
		CHECK_TRUE("the island is connected",
		           craftGroupConnected(&c, c.part[3].group));

		// Refusals: the root defines craft space and cannot be detached; bad slots refuse.
		CHECK_EQ_INT("detach refuses the root", editorDetach(&c, 0, v2(9.0f, 9.0f)), 0);
		CHECK_EQ_INT("detach refuses an out-of-range slot",
		             editorDetach(&c, 99, v2(9.0f, 9.0f)), 0);
		CHECK_EQ_INT("detach refuses a NULL craft", editorDetach(NULL, 1, v2(0, 0)), 0);

		// And back: snap the island onto the sibling decoupler's bottom node. The move
		// re-welds the whole subtree into the host's group.
		EditorSnap back;
		CHECK_TRUE("re-attach finds the snap",
		           editorFindSnapFor(&c, 3, v2(0.0f, -1.5f), 0.0f, 1.0f, &back));
		const int removed = editorMove(&c, 3, &back, 0.0f);
		CHECK_EQ_INT("re-attach moves the subtree", removed, 2);
		CHECK_EQ_INT("re-attached root is back in the tree's group",
		             c.part[3].group, CRAFT_GROUP_ROOT);
		CHECK_EQ_INT("re-attached child too", c.part[4].group, CRAFT_GROUP_ROOT);
		CHECK_TRUE("and the craft is one connected body again",
		           craftGroupConnected(&c, CRAFT_GROUP_ROOT) &&
		           craftGroupCount(&c, CRAFT_GROUP_ROOT) == 5);
	}

	// ---- FLIP: mirroring one part in place, holding its join still ------------------------
	//
	// fin_small is the part this feature exists for and the only one in data/parts.txt whose
	// geometry can prove it: a right triangle whose hull is asymmetric in x, with its single
	// attach node off-centre at (-0.5, 0). A symmetric part would pass every check below with
	// the flip code deleted.
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");                       // slot 0, centre (0,0)
		const int fin = craftAttach(&c, "fin_small", 0, "right", "root");
		CHECK_EQ_INT("a fin mounts on the tank's right flank", fin, 1);

		// Placement put the fin's root node on the tank's right node at (1, 0), so the fin's
		// centre is half a metre outboard of it.
		CHECK_NEAR_F("the unflipped fin sits outboard", c.part[fin].offset.x, 1.5f, 1e-4f);
		CHECK_EQ_INT("and starts unflipped", c.part[fin].flip, 0);

		const Part *fp = &s_table.part[c.part[fin].part];

		// The join, in craft space, before anything moves.
		const vec2 joint_before =
			v2Add(c.part[fin].offset, partNodePoint(fp, 0, c.part[fin].flip != 0));

		CHECK_EQ_INT("flip reports the one part it moved", editorFlip(&c, fin), 1);
		CHECK_EQ_INT("the flip bit is set", c.part[fin].flip, 1);

		const vec2 joint_after =
			v2Add(c.part[fin].offset, partNodePoint(fp, 0, c.part[fin].flip != 0));
		CHECK_NEAR_F("the join does not move, x", joint_after.x, joint_before.x, 1e-4f);
		CHECK_NEAR_F("the join does not move, y", joint_after.y, joint_before.y, 1e-4f);

		// Holding the join still means the CENTRE had to move: the node is off-centre, so a
		// flip that left the centre alone would have dragged the fin off the tank. This is
		// the check that goes red if the translate-back is dropped.
		CHECK_NEAR_F("so the centre moved instead", c.part[fin].offset.x, 0.5f, 1e-4f);

		// The hull really is mirrored, and still counter-clockwise. A clockwise hull is the
		// failure Box2D does not report: b2PolygonShape::Set accepts it and builds inward
		// normals, and everything falls through the fin. See sim/part.h.
		float area2 = 0.0f;
		for (int k = 0; k < fp->hull_count; k++) {
			const vec2 a = partHullPoint(fp, k, true);
			const vec2 b = partHullPoint(fp, (k + 1) % fp->hull_count, true);
			area2 += a.x * b.y - b.x * a.y;
		}
		CHECK_TRUE("the mirrored hull is still counter-clockwise", area2 > 0.0f);

		float area2_plain = 0.0f;
		for (int k = 0; k < fp->hull_count; k++) {
			const vec2 a = partHullPoint(fp, k, false);
			const vec2 b = partHullPoint(fp, (k + 1) % fp->hull_count, false);
			area2_plain += a.x * b.y - b.x * a.y;
		}
		CHECK_NEAR_F("and encloses exactly the same area", area2, area2_plain, 1e-4f);

		// The mirrored hull is a different shape, not the same one relabelled: fin_small's
		// vertical edge is on the left unflipped and on the right flipped.
		float min_x = 0.0f, max_x = 0.0f;
		int on_left = 0, on_right = 0;
		for (int k = 0; k < fp->hull_count; k++) {
			const vec2 v = partHullPoint(fp, k, true);
			if (k == 0 || v.x < min_x) min_x = v.x;
			if (k == 0 || v.x > max_x) max_x = v.x;
		}
		for (int k = 0; k < fp->hull_count; k++) {
			const vec2 v = partHullPoint(fp, k, true);
			if (v.x <= min_x + 1e-4f) on_left++;
			if (v.x >= max_x - 1e-4f) on_right++;
		}
		CHECK_EQ_INT("the flipped fin's straight edge is on the right", on_right, 2);
		CHECK_EQ_INT("and its point is on the left", on_left, 1);

		// Flipping twice is the identity, hull, node and offset alike. A sign error here is
		// invisible on a symmetric part and fatal on this one.
		CHECK_EQ_INT("flip again", editorFlip(&c, fin), 1);
		CHECK_EQ_INT("the bit is clear again", c.part[fin].flip, 0);
		CHECK_NEAR_F("and the fin is exactly back where it started",
		             c.part[fin].offset.x, 1.5f, 1e-4f);
		CHECK_NEAR_F("in y too", c.part[fin].offset.y, 0.0f, 1e-4f);

		// A part attached to nothing has no join to hold, so its centre stays put.
		const int island = editorPlaceFree(&c, "fin_small", v2(6.0f, 6.0f), 0.0f);
		CHECK_TRUE("an island fin is placed", island > 0);
		CHECK_EQ_INT("flip moves it", editorFlip(&c, island), 1);
		CHECK_NEAR_F("an unattached part keeps its centre, x",
		             c.part[island].offset.x, 6.0f, 1e-4f);
		CHECK_NEAR_F("an unattached part keeps its centre, y",
		             c.part[island].offset.y, 6.0f, 1e-4f);

		CHECK_EQ_INT("flip refuses an out-of-range slot", editorFlip(&c, 99), 0);
		CHECK_EQ_INT("flip refuses a negative slot", editorFlip(&c, -1), 0);
		CHECK_EQ_INT("flip refuses a NULL craft", editorFlip(NULL, 0), 0);
	}

	// ---- FLIP CARRIES ITS SUBTREE ---------------------------------------------------------
	//
	// The part moves to keep its join still, and anything bolted to it has to come along or
	// it is left hanging in space.
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");
		const int fin = craftAttach(&c, "fin_small", 0, "right", "root");
		const int rcs = craftAttach(&c, "rcs_block", fin, "root", "top");
		CHECK_TRUE("something is bolted to the fin", rcs > fin);

		const vec2 gap = v2Sub(c.part[rcs].offset, c.part[fin].offset);
		editorFlip(&c, fin);
		const vec2 gap_after = v2Sub(c.part[rcs].offset, c.part[fin].offset);
		CHECK_NEAR_F("the subtree is carried rigidly, x", gap_after.x, gap.x, 1e-4f);
		CHECK_NEAR_F("the subtree is carried rigidly, y", gap_after.y, gap.y, 1e-4f);
		CHECK_EQ_INT("and the child is NOT itself flipped", c.part[rcs].flip, 0);
	}

	// ---- FLIP MISPOSITIONS A CHILD ON AN OFF-AXIS NODE, P24 wave 7 ------------------------
	//
	// separator_radial has TWO nodes, both off the part's own centre-line: `root` at
	// (-0.5, 0) is where it joins the stack, and `out` at (0.5, 0) is where a side booster
	// hangs off it. Every part flipped above (fin_small included) has only ONE node, so
	// `keep` -- the node the flip solves for and holds fixed -- and the node any child
	// attaches to were always the SAME node, and the single uniform translation the old code
	// applied to the whole subtree was, by coincidence, also the right answer for whatever
	// hung off that one node. separator_radial is the first part in this file with a SECOND
	// node to be wrong about, and it ships on the real craft, so this is not a hypothetical.
	//
	// A CHILD ON THE `out` NODE: after the flip, `out`'s own craft-space position has moved
	// by a DIFFERENT amount than `root`'s did -- `root` stayed exactly put (that is what the
	// translation is solved for), `out` did not, because mirroring negates node x in the
	// part's own frame and root.x and out.x have opposite signs. A child rigidly bolted to
	// `out` has to move by exactly how far `out` moved, not by the correction computed for
	// `root`, or it comes loose from the node it is still nominally attached to.
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");                                             // slot 0
		const int sep = craftAttach(&c, "separator_radial", 0, "right", "root");    // slot 1
		const int rcs = craftAttach(&c, "rcs_block", sep, "out", "bottom");          // slot 2
		CHECK_EQ_INT("separator mounts on the tank's right flank", sep, 1);
		CHECK_EQ_INT("rcs mounts on the separator's out node", rcs, 2);

		const Part *sp = &s_table.part[c.part[sep].part];
		const Part *rp = &s_table.part[c.part[rcs].part];

		// Node indices, straight from data/parts.txt's declaration order: separator_radial
		// declares `root` then `out`, so root = 0, out = 1; rcs_block declares `top` then
		// `bottom`, so bottom = 1.
		const int OUT_NODE    = 1;
		const int BOTTOM_NODE = 1;

		// The rcs's own node is glued to the separator's `out` node before anything moves --
		// re-stating what craftAttach already guaranteed, as a check on the fixture rather
		// than on the code under test.
		const vec2 out_before = v2Add(c.part[sep].offset,
		                              v2Rot(partNodePoint(sp, OUT_NODE, c.part[sep].flip != 0),
		                                    c.part[sep].rot));
		const vec2 join_before = v2Add(c.part[rcs].offset,
		                               v2Rot(partNodePoint(rp, BOTTOM_NODE, c.part[rcs].flip != 0),
		                                     c.part[rcs].rot));
		CHECK_NEAR_F("setup: rcs starts glued to the separator's out node, x",
		             join_before.x, out_before.x, 1e-4f);
		CHECK_NEAR_F("setup: rcs starts glued to the separator's out node, y",
		             join_before.y, out_before.y, 1e-4f);

		CHECK_EQ_INT("flip reports the one part it moved", editorFlip(&c, sep), 1);

		// THE CHECK THAT GOES RED ON THE OLD CODE: the join has to survive the flip. `out`
		// moved (unlike `root`, which the flip explicitly holds still), so this is NOT
		// asserting the rcs stays where it was -- it asserts the rcs followed the node it is
		// bolted to, wherever that node ended up.
		const vec2 out_after = v2Add(c.part[sep].offset,
		                             v2Rot(partNodePoint(sp, OUT_NODE, c.part[sep].flip != 0),
		                                   c.part[sep].rot));
		const vec2 join_after = v2Add(c.part[rcs].offset,
		                              v2Rot(partNodePoint(rp, BOTTOM_NODE, c.part[rcs].flip != 0),
		                                    c.part[rcs].rot));
		CHECK_NEAR_F("FLIP OFF-AXIS: rcs stays glued to the separator's out node, x",
		             join_after.x, out_after.x, 1e-4f);
		CHECK_NEAR_F("FLIP OFF-AXIS: rcs stays glued to the separator's out node, y",
		             join_after.y, out_after.y, 1e-4f);

		// The hand-computed numbers behind that check, at rot = 0, so a future reader does
		// not have to re-derive them: the tank's right node is at (1,0); the separator's
		// centre starts at (1.5,0) so its root node (local -0.5,0) lands there. Flipping
		// negates root's local x too, so holding it fixed moves the separator's centre by
		// (-1,0), to (0.5,0). The separator's `out` node (local 0.5,0) was at (2,0) and,
		// mirrored about the NEW centre, ends up at (0.5,0)+(-0.5,0) = (0,0) -- a 2 m swing,
		// not the 1 m `root` got. The rcs, attached there via its own `bottom` node (local
		// 0,-0.25), has to land at (0,-0.25) relative to that, i.e. centre (0, 0.25) --
		// exactly 1 m away from where the OLD code (translating the rcs by the separator's
		// own correction for `root`) would have put it, which is the audit's "1 m adrift".
		CHECK_NEAR_F("rot=0: separator's centre moved by its own correction",
		             c.part[sep].offset.x, 0.5f, 1e-4f);
		CHECK_NEAR_F("rot=0: rcs's centre followed the OUT node, not the separator's own delta",
		             c.part[rcs].offset.x, 0.0f, 1e-4f);
		CHECK_NEAR_F("rot=0: rcs's centre y is unaffected", c.part[rcs].offset.y, 0.25f, 1e-4f);
	}

	// ---- SAME DEFECT, RECHECKED AT A NON-ZERO ROTATION, P24 wave 7 -----------------------
	//
	// The residual error the old code left behind carries a `(cos rot, sin rot)` factor --
	// a fix that only gets rot = 0 right (say, one that hard-codes an axis instead of
	// rotating the correction) would pass the block above and still be wrong here.
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");
		const int sep = craftAttachAt(&c, "separator_radial", 0, "right", "root", 0.7f);
		const int rcs = craftAttach(&c, "rcs_block", sep, "out", "bottom");
		CHECK_TRUE("setup: rotated separator placed", sep > 0);
		CHECK_TRUE("setup: rcs placed on it", rcs > sep);

		const Part *sp = &s_table.part[c.part[sep].part];
		const Part *rp = &s_table.part[c.part[rcs].part];
		const int OUT_NODE = 1, BOTTOM_NODE = 1;

		CHECK_EQ_INT("flip at a non-zero rot still reports 1", editorFlip(&c, sep), 1);

		const vec2 out_after = v2Add(c.part[sep].offset,
		                             v2Rot(partNodePoint(sp, OUT_NODE, c.part[sep].flip != 0),
		                                   c.part[sep].rot));
		const vec2 join_after = v2Add(c.part[rcs].offset,
		                              v2Rot(partNodePoint(rp, BOTTOM_NODE, c.part[rcs].flip != 0),
		                                    c.part[rcs].rot));
		CHECK_NEAR_F("FLIP OFF-AXIS at rot=0.7: rcs stays glued to out, x",
		             join_after.x, out_after.x, 1e-4f);
		CHECK_NEAR_F("FLIP OFF-AXIS at rot=0.7: rcs stays glued to out, y",
		             join_after.y, out_after.y, 1e-4f);
	}

	// ---- THREE DEEP: a grandchild has to follow its OWN parent's carry, not slot's, P24
	// wave 7 ---------------------------------------------------------------------------------
	//
	// rcs2 is not attached to the flipped separator at all -- it is bolted to the rcs block
	// that IS. The fix has to get this right by walking the subtree in increasing slot order
	// and having rcs2 inherit whatever displacement its own parent (rcs) already received,
	// not by re-deriving a node pair against `sep` a second time.
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");
		const int sep  = craftAttach(&c, "separator_radial", 0, "right", "root");
		const int rcs  = craftAttach(&c, "rcs_block", sep, "out", "bottom");
		const int rcs2 = craftAttach(&c, "rcs_block", rcs, "top", "bottom");
		CHECK_TRUE("setup: three-deep chain built", rcs2 > rcs && rcs > sep && sep > 0);

		const Part *sp  = &s_table.part[c.part[sep].part];
		const Part *rp  = &s_table.part[c.part[rcs].part];
		const Part *rp2 = &s_table.part[c.part[rcs2].part];
		const int OUT_NODE = 1, TOP_NODE = 0, BOTTOM_NODE = 1;

		CHECK_EQ_INT("flip reports 1 for the three-deep chain", editorFlip(&c, sep), 1);

		const vec2 out_after = v2Add(c.part[sep].offset,
		                             v2Rot(partNodePoint(sp, OUT_NODE, c.part[sep].flip != 0),
		                                   c.part[sep].rot));
		const vec2 rcs_bottom_after =
			v2Add(c.part[rcs].offset,
			      v2Rot(partNodePoint(rp, BOTTOM_NODE, c.part[rcs].flip != 0), c.part[rcs].rot));
		CHECK_NEAR_F("three-deep: rcs (sep's direct child) still glued to out, x",
		             rcs_bottom_after.x, out_after.x, 1e-4f);
		CHECK_NEAR_F("three-deep: rcs (sep's direct child) still glued to out, y",
		             rcs_bottom_after.y, out_after.y, 1e-4f);

		const vec2 rcs_top_after =
			v2Add(c.part[rcs].offset,
			      v2Rot(partNodePoint(rp, TOP_NODE, c.part[rcs].flip != 0), c.part[rcs].rot));
		const vec2 rcs2_bottom_after =
			v2Add(c.part[rcs2].offset,
			      v2Rot(partNodePoint(rp2, BOTTOM_NODE, c.part[rcs2].flip != 0), c.part[rcs2].rot));
		CHECK_NEAR_F("three-deep: the GRANDCHILD is still glued to rcs's top node, x",
		             rcs2_bottom_after.x, rcs_top_after.x, 1e-4f);
		CHECK_NEAR_F("three-deep: the GRANDCHILD is still glued to rcs's top node, y",
		             rcs2_bottom_after.y, rcs_top_after.y, 1e-4f);
	}

	// ---- MIRROR NOW FLIPS WHAT IT MOVES ----------------------------------------------------
	//
	// Before P18 a mirrored side booster arrived on the far side of the rocket still drawn the
	// way it had been drawn. Mirroring twice must still be the identity.
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");
		const int fin = craftAttach(&c, "fin_small", 0, "right", "root");

		const float x0 = c.part[fin].offset.x;
		CHECK_EQ_INT("mirror moves the fin", editorMirror(&c, fin), 1);
		CHECK_NEAR_F("to the other side", c.part[fin].offset.x, -x0, 1e-4f);
		CHECK_EQ_INT("and mirrors the part itself", c.part[fin].flip, 1);

		CHECK_EQ_INT("mirror back", editorMirror(&c, fin), 1);
		CHECK_NEAR_F("returns the position", c.part[fin].offset.x, x0, 1e-4f);
		CHECK_EQ_INT("and the flip bit", c.part[fin].flip, 0);
	}

	// ---- DELETE: the drag-to-the-bin gesture ------------------------------------------------
	{
		Craft c;
		buildChain(&c);   // 0 engine · 1 tank(par 0) · 2 decoupler(par 0)
		                  // 3 decoupler(par 1) · 4 rcs(par 3)
		const int part2 = c.part[2].part;   // remember what survives, by part id

		CHECK_EQ_INT("deleting the tank takes its subtree with it", editorDelete(&c, 1), 3);
		CHECK_EQ_INT("two parts are left", c.count, 2);
		CHECK_EQ_INT("the engine is still slot 0", c.part[0].parent, -1);
		CHECK_EQ_INT("the sibling decoupler compacted down into slot 1",
		             c.part[1].part, part2);
		CHECK_EQ_INT("and its parent index was remapped, not left at 0 by luck",
		             c.part[1].parent, 0);

		// THE INVARIANT the whole of sim/craft.c walks on. Asserted rather than trusted.
		for (int i = 0; i < c.count; i++)
			CHECK_TRUE("every parent is a lower index than its child",
			           c.part[i].parent < i);

		CHECK_EQ_INT("delete refuses an out-of-range slot", editorDelete(&c, 99), 0);
		CHECK_EQ_INT("delete refuses a negative slot", editorDelete(&c, -1), 0);
		CHECK_EQ_INT("delete refuses a NULL craft", editorDelete(NULL, 0), 0);
	}

	// ---- DELETE: a remap that a straight copy would get wrong -------------------------------
	//
	// Deleting slot 1 shifts everything above it down by one. If the parent indices were
	// copied across unchanged, slot 4's parent would still read 3 and it would silently end
	// up hanging off a different part. This is the case that goes red without the remap.
	{
		Craft c;
		buildChain(&c);
		const int rcs_id = c.part[4].part;

		CHECK_EQ_INT("delete the sibling decoupler alone", editorDelete(&c, 2), 1);
		CHECK_EQ_INT("four parts left", c.count, 4);
		// Old 3 -> new 2, old 4 -> new 3.
		CHECK_EQ_INT("the top decoupler is now slot 2", c.part[2].parent, 1);
		CHECK_EQ_INT("the rcs block followed it down", c.part[3].part, rcs_id);
		CHECK_EQ_INT("and still points at the decoupler that carries it",
		             c.part[3].parent, 2);
		for (int i = 0; i < c.count; i++)
			CHECK_TRUE("parent still below child after a mid-craft delete",
			           c.part[i].parent < i);
	}

	// ---- DELETE: the root ------------------------------------------------------------------
	{
		Craft c;
		buildChain(&c);
		CHECK_EQ_INT("deleting the root clears the whole craft", editorDelete(&c, 0), 5);
		CHECK_EQ_INT("nothing is left", c.count, 0);
	}
	{
		Craft c;
		buildChain(&c);
		const int island = editorPlaceFree(&c, "fin_small", v2(8.0f, 0.0f), 0.0f);
		CHECK_TRUE("an island exists beside the tree", island > 0);
		CHECK_EQ_INT("so deleting the root is refused", editorDelete(&c, 0), 0);
		CHECK_EQ_INT("and nothing was removed", c.count, 6);

		// Clear the island and the root goes, because now it really is everything.
		CHECK_EQ_INT("the island deletes on its own", editorDelete(&c, island), 1);
		CHECK_EQ_INT("now the root takes the rest", editorDelete(&c, 0), 5);
		CHECK_EQ_INT("craft empty", c.count, 0);
	}
}
