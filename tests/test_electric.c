// APSIS — electrical charge: generation, draw, storage, and going dark. P18.
//
// The fixture parts are defined INLINE rather than read out of data/parts.txt, which is the
// opposite of what test_part.c and test_docking.c do and is deliberate. Those suites are
// checking the shipping data; this one is checking the arithmetic, and every expected number
// below is derived by hand from the four figures in the fixture. Pointing it at the real
// file would make every assertion here re-derive itself the next time a battery's capacity
// is retuned, and a test that changes its expectations when the data changes is not testing
// the code.
//
// THE ONE ARITHMETIC FACT WORTH WRITING DOWN BEFORE READING ANY OF IT
//
// craftPowerStep integrates watts over seconds into joules: a 40 W surplus for 10 s is
// 400 J, and every charge figure below is that multiplication done twice — once here and
// once in electric.c. If the two disagree the suite says which.

#include <math.h>
#include <string.h>

#include "sim/craft.h"
#include "sim/electric.h"
#include "sim/part.h"
#include "test.h"

// A minimal square hull, 1 m on a side, CCW. Every fixture part uses it: this suite never
// asks a question that geometry can answer, so one shape is honest and four would be noise.
#define SQUARE_HULL "hull -0.5 -0.5  0.5 -0.5  0.5 0.5  -0.5 0.5"

static const char s_parts_src[] =
	"part probe_core\n"
	"  sprite probe_core\n"
	"  category electrical\n"
	"  size 1 1\n"
	"  mass 40\n"
	"  probe 1\n"
	"  draw 15\n"
	"  " SQUARE_HULL "\n"
	"  node top 0 0.5\n"
	"  node bottom 0 -0.5\n"
	"end\n"
	"part crew_pod\n"
	"  sprite crew_pod\n"
	"  category command\n"
	"  size 1 1\n"
	"  mass 400\n"
	"  crew 1\n"
	"  " SQUARE_HULL "\n"
	"  node top 0 0.5\n"
	"  node bottom 0 -0.5\n"
	"end\n"
	"part battery_a\n"
	"  sprite battery_a\n"
	"  category electrical\n"
	"  size 1 1\n"
	"  mass 50\n"
	"  battery 1000\n"
	"  " SQUARE_HULL "\n"
	"  node top 0 0.5\n"
	"  node bottom 0 -0.5\n"
	"end\n"
	"part panel_a\n"
	"  sprite panel_a\n"
	"  category electrical\n"
	"  size 1 1\n"
	"  mass 20\n"
	"  solar 50\n"
	"  " SQUARE_HULL "\n"
	"  node top 0 0.5\n"
	"  node bottom 0 -0.5\n"
	"end\n"
	"part rtg_a\n"
	"  sprite rtg_a\n"
	"  category electrical\n"
	"  size 1 1\n"
	"  mass 90\n"
	"  rtg 40\n"
	"  " SQUARE_HULL "\n"
	"  node top 0 0.5\n"
	"  node bottom 0 -0.5\n"
	"end\n"
	"part rcs_a\n"
	"  sprite rcs_a\n"
	"  category utility\n"
	"  size 1 1\n"
	"  mass 30\n"
	"  rcs 500\n"
	"  draw 20\n"
	"  " SQUARE_HULL "\n"
	"  node top 0 0.5\n"
	"  node bottom 0 -0.5\n"
	"end\n"
	"part strut_a\n"
	"  sprite strut_a\n"
	"  category structural\n"
	"  size 1 1\n"
	"  mass 10\n"
	"  " SQUARE_HULL "\n"
	"  node top 0 0.5\n"
	"  node bottom 0 -0.5\n"
	"end\n";

static PartTable s_table;

// Stacks `ids[1..n)` beneath `ids[0]`, each part's top node onto the one above's bottom.
// Returns the craft by value through `out` so each test starts from nothing.
static void buildStack(Craft *out, const char *const *ids, int n)
{
	craftInit(out, &s_table);
	craftSetRoot(out, ids[0]);
	for (int i = 1; i < n; i++)
		craftAttach(out, ids[i], i - 1, "bottom", "top");
}

