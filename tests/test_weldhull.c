// APSIS — Phase 5.1. The group's single collision outline, and the cached mass properties.
//
// These are the two pieces of 5.1 that exist for SPEED, and both of them are the kind of
// optimisation that can be silently wrong: a hull that is a little too small lets a rocket
// sink into the ground at one corner, and a mass cache that drifts from the thing it caches
// gives a craft the right weight in the test and the wrong weight in the air.
//
// So the hull is checked for CONTAINMENT — every hull vertex of every part must be inside
// it — and the cache is checked against weldGroup, which is the uncached arithmetic the
// device already proved equal to Box2D's own (the 5.1 bench prints an I ratio of 1.0000).

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/craft.h"
#include "sim/fuel.h"
#include "sim/part.h"
#include "sim/weld.h"
#include "test.h"

static char *readWholeFile2(const char *path, size_t *out_len)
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
static CraftFuel s_fuel;
static WeldCache s_cache;

// Is `p` inside the convex CCW polygon `v`, allowing `slack` metres of tolerance? Every
// edge's outward side is tested; a point outside any edge is outside the polygon.
static bool insidePoly(const vec2 *v, int n, vec2 p, float slack)
{
	for (int i = 0; i < n; i++) {
		const vec2 a = v[i];
		const vec2 b = v[(i + 1) % n];
		const vec2 e = v2Sub(b, a);
		const float len = v2Len(e);
		if (len <= 0.0f)
			continue;
		// Cross product over the edge length is the signed DISTANCE from the edge, so the
		// slack is in metres rather than in metres-squared — a distinction that matters on a
		// 316 m craft, where an area tolerance would be a hundred times looser than intended.
		if (v2Cross(e, v2Sub(p, a)) / len < -slack)
			return false;
	}
	return true;
}

void test_weld_hull(void);

