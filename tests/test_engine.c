// APSIS — Phase 4.4. Engine performance and fuel burn.
//
// Every number below is hand-computed from data/parts.txt with a calculator, then typed in.
// None of it is a recomputation of what the code does, because the failure mode here is not
// a crash — it is a rocket that flies, looks completely plausible, and is quietly 12% short
// on thrust or burns for 70 seconds instead of 84. That is invisible until Phase 8 asks it
// to reach orbit and it cannot, by which point the cause is four phases back.
//
// engine_small "Kestrel": 120,000 N vacuum, Isp 250 s sea level / 285 s vacuum, 300 kg dry,
// no propellant. tank_small: 400 kg dry, 3600 kg of propellant.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/craft.h"
#include "sim/engine.h"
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
static CraftFuel s_fuel;

void test_engine(void);

void test_engine(void)
{
	printf("\n-- engine performance and fuel burn (4.4) --\n");

	{
		size_t len = 0;
		char *text = readWholeFile("data/parts.txt", &len);
		CHECK_TRUE("data/parts.txt is readable", text != NULL);
		if (!text)
			return;
		PartParseError err;
		const bool ok = partTableParse(&s_table, text, len, &err);
		free(text);
		CHECK_TRUE("data/parts.txt parses", ok);
		if (!ok)
			return;
	}

	const Part *eng  = partFind(&s_table, "engine_small");
	const Part *tank = partFind(&s_table, "tank_small");
	CHECK_TRUE("both parts are in the table", eng != NULL && tank != NULL);
	if (!eng || !tank)
		return;

	// ---- what is and is not an engine ------------------------------------------------
	CHECK_TRUE("the engine is an engine", engineIsEngine(eng));
	CHECK_TRUE("the tank is not an engine", !engineIsEngine(tank));
	CHECK_NEAR_F("a tank has no mass flow", engineMassFlowMax(tank), 0.0f, 0.0f);
	CHECK_NEAR_F("a tank makes no thrust", engineThrust(tank, 1.0f, 0.0f), 0.0f, 0.0f);

	// ---- specific impulse, and its clamps ---------------------------------------------
	CHECK_NEAR_F("Isp in vacuum is the vacuum figure", engineIsp(eng, 0.0f), 285.0f, 1e-4f);
	CHECK_NEAR_F("Isp at sea level is the sea-level figure", engineIsp(eng, 1.0f),
	             250.0f, 1e-4f);
	CHECK_NEAR_F("Isp is linear in between", engineIsp(eng, 0.5f), 267.5f, 1e-4f);
	// Terrain relief puts ground BELOW the reference radius, so a density over 1 is
	// reachable. It must not buy an Isp better than sea level.
	CHECK_NEAR_F("a density above 1 clamps to sea level", engineIsp(eng, 4.0f),
	             250.0f, 1e-4f);
	CHECK_NEAR_F("a negative density clamps to vacuum", engineIsp(eng, -1.0f),
	             285.0f, 1e-4f);

	// ---- mass flow: 120000 / (285 * 9.80665) = 42.9354 kg/s ----------------------------
	// The constant of the whole model. It does NOT change with altitude, and if it ever
	// does then thrust and fuel burn have stopped being the same physical quantity.
	CHECK_NEAR_F("mass flow at full throttle is 42.935 kg/s",
	             engineMassFlowMax(eng), 42.9354f, 1e-3f);

	// ---- thrust ------------------------------------------------------------------------
	// Vacuum, full throttle: the quoted figure, exactly.
	CHECK_NEAR_F("full throttle in vacuum is the quoted 120 kN",
	             engineThrust(eng, 1.0f, 0.0f), 120000.0f, 1.0f);
	// Sea level: 120000 * 250 / 285 = 105,263.16 N. This is the number that decides whether
	// the rocket leaves the pad at all.
	CHECK_NEAR_F("full throttle at sea level is 105.26 kN",
	             engineThrust(eng, 1.0f, 1.0f), 105263.16f, 1.0f);
	CHECK_NEAR_F("half throttle is half the thrust",
	             engineThrust(eng, 0.5f, 1.0f), 105263.16f * 0.5f, 1.0f);
	CHECK_NEAR_F("zero throttle is zero thrust", engineThrust(eng, 0.0f, 0.0f), 0.0f, 0.0f);
	CHECK_NEAR_F("throttle above 1 is clamped", engineThrust(eng, 3.0f, 0.0f),
	             120000.0f, 1.0f);
	CHECK_NEAR_F("a negative throttle is clamped", engineThrust(eng, -2.0f, 0.0f),
	             0.0f, 0.0f);

	// ---- the craft ---------------------------------------------------------------------
	craftInit(&s_ship, &s_table);
	CHECK_EQ_INT("the engine is the root", craftSetRoot(&s_ship, "engine_small"), 0);
	CHECK_EQ_INT("the tank goes on top",
	             craftAttach(&s_ship, "tank_small", 0, "top", "bottom"), 1);

	craftFuelInit(&s_fuel, &s_ship);
	CHECK_EQ_INT("fuel state covers every slot", s_fuel.count, s_ship.count);
	CHECK_NEAR_F("the tanks start full at 3600 kg", craftFuelRemaining(&s_fuel),
	             3600.0f, 1e-3f);
	CHECK_NEAR_F("capacity is 3600 kg", craftFuelCapacity(&s_ship), 3600.0f, 1e-3f);
	CHECK_NEAR_F("a full craft reads 1.0", craftFuelFraction(&s_fuel, &s_ship), 1.0f, 1e-6f);
	CHECK_TRUE("a full craft has fuel", craftHasFuel(&s_fuel));

	// The two ends have to meet sim/craft.h's numbers exactly, or "mass falls as fuel
	// burns" has silently become "mass is a different quantity now".
	CHECK_NEAR_F("full, the craft masses what craft.h says it wet-masses",
	             craftMassNow(&s_ship, &s_fuel), craftWetMass(&s_ship), 1e-3f);
	CHECK_NEAR_F("the engine carries no propellant",
	             craftPartMassNow(&s_ship, &s_fuel, 0), 300.0f, 1e-3f);
	CHECK_NEAR_F("the full tank masses 4000 kg",
	             craftPartMassNow(&s_ship, &s_fuel, 1), 4000.0f, 1e-3f);
	CHECK_NEAR_F("an out-of-range slot has no mass",
	             craftPartMassNow(&s_ship, &s_fuel, 9), 0.0f, 0.0f);

	// Density is what Box2D is handed. Full tank: 4000 kg over an 8 m^2 hull = 500.
	CHECK_NEAR_F("the full tank's density is 500 kg/m^2",
	             craftFuelDensity(&s_ship, &s_fuel, 1), 500.0f, 1e-3f);
	CHECK_NEAR_F("a full craft's density matches craft.h's static one",
	             craftFuelDensity(&s_ship, &s_fuel, 1), craftPartDensity(&s_ship, 1), 1e-3f);

	// ---- craft totals -------------------------------------------------------------------
	CHECK_NEAR_F("the craft's sea-level thrust is the engine's",
	             craftThrust(&s_ship, &s_fuel, 1.0f, 1.0f), 105263.16f, 1.0f);
	CHECK_NEAR_F("the craft's demand is the engine's mass flow",
	             craftMassFlow(&s_ship, 1.0f), 42.9354f, 1e-3f);
	CHECK_NEAR_F("half throttle halves the demand",
	             craftMassFlow(&s_ship, 0.5f), 42.9354f * 0.5f, 1e-3f);

	// Thrust-to-weight on the pad: 105263 / (4300 * 9.81) = 2.495. Under 1.0 and the rocket
	// simply does not move, which would read as a broken physics step rather than as a
	// rocket that is too heavy.
	{
		const float twr = craftThrust(&s_ship, &s_fuel, 1.0f, 1.0f) / (4300.0f * 9.81f);
		CHECK_NEAR_F("thrust-to-weight on the pad is 2.49", twr, 2.4953f, 1e-3f);
		CHECK_TRUE("which is above 1, so it can leave the pad", twr > 1.0f);
	}

	// ---- burning ------------------------------------------------------------------------
	{
		const float got = craftFuelBurn(&s_fuel, &s_ship, 100.0f);
		CHECK_NEAR_F("burning 100 kg removes 100 kg", got, 100.0f, 1e-3f);
		CHECK_NEAR_F("3500 kg is left", craftFuelRemaining(&s_fuel), 3500.0f, 1e-2f);
		CHECK_NEAR_F("the craft is 100 kg lighter", craftMassNow(&s_ship, &s_fuel),
		             4200.0f, 1e-2f);
		// 3900 kg over 8 m^2.
		CHECK_NEAR_F("and the tank's density fell with it",
		             craftFuelDensity(&s_ship, &s_fuel, 1), 487.5f, 1e-2f);
		CHECK_NEAR_F("the engine's density did not move",
		             craftFuelDensity(&s_ship, &s_fuel, 0), 300.0f / 2.55f, 1e-3f);

		CHECK_NEAR_F("burning nothing removes nothing",
		             craftFuelBurn(&s_fuel, &s_ship, 0.0f), 0.0f, 0.0f);
		CHECK_NEAR_F("a negative burn removes nothing",
		             craftFuelBurn(&s_fuel, &s_ship, -50.0f), 0.0f, 0.0f);
		CHECK_NEAR_F("and none of that changed the tanks", craftFuelRemaining(&s_fuel),
		             3500.0f, 1e-2f);
	}

	// Running dry mid-step. The RETURNED figure is what matters: the caller scales its
	// thrust by it, and without that a rocket gets a full step of thrust out of propellant
	// that was not there.
	{
		const float got = craftFuelBurn(&s_fuel, &s_ship, 999999.0f);
		CHECK_NEAR_F("asking for more than is left returns only what was left",
		             got, 3500.0f, 1e-2f);
		CHECK_NEAR_F("the tanks are dry", craftFuelRemaining(&s_fuel), 0.0f, 1e-4f);
		CHECK_TRUE("a dry craft has no fuel", !craftHasFuel(&s_fuel));
		CHECK_NEAR_F("a dry craft reads 0.0", craftFuelFraction(&s_fuel, &s_ship),
		             0.0f, 1e-6f);

		// The other end of the identity: dry mass, exactly craft.h's figure.
		CHECK_NEAR_F("dry, the craft masses what craft.h says it dry-masses",
		             craftMassNow(&s_ship, &s_fuel), craftDryMass(&s_ship), 1e-2f);
		CHECK_NEAR_F("the empty tank is 400 kg over 8 m^2",
		             craftFuelDensity(&s_ship, &s_fuel, 1), 50.0f, 1e-3f);

		// An engine with nothing to burn makes nothing. Checked at the CRAFT level because
		// that is where the tanks are known — engineThrust alone cannot know.
		CHECK_NEAR_F("a dry craft makes no thrust",
		             craftThrust(&s_ship, &s_fuel, 1.0f, 0.0f), 0.0f, 0.0f);
		CHECK_NEAR_F("burning a dry craft removes nothing",
		             craftFuelBurn(&s_fuel, &s_ship, 10.0f), 0.0f, 0.0f);
	}

	// ---- NaN burn request defence (P24, wave 7) ------------------------------------------
	// `kg <= 0.0f` is false for a NaN kg, so the old guard let it straight through to
	// `frac = kg / total`, which came out NaN, and the per-tank loop then wrote NaN into
	// EVERY tank in the group. Refilled fresh here so the dry tanks left by the block above
	// cannot mask a poisoned tank as "already zero".
	{
		craftFuelInit(&s_fuel, &s_ship);
		const float before_total = craftFuelRemaining(&s_fuel);
		const float before_tank0 = s_fuel.remaining[0];
		const float before_tank1 = s_fuel.remaining[1];

		const float got = craftFuelBurn(&s_fuel, &s_ship, NAN);
		CHECK_NEAR_F("a NaN burn request returns zero", got, 0.0f, 0.0f);
		CHECK_TRUE("...and leaves the engine's tank bit-for-bit untouched",
		           s_fuel.remaining[0] == before_tank0);
		CHECK_TRUE("...and the fuel tank's too",
		           s_fuel.remaining[1] == before_tank1);
		CHECK_TRUE("...neither of which is now NaN",
		           !isnan(s_fuel.remaining[0]) && !isnan(s_fuel.remaining[1]));
		CHECK_NEAR_F("...and total remaining fuel is unchanged",
		             craftFuelRemaining(&s_fuel), before_total, 0.0f);

		// Positive control: an ordinary burn right after still drains exactly what it asks
		// for. Without this a guard broad enough to reject every request would pass the
		// checks above for the wrong reason.
		const float got2 = craftFuelBurn(&s_fuel, &s_ship, 200.0f);
		CHECK_NEAR_F("an ordinary burn afterwards still removes exactly 200 kg",
		             got2, 200.0f, 1e-3f);
		CHECK_NEAR_F("...leaving 3400 kg", craftFuelRemaining(&s_fuel), 3400.0f, 1e-2f);
	}

	// ---- NaN throttle defence (P24, wave 7) ----------------------------------------------
	// Neither craftGroupMassFlow's own `< 0 / > 1` pair nor engine.c's identical clamp01 stop
	// a NaN throttle — every comparison against NaN is false — so both used to let it
	// straight through to the multiply that produces the mass flow or thrust figure.
	{
		// Fresh, full, valid tanks of its own — not the tanks the NaN-burn test above just
		// exercised. Without this, craftThrust's own craftGroupHasFuel check would see a
		// NaN sum from an already-poisoned tank, return false, and short-circuit BEFORE the
		// clamp this test exists to exercise — a pass for the wrong reason.
		CraftFuel fresh_fuel;
		craftFuelInit(&fresh_fuel, &s_ship);

		CHECK_NEAR_F("a NaN throttle gives zero mass flow, not NaN",
		             craftMassFlow(&s_ship, NAN), 0.0f, 0.0f);
		CHECK_NEAR_F("a NaN throttle gives zero engine thrust, not NaN",
		             engineThrust(eng, NAN, 1.0f), 0.0f, 0.0f);
		CHECK_NEAR_F("a NaN throttle gives zero craft thrust, not NaN",
		             craftThrust(&s_ship, &fresh_fuel, NAN, 1.0f), 0.0f, 0.0f);

		// Positive control: an ordinary throttle right next to it still gives the real
		// figures, so the guards above are not just refusing everything.
		CHECK_NEAR_F("...while an ordinary mass flow is still the real 42.935 kg/s",
		             craftMassFlow(&s_ship, 1.0f), 42.9354f, 1e-3f);
		CHECK_NEAR_F("...and an ordinary engine thrust is still the real 120 kN",
		             engineThrust(eng, 1.0f, 0.0f), 120000.0f, 1.0f);
		CHECK_NEAR_F("...and an ordinary craft thrust with fresh tanks is the real 105.26 kN",
		             craftThrust(&s_ship, &fresh_fuel, 1.0f, 1.0f), 105263.16f, 1.0f);
	}

	// ---- burn time, integrated the way the game will --------------------------------------
	// 3600 kg at 42.9354 kg/s is 83.85 s. Stepped at 1/60 s so the loop is the real one,
	// not a division dressed up as a test.
	{
		craftFuelInit(&s_fuel, &s_ship);
		const float dt = 1.0f / 60.0f;
		float t = 0.0f;
		int   steps = 0;
		while (craftHasFuel(&s_fuel) && steps < 20000) {
			craftFuelBurn(&s_fuel, &s_ship, craftMassFlow(&s_ship, 1.0f) * dt);
			t += dt;
			steps++;
		}
		CHECK_TRUE("the burn terminates", steps < 20000);
		CHECK_NEAR_F("full throttle empties the tank in 83.85 s", t, 83.848f, 0.05f);
	}
}