void test_electric(void)
{
	PartParseError err;
	memset(&err, 0, sizeof err);
	const bool parsed = partTableParse(&s_table, s_parts_src, sizeof s_parts_src - 1, &err);
	CHECK_TRUE("electric fixture parts parse", parsed);
	if (!parsed) {
		TEST_LOG("      parts line %d: %s\n", err.line, err.msg);
		return;
	}

	// ---- the parser actually kept the four new numbers -------------------------------
	{
		const Part *core = partFind(&s_table, "probe_core");
		const Part *bat  = partFind(&s_table, "battery_a");
		const Part *pan  = partFind(&s_table, "panel_a");
		const Part *rtg  = partFind(&s_table, "rtg_a");
		const Part *pod  = partFind(&s_table, "crew_pod");
		const Part *nub  = partFind(&s_table, "strut_a");

		CHECK_EQ_INT("probe core carries one autopilot", core ? core->probe : -1, 1);
		CHECK_NEAR_F("probe core draws 15 W", core ? core->power_draw : -1.0f, 15.0f, 1e-6f);
		CHECK_NEAR_F("battery stores 1000 J", bat ? bat->charge_max : -1.0f, 1000.0f, 1e-6f);
		CHECK_NEAR_F("panel makes 50 W", pan ? pan->solar_output : -1.0f, 50.0f, 1e-6f);
		CHECK_NEAR_F("rtg makes 40 W", rtg ? rtg->rtg_output : -1.0f, 40.0f, 1e-6f);

		// The predicates, and — the half that matters — that they stay FALSE for a part
		// written before any of these fields existed. A strut with no electrical keywords
		// must be electrically invisible, or every craft already flying gains a system.
		CHECK_TRUE("probe core is a command part", core && partIsCommand(core));
		CHECK_TRUE("probe core is not crewed", core && !partIsCrewed(core));
		CHECK_TRUE("crew pod is a command part", pod && partIsCommand(pod));
		CHECK_TRUE("crew pod is not a probe", pod && !partIsProbe(pod));
		CHECK_TRUE("battery is a battery", bat && partIsBattery(bat));
		CHECK_TRUE("panel is solar, not an rtg", pan && partIsSolar(pan) && !partIsRtg(pan));
		CHECK_TRUE("rtg is an rtg, not solar", rtg && partIsRtg(rtg) && !partIsSolar(rtg));
		CHECK_TRUE("strut is none of the above",
		           nub && !partIsBattery(nub) && !partIsSolar(nub) && !partIsRtg(nub) &&
		           !partDrawsPower(nub) && !partIsCommand(nub));
		CHECK_NEAR_F("panel peak output is its solar figure",
		             pan ? partPeakOutput(pan) : -1.0f, 50.0f, 1e-6f);
	}

	// ---- a negative figure is refused rather than flagged off --------------------------
	{
		static const char bad[] =
			"part sucker\n  sprite s\n  size 1 1\n  mass 1\n  battery -5\n  "
			SQUARE_HULL "\nend\n";
		PartTable t;
		PartParseError e2;
		memset(&e2, 0, sizeof e2);
		CHECK_TRUE("a negative battery capacity is a parse error",
		           !partTableParse(&t, bad, sizeof bad - 1, &e2));
	}

	// ---- solar exposure ---------------------------------------------------------------
	//
	// dayNightLightAtPoint returns DAYNIGHT_AMBIENT (0.15) at solar midnight and 1.0 in
	// full day. Remapped onto [0,1], those are exactly 0 and 1; the midpoint 0.575 is
	// (0.575 - 0.15) / 0.85 = 0.5.
	{
		CHECK_NEAR_F("full day at the reference orbit is full exposure",
		             electricSolarExposure(1.0f, 0.15f, ELECTRIC_SOLAR_REF_DIST),
		             1.0f, 1e-5f);
		CHECK_NEAR_F("the night side makes nothing",
		             electricSolarExposure(0.15f, 0.15f, ELECTRIC_SOLAR_REF_DIST),
		             0.0f, 1e-5f);
		CHECK_NEAR_F("half-lit is half exposure",
		             electricSolarExposure(0.575f, 0.15f, ELECTRIC_SOLAR_REF_DIST),
		             0.5f, 1e-4f);
		// Twice as far out is a quarter the light.
		CHECK_NEAR_F("inverse square: double the distance is a quarter the output",
		             electricSolarExposure(1.0f, 0.15f, ELECTRIC_SOLAR_REF_DIST * 2.0),
		             0.25f, 1e-5f);
		// Closer than the reference orbit is capped, not amplified.
		CHECK_NEAR_F("closer than the reference orbit is capped at full",
		             electricSolarExposure(1.0f, 0.15f, ELECTRIC_SOLAR_REF_DIST * 0.5),
		             1.0f, 1e-5f);
		CHECK_NEAR_F("a zero distance is zero exposure, not a divide",
		             electricSolarExposure(1.0f, 0.15f, 0.0), 0.0f, 1e-6f);
	}

	// ---- output, draw, and the RCS duty cycle -------------------------------------------
	{
		static const char *const ids[] = { "probe_core", "battery_a", "panel_a", "rcs_a" };
		Craft c;
		buildStack(&c, ids, 4);
		CHECK_EQ_INT("the four-part probe stack built", c.count, 4);

		CHECK_NEAR_F("one 50 W panel in full sun makes 50 W",
		             craftPowerOutput(&c, 1.0f), 50.0f, 1e-4f);
		CHECK_NEAR_F("the same panel in the dark makes nothing",
		             craftPowerOutput(&c, 0.0f), 0.0f, 1e-6f);
		CHECK_NEAR_F("half sun is half output",
		             craftPowerOutput(&c, 0.5f), 25.0f, 1e-4f);

		// The core draws always; the RCS block only while it is firing. 15 and 15 + 20.
		CHECK_NEAR_F("idle draw is the core alone",
		             craftPowerDraw(&c, false), 15.0f, 1e-4f);
		CHECK_NEAR_F("firing RCS adds its own load",
		             craftPowerDraw(&c, true), 35.0f, 1e-4f);

		// Capacity and a full start.
		CraftPower e;
		craftPowerInit(&e, &c);
		CHECK_NEAR_F("one battery is 1000 J of capacity",
		             craftChargeCapacity(&c), 1000.0f, 1e-4f);
		CHECK_NEAR_F("a craft leaves the pad charged",
		             craftChargeFraction(&e, &c), 1.0f, 1e-6f);

		// ---- the step integrates watt-seconds ----------------------------------------
		//
		// Full sun, RCS idle: 50 W made, 15 W spent, +35 W net. The battery is already
		// full, so nothing accumulates — but the RETURNED figure is still the real net,
		// because the gauge wants the balance and not the leftover.
		CHECK_NEAR_F("a full battery in surplus still reports the surplus",
		             craftPowerStep(&e, &c, CRAFT_GROUP_ALL, 1.0f, false, 1.0f),
		             35.0f, 1e-4f);
		CHECK_NEAR_F("and does not bank it", craftChargeStored(&e), 1000.0f, 1e-3f);

		// Dark, RCS firing: 0 made, 35 spent, -35 W. Ten seconds is 350 J out of 1000.
		CHECK_NEAR_F("ten seconds of dark RCS is a 350 J deficit",
		             craftPowerStep(&e, &c, CRAFT_GROUP_ALL, 0.0f, true, 10.0f),
		             -35.0f, 1e-4f);
		CHECK_NEAR_F("which comes straight out of the battery",
		             craftChargeStored(&e), 650.0f, 1e-2f);

		// And back: full sun, idle, +35 W for 10 s puts 350 J back.
		craftPowerStep(&e, &c, CRAFT_GROUP_ALL, 1.0f, false, 10.0f);
		CHECK_NEAR_F("and goes back in when the sun comes round",
		             craftChargeStored(&e), 1000.0f, 1e-2f);

		// A flat battery does not go negative, however long the dark lasts.
		craftPowerStep(&e, &c, CRAFT_GROUP_ALL, 0.0f, true, 10000.0f);
		CHECK_NEAR_F("a flat battery stops at zero rather than going negative",
		             craftChargeStored(&e), 0.0f, 1e-4f);

		// ---- going dark ---------------------------------------------------------------
		CHECK_TRUE("a flat probe is dark",
		           !craftGroupIsPowered(&e, &c, CRAFT_GROUP_ALL, 0.0f));
		craftGroupChargeMove(&e, &c, CRAFT_GROUP_ALL, 500.0f);
		CHECK_TRUE("and comes back the moment there is charge in it",
		           craftGroupIsPowered(&e, &c, CRAFT_GROUP_ALL, 0.0f));
	}

	// ---- a crewed pod is never lost to a flat battery ------------------------------------
	{
		static const char *const ids[] = { "crew_pod", "battery_a" };
		Craft c;
		buildStack(&c, ids, 2);
		CraftPower e;
		craftPowerInit(&e, &c);
		craftGroupChargeMove(&e, &c, CRAFT_GROUP_ALL, -1000.0f);
		CHECK_NEAR_F("the pod's battery really is flat", craftChargeStored(&e), 0.0f, 1e-4f);
		CHECK_TRUE("a crewed pod flies on a flat battery",
		           craftGroupIsPowered(&e, &c, CRAFT_GROUP_ALL, 0.0f));
	}

	// ---- an RTG-and-nothing-else build ---------------------------------------------------
	{
		static const char *const ids[] = { "probe_core", "rtg_a" };
		Craft c;
		buildStack(&c, ids, 2);
		CraftPower e;
		craftPowerInit(&e, &c);
		CHECK_NEAR_F("no battery is no capacity", craftChargeCapacity(&c), 0.0f, 1e-6f);
		// 40 W made against a 15 W core, in permanent darkness, forever.
		CHECK_NEAR_F("an RTG ignores the sun entirely",
		             craftPowerOutput(&c, 0.0f), 40.0f, 1e-4f);
		CHECK_TRUE("a batteryless RTG probe stays alive in the dark",
		           craftGroupIsPowered(&e, &c, CRAFT_GROUP_ALL, 0.0f));
	}

	// ---- a batteryless SOLAR probe dies at night -------------------------------------------
	{
		static const char *const ids[] = { "probe_core", "panel_a" };
		Craft c;
		buildStack(&c, ids, 2);
		CraftPower e;
		craftPowerInit(&e, &c);
		CHECK_TRUE("a batteryless solar probe is alive in the sun",
		           craftGroupIsPowered(&e, &c, CRAFT_GROUP_ALL, 1.0f));
		CHECK_TRUE("and dark on the night side",
		           !craftGroupIsPowered(&e, &c, CRAFT_GROUP_ALL, 0.0f));
	}

	// ---- a dropped booster has nothing aboard that can command -----------------------------
	{
		static const char *const ids[] = { "strut_a", "rtg_a" };
		Craft c;
		buildStack(&c, ids, 2);
		CraftPower e;
		craftPowerInit(&e, &c);
		CHECK_TRUE("a stage with power but no core cannot fly itself",
		           !craftGroupIsPowered(&e, &c, CRAFT_GROUP_ALL, 1.0f));
	}

	// ---- groups do not share a bus ----------------------------------------------------------
	//
	// Two probe stacks in one Craft, group 0 and group 1. Group 0 has the panel; group 1 has
	// the battery. Neither may reach the other's hardware — the same rule that stops an upper
	// stage draining the booster it dropped, applied to the electrical bus.
	{
		static const char *const ids[] = { "probe_core", "panel_a", "probe_core", "battery_a" };
		Craft c;
		buildStack(&c, ids, 4);
		c.part[2].group = 1;
		c.part[3].group = 1;

		CraftPower e;
		craftPowerInit(&e, &c);

		CHECK_NEAR_F("group 0 owns the panel",
		             craftGroupPowerOutput(&c, 0, 1.0f), 50.0f, 1e-4f);
		CHECK_NEAR_F("group 1 owns none of it",
		             craftGroupPowerOutput(&c, 1, 1.0f), 0.0f, 1e-6f);
		CHECK_NEAR_F("group 1 owns the battery",
		             craftGroupChargeCapacity(&c, 1), 1000.0f, 1e-4f);
		CHECK_NEAR_F("group 0 owns none of it",
		             craftGroupChargeCapacity(&c, 0), 0.0f, 1e-6f);

		// Group 1 in the dark: 15 W core, no generation, 1000 J of battery. 10 s is 150 J.
		craftPowerStep(&e, &c, 1, 0.0f, false, 10.0f);
		CHECK_NEAR_F("group 1 spends its own charge",
		             craftGroupChargeStored(&e, &c, 1), 850.0f, 1e-2f);

		// Group 0's surplus cannot fill group 1's battery, however long it runs.
		craftPowerStep(&e, &c, 0, 1.0f, false, 1000.0f);
		CHECK_NEAR_F("and group 0's surplus never reaches it",
		             craftGroupChargeStored(&e, &c, 1), 850.0f, 1e-2f);
	}

	// ---- craftGroupChargeFraction and craftGroupPowerDraw, asked for a REAL group ----------
	//
	// P24, wave 7. Both are called constantly above, but only ever through the
	// CRAFT_GROUP_ALL wrappers (craftChargeFraction, craftPowerDraw) or with the fraction
	// itself never asked at all. Neither exercises the actual per-GROUP filter — the thing
	// that is supposed to keep one stage's gauge and one stage's draw from leaking into
	// another's, which is the entire point of the header's "groups do not share a bus"
	// rule applied to these two functions specifically.
	{
		static const char *const ids[] =
			{ "probe_core", "rcs_a", "probe_core", "battery_a" };
		Craft c;
		buildStack(&c, ids, 4);
		c.part[2].group = 1;
		c.part[3].group = 1;

		CraftPower e;
		craftPowerInit(&e, &c);

		// ---- craftGroupChargeFraction --------------------------------------------------
		// Group 0 has the RCS block but no battery: zero capacity, so the fraction must
		// be the honest 0.0 the header promises rather than a division by zero.
		CHECK_NEAR_F("group 0 has no battery, so its charge fraction is 0",
		             craftGroupChargeFraction(&e, &c, 0), 0.0f, 1e-6f);
		// Group 1 owns the only battery and starts full.
		CHECK_NEAR_F("group 1 owns the battery and starts full",
		             craftGroupChargeFraction(&e, &c, 1), 1.0f, 1e-6f);

		// Drain group 1 by a known amount and check the fraction follows it exactly:
		// 250 J out of the 1000 J battery_a holds is 0.75 remaining. This is the
		// trickiest claim in the section — a craftGroupChargeFraction that silently
		// read craftChargeStored/craftChargeCapacity (the CRAFT_GROUP_ALL forms) instead
		// of the group-filtered ones would still produce a plausible fraction here,
		// because group 0 contributes nothing to either sum. Proven able to fail below.
		craftGroupChargeMove(&e, &c, 1, -250.0f);
		CHECK_NEAR_F("draining 250 of 1000 J leaves a 0.75 fraction",
		             craftGroupChargeFraction(&e, &c, 1), 0.75f, 1e-4f);
		// Group 0's fraction is untouched by group 1's drain — the same "no shared bus"
		// rule the existing capacity/output tests already checked, now checked for
		// the fraction specifically.
		CHECK_NEAR_F("group 0's fraction is unaffected by group 1's drain",
		             craftGroupChargeFraction(&e, &c, 0), 0.0f, 1e-6f);

		// ---- craftGroupPowerDraw ---------------------------------------------------------
		// Group 0: a core (15 W, always) plus an RCS block (20 W, only while firing).
		CHECK_NEAR_F("group 0 idle draw is the core alone",
		             craftGroupPowerDraw(&c, 0, false), 15.0f, 1e-4f);
		CHECK_NEAR_F("group 0 firing draw adds the RCS block",
		             craftGroupPowerDraw(&c, 0, true), 35.0f, 1e-4f);

		// Group 1 has a core and a battery, no RCS block at all. Passing rcs_firing =
		// true must NOT add anything to its draw — the duty-cycle flag is global (one
		// input to the whole call, per the header) but the PART it gates is scoped to
		// whichever group actually holds an RCS block. A draw function that ignored the
		// group filter on partIsRcs and just used the flag directly would report 35 W
		// here as well, which is the exact failure this line exists to catch.
		CHECK_NEAR_F("group 1 has no RCS, so 'rcs firing' changes nothing for it",
		             craftGroupPowerDraw(&c, 1, true), 15.0f, 1e-4f);
		CHECK_NEAR_F("...same idle draw whichever way the flag is passed",
		             craftGroupPowerDraw(&c, 1, false), 15.0f, 1e-4f);

		// Positive control: the whole-craft CRAFT_GROUP_ALL draw really is the sum of
		// both groups, so the per-group numbers above are not passing by both groups
		// secretly reading the same total.
		CHECK_NEAR_F("the whole-craft draw is both groups added together",
		             craftGroupPowerDraw(&c, CRAFT_GROUP_ALL, true), 50.0f, 1e-4f);
	}

	// ---- two batteries fill and drain together ------------------------------------------------
	{
		static const char *const ids[] = { "probe_core", "battery_a", "battery_a" };
		Craft c;
		buildStack(&c, ids, 3);
		CraftPower e;
		craftPowerInit(&e, &c);
		CHECK_NEAR_F("two cells are 2000 J", craftChargeCapacity(&c), 2000.0f, 1e-4f);

		// Empty ONE cell by hand, then charge the bank: the emptier cell must take the
		// larger share, which is what "proportional across the headroom" means. 500 J into
		// a bank with 1000 J of headroom, all of it in slot 2, must land entirely in slot 2.
		e.charge[2] = 0.0f;
		const float moved = craftGroupChargeMove(&e, &c, CRAFT_GROUP_ALL, 500.0f);
		CHECK_NEAR_F("500 J really went in", moved, 500.0f, 1e-3f);
		CHECK_NEAR_F("the full cell stayed full", e.charge[1], 1000.0f, 1e-3f);
		CHECK_NEAR_F("the empty one took all of it", e.charge[2], 500.0f, 1e-3f);

		// Overfilling returns only what fit.
		CHECK_NEAR_F("charging past full returns only what fit",
		             craftGroupChargeMove(&e, &c, CRAFT_GROUP_ALL, 9999.0f), 500.0f, 1e-3f);
		CHECK_NEAR_F("and the bank is full", craftChargeStored(&e), 2000.0f, 1e-2f);

		// Draining is proportional across what is stored, so a full bank empties evenly.
		craftGroupChargeMove(&e, &c, CRAFT_GROUP_ALL, -1000.0f);
		CHECK_NEAR_F("draining takes half from each cell (a)", e.charge[1], 500.0f, 1e-2f);
		CHECK_NEAR_F("draining takes half from each cell (b)", e.charge[2], 500.0f, 1e-2f);
	}

	// ---- a craft with no electrical hardware at all is untouched --------------------------------
	//
	// The regression that matters most: every craft built before P18 must behave exactly as it
	// did. No capacity, no output, no draw, no step, and a crewed one still flies.
	{
		static const char *const ids[] = { "crew_pod", "strut_a", "strut_a" };
		Craft c;
		buildStack(&c, ids, 3);
		CraftPower e;
		craftPowerInit(&e, &c);
		CHECK_NEAR_F("a pre-P18 craft has no capacity", craftChargeCapacity(&c), 0.0f, 1e-6f);
		CHECK_NEAR_F("no output", craftPowerOutput(&c, 1.0f), 0.0f, 1e-6f);
		CHECK_NEAR_F("no draw", craftPowerDraw(&c, true), 0.0f, 1e-6f);
		CHECK_NEAR_F("and its step is a no-op",
		             craftPowerStep(&e, &c, CRAFT_GROUP_ALL, 1.0f, true, 10.0f), 0.0f, 1e-6f);
		CHECK_TRUE("and it still flies", craftGroupIsPowered(&e, &c, CRAFT_GROUP_ALL, 0.0f));
	}

	// ---- non-finite inputs are refused, not propagated ------------------------------------
	//
	// P24-style follow-up. electric.c already spells every one of these guards the house way —
	// `!(sun_dist > 0.0) || !isfinite(sun_dist)` in electricSolarExposure, `!(dt > 0.0f) ||
	// !isfinite(dt)` in craftPowerStep, `!isfinite(joules)` in craftGroupChargeMove — rather
	// than the `x <= 0.0` spelling that lets a NaN sail straight through. Nothing above ever
	// actually calls any of the three with a NaN, a negative, or an infinite argument: every
	// exposure, every dt, and every joules figure so far has been an honest number. This is
	// that case, checked against the guard's own documented behaviour: refuse and change
	// nothing, rather than bank a NaN into a battery or report a NaN net.
	{
		CHECK_NEAR_F("a NaN sun distance makes no exposure, not a NaN",
		             electricSolarExposure(1.0f, 0.15f, (double)NAN), 0.0f, 1e-6f);
		CHECK_NEAR_F("a negative sun distance is refused the same as zero",
		             electricSolarExposure(1.0f, 0.15f, -1.0), 0.0f, 1e-6f);
		CHECK_NEAR_F("an infinite sun distance also makes no exposure",
		             electricSolarExposure(1.0f, 0.15f, (double)INFINITY), 0.0f, 1e-6f);

		// A fresh craft and a fresh CraftPower, so an earlier section's already-poisoned or
		// already-drained state cannot be the reason a check here happens to pass.
		static const char *const ids[] = { "probe_core", "battery_a", "panel_a" };
		Craft c;
		buildStack(&c, ids, 3);
		CraftPower e;
		craftPowerInit(&e, &c);
		CHECK_NEAR_F("the fresh fixture starts with a full 1000 J battery",
		             craftChargeStored(&e), 1000.0f, 1e-3f);

		CHECK_NEAR_F("a NaN dt steps nothing",
		             craftPowerStep(&e, &c, CRAFT_GROUP_ALL, 1.0f, false, (float)NAN),
		             0.0f, 1e-6f);
		CHECK_NEAR_F("...and the battery is untouched", craftChargeStored(&e), 1000.0f, 1e-3f);

		CHECK_NEAR_F("a negative dt steps nothing",
		             craftPowerStep(&e, &c, CRAFT_GROUP_ALL, 1.0f, false, -5.0f),
		             0.0f, 1e-6f);
		CHECK_NEAR_F("...still untouched", craftChargeStored(&e), 1000.0f, 1e-3f);

		CHECK_NEAR_F("an infinite dt steps nothing",
		             craftPowerStep(&e, &c, CRAFT_GROUP_ALL, 1.0f, false, (float)INFINITY),
		             0.0f, 1e-6f);
		CHECK_NEAR_F("...still untouched, not charged to infinity",
		             craftChargeStored(&e), 1000.0f, 1e-3f);

		CHECK_NEAR_F("moving a NaN amount of charge moves nothing",
		             craftGroupChargeMove(&e, &c, CRAFT_GROUP_ALL, (float)NAN), 0.0f, 1e-6f);
		CHECK_NEAR_F("...and the battery is exactly where it started",
		             craftChargeStored(&e), 1000.0f, 1e-3f);
	}
}
