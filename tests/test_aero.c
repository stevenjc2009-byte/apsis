// APSIS — Phase 4.5. Gravity and atmospheric drag.
//
// Same discipline as test_engine.c: every expected number below is hand-computed from
// data/parts.txt and the planet constants with a calculator, not recomputed from the code.
// A drag model that is wrong by a factor of two produces an ascent that looks entirely
// plausible and quietly costs 300 m/s, and a gravity field that is uniform instead of radial
// looks correct for the whole of Phase 4 and only fails when Phase 6 tries to close an orbit.
//
// The test craft is the one the game flies: tank_small (2.0 x 4.0 m, cd 0.30) with
// engine_small (2.0 x 1.5 m, cd 0.40) on its bottom node.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/aero.h"
#include "sim/atmosphere.h"
#include "sim/craft.h"
#include "sim/gravity.h"
#include "sim/part.h"
#include "test.h"

// The planet, as scene/world.c defines it. Duplicated rather than included because world.c
// is a device translation unit; if these ever drift, the ascent numbers below stop matching
// the game and that is the signal to come and fix it.
#define PLANET_R 318550.0
#define ATMO_H    50000.0
#define SCALE_H   10000.0
#define SURFACE_G     9.81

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

void test_aero(void);

void test_aero(void)
{
	printf("\n-- gravity and drag (4.5) --\n");

	// ---- gravity ----------------------------------------------------------------------
	// mu = g R^2 = 9.81 * 318550^2. 318550^2 = 101,474,102,500, and
	// 101,474,102,500 * 9.81 = 913,266,922,500 + 81,179,282,000 + 1,014,741,025
	//                        = 995,460,945,525.
	const double mu = gravityMu(SURFACE_G, PLANET_R);
	CHECK_NEAR_D("mu is g R^2", mu, 995460945525.0, 1.0);

	// The whole point of deriving mu this way: the field is EXACTLY the old placeholder at
	// the reference radius, so every 4.3 and 4.4 measurement taken on the pad still holds.
	CHECK_NEAR_D("gravity at the reference radius is the surface value",
	             gravityAccel(mu, PLANET_R), 9.81, 1e-9);

	// ...and is not uniform anywhere else. At twice the radius it is a quarter.
	CHECK_NEAR_D("gravity at 2R is a quarter", gravityAccel(mu, 2.0 * PLANET_R),
	             9.81 / 4.0, 1e-9);

	// At the 116 km burnout altitude 4.4 measured: r = 434,550 m.
	// 9.81 * (318550/434550)^2 = 9.81 * 0.537379... = 5.27... m/s^2.
	{
		const double r  = PLANET_R + 116000.0;
		const double k  = PLANET_R / r;
		CHECK_NEAR_D("gravity at the 4.4 burnout altitude", gravityAccel(mu, r),
		             9.81 * k * k, 1e-9);
		CHECK_TRUE("...which is visibly less than the surface value",
		           gravityAccel(mu, r) < 9.0);
	}

	CHECK_NEAR_D("gravity at the centre is guarded, not infinite",
	             gravityAccel(mu, 0.0), 0.0, 0.0);
	CHECK_NEAR_D("a negative radius is guarded too", gravityAccel(mu, -1.0), 0.0, 0.0);

	// ---- the parts --------------------------------------------------------------------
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

	craftInit(&s_ship, &s_table);
	CHECK_TRUE("the tank is the root", craftSetRoot(&s_ship, "tank_small") >= 0);
	CHECK_TRUE("the engine attaches below it",
	           craftAttach(&s_ship, "engine_small", 0, "bottom", "top") >= 0);

	// ---- the cached cross-section (C18) -----------------------------------------------
	CrossSection cs;
	aeroCrossSection(&s_ship, &cs);

	// Both parts are 2.0 m wide and centred on x = 0, so their x spans are both [-1, 1] and
	// the UNION is 2.0 — not the 4.0 a sum would give. This is the assertion that says the
	// union is a union.
	CHECK_NEAR_F("nose-on the craft presents ONE tank width, not two", cs.axial, 2.0f, 1e-4f);

	// Broadside: the tank spans y [-2, 2] and the engine, hung off the tank's bottom node
	// at y = -2 with its own top node at +0.75, is centred at y = -2.75 and spans
	// [-3.5, -2.0]. The union is [-3.5, 2.0] = 5.5 m, which is the craft's whole length.
	CHECK_NEAR_F("broadside it presents its whole length", cs.lateral, 5.5f, 1e-4f);

	// Cd is the mean of the parts' own coefficients weighted by each part's own span.
	// Axial: both spans are 2.0 wide, so it is the straight mean of 0.30 and 0.40 = 0.35.
	CHECK_NEAR_F("axial Cd is the width-weighted mean of the parts' own",
	             cs.cd_axial, 0.35f, 1e-4f);
	// Lateral: the tank's y span is 4.0 and the engine's is 1.5, so
	// (4.0*0.30 + 1.5*0.40) / 5.5 = (1.2 + 0.6) / 5.5 = 1.8 / 5.5 = 0.327272...
	CHECK_NEAR_F("lateral Cd is weighted by the parts' y extents",
	             cs.cd_lateral, 1.8f / 5.5f, 1e-4f);

	{
		// An empty craft must not produce a NaN or a divide by zero downstream.
		Craft empty;
		craftInit(&empty, &s_table);
		CrossSection z;
		aeroCrossSection(&empty, &z);
		CHECK_NEAR_F("an empty craft has no cross-section", z.axial, 0.0f, 0.0f);
		CHECK_NEAR_F("...and no lateral one", z.lateral, 0.0f, 0.0f);
		CHECK_NEAR_F("...and drag on it is zero, not a NaN",
		             v2Len(aeroDrag(&z, v2(0.0f, -300.0f), 1.225f)), 0.0f, 0.0f);
	}

	// ---- density ----------------------------------------------------------------------
	Atmosphere atmo;
	atmosphereInit(&atmo, PLANET_R, ATMO_H, SCALE_H, 0, 0, 0);

	CHECK_NEAR_F("density at the reference radius is AERO_RHO0",
	             aeroDensity(&atmo, 0.0f), 1.225f, 1e-4f);
	CHECK_NEAR_F("density at the top of atmosphere is exactly zero",
	             aeroDensity(&atmo, (float)ATMO_H), 0.0f, 0.0f);
	CHECK_NEAR_F("a NULL atmosphere is a vacuum", aeroDensity(NULL, 0.0f), 0.0f, 0.0f);
	CHECK_TRUE("density falls with altitude",
	           aeroDensity(&atmo, 10000.0f) < aeroDensity(&atmo, 0.0f));

	// ---- the force --------------------------------------------------------------------
	// Nose-first, climbing at 300 m/s at sea-level density:
	//   0.5 * 1.225 * 300^2 * 0.35 * 2.0 = 0.5 * 1.225 * 90000 * 0.7 = 38,587.5 N
	{
		const vec2 f = aeroDrag(&cs, v2(0.0f, 300.0f), 1.225f);
		CHECK_NEAR_F("nose-first drag magnitude", v2Len(f), 38587.5f, 0.5f);
		CHECK_TRUE("...and it opposes the motion", f.y < 0.0f);
		CHECK_NEAR_F("...with no sideways component", f.x, 0.0f, 1e-3f);
	}

	// Falling nose-down at the same speed must give the same magnitude the other way: the
	// model has no front and no back.
	{
		const vec2 f = aeroDrag(&cs, v2(0.0f, -300.0f), 1.225f);
		CHECK_NEAR_F("descending drag has the same magnitude", v2Len(f), 38587.5f, 0.5f);
		CHECK_TRUE("...and points up", f.y > 0.0f);
	}

	// Broadside at the same speed:
	//   0.5 * 1.225 * 90000 * (1.8/5.5) * 5.5 = 0.5 * 1.225 * 90000 * 1.8 = 99,225 N
	{
		const vec2 f = aeroDrag(&cs, v2(300.0f, 0.0f), 1.225f);
		CHECK_NEAR_F("broadside drag magnitude", v2Len(f), 99225.0f, 1.0f);
		CHECK_TRUE("...and it opposes the motion", f.x < 0.0f);
		CHECK_TRUE("...and is far larger than nose-first, which is the whole point",
		           v2Len(f) > 2.0f * 38587.5f);
	}

	// Quadratic in speed and linear in density — the two scalings that make the difference
	// between a drag model and a fudge factor.
	{
		const float a = v2Len(aeroDrag(&cs, v2(0.0f, 100.0f), 1.225f));
		const float b = v2Len(aeroDrag(&cs, v2(0.0f, 200.0f), 1.225f));
		CHECK_NEAR_F("doubling the speed quadruples the drag", b, 4.0f * a, 0.5f);

		const float c = v2Len(aeroDrag(&cs, v2(0.0f, 100.0f), 0.6125f));
		CHECK_NEAR_F("halving the density halves it", c, 0.5f * a, 0.5f);
	}

	CHECK_NEAR_F("no air, no drag", v2Len(aeroDrag(&cs, v2(0.0f, 3000.0f), 0.0f)),
	             0.0f, 0.0f);
	CHECK_NEAR_F("no motion, no drag", v2Len(aeroDrag(&cs, v2(0.0f, 0.0f), 1.225f)),
	             0.0f, 0.0f);

	// At 45 degrees the blend must land halfway between the two, since `along` is
	// |cos 45| = 0.7071 and both the area and the Cd are lerped on it.
	{
		const float s   = 300.0f / sqrtf(2.0f);
		const float al  = 1.0f / sqrtf(2.0f);
		const float ar  = 5.5f + (2.0f - 5.5f) * al;
		const float cd  = (1.8f / 5.5f) + (0.35f - (1.8f / 5.5f)) * al;
		const float exp = 0.5f * 1.225f * 90000.0f * cd * ar;
		CHECK_NEAR_F("at 45 degrees the blend is the lerp of both",
		             v2Len(aeroDrag(&cs, v2(s, s), 1.225f)), exp, 1.0f);
	}

	// ---- the number that decides whether the ascent is right ---------------------------
	// 4.4 measured v = +293.1 m/s at alt 2392 m with drag NOT yet implemented, and predicted
	// 296.7 without it. Drag has to be big enough to explain a gap of that order and small
	// enough not to swamp a 108 kN engine. At that altitude and speed, nose-first:
	//   rho = 1.225 * exp(-2392/10000) * (the 3.4 model's top-of-atmosphere zeroing)
	{
		const float rho = aeroDensity(&atmo, 2392.0f);
		const float f   = v2Len(aeroDrag(&cs, v2(0.0f, 293.1f), rho));
		CHECK_TRUE("drag at the 4.4 sample point is a real force, not a rounding error",
		           f > 1000.0f);
		CHECK_TRUE("...and is well under the 108 kN the engine was making there",
		           f < 108414.0f);
	}
}
