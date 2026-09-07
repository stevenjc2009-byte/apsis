// APSIS — Phase 5.1. Welded groups: the attachment graph, and the mass properties of the
// rigid body a group compiles to.
//
// Every expected number is worked out by hand from data/parts.txt and written into the
// comments beside the assertion, so a failure says which number moved rather than only
// that two computations disagree.
//
// The moment of inertia is the reason this file exists. Mass and centre of mass have been
// checked since 4.3 and both are visible in the craft's behaviour within a second of
// launch. Inertia is invisible standing still, wrong by a factor rather than by a
// percentage when it is wrong at all, and it is what turns a gimbal deflection into a
// rotation rate — so it gets checked against arithmetic, not against a second run.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/craft.h"
#include "sim/fuel.h"
#include "sim/part.h"
#include "sim/weld.h"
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
static Craft     s_craft;
static Weld      s_whole;   // the 80-part stack before it is cut, for the split-vs-whole compare

void test_weld(void);

void test_weld(void)
{
	printf("\n-- welded groups (5.1) --\n");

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

	// ---- the polygon integrals, on shapes whose answers are known ----------------------
	{
		const vec2 unit[4] = { {-0.5f,-0.5f}, {0.5f,-0.5f}, {0.5f,0.5f}, {-0.5f,0.5f} };
		CHECK_NEAR_F("area of a 1x1 square is 1", weldArea(unit, 4), 1.0f, 1e-6f);
		CHECK_NEAR_F("its centroid x is 0", weldCentroid(unit, 4).x, 0.0f, 1e-6f);
		CHECK_NEAR_F("its centroid y is 0", weldCentroid(unit, 4).y, 0.0f, 1e-6f);
		// J = (w h^3 + h w^3) / 12 = (1 + 1) / 12 = 1/6.
		CHECK_NEAR_F("its second moment about the centre is 1/6",
		             weldSecondMoment(unit, 4), 1.0f / 6.0f, 1e-6f);

		// The same square, moved two metres out. Parallel axis: J' = J + A d^2 = 1/6 + 4.
		const vec2 moved[4] = { {1.5f,-0.5f}, {2.5f,-0.5f}, {2.5f,0.5f}, {1.5f,0.5f} };
		CHECK_NEAR_F("moving it does not change its area", weldArea(moved, 4), 1.0f, 1e-6f);
		CHECK_NEAR_F("its centroid moves with it", weldCentroid(moved, 4).x, 2.0f, 1e-6f);
		CHECK_NEAR_F("and the second moment picks up A d^2",
		             weldSecondMoment(moved, 4), 1.0f / 6.0f + 4.0f, 1e-5f);

		// tank_small's hull: 2 x 4 centred on the part. J = (2*64 + 4*8)/12 = 13.3333.
		const vec2 tank[4] = { {-1.0f,-2.0f}, {1.0f,-2.0f}, {1.0f,2.0f}, {-1.0f,2.0f} };
		CHECK_NEAR_F("tank hull area is 8", weldArea(tank, 4), 8.0f, 1e-5f);
		CHECK_NEAR_F("tank second moment is 160/12",
		             weldSecondMoment(tank, 4), 160.0f / 12.0f, 1e-4f);

		// engine_small's hull: a trapezoid 2.0 wide at the base, 1.4 at the top, 1.5 tall.
		// Area = (2.0 + 1.4)/2 * 1.5 = 2.55. Centroid, measured up from the base:
		// h(2b+a)/(3(a+b)) = 1.5 * 4.8 / 10.2 = 0.705882, i.e. 0.044118 BELOW the part
		// centre — which is the 4.4 cm craftbody.h's note explains the 3 mm com gap with.
		const vec2 eng[4] = { {-1.0f,-0.75f}, {1.0f,-0.75f}, {0.7f,0.75f}, {-0.7f,0.75f} };
		CHECK_NEAR_F("engine hull area is 2.55", weldArea(eng, 4), 2.55f, 1e-5f);
		CHECK_NEAR_F("its centroid sits 0.0441 m below the part centre",
		             weldCentroid(eng, 4).y, -0.0441176f, 1e-5f);
		CHECK_NEAR_F("its centroid x is on the axis", weldCentroid(eng, 4).x, 0.0f, 1e-6f);
		// Sum over the four edges of cross(a,b) * (|a|^2 + a.b + |b|^2), over 12:
		// (4.03125 + 3.509437 + 2.286375 + 3.509437) / 12 = 1.111375.
		CHECK_NEAR_F("its second moment about the part centre is 1.111375",
		             weldSecondMoment(eng, 4), 1.111375f, 1e-5f);

		// A degenerate hull must not produce a NaN or a divide by zero.
		const vec2 line[2] = { {0.0f,0.0f}, {1.0f,0.0f} };
		CHECK_NEAR_F("a two-point hull has no area", weldArea(line, 2), 0.0f, 1e-9f);
		CHECK_NEAR_F("...and no second moment", weldSecondMoment(line, 2), 0.0f, 1e-9f);
		CHECK_NEAR_F("...and its centroid is the origin", weldCentroid(line, 2).y, 0.0f, 1e-9f);

		// P24, wave 7: a NaN vertex must not produce a NaN centroid either. `area2 == 0.0f`
		// is false for a NaN area2 (cross() of a NaN coordinate is NaN), so the old guard let
		// it through to `sum / (3.0f * area2)`. This can NOT use `!(area2 > 0.0f)` like the
		// wave's other guards — a clockwise polygon has a legitimately negative area2 — so it
		// stays a plain `== 0.0f`, with `|| !isfinite(area2)` added beside it.
		const vec2 nan_hull[4] = { {(float)NAN,-0.5f}, {0.5f,-0.5f}, {0.5f,0.5f}, {-0.5f,0.5f} };
		const vec2 c = weldCentroid(nan_hull, 4);
		CHECK_TRUE("a NaN hull vertex gives a finite centroid, not a NaN one",
		           isfinite(c.x) && isfinite(c.y));
	}

	// ---- the pad craft, welded ---------------------------------------------------------
	// The rocket world.c actually flies: engine_small as root, tank_small on its top node.
	// tank offset = engine top (0, 0.75) - tank bottom (0, -2.0) = (0, 2.75).
	{
		craftInit(&s_craft, &s_table);
		CHECK_EQ_INT("engine_small is the root", craftSetRoot(&s_craft, "engine_small"), 0);
		CHECK_EQ_INT("tank_small goes on its top",
		             craftAttach(&s_craft, "tank_small", 0, "top", "bottom"), 1);

		CHECK_EQ_INT("the root has no parent", s_craft.part[0].parent, -1);
		CHECK_EQ_INT("the tank's parent is the engine", s_craft.part[1].parent, 0);
		CHECK_EQ_INT("both are in the root group", craftGroupCount(&s_craft, CRAFT_GROUP_ROOT), 2);
		CHECK_TRUE("and that group is connected", craftGroupConnected(&s_craft, CRAFT_GROUP_ROOT));
		CHECK_EQ_INT("whose root is slot 0", craftGroupRoot(&s_craft, CRAFT_GROUP_ROOT), 0);

		const Weld w = weldGroup(&s_craft, NULL, CRAFT_GROUP_ROOT);

		CHECK_EQ_INT("the weld covers both parts", w.parts, 2);
		// 300 kg engine + 4000 kg wet tank.
		CHECK_NEAR_F("welded mass is 4300 kg", w.mass, 4300.0f, 0.01f);
		CHECK_NEAR_F("welded com is on the axis", w.com.x, 0.0f, 1e-5f);
		// (300 * -0.0441176 + 4000 * 2.75) / 4300 = 10986.7647 / 4300 = 2.5550615.
		// NOT 2.5581, which is what you get placing each part's mass at its part CENTRE —
		// that 3 mm difference is the whole point of integrating the hulls, and it is the
		// gap craftbody.h documents between the analytic and the Box2D figures at 4.3.
		CHECK_NEAR_F("welded com is 2.5551 m, the HULL-integrated one",
		             w.com.y, 2.5550615f, 1e-3f);
		CHECK_TRUE("...which is below the part-centre answer",
		           w.com.y < craftCentreOfMass(&s_craft).y);

		// I about the craft origin: engine 117.647 * 1.111375 = 130.750, tank
		// 500 * (13.3333 + 8 * 2.75^2) = 500 * 73.8333 = 36916.667. Sum 37047.417.
		// Parallel axis to the com: 37047.417 - 4300 * 2.5550615^2 = 37047.417 - 28071.86.
		CHECK_NEAR_F("welded moment of inertia is 8975.6 kg m^2", w.inertia, 8975.56f, 2.0f);

		// A sanity bound that would catch an inertia wrong by a factor rather than by a
		// percent: a 4300 kg body 5.5 m long cannot have less inertia than the same mass
		// as a point at its own com, nor more than as two point masses at its ends.
		CHECK_TRUE("inertia is positive", w.inertia > 0.0f);
		CHECK_TRUE("inertia is smaller than the whole mass at the tank's far end",
		           w.inertia < 4300.0f * 4.75f * 4.75f);
	}

	// ---- fuel changes the weld, and in the right direction ------------------------------
	// The tank is above the engine, so burning its propellant must bring the centre of mass
	// DOWN and make the craft easier to rotate. A weld that ignored the fuel state would
	// pass every assertion above and be wrong for the whole of every flight.
	{
		CraftFuel f;
		craftFuelInit(&f, &s_craft);
		const Weld full = weldGroup(&s_craft, &f, CRAFT_GROUP_ROOT);
		CHECK_NEAR_F("a full weld matches the no-fuel-argument weld",
		             full.mass, weldGroup(&s_craft, NULL, CRAFT_GROUP_ROOT).mass, 0.01f);

		craftFuelBurn(&f, &s_craft, 3600.0f);   // every kilogram of it
		const Weld dry = weldGroup(&s_craft, &f, CRAFT_GROUP_ROOT);

		CHECK_NEAR_F("a dry weld weighs the dry mass", dry.mass, 700.0f, 0.01f);
		CHECK_TRUE("burning the tank lowers the centre of mass", dry.com.y < full.com.y);
		CHECK_TRUE("...and lowers the moment of inertia", dry.inertia < full.inertia);
		// 400 kg tank at 2.75 and 300 kg engine at -0.0441:
		// (400*2.75 + 300*-0.0441176) / 700 = (1100 - 13.235) / 700 = 1.55252.
		CHECK_NEAR_F("the dry com is 1.5525 m", dry.com.y, 1.55252f, 1e-3f);
	}

	// ---- P24, wave 7: a poisoned part must not poison the WHOLE group's mass properties ----
	//
	// The pad craft (engine_small + tank_small) is still set up from the section above.
	// Three independent NaN sources are exercised here, one per function, because each of
	// weldCacheBuild/weldCached/weldGroup accumulates mass properties with its own guard and
	// a fix to one does not imply the others were fixed too.
	{
		// weldCacheBuild: a NaN part OFFSET makes that part's hull NaN, which makes its area
		// NaN. `area <= 0.0f` is false for NaN, so the old code did not skip it — it stored
		// `1.0f / NaN` in wc->inv_area, poisoning the CACHE rather than one frame's answer.
		const float saved_x = s_craft.part[1].offset.x;
		s_craft.part[1].offset.x = (float)NAN;

		WeldCache wc;
		weldCacheBuild(&wc, &s_craft, CRAFT_GROUP_ROOT);
		CHECK_EQ_INT("a NaN part offset is left OUT of the weld cache, not cached as NaN",
		             wc.n, 1);
		for (int i = 0; i < wc.n; i++)
			CHECK_TRUE("every cached entry that DOES survive is finite",
			           isfinite(wc.inv_area[i]) && isfinite(wc.area[i]) &&
			           isfinite(wc.cent[i].x) && isfinite(wc.cent[i].y) &&
			           isfinite(wc.second[i]));

		s_craft.part[1].offset.x = saved_x;   // restore before the sections below reuse s_craft
	}
	{
		// weldCached: a NaN FUEL LEVEL, which changes every physics step rather than being
		// fixed part data like the offset above. `m <= 0.0f` was false for NaN, so a NaN
		// tank leaked into w.mass, w.com AND w.inertia — not just the field the guard names.
		WeldCache wc;
		weldCacheBuild(&wc, &s_craft, CRAFT_GROUP_ROOT);

		CraftFuel f;
		craftFuelInit(&f, &s_craft);
		f.remaining[1] = (float)NAN;   // the tank's propellant

		const Weld w = weldCached(&wc, &s_craft, &f);
		CHECK_TRUE("a NaN fuel level leaves weldCached's mass finite",
		           isfinite(w.mass));
		CHECK_TRUE("...and its centre of mass finite",
		           isfinite(w.com.x) && isfinite(w.com.y));
		CHECK_TRUE("...and its moment of inertia finite",
		           isfinite(w.inertia));
		// The engine alone (300 kg, dry — engine_small carries no propellant) is what should
		// be left once the poisoned tank is filtered out, not zero and not the full 4300 kg.
		CHECK_NEAR_F("...and it is specifically the UNPOISONED part's own mass",
		             w.mass, 300.0f, 0.01f);
	}
	{
		// weldGroup: the same NaN fuel level, but reaching w.mass through craftFuelDensity —
		// mass over area — rather than through weldCached's cached per-slot mass. `rho <= 0.0f`
		// was false for a NaN rho, so weldGroup's OWN accumulation (not fuel.c's, which is not
		// this wave's file to fix) let it through into w.mass, w.com and w.inertia.
		CraftFuel f;
		craftFuelInit(&f, &s_craft);
		f.remaining[1] = (float)NAN;

		const Weld w = weldGroup(&s_craft, &f, CRAFT_GROUP_ROOT);
		CHECK_TRUE("a NaN fuel level leaves weldGroup's mass finite",
		           isfinite(w.mass));
		CHECK_TRUE("...and its centre of mass finite",
		           isfinite(w.com.x) && isfinite(w.com.y));
		CHECK_TRUE("...and its moment of inertia finite",
		           isfinite(w.inertia));
		CHECK_NEAR_F("...and it is specifically the UNPOISONED part's own mass",
		             w.mass, 300.0f, 0.01f);
	}

	// ---- an 80-part stack: the craft 5.1's performance target is stated against ---------
	{
		craftInit(&s_craft, &s_table);
		CHECK_EQ_INT("engine at the bottom of the tall stack",
		             craftSetRoot(&s_craft, "engine_small"), 0);
		bool built = true;
		for (int i = 1; i < 80; i++)
			built = built && craftAttach(&s_craft, "tank_small", i - 1,
			                             i == 1 ? "top" : "top", "bottom") == i;
		CHECK_TRUE("79 tanks stack onto it", built);
		CHECK_EQ_INT("that is 80 parts", s_craft.count, 80);
		CHECK_EQ_INT("all in one group", craftGroupCount(&s_craft, CRAFT_GROUP_ROOT), 80);
		CHECK_TRUE("and it is connected", craftGroupConnected(&s_craft, CRAFT_GROUP_ROOT));

		const Weld w = weldGroup(&s_craft, NULL, CRAFT_GROUP_ROOT);
		CHECK_EQ_INT("the weld covers all 80", w.parts, 80);
		// 300 + 79 * 4000.
		CHECK_NEAR_F("it weighs 316,300 kg", w.mass, 316300.0f, 1.0f);
		// The stack is 79 * 4 m of tank on a 1.5 m engine, so it is enormously harder to
		// rotate than the pad craft. The exact figure is not hand-computed here; what is
		// asserted is the ORDER, because an inertia that did not grow with the stack would
		// mean the parallel-axis term was being dropped — which is precisely the mistake
		// that makes a 300 m rocket spin like a pencil.
		CHECK_TRUE("its inertia dwarfs the two-part craft's", w.inertia > 1.0e8f);
		s_whole = w;
	}

	// ---- cutting a group in two ---------------------------------------------------------
	// This is the operation 5.2 performs; 5.1 provides it and proves it does not leave
	// islands behind. Slot 40 and everything above it becomes group 1.
	{
		const int moved = craftGroupAssignSubtree(&s_craft, 40, 1);
		CHECK_EQ_INT("slot 40 and everything above it moves", moved, 40);
		CHECK_EQ_INT("group 0 keeps the lower 40", craftGroupCount(&s_craft, CRAFT_GROUP_ROOT), 40);
		CHECK_EQ_INT("group 1 gets the upper 40", craftGroupCount(&s_craft, 1), 40);
		CHECK_TRUE("group 0 is still connected", craftGroupConnected(&s_craft, CRAFT_GROUP_ROOT));
		CHECK_TRUE("group 1 is connected too", craftGroupConnected(&s_craft, 1));
		CHECK_EQ_INT("group 1's root is the part that was cut", craftGroupRoot(&s_craft, 1), 40);

		// The two welds must add back up to the whole. Mass exactly; inertia NOT, and that
		// is not an error — splitting a body removes the parallel-axis term that tied the
		// two halves to a shared centre of mass, which is the physical fact that a
		// separated booster tumbles more easily than the stack it came from.
		const Weld lo = weldGroup(&s_craft, NULL, CRAFT_GROUP_ROOT);
		const Weld hi = weldGroup(&s_craft, NULL, 1);
		CHECK_NEAR_F("the two halves weigh the whole", lo.mass + hi.mass, 316300.0f, 1.0f);
		CHECK_EQ_INT("and cover every part between them", lo.parts + hi.parts, 80);
		// Both halves together are easier to rotate than the stack was, and by a long way:
		// each half now spins about its OWN centre instead of about a shared one 160 m
		// away, and it is that removed d^2 term — not the mass, which is unchanged — that
		// makes a separated booster tumble.
		CHECK_TRUE("both halves together are easier to rotate than the whole was",
		           lo.inertia + hi.inertia < s_whole.inertia);
		CHECK_TRUE("...but neither half is weightless nonsense",
		           lo.inertia > 0.0f && hi.inertia > 0.0f);

		// An island: move ONE part in the middle of group 1 back to group 0 without its
		// children. Group 0 now has two disconnected pieces sharing an id, which is the
		// exact failure craftGroupConnected exists to catch — Box2D would weld them into
		// one body across 160 m of empty space.
		s_craft.part[60].group = CRAFT_GROUP_ROOT;
		CHECK_TRUE("a stranded part makes its group disconnected",
		           !craftGroupConnected(&s_craft, CRAFT_GROUP_ROOT));
		CHECK_EQ_INT("...and gives it two roots, which is how it is detected",
		             craftGroupRoot(&s_craft, CRAFT_GROUP_ROOT), -1);
		CHECK_TRUE("the group it was taken from is also broken now",
		           !craftGroupConnected(&s_craft, 1));
	}
}
