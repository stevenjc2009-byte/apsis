// APSIS — Phase 4.3. Craft assembly and mass properties.
//
// Everything here is arithmetic that is invisible until it is wrong, and then is wrong in
// a way that looks like a physics bug: a centre of mass a few centimetres off makes a
// rocket that slowly leans, which reads as "the engine gimbal is broken" rather than as
// "the tank was attached in the wrong place". So the numbers are checked against
// hand-computed values from data/parts.txt, not against whatever the code produces.
//
// The shipping part file is parsed with the shipping parser, exactly as tests/test_part.c
// and tests/test_atlas_uv.c do. Nothing here invents a part.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/craft.h"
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
static Craft     s_craft;

void test_craft(void);

void test_craft(void)
{
	printf("\n-- craft assembly and mass (4.3) --\n");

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

	// ---- hull area, checked against shapes whose area is known by inspection ---------
	// craftPartDensity divides by this, so a wrong area is a wrong mass is a wrong
	// acceleration — and it would be wrong by a plausible-looking factor, not by an
	// obvious one.
	{
		const vec2 unit[4] = { {-0.5f,-0.5f}, {0.5f,-0.5f}, {0.5f,0.5f}, {-0.5f,0.5f} };
		CHECK_NEAR_F("hull area of a 1x1 square is 1", craftHullArea(unit, 4), 1.0f, 1e-6f);

		const vec2 tri[3] = { {0.0f,0.0f}, {2.0f,0.0f}, {0.0f,3.0f} };
		CHECK_NEAR_F("hull area of a 2x3 right triangle is 3",
		             craftHullArea(tri, 3), 3.0f, 1e-6f);

		CHECK_NEAR_F("hull area of a degenerate polygon is 0", craftHullArea(tri, 2),
		             0.0f, 0.0f);

		// The tank's hull is the full 2.0 x 4.0 m rectangle: area 8.
		const Part *tank = partFind(&s_table, "tank_small");
		CHECK_TRUE("tank_small is in the table", tank != NULL);
		if (tank)
			CHECK_NEAR_F("tank_small's hull area is 8 m^2",
			             craftHullArea(tank->hull, tank->hull_count), 8.0f, 1e-5f);

		// The engine is a trapezoid: 2.0 wide at the bottom, 1.4 at the top, 1.5 tall.
		// Area = (2.0 + 1.4) / 2 * 1.5 = 2.55.
		const Part *eng = partFind(&s_table, "engine_small");
		CHECK_TRUE("engine_small is in the table", eng != NULL);
		if (eng)
			CHECK_NEAR_F("engine_small's hull area is 2.55 m^2",
			             craftHullArea(eng->hull, eng->hull_count), 2.55f, 1e-5f);
	}

	// ---- an empty craft answers sensibly rather than dividing by zero ----------------
	craftInit(&s_craft, &s_table);
	CHECK_EQ_INT("a fresh craft has no parts", s_craft.count, 0);
	CHECK_NEAR_F("an empty craft has no mass", craftWetMass(&s_craft), 0.0f, 0.0f);
	CHECK_NEAR_F("an empty craft's centre of mass is the origin (x)",
	             craftCentreOfMass(&s_craft).x, 0.0f, 0.0f);
	CHECK_NEAR_F("an empty craft's centre of mass is the origin (y)",
	             craftCentreOfMass(&s_craft).y, 0.0f, 0.0f);
	CHECK_NEAR_F("an empty craft has no radius", craftRadius(&s_craft), 0.0f, 0.0f);
	CHECK_EQ_INT("attaching to an empty craft fails",
	             craftAttach(&s_craft, "tank_small", 0, "bottom", "top"), -1);

	// ---- the root defines craft space -----------------------------------------------
	const int engine = craftSetRoot(&s_craft, "engine_small");
	CHECK_EQ_INT("the engine becomes slot 0", engine, 0);
	CHECK_NEAR_F("the root sits at the craft origin (x)", s_craft.part[0].offset.x,
	             0.0f, 0.0f);
	CHECK_NEAR_F("the root sits at the craft origin (y)", s_craft.part[0].offset.y,
	             0.0f, 0.0f);
	CHECK_EQ_INT("a second root is refused", craftSetRoot(&s_craft, "tank_small"), -1);
	CHECK_EQ_INT("an unknown part cannot be a root",
	             craftSetRoot(&s_craft, "nonexistent"), -1);

	// ---- attaching derives the offset, and derives it correctly ---------------------
	// The engine's `top` node is at (0, +0.75) in its own frame, so at (0, +0.75) in
	// craft space. The tank's `bottom` node is at (0, -2.0) in its own frame. For those
	// two points to coincide the tank's CENTRE must be at (0, 0.75) - (0, -2.0)
	// = (0, +2.75). Typed here as the hand-computed answer, not as the formula.
	const int tank = craftAttach(&s_craft, "tank_small", engine, "top", "bottom");
	CHECK_EQ_INT("the tank becomes slot 1", tank, 1);
	CHECK_EQ_INT("the craft now has two parts", s_craft.count, 2);
	CHECK_NEAR_F("the tank's centre is on the craft axis", s_craft.part[1].offset.x,
	             0.0f, 1e-6f);
	CHECK_NEAR_F("the tank's centre is 2.75 m up", s_craft.part[1].offset.y,
	             2.75f, 1e-6f);

	// And the point of doing it by nodes at all: the two parts TOUCH. The engine's top
	// edge is at +0.75 and the tank's bottom edge is at 2.75 - 2.0 = 0.75.
	CHECK_NEAR_F("the parts meet with no gap and no overlap",
	             s_craft.part[1].offset.y - 2.0f, 0.75f, 1e-6f);

	// ---- attachment failures place nothing ------------------------------------------
	{
		const int before = s_craft.count;
		CHECK_EQ_INT("attaching an unknown part fails",
		             craftAttach(&s_craft, "nope", 0, "top", "bottom"), -1);
		CHECK_EQ_INT("attaching to an unknown host node fails",
		             craftAttach(&s_craft, "tank_small", 0, "side", "bottom"), -1);
		CHECK_EQ_INT("attaching by an unknown node of my own fails",
		             craftAttach(&s_craft, "tank_small", 0, "top", "side"), -1);
		CHECK_EQ_INT("attaching to a slot that does not exist fails",
		             craftAttach(&s_craft, "tank_small", 7, "top", "bottom"), -1);
		CHECK_EQ_INT("attaching to a negative slot fails",
		             craftAttach(&s_craft, "tank_small", -1, "top", "bottom"), -1);
		CHECK_EQ_INT("no failed attachment added a part", s_craft.count, before);
	}

	// ---- mass, hand-computed from data/parts.txt ------------------------------------
	// engine_small: 300 kg dry, no fuel.  tank_small: 400 kg dry + 3600 kg fuel.
	CHECK_NEAR_F("dry mass is 700 kg", craftDryMass(&s_craft), 700.0f, 1e-3f);
	CHECK_NEAR_F("wet mass is 4300 kg", craftWetMass(&s_craft), 4300.0f, 1e-3f);

	// Centre of mass: (300 * 0.0 + 4000 * 2.75) / 4300 = 11000 / 4300 = 2.558139...
	// It sits well up inside the tank, which is exactly why a rocket is unstable in
	// atmosphere and why this number has to be right rather than approximately right.
	{
		const vec2 com = craftCentreOfMass(&s_craft);
		CHECK_NEAR_F("centre of mass is on the axis", com.x, 0.0f, 1e-6f);
		CHECK_NEAR_F("centre of mass is 2.5581 m up", com.y, 11000.0f / 4300.0f, 1e-4f);
	}

	// ---- density is what Box2D is handed, so it must reproduce the part's mass -------
	// This is the assertion that makes craftbody.c's "let Box2D compute the mass"
	// decision safe: density * area must come back out as the part's own wet mass.
	{
		int agree = 0;
		for (int i = 0; i < s_craft.count; i++) {
			const Part *p = &s_table.part[s_craft.part[i].part];
			const float d = craftPartDensity(&s_craft, i);
			const float m = d * craftHullArea(p->hull, p->hull_count);
			if (fabsf(m - partWetMass(p)) <= 1e-2f)
				agree++;
			else
				printf("      part '%s': density %.4f x area %.4f = %.4f kg, "
				       "but the part is %.4f kg\n", p->id, (double)d,
				       (double)craftHullArea(p->hull, p->hull_count), (double)m,
				       (double)partWetMass(p));
		}
		CHECK_EQ_INT("density x hull area reproduces every part's wet mass",
		             agree, s_craft.count);

		CHECK_NEAR_F("an out-of-range slot has no density",
		             craftPartDensity(&s_craft, 9), 0.0f, 0.0f);
		CHECK_NEAR_F("a negative slot has no density",
		             craftPartDensity(&s_craft, -1), 0.0f, 0.0f);
	}

	// ---- bounding radius ------------------------------------------------------------
	// The furthest hull vertex from the craft origin is a top corner of the tank, at
	// (+/-1.0, 2.75 + 2.0 = 4.75). sqrt(1 + 22.5625) = sqrt(23.5625) = 4.85411...
	CHECK_NEAR_F("craft radius reaches the tank's far corner",
	             craftRadius(&s_craft), sqrtf(23.5625f), 1e-4f);
	CHECK_TRUE("craft radius is at least the distance to the furthest part centre",
	           craftRadius(&s_craft) >= 2.75f);

	// ---- bounds, which are what put the rocket ON the pad rather than in it -----------
	// The engine is the root, so craft space is centred on the ENGINE'S CENTRE and the
	// engine's hull reaches 0.75 m below it. lo.y is therefore -0.75, and that number is
	// exactly how far the craft origin has to be lifted above the ground.
	// The stack's top is the tank's top corner at 2.75 + 2.0 = 4.75, and the widest thing
	// is the tank at +/-1.0 (the engine's hull is 1.0 at its base too, so x is +/-1.0).
	{
		vec2 lo, hi;
		craftBounds(&s_craft, &lo, &hi);
		CHECK_NEAR_F("the craft reaches 0.75 m below its origin", lo.y, -0.75f, 1e-6f);
		CHECK_NEAR_F("the craft reaches 4.75 m above its origin", hi.y, 4.75f, 1e-6f);
		CHECK_NEAR_F("the craft is 1.0 m wide to the left", lo.x, -1.0f, 1e-6f);
		CHECK_NEAR_F("the craft is 1.0 m wide to the right", hi.x, 1.0f, 1e-6f);
		CHECK_TRUE("the bounding radius encloses the bounds",
		           craftRadius(&s_craft) >= hi.y);

		Craft empty;
		craftInit(&empty, &s_table);
		craftBounds(&empty, &lo, &hi);
		CHECK_NEAR_F("an empty craft's bounds collapse to the origin (lo.y)", lo.y, 0.0f, 0.0f);
		CHECK_NEAR_F("an empty craft's bounds collapse to the origin (hi.y)", hi.y, 0.0f, 0.0f);
	}

	// ---- the table is borrowed, and the craft must not have copied it ---------------
	CHECK_TRUE("the craft points at the table it was built from",
	           s_craft.table == &s_table);
}
