// APSIS host tests — reaction control (Phase 5.5).
//
// The layout used through most of this file is the one a player would actually build: four
// thrusters in a block near the nose, 3 m above the centre of mass, one metre out on each
// side, firing sideways. Two push +X, two push -X, and which pair opens is what turns the
// craft.
//
//      (-1, +3) dir (-1,0)      (+1, +3) dir (+1,0)
//      (-1, -3) dir (-1,0)      (+1, -3) dir (+1,0)
//
// A thruster at +Y pushing +X twists the craft CLOCKWISE (negative torque); the same
// thruster at -Y twists it counter-clockwise. Getting that backwards is the single most
// likely mistake in the file, so the first thing tested is the raw sign, before anything
// is asked to solve for it.

#include "sim/rcs.h"

#include <math.h>

#include "test.h"

// The standard block. Force is 500 N a thruster, which at a 1 m arm is 500 N*m each.
static const RcsThruster BLOCK[4] = {
	{ .at = { -1.0f,  3.0f }, .dir = { -1.0f, 0.0f }, .force = 500.0f },  // 0: upper left
	{ .at = {  1.0f,  3.0f }, .dir = {  1.0f, 0.0f }, .force = 500.0f },  // 1: upper right
	{ .at = { -1.0f, -3.0f }, .dir = { -1.0f, 0.0f }, .force = 500.0f },  // 2: lower left
	{ .at = {  1.0f, -3.0f }, .dir = {  1.0f, 0.0f }, .force = 500.0f },  // 3: lower right
};

