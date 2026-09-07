// APSIS — Phase 5.3. Structural failure: the force a join carries, and which joins let go.
//
// Same discipline as test_staging.c and test_aero.c: every expected number below is worked
// out by hand from data/parts.txt and written here as a constant. Nothing in this file asks
// sim/damage.c what the answer is and then agrees with it — a free-body sum that dropped the
// thrust term, or counted the wrong side of the cut, still returns a plausible number of
// newtons, and a test that recomputed it the same way would happily confirm it.
//
// TWO STACKS, and the second exists only to make the thrust term visible.
//
//   STACK A — one engine, at the bottom, so every join's root side has NO thrust of its own
//   and the whole answer is m * (a - g):
//
//     slot 0  tank_small       4000 kg wet   (the root)
//     slot 1  decoupler_small   100 kg
//     slot 2  tank_small       4000 kg wet
//     slot 3  engine_small      300 kg
//                             --------
//                              8400 kg
//
//   STACK B — the shipping two-stage flight craft, engine 1 ABOVE the decoupler, so joins
//   below it have an engine on their root side and the `- T_root` term stops being zero:
//
//     slot 0  tank_small       4000 kg wet   (the root, the payload)
//     slot 1  engine_small      300 kg
//     slot 2  decoupler_small   100 kg
//     slot 3  tank_small       4000 kg wet
//     slot 4  engine_small      300 kg
//                             --------
//                              8700 kg
//
//   STACK C — two tanks and a decoupler, NO engine anywhere, so `tv_all` is zero. It is here
//   for one assertion: a group with no engines must not divide by zero when a caller hands it
//   a thrust figure anyway.
//
// Accelerations are given directly rather than being simulated. That is the point of the
// module: phys/craftbody.c measures `a` from the body's velocity change across one substep,
// and this file tests what is done WITH that number, on the PC, where a wrong break is a
// printed line instead of a rocket that comes apart on a handheld for reasons nobody can
// reproduce.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/craft.h"
#include "sim/damage.h"
#include "sim/fuel.h"
#include "sim/part.h"
#include "test.h"

static char *readWholeFile(const char *path, size_t *out_len)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	const long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n < 0) {
		fclose(f);
		return NULL;
	}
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
static Craft     s_a, s_b, s_c;
static CraftFuel s_fa, s_fb, s_fc;

// Surface gravity, pointing down, in craft-local coordinates — the craft is upright in every
// case here, so craft-local and world happen to coincide. See damage.h on why this function
// takes the two frames already reconciled.
#define G0 (-9.81f)

void test_damage(void);