void test_weld_hull(void)
{
	printf("\n-- weld hull + mass cache (5.1) --\n");

	{
		size_t len = 0;
		char *text = readWholeFile2("data/parts.txt", &len);
		CHECK_TRUE("data/parts.txt is readable", text != NULL);
		if (!text)
			return;

		PartParseError err;
		const bool ok = partTableParse(&s_table, text, len, &err);
		CHECK_TRUE("data/parts.txt parses", ok);
		free(text);
		if (!ok)
			return;
	}

	// --- the pad craft: engine at the bottom, one tank on top --------------------------
	{
		craftInit(&s_craft, &s_table);
		CHECK_EQ_INT("the engine is the root", craftSetRoot(&s_craft, "engine_small"), 0);
		CHECK_EQ_INT("the tank goes on top",
		             craftAttach(&s_craft, "tank_small", 0, "top", "bottom"), 1);

		vec2 hull[WELD_HULL_MAX];
		const int n = weldHull(&s_craft, CRAFT_GROUP_ROOT, hull, WELD_HULL_MAX);

		// The engine is 2.0 wide and the tank is 2.0 wide, so the group's outline is a plain
		// rectangle: x from -1 to 1, y from -0.75 (the engine's base) to 4.75 (the tank's top,
		// at offset 2.75 plus its own half-height of 2). The diagonal half-planes touch its
		// four corners and contribute nothing, which is the whole reason the redundant-corner
		// test exists — without it this would come back as an octagon.
		CHECK_EQ_INT("a stack of rectangles is a rectangle, not an octagon", n, 4);

		float lo_x = 1.0e9f, hi_x = -1.0e9f, lo_y = 1.0e9f, hi_y = -1.0e9f;
		for (int i = 0; i < n; i++) {
			if (hull[i].x < lo_x) lo_x = hull[i].x;
			if (hull[i].x > hi_x) hi_x = hull[i].x;
			if (hull[i].y < lo_y) lo_y = hull[i].y;
			if (hull[i].y > hi_y) hi_y = hull[i].y;
		}
		CHECK_NEAR_F("it reaches the craft's left edge",   lo_x, -1.0f,  0.001f);
		CHECK_NEAR_F("it reaches the craft's right edge",  hi_x,  1.0f,  0.001f);
		CHECK_NEAR_F("its base is the engine's base",      lo_y, -0.75f, 0.001f);
		CHECK_NEAR_F("its top is the tank's top",          hi_y,  4.75f, 0.001f);

		// CCW, because Box2D's b2PolygonShape::Set assumes it and a clockwise polygon becomes
		// a shape with inverted normals — one that pushes a landing rocket INTO the ground.
		float area2 = 0.0f;
		for (int i = 0; i < n; i++)
			area2 += v2Cross(hull[i], hull[(i + 1) % n]);
		CHECK_TRUE("wound counter-clockwise", area2 > 0.0f);

		// Containment. This is the assertion that matters: nothing the craft is made of may
		// stick out of the shape the craft collides with.
		bool contains = true;
		for (int s = 0; s < s_craft.count; s++) {
			const Part *p = &s_table.part[s_craft.part[s].part];
			for (int k = 0; k < p->hull_count; k++) {
				const vec2 w = v2Add(s_craft.part[s].offset,
				                     v2Rot(p->hull[k], s_craft.part[s].rot));
				if (!insidePoly(hull, n, w, 0.001f))
					contains = false;
			}
		}
		CHECK_TRUE("every part vertex is inside the collision hull", contains);
	}

	// --- the cache agrees with the arithmetic it caches ---------------------------------
	{
		craftFuelInit(&s_fuel, &s_craft);
		weldCacheBuild(&s_cache, &s_craft, CRAFT_GROUP_ROOT);
		CHECK_EQ_INT("the cache holds both parts", s_cache.n, 2);

		const Weld direct = weldGroup(&s_craft, &s_fuel, CRAFT_GROUP_ROOT);
		const Weld cached = weldCached(&s_cache, &s_craft, &s_fuel);

		// 0.05 kg on 4300, 0.1 mm on the centre of mass, 0.1 kg m^2 on 8975: the two do the
		// same integrals in a different order, so they differ by float rounding and nothing
		// else. A tolerance any looser would hide a real drift.
		CHECK_NEAR_F("full tanks: same mass",    cached.mass,    direct.mass,    0.05f);
		CHECK_NEAR_F("full tanks: same com y",   cached.com.y,   direct.com.y,   0.0001f);
		CHECK_NEAR_F("full tanks: same inertia", cached.inertia, direct.inertia, 0.1f);

		// Drain 40% and ask again. This is the case the cache exists for and the one where a
		// stale entry would show: the mass falls, the centre of mass slides DOWN towards the
		// engine, and both have to keep matching.
		const float burned = craftFuelBurn(&s_fuel, &s_craft, 1440.0f);
		CHECK_NEAR_F("1440 kg of propellant leaves", burned, 1440.0f, 0.5f);

		const Weld d2 = weldGroup(&s_craft, &s_fuel, CRAFT_GROUP_ROOT);
		const Weld c2 = weldCached(&s_cache, &s_craft, &s_fuel);
		CHECK_NEAR_F("part-drained: same mass",    c2.mass,    d2.mass,    0.05f);
		CHECK_NEAR_F("part-drained: same com y",   c2.com.y,   d2.com.y,   0.0001f);
		CHECK_NEAR_F("part-drained: same inertia", c2.inertia, d2.inertia, 5.0f);
		CHECK_TRUE("draining moved the centre of mass down", c2.com.y < cached.com.y);
		CHECK_NEAR_F("...and took the propellant off the mass",
		             c2.mass, cached.mass - 1440.0f, 0.5f);
	}

	// --- an 80-part stack: the shape 5.1's benchmark actually flies ---------------------
	{
		craftInit(&s_craft, &s_table);
		craftSetRoot(&s_craft, "engine_small");
		for (int i = 1; i < 80; i++)
			craftAttach(&s_craft, "tank_small", i - 1, "top", "bottom");
		CHECK_EQ_INT("80 parts", s_craft.count, 80);

		vec2 hull[WELD_HULL_MAX];
		const int n = weldHull(&s_craft, CRAFT_GROUP_ROOT, hull, WELD_HULL_MAX);
		CHECK_EQ_INT("a 316 m stack is still a rectangle", n, 4);

		// One fixture, four vertices — Box2D's ceiling is eight, and a craft that produced
		// more than that would be refused at build time rather than simulated wrongly.
		CHECK_TRUE("and inside Box2D's vertex limit", n <= WELD_HULL_MAX);

		bool contains = true;
		for (int s = 0; s < s_craft.count; s++) {
			const Part *p = &s_table.part[s_craft.part[s].part];
			for (int k = 0; k < p->hull_count; k++) {
				const vec2 w = v2Add(s_craft.part[s].offset,
				                     v2Rot(p->hull[k], s_craft.part[s].rot));
				if (!insidePoly(hull, n, w, 0.001f))
					contains = false;
			}
		}
		CHECK_TRUE("every one of 80 parts is inside it", contains);

		// The cache over 80 parts, which is where an off-by-one in the slot mapping would
		// finally show up: the pad craft's two parts are too few for a wrong index to miss.
		craftFuelInit(&s_fuel, &s_craft);
		weldCacheBuild(&s_cache, &s_craft, CRAFT_GROUP_ROOT);
		CHECK_EQ_INT("the cache holds all 80", s_cache.n, 80);

		const Weld direct = weldGroup(&s_craft, &s_fuel, CRAFT_GROUP_ROOT);
		const Weld cached = weldCached(&s_cache, &s_craft, &s_fuel);
		CHECK_NEAR_F("80 parts: same mass", cached.mass, direct.mass, 5.0f);
		CHECK_NEAR_F("80 parts: same com y", cached.com.y, direct.com.y, 0.01f);
		// 1 part in 10^4 of 2.6e9 kg m^2. Both sums run over eighty terms whose largest is
		// 1e8, so the last digits of a float are gone before the comparison starts; a real
		// mistake in the cache moves this by percent, not by hundredths of one.
		CHECK_NEAR_F("80 parts: same inertia", cached.inertia, direct.inertia,
		             direct.inertia * 1.0e-4f);
	}

	// --- a group that does not exist has no hull ----------------------------------------
	{
		vec2 hull[WELD_HULL_MAX];
		CHECK_EQ_INT("an empty group has no outline",
		             weldHull(&s_craft, 7, hull, WELD_HULL_MAX), 0);
		CHECK_EQ_INT("...and a buffer too small for a triangle is refused",
		             weldHull(&s_craft, CRAFT_GROUP_ROOT, hull, 2), 0);
	}
}