void test_rcs(void)
{
	printf("\n-- sim/rcs (5.5) --\n");

	const vec2 com = v2(0.0f, 0.0f);

	// -- the raw signs, before any solving -----------------------------------------------
	{
		float all[4] = { 1.0f, 0.0f, 0.0f, 0.0f };

		// Upper-left thruster alone, pushing -X from 3 m above the centre.
		// tau = r x F = (-1, 3) x (-500, 0) = (-1)(0) - (3)(-500) = +1500. Counter-clockwise.
		Wrench w = rcsResultant(BLOCK, all, 4, com);
		CHECK_NEAR_F("upper-left alone twists counter-clockwise", w.torque, 1500.0f, 1e-2f);
		CHECK_NEAR_F("and pushes the craft -X", w.force.x, -500.0f, 1e-2f);

		// Upper-RIGHT alone is the mirror image.
		float one_right[4] = { 0.0f, 1.0f, 0.0f, 0.0f };
		w = rcsResultant(BLOCK, one_right, 4, com);
		CHECK_NEAR_F("upper-right alone twists clockwise", w.torque, -1500.0f, 1e-2f);

		// The whole block open at once: every force and every torque cancels. A craft that
		// drifts with all thrusters firing has a layout bug, and this is the assertion that
		// would catch it.
		w = rcsResultant(BLOCK, NULL, 4, com);
		CHECK_NEAR_F("the whole block cancels its force (x)", w.force.x, 0.0f, 1e-2f);
		CHECK_NEAR_F("the whole block cancels its force (y)", w.force.y, 0.0f, 1e-2f);
		CHECK_NEAR_F("the whole block cancels its torque",    w.torque,  0.0f, 1e-2f);
	}

	// -- rcsSolve: rotation ---------------------------------------------------------------
	{
		float lvl[4];

		// Ask for counter-clockwise. The two that help are upper-left (0) and lower-right
		// (3) — the classic diagonal couple.
		int open = rcsSolve(BLOCK, 4, com, 1.0f, v2(0.0f, 0.0f), lvl);
		CHECK_EQ_INT("CCW opens two thrusters", open, 2);
		CHECK_NEAR_F("  upper-left is one",  lvl[0], 1.0f, 1e-6f);
		CHECK_NEAR_F("  upper-right is not", lvl[1], 0.0f, 1e-6f);
		CHECK_NEAR_F("  lower-left is not",  lvl[2], 0.0f, 1e-6f);
		CHECK_NEAR_F("  lower-right is the other", lvl[3], 1.0f, 1e-6f);

		// And the couple produces torque with no net force — which is the whole point of
		// firing them diagonally rather than firing whichever two are nearest.
		Wrench w = rcsResultant(BLOCK, lvl, 4, com);
		CHECK_TRUE("the CCW couple really is counter-clockwise", w.torque > 0.0f);
		CHECK_NEAR_F("  and is worth 3000 N*m", w.torque, 3000.0f, 1e-2f);
		CHECK_NEAR_F("  with no net side force", w.force.x, 0.0f, 1e-2f);
		CHECK_NEAR_F("  and no net axial force", w.force.y, 0.0f, 1e-2f);

		// Clockwise is the other diagonal, and the mirror image throughout.
		open = rcsSolve(BLOCK, 4, com, -1.0f, v2(0.0f, 0.0f), lvl);
		CHECK_EQ_INT("CW opens the other two", open, 2);
		CHECK_NEAR_F("  upper-right is one",   lvl[1], 1.0f, 1e-6f);
		CHECK_NEAR_F("  lower-left is the other", lvl[2], 1.0f, 1e-6f);
		w = rcsResultant(BLOCK, lvl, 4, com);
		CHECK_NEAR_F("the CW couple is worth -3000 N*m", w.torque, -3000.0f, 1e-2f);

		// A stick sitting still opens nothing. An RCS system that idles at even one open
		// valve empties itself over a coast.
		open = rcsSolve(BLOCK, 4, com, 0.0f, v2(0.0f, 0.0f), lvl);
		CHECK_EQ_INT("no demand opens nothing", open, 0);
		CHECK_NEAR_F("  and clears every level", lvl[0] + lvl[1] + lvl[2] + lvl[3],
		             0.0f, 1e-6f);

		// A demand inside the deadband is the same as no demand.
		open = rcsSolve(BLOCK, 4, com, 0.01f, v2(0.0f, 0.0f), lvl);
		CHECK_EQ_INT("a demand under the threshold opens nothing", open, 0);
	}

	// -- rcsSolve: translation -------------------------------------------------------------
	{
		float lvl[4];

		// Push +X. Both +X thrusters open regardless of where they are, and the torques
		// cancel because they are symmetric about the centre.
		int open = rcsSolve(BLOCK, 4, com, 0.0f, v2(1.0f, 0.0f), lvl);
		CHECK_EQ_INT("+X translation opens both +X thrusters", open, 2);
		CHECK_NEAR_F("  upper-right", lvl[1], 1.0f, 1e-6f);
		CHECK_NEAR_F("  lower-right", lvl[3], 1.0f, 1e-6f);

		Wrench w = rcsResultant(BLOCK, lvl, 4, com);
		CHECK_NEAR_F("  giving 1000 N of +X", w.force.x, 1000.0f, 1e-2f);
		CHECK_NEAR_F("  and no rotation",     w.torque,  0.0f,    1e-2f);

		// Only the DIRECTION of the demand matters: a stick at a tenth of its travel opens
		// the same valves, because a valve has no half-open.
		float small[4];
		open = rcsSolve(BLOCK, 4, com, 0.0f, v2(0.1f, 0.0f), small);
		CHECK_EQ_INT("a small demand opens the same valves", open, 2);
		CHECK_NEAR_F("  at the same level", small[1], lvl[1], 1e-6f);

		// This block has no thruster pointing along Y at all, so it cannot translate that
		// way. It must report zero rather than firing something sideways and hoping.
		open = rcsSolve(BLOCK, 4, com, 0.0f, v2(0.0f, 1.0f), lvl);
		CHECK_EQ_INT("a direction the layout cannot push opens nothing", open, 0);

		// A demand that is numerically nothing is not a direction.
		open = rcsSolve(BLOCK, 4, com, 0.0f, v2(0.0f, 0.0f), lvl);
		CHECK_EQ_INT("a zero-length demand opens nothing", open, 0);
	}

	// -- rotation wins over translation when both are asked ---------------------------------
	{
		float lvl[4];

		// Rotate counter-clockwise AND push +X. Thruster 3 (lower right) helps both; 1
		// (upper right) helps only the translation; 0 (upper left) helps only the rotation.
		// All three open — a valve is open or shut, and there is nothing to prioritise.
		const int open = rcsSolve(BLOCK, 4, com, 1.0f, v2(1.0f, 0.0f), lvl);
		CHECK_EQ_INT("a combined demand opens three", open, 3);
		CHECK_NEAR_F("  rotation-only helper opens",    lvl[0], 1.0f, 1e-6f);
		CHECK_NEAR_F("  translation-only helper opens", lvl[1], 1.0f, 1e-6f);
		CHECK_NEAR_F("  the one that helps neither stays shut", lvl[2], 0.0f, 1e-6f);
		CHECK_NEAR_F("  the one that helps both opens", lvl[3], 1.0f, 1e-6f);

		// And the result is genuinely cross-coupled: still turning, still pushing. The
		// header says this is not cancelled; this is the assertion that says so out loud.
		const Wrench w = rcsResultant(BLOCK, lvl, 4, com);
		CHECK_TRUE("the combined result still rotates",  w.torque  > 0.0f);
		CHECK_TRUE("the combined result still pushes +X", w.force.x > 0.0f);
	}

	// -- the centre of mass argument really is used -----------------------------------------
	{
		float lvl[4];

		// Drain the lower tanks and the centre of mass climbs. Move it to +3, level with the
		// upper pair: those two now have NO moment arm at all, and only the lower pair can
		// turn the craft. A craft whose RCS authority does not change as it burns is a craft
		// computing torque about a fixed point.
		const vec2 high = v2(0.0f, 3.0f);

		const int open = rcsSolve(BLOCK, 4, high, 1.0f, v2(0.0f, 0.0f), lvl);
		CHECK_EQ_INT("with the CoM level with the upper pair, only one helps CCW", open, 1);
		CHECK_NEAR_F("  and it is the lower-right", lvl[3], 1.0f, 1e-6f);
		CHECK_NEAR_F("  the upper pair contributes nothing", lvl[0] + lvl[1], 0.0f, 1e-6f);

		// Same layout, torque now measured about the same moved centre.
		const Wrench w = rcsResultant(BLOCK, lvl, 4, high);
		CHECK_NEAR_F("half the couple, half the torque", w.torque, 3000.0f, 1e-2f);
		CHECK_TRUE("but now with an uncancelled side force", w.force.x > 0.0f);
	}

	// -- rcsTorqueAuthority -------------------------------------------------------------------
	{
		CHECK_NEAR_F("the block can make 3000 N*m counter-clockwise",
		             rcsTorqueAuthority(BLOCK, 4, com, true), 3000.0f, 1e-2f);
		CHECK_NEAR_F("and 3000 N*m clockwise",
		             rcsTorqueAuthority(BLOCK, 4, com, false), 3000.0f, 1e-2f);

		// A craft with no thrusters at all cannot turn, and must say so rather than
		// returning something the HUD would print as authority.
		CHECK_NEAR_F("no thrusters, no authority",
		             rcsTorqueAuthority(BLOCK, 0, com, true), 0.0f, 1e-6f);
		CHECK_NEAR_F("NULL layout, no authority",
		             rcsTorqueAuthority(NULL, 4, com, true), 0.0f, 1e-6f);

		// A single thruster whose line of action passes straight through the centre of mass
		// pushes but cannot turn. This is the layout a player builds by accident.
		const RcsThruster useless[1] = {
			{ .at = { 0.0f, 3.0f }, .dir = { 0.0f, 1.0f }, .force = 500.0f },
		};
		CHECK_NEAR_F("a thruster on the line through the CoM has no authority (ccw)",
		             rcsTorqueAuthority(useless, 1, com, true), 0.0f, 1e-3f);
		CHECK_NEAR_F("nor clockwise",
		             rcsTorqueAuthority(useless, 1, com, false), 0.0f, 1e-3f);

		// And rcsSolve must refuse to open it for a rotation it cannot serve.
		float lvl[1];
		CHECK_EQ_INT("and it is not opened for a rotation demand",
		             rcsSolve(useless, 1, com, 1.0f, v2(0.0f, 0.0f), lvl), 0);
		// It IS opened to translate, because pushing is the one thing it can do.
		CHECK_EQ_INT("but it is opened to push",
		             rcsSolve(useless, 1, com, 0.0f, v2(0.0f, 1.0f), lvl), 1);
	}

	// -- degenerate inputs ---------------------------------------------------------------------
	{
		float lvl[4];
		CHECK_EQ_INT("NULL thrusters solve to nothing",
		             rcsSolve(NULL, 4, com, 1.0f, v2(0.0f, 0.0f), lvl), 0);
		CHECK_EQ_INT("NULL output solves to nothing",
		             rcsSolve(BLOCK, 4, com, 1.0f, v2(0.0f, 0.0f), NULL), 0);
		CHECK_EQ_INT("a negative count solves to nothing",
		             rcsSolve(BLOCK, -1, com, 1.0f, v2(0.0f, 0.0f), lvl), 0);

		// A thruster with no force is in the list and does nothing — a part that has been
		// damaged or has run dry should not be a special case in the caller.
		RcsThruster dead[2] = {
			{ .at = { -1.0f, 3.0f }, .dir = { -1.0f, 0.0f }, .force =   0.0f },
			{ .at = {  1.0f, -3.0f }, .dir = {  1.0f, 0.0f }, .force = 500.0f },
		};
		CHECK_EQ_INT("a dead thruster is never opened to rotate",
		             rcsSolve(dead, 2, com, 1.0f, v2(0.0f, 0.0f), lvl), 1);
		CHECK_NEAR_F("  and it is the live one", lvl[1], 1.0f, 1e-6f);
		CHECK_NEAR_F("  the dead one stays shut", lvl[0], 0.0f, 1e-6f);

		// And not to TRANSLATE either. This is the case that needs the force guard: the
		// rotation test above passes without it, because a thruster with no force also has
		// no torque and fails the threshold anyway, but the translation test is a pure
		// direction check and would happily open a valve with nothing behind it.
		CHECK_EQ_INT("nor is it opened to push the way it faces",
		             rcsSolve(dead, 2, com, 0.0f, v2(-1.0f, 0.0f), lvl), 0);
		CHECK_NEAR_F("  it stays shut", lvl[0], 0.0f, 1e-6f);
	}

	// -- P24, wave 7: a NaN force is not a positive force ---------------------------------
	//
	// `t[i].force <= 0.0f` and `l <= 0.0f` are both false for NaN, so a thruster whose force
	// (or a caller's level array entry) came back NaN was NOT being skipped by the old spelling
	// — it was falling through into `torqueOf`/`v2Scale`, poisoning the sum with a NaN torque
	// or force that `rcsResultant`/`rcsTorqueAuthority` would then hand the caller as gospel.
	// force comes from data/parts.txt via craftbody.c, and part.c already rejects a non-finite
	// value at parse time, so this is not reachable today — fixed anyway for consistency with
	// fuel.c/electric.c/mechanics.c/heating.c, which all carry this exact guard already.
	{
		float lvl[1];
		const RcsThruster nanForce[1] = {
			{ .at = { -1.0f, 3.0f }, .dir = { -1.0f, 0.0f }, .force = (float)NAN },
		};

		CHECK_EQ_INT("rcsSolve never opens a NaN-force thruster to rotate",
		             rcsSolve(nanForce, 1, com, 1.0f, v2(0.0f, 0.0f), lvl), 0);
		CHECK_EQ_INT("...nor to translate",
		             rcsSolve(nanForce, 1, com, 0.0f, v2(-1.0f, 0.0f), lvl), 0);

		CHECK_NEAR_F("rcsTorqueAuthority ignores a NaN-force thruster (ccw)",
		             rcsTorqueAuthority(nanForce, 1, com, true), 0.0f, 1e-6f);
		CHECK_NEAR_F("...and (cw)",
		             rcsTorqueAuthority(nanForce, 1, com, false), 0.0f, 1e-6f);

		// rcsResultant's guard is on the LEVEL array, not the thruster's own force, so this
		// exercises it with an ordinary thruster and a NaN level instead.
		const float nanLevel[1] = { (float)NAN };
		const Wrench w = rcsResultant(BLOCK, nanLevel, 1, com);
		CHECK_TRUE("rcsResultant with a NaN level contributes nothing, not a NaN wrench",
		           w.force.x == 0.0f && w.force.y == 0.0f && w.torque == 0.0f);
	}
}