void test_damage(void)
{
	printf("\n-- structural failure (5.3) --\n");

	// ---- build the three stacks ---------------------------------------------------------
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

	craftInit(&s_a, &s_table);
	CHECK_EQ_INT("A: root tank is slot 0", craftSetRoot(&s_a, "tank_small"), 0);
	CHECK_EQ_INT("A: decoupler is slot 1",
	             craftAttach(&s_a, "decoupler_small", 0, "bottom", "top"), 1);
	CHECK_EQ_INT("A: lower tank is slot 2",
	             craftAttach(&s_a, "tank_small", 1, "bottom", "top"), 2);
	CHECK_EQ_INT("A: engine is slot 3",
	             craftAttach(&s_a, "engine_small", 2, "bottom", "top"), 3);
	craftFuelInit(&s_fa, &s_a);
	CHECK_NEAR_F("A weighs 8400 kg with full tanks",
	             craftMassNow(&s_a, &s_fa), 8400.0f, 0.1f);

	craftInit(&s_b, &s_table);
	CHECK_EQ_INT("B: payload tank is slot 0", craftSetRoot(&s_b, "tank_small"), 0);
	CHECK_EQ_INT("B: upper engine is slot 1",
	             craftAttach(&s_b, "engine_small", 0, "bottom", "top"), 1);
	CHECK_EQ_INT("B: decoupler is slot 2",
	             craftAttach(&s_b, "decoupler_small", 1, "bottom", "top"), 2);
	CHECK_EQ_INT("B: booster tank is slot 3",
	             craftAttach(&s_b, "tank_small", 2, "bottom", "top"), 3);
	CHECK_EQ_INT("B: booster engine is slot 4",
	             craftAttach(&s_b, "engine_small", 3, "bottom", "top"), 4);
	craftFuelInit(&s_fb, &s_b);
	CHECK_NEAR_F("B weighs 8700 kg with full tanks",
	             craftMassNow(&s_b, &s_fb), 8700.0f, 0.1f);

	craftInit(&s_c, &s_table);
	CHECK_EQ_INT("C: root tank is slot 0", craftSetRoot(&s_c, "tank_small"), 0);
	CHECK_EQ_INT("C: decoupler is slot 1",
	             craftAttach(&s_c, "decoupler_small", 0, "bottom", "top"), 1);
	CHECK_EQ_INT("C: second tank is slot 2",
	             craftAttach(&s_c, "tank_small", 1, "bottom", "top"), 2);
	craftFuelInit(&s_fc, &s_c);

	// ---- 5.3b: the cases that must be zero, and are not failures --------------------------
	//
	// These come first because every one of them would otherwise show up later as a break in
	// a place a rocket has no join, and a break at the root would move the entire group and
	// leave an empty body behind.
	{
		const vec2 pad = v2(0.0f, 0.0f);
		const vec2 g   = v2(0.0f, G0);

		CHECK_NEAR_F("the group's root has no join above it",
		             damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 0, pad, g, 0.0f),
		             0.0f, 0.0f);
		CHECK_NEAR_F("a slot past the end of the craft is zero",
		             damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 9, pad, g, 0.0f),
		             0.0f, 0.0f);
		CHECK_NEAR_F("a negative slot is zero",
		             damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, -1, pad, g, 0.0f),
		             0.0f, 0.0f);
		CHECK_NEAR_F("a slot that is not in the group asked about is zero",
		             damageJointForce(&s_a, &s_fa, 7, 2, pad, g, 0.0f),
		             0.0f, 0.0f);
		CHECK_NEAR_F("a NULL craft is zero",
		             damageJointForce(NULL, &s_fa, CRAFT_GROUP_ROOT, 2, pad, g, 0.0f),
		             0.0f, 0.0f);
	}

	// ---- 5.3b: sitting on the pad ---------------------------------------------------------
	//
	// Engines off, not moving, so a = 0 and the whole load is the weight HANGING BELOW each
	// join — which on the pad is really being held up by the ground through the parts below,
	// not by the join. damage.h says why the root side is used anyway: the ground contact is
	// the one force this model does not have, and it always acts on the far side.
	//
	// Every figure is (mass above the join) * 9.81:
	//   slot 1:  4000 * 9.81 =  39240 N
	//   slot 2:  4100 * 9.81 =  40221 N
	//   slot 3:  8100 * 9.81 =  79461 N
	{
		const vec2 a = v2(0.0f, 0.0f);
		const vec2 g = v2(0.0f, G0);

		CHECK_NEAR_F("A/1 carries the payload tank's weight",
		             damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 1, a, g, 0.0f),
		             39240.0f, 1.0f);
		CHECK_NEAR_F("A/2 carries the tank plus the decoupler",
		             damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 2, a, g, 0.0f),
		             40221.0f, 1.0f);
		CHECK_NEAR_F("A/3 carries everything except the engine",
		             damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 3, a, g, 0.0f),
		             79461.0f, 1.0f);

		// A join lower down always carries at least as much as one above it, because the
		// root side only ever grows. If this ever inverts, `inSubtree` is walking the wrong
		// way and the rocket would break from the top.
		CHECK_TRUE("load grows down the stack",
		           damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 1, a, g, 0.0f) <
		           damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 3, a, g, 0.0f));
	}

	// ---- 5.3b: free fall carries nothing ---------------------------------------------------
	//
	// a == g, engines off. Every join goes slack: nothing is being held up because everything
	// is falling together. This is the assertion that proves the model subtracts gravity
	// rather than adding a weight term — a sign error here reads as 2 g on the pad and would
	// be invisible in the numbers above.
	{
		const vec2 g = v2(0.0f, G0);
		for (int slot = 1; slot <= 3; slot++) {
			char name[96];
			snprintf(name, sizeof name, "A/%d is unloaded in free fall", slot);
			CHECK_NEAR_F(name,
			             damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, slot, g, g, 0.0f),
			             0.0f, 0.01f);
		}
	}

	// ---- 5.3b: under power ------------------------------------------------------------------
	//
	// One engine, 120 kN, 8400 kg, so the body's actual acceleration is
	//   a = 120000 / 8400 - 9.81 = 14.285714 - 9.81 = 4.475714 m/s^2
	// and every join sees its root-side mass times the SPECIFIC FORCE 14.285714 m/s^2 — the
	// (a - g) figure, not the acceleration. The lowest join is the 115.7 kN that data/parts.txt
	// quotes as the worst load normal flight ever produces.
	{
		const float acc = 120000.0f / 8400.0f + G0;   // +G0 because G0 is negative
		const vec2  a   = v2(0.0f, acc);
		const vec2  g   = v2(0.0f, G0);

		CHECK_NEAR_F("A accelerates at 4.4757 m/s^2 under full thrust", acc, 4.475714f, 1e-4f);
		CHECK_NEAR_F("A/1 under power",
		             damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 1, a, g, 120000.0f),
		             57142.86f, 1.0f);
		CHECK_NEAR_F("A/2 under power",
		             damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 2, a, g, 120000.0f),
		             58571.43f, 1.0f);
		CHECK_NEAR_F("A/3 under power is the worst join in normal flight",
		             damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 3, a, g, 120000.0f),
		             115714.29f, 1.0f);
		CHECK_TRUE("...and it is nowhere near the 4 MN the parts are rated for",
		           damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 3, a, g, 120000.0f) <
		           4000000.0f);
	}

	// ---- 5.3b: a sideways load is a load ----------------------------------------------------
	//
	// 100 m/s^2 straight across, gravity still down, engines off. The join has to transmit
	// sqrt(100^2 + 9.81^2) = 100.4800 m/s^2 of specific force over 4000 kg = 401920 N. This is
	// the assertion behind damage.h's "one limit, on the MAGNITUDE": a model that took only
	// the Y component would return 39240 here and a rocket hit from the side would not break.
	{
		const vec2 a = v2(100.0f, 0.0f);
		const vec2 g = v2(0.0f, G0);
		CHECK_NEAR_F("a sideways acceleration loads the join",
		             damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 1, a, g, 0.0f),
		             401920.1f, 2.0f);
	}

	// ---- 5.3b: thrust on the ROOT side, which is what stack B is for -------------------------
	//
	// Both engines lit: 240 kN on 8700 kg, so
	//   a = 240000 / 8700 - 9.81 = 27.586207 - 9.81 = 17.776207 m/s^2
	// and the specific force is 27.586207 m/s^2. The engine at slot 1 sits on the root side of
	// joins 2, 3 and 4, so half the group's thrust (120000 of 240000 N of vacuum rating) is
	// subtracted from those three:
	//
	//   slot 1:  4000 * 27.586207              = 110344.83 N   (no engine above it)
	//   slot 2:  4300 * 27.586207 - 120000     =  -1379.31 N -> 1379.31 by magnitude
	//   slot 3:  4400 * 27.586207 - 120000     =   1379.31 N
	//   slot 4:  8400 * 27.586207 - 120000     = 111724.14 N
	//
	// Slots 2 and 3 are the discriminating pair. They are nearly unloaded because the upper
	// stage very nearly flies itself, and a model that forgot the thrust term would return
	// 118620 and 121379 there — a hundred times too much, and enough to make an ascent look
	// like a structural emergency. They also have OPPOSITE SIGNS and equal magnitude, which is
	// the compression/tension pair damage.h says is deliberately not distinguished.
	{
		const float acc = 240000.0f / 8700.0f + G0;
		const vec2  a   = v2(0.0f, acc);
		const vec2  g   = v2(0.0f, G0);
		const float T   = 240000.0f;

		CHECK_NEAR_F("B accelerates at 17.7762 m/s^2 on both engines", acc, 17.776207f, 1e-4f);
		CHECK_NEAR_F("B/1 carries the payload alone",
		             damageJointForce(&s_b, &s_fb, CRAFT_GROUP_ROOT, 1, a, g, T),
		             110344.83f, 1.0f);
		CHECK_NEAR_F("B/2 is nearly unloaded — the upper stage carries itself",
		             damageJointForce(&s_b, &s_fb, CRAFT_GROUP_ROOT, 2, a, g, T),
		             1379.31f, 1.0f);
		CHECK_NEAR_F("B/3 is the same magnitude the other way",
		             damageJointForce(&s_b, &s_fb, CRAFT_GROUP_ROOT, 3, a, g, T),
		             1379.31f, 1.0f);
		CHECK_NEAR_F("B/4 carries everything above the booster engine",
		             damageJointForce(&s_b, &s_fb, CRAFT_GROUP_ROOT, 4, a, g, T),
		             111724.14f, 1.0f);
	}

	// ---- 5.3b: a group with no engines at all ------------------------------------------------
	//
	// Stack C, handed 5000 N of thrust it cannot possibly have made. The share of it that any
	// join sees must be zero, not a division by zero — so the answer is the plain weight,
	// 4000 * 9.81 = 39240 N.
	{
		const vec2 a = v2(0.0f, 0.0f);
		const vec2 g = v2(0.0f, G0);
		CHECK_NEAR_F("a group with no engines takes no share of a thrust figure",
		             damageJointForce(&s_c, &s_fc, CRAFT_GROUP_ROOT, 1, a, g, 5000.0f),
		             39240.0f, 1.0f);
	}

	// ---- 5.3b: which joins actually fail -----------------------------------------------------
	//
	// A crash. 1800 m/s^2 is what arresting 30 m/s in one 1/60 s substep looks like, which is
	// the case data/parts.txt sized 4 MN against. Specific force 1809.81 m/s^2, so
	//
	//   slot 1:  4000 * 1809.81 =  7239240 N  / 4 MN = 1.81x over
	//   slot 2:  4100 * 1809.81 =  7420221 N  / 4 MN = 1.86x over
	//   slot 3:  8100 * 1809.81 = 14659461 N  / 4 MN = 3.66x over
	//
	// All three go, and the ORDER is what the caller depends on when it can only afford some
	// of them: worst first, so slot 3, then 2, then 1.
	{
		const vec2 a = v2(0.0f, 1800.0f);
		const vec2 g = v2(0.0f, G0);
		int out[CRAFT_PART_MAX];

		CHECK_NEAR_F("the crash overloads A/3 by ten times",
		             damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 3, a, g, 0.0f),
		             14659461.0f, 200.0f);

		for (int i = 0; i < CRAFT_PART_MAX; i++)
			out[i] = -99;
		int n = damageFailedJoints(&s_a, &s_fa, CRAFT_GROUP_ROOT, a, g, 0.0f,
		                           out, CRAFT_PART_MAX);
		CHECK_EQ_INT("every join in the stack fails", n, 3);
		CHECK_EQ_INT("the worst is reported first", out[0], 3);
		CHECK_EQ_INT("then the next worst", out[1], 2);
		CHECK_EQ_INT("then the least bad", out[2], 1);
		CHECK_EQ_INT("and nothing was written past the end", out[3], -99);

		// The cap. This is the path scene/world.c takes when WORLD_BODY_MAX is nearly used
		// up, and getting it wrong would write past a caller's array — so it is checked with
		// a canary rather than by reading the return value alone.
		for (int i = 0; i < CRAFT_PART_MAX; i++)
			out[i] = -99;
		n = damageFailedJoints(&s_a, &s_fa, CRAFT_GROUP_ROOT, a, g, 0.0f, out, 1);
		CHECK_EQ_INT("capped at one, only one comes back", n, 1);
		CHECK_EQ_INT("and it is the worst one, not the first one found", out[0], 3);
		CHECK_EQ_INT("the caller's second slot was not touched", out[1], -99);

		for (int i = 0; i < CRAFT_PART_MAX; i++)
			out[i] = -99;
		n = damageFailedJoints(&s_a, &s_fa, CRAFT_GROUP_ROOT, a, g, 0.0f, out, 2);
		CHECK_EQ_INT("capped at two, two come back", n, 2);
		CHECK_EQ_INT("worst first", out[0], 3);
		CHECK_EQ_INT("then the next", out[1], 2);
		CHECK_EQ_INT("the third was dropped, not written", out[2], -99);

		// Degenerate callers.
		CHECK_EQ_INT("no room means nothing is reported",
		             damageFailedJoints(&s_a, &s_fa, CRAFT_GROUP_ROOT, a, g, 0.0f, out, 0), 0);
		CHECK_EQ_INT("a NULL output array reports nothing",
		             damageFailedJoints(&s_a, &s_fa, CRAFT_GROUP_ROOT, a, g, 0.0f, NULL, 4), 0);
		CHECK_EQ_INT("a group that does not exist has nothing to break",
		             damageFailedJoints(&s_a, &s_fa, 7, a, g, 0.0f, out, CRAFT_PART_MAX), 0);
	}

	// ---- 5.3b: nothing fails in normal flight -------------------------------------------------
	//
	// The control for the section above. If this ever goes red the rocket is breaking on the
	// pad, which is the single worst failure this module could have.
	{
		int out[CRAFT_PART_MAX];
		const vec2 g = v2(0.0f, G0);

		CHECK_EQ_INT("nothing breaks sitting on the pad",
		             damageFailedJoints(&s_a, &s_fa, CRAFT_GROUP_ROOT, v2(0.0f, 0.0f), g,
		                                0.0f, out, CRAFT_PART_MAX), 0);

		const vec2 ascent = v2(0.0f, 120000.0f / 8400.0f + G0);
		CHECK_EQ_INT("nothing breaks under full thrust",
		             damageFailedJoints(&s_a, &s_fa, CRAFT_GROUP_ROOT, ascent, g,
		                                120000.0f, out, CRAFT_PART_MAX), 0);

		// The bottom join fails at a specific force of 4000000 / 8100 = 493.8 m/s^2, so
		// 400 m/s^2 of acceleration — 409.81 of specific force, 8100 * 409.81 = 3319461 N —
		// is a touchdown inside the limit. About 6.7 m/s arrested in one 1/60 s substep,
		// which is the boundary data/parts.txt picked the 4 MN figure at. The craft's own
		// spawn drop, 3.13 m/s, is well under half of this.
		const vec2 landing = v2(0.0f, 400.0f);
		CHECK_EQ_INT("a gentle touchdown survives",
		             damageFailedJoints(&s_a, &s_fa, CRAFT_GROUP_ROOT, landing, g,
		                                0.0f, out, CRAFT_PART_MAX), 0);
		// 8100 * (590 + 9.81) = 4858461 N, over the 4000000 the engine's join is rated for,
		// while the joins above it — 4000 and 4100 kg, so 2.40 and 2.46 MN — are still under.
		// So a harder arrival breaks exactly ONE join, at the bottom, which is what a rocket
		// that lands too fast should look like: it loses its engine, not its whole stack.
		const vec2 hard = v2(0.0f, 590.0f);
		CHECK_EQ_INT("a harder one breaks the bottom join only",
		             damageFailedJoints(&s_a, &s_fa, CRAFT_GROUP_ROOT, hard, g,
		                                0.0f, out, CRAFT_PART_MAX), 1);
		CHECK_EQ_INT("...and that join is the engine's", out[0], 3);
	}

	// ---- 5.3a/b: strength 0 is indestructible -------------------------------------------------
	//
	// The table is edited in place here rather than parsed from a second file, so what is being
	// tested is exactly the field data/parts.txt fills in. The tank's rating is put back
	// afterwards; nothing below this block depends on it, but leaving a mutated table behind
	// for the next suite that shares this parse would be a booby trap.
	{
		Part *tank = (Part *)partFind(&s_table, "tank_small");
		CHECK_TRUE("tank_small is in the table", tank != NULL);
		if (tank) {
			const float saved = tank->joint_strength;
			tank->joint_strength = 0.0f;
			CHECK_TRUE("a zero-strength part cannot break", !partCanBreak(tank));

			const vec2 a = v2(0.0f, 1800.0f);
			const vec2 g = v2(0.0f, G0);
			int out[CRAFT_PART_MAX];
			const int n = damageFailedJoints(&s_a, &s_fa, CRAFT_GROUP_ROOT, a, g, 0.0f,
			                                 out, CRAFT_PART_MAX);
			// Slot 2 is the lower TANK, so its join is the one that disappears. Slots 1 and
			// 3 — decoupler and engine — still fail at 7.24 MN and 14.66 MN against their
			// own 4 MN, and still in worst-first order.
			CHECK_EQ_INT("the indestructible part's join is not reported", n, 2);
			CHECK_EQ_INT("the engine's join still fails first", out[0], 3);
			CHECK_EQ_INT("the decoupler's still fails second", out[1], 1);

			tank->joint_strength = saved;
			CHECK_TRUE("the rating was put back", partCanBreak(tank));
		}
	}

	// ---- P24, wave 7: a NaN load is not an overload, it is a measurement that failed --------
	//
	// `if (load <= p->joint_strength) continue;` is the OPPOSITE polarity from every other site
	// in this wave: `NaN <= strength` is false, so a NaN load was NOT being skipped — it fell
	// through, `r = load / strength` came out NaN, and the insertion sort's comparisons (all
	// false against NaN) let it lodge in the worst slot regardless of where it landed. The
	// caller then reports a real joint failure that never happened — the failure mode here is a
	// PHANTOM BREAK, not a swallowed one. accel/gravity are the caller's own inputs (a body's
	// measured acceleration each substep), so a NaN reaching this function is not hypothetical
	// in the way a hand-edited save is.
	{
		const vec2 nan_accel = v2((float)NAN, 0.0f);
		const vec2 g         = v2(0.0f, G0);

		CHECK_TRUE("a NaN acceleration produces a NaN load (confirming the premise)",
		           !isfinite(damageJointForce(&s_a, &s_fa, CRAFT_GROUP_ROOT, 3,
		                                      nan_accel, g, 0.0f)));

		int out[CRAFT_PART_MAX];
		const int n = damageFailedJoints(&s_a, &s_fa, CRAFT_GROUP_ROOT, nan_accel, g,
		                                 0.0f, out, CRAFT_PART_MAX);
		CHECK_EQ_INT("a NaN load reports NO failed joints, not every joint failed", n, 0);
	}
}
