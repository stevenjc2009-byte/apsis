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
}
