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

// P3. The same two parts arranged the two ways that decide whether a rocket flies or
// tumbles: light drag area BEHIND the mass, and the identical craft built upside down.
// File-scope because a Craft is 4.5 KB and this runs on the 32 KB main thread on the device
// side of the same source tree.
static Craft s_stable, s_unstable;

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
	// gravity.c:8-18's own comment says its `!(r > 0.0)` spelling was chosen specifically
	// so a NaN radius fails the test — but the NaN case itself was never asserted here, so
	// the comment was the only thing holding the guard in place. `r <= 0.0` would pass the
	// two checks above and let a NaN straight through to mu/(r*r).
	CHECK_NEAR_D("a NaN radius is guarded too", gravityAccel(mu, (double)NAN), 0.0, 0.0);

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
		// P3. Nothing to weight the centroid by, so it must be the origin rather than 0/0.
		const vec2 zc = aeroCentreOfPressure(&z, v2(0.0f, -300.0f));
		CHECK_NEAR_F("...and its centre of pressure is the origin, not a NaN", zc.x, 0.0f, 0.0f);
		CHECK_NEAR_F("...on both axes", zc.y, 0.0f, 0.0f);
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

	// ---- NaN input defence (P24, wave 7) -------------------------------------------------
	// `rho <= 0.0f || vsq <= 0.0f` is false for a NaN on either side — every comparison
	// against NaN is false — so a NaN density or a NaN velocity component used to fall
	// through into the force calculation and come out as a NaN force. The caller's own
	// safety clamp (phys/craftbody.c) cannot catch it either, because it compares the total
	// force against a maximum the same loose way, and Box2D never recovers from a NaN force.
	CHECK_NEAR_F("a NaN air density gives zero drag, not NaN",
	             v2Len(aeroDrag(&cs, v2(0.0f, 300.0f), NAN)), 0.0f, 0.0f);
	CHECK_NEAR_F("a NaN x-velocity component gives zero drag, not NaN",
	             v2Len(aeroDrag(&cs, v2(NAN, 300.0f), 1.225f)), 0.0f, 0.0f);
	CHECK_NEAR_F("a NaN y-velocity component gives zero drag, not NaN",
	             v2Len(aeroDrag(&cs, v2(0.0f, NAN), 1.225f)), 0.0f, 0.0f);

	// Positive control: ordinary drag right next to it is unaffected — the guard above is
	// catching NaN specifically, not refusing every input it is handed.
	CHECK_NEAR_F("...while an ordinary nose-first drag is still the real 38.59 kN",
	             v2Len(aeroDrag(&cs, v2(0.0f, 300.0f), 1.225f)), 38587.5f, 0.5f);

	// The asymmetry the fix has to preserve: a genuine INFINITY is not a NaN, and ordering
	// comparisons against infinity work fine in IEEE-754, so `!(rho > 0.0f)` must NOT catch
	// it the way it catches NaN — the guard has to let it fall through exactly as the old
	// `rho <= 0.0f` did. Velocity is diagonal (both components nonzero) so the multiply
	// downstream is component * inf rather than 0 * inf, which is its own NaN artifact with
	// nothing to do with this guard.
	CHECK_TRUE("an infinite density is not swallowed by the NaN guard",
	           v2Len(aeroDrag(&cs, v2(300.0f, 300.0f), INFINITY)) > 0.0f);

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

	// ---- the centre of pressure (P3) ---------------------------------------------------
	// Every figure below is a weighted mean worked out on paper from data/parts.txt, not a
	// second run of the code's own arithmetic. The craft is still tank_small at the origin
	// with engine_small centred at y = -2.75.
	//
	// A part's weight is its own presented span on that axis times its own cd:
	//
	//   AXIAL   (what a headwind sees)   tank 2.0 x 0.30 = 0.60 at y = 0
	//                                    engine 2.0 x 0.40 = 0.80 at y = -2.75
	//                                    sum 1.40, moment -2.20, centroid -2.20/1.40
	//   LATERAL (what a broadside sees)  tank 4.0 x 0.30 = 1.20 at y = 0
	//                                    engine 1.5 x 0.40 = 0.60 at y = -2.75
	//                                    sum 1.80, moment -1.65, centroid -1.65/1.80
	CHECK_NEAR_F("the axial drag-area sum is 1.4", cs.wsum_axial, 1.4f, 1e-5f);
	CHECK_NEAR_F("the lateral drag-area sum is 1.8", cs.wsum_lateral, 1.8f, 1e-5f);

	// The lateral sum happens to equal `lateral * cd_lateral` because nothing overlaps on y.
	// The axial one does NOT — the two parts' x spans are the same span, so the union is 2.0
	// while the sum of their own spans is 4.0. That difference is the whole reason the weight
	// is stored separately instead of being reconstructed from the two cached widths.
	CHECK_NEAR_F("...and lateral matches width x Cd, because nothing overlaps on y",
	             cs.wsum_lateral, cs.lateral * cs.cd_lateral, 1e-5f);
	CHECK_TRUE("...while the axial one does NOT, because the x spans are the same span",
	           cs.wsum_axial > 1.5f * cs.axial * cs.cd_axial);

	CHECK_NEAR_F("the axial centre of pressure is 1.5714 m below the tank centre",
	             cs.cop_axial.y, -1.5714286f, 1e-4f);
	CHECK_NEAR_F("...and sits on the craft's axis", cs.cop_axial.x, 0.0f, 1e-6f);
	CHECK_NEAR_F("the lateral centre of pressure is 0.9167 m below it",
	             cs.cop_lateral.y, -0.9166667f, 1e-4f);
	CHECK_NEAR_F("...and on the axis too", cs.cop_lateral.x, 0.0f, 1e-6f);

	// The blend picks the right end at each extreme.
	CHECK_NEAR_F("nose-on, the applied point is the axial centre",
	             aeroCentreOfPressure(&cs, v2(0.0f, 300.0f)).y, -1.5714286f, 1e-4f);
	CHECK_NEAR_F("broadside, it is the lateral one",
	             aeroCentreOfPressure(&cs, v2(300.0f, 0.0f)).y, -0.9166667f, 1e-4f);
	CHECK_NEAR_F("a craft that is not moving reports the broadside centre",
	             aeroCentreOfPressure(&cs, v2(0.0f, 0.0f)).y, -0.9166667f, 1e-4f);

	// At 45 degrees the answer must be the centroid of the parts weighted by the area each
	// presents AT 45 degrees, which is NOT the halfway point between the two centroids. The
	// numerators lerp to -1.65 + (-2.2 + 1.65)/sqrt(2) = -2.0389088 and the weights to
	// 1.8 + (1.4 - 1.8)/sqrt(2) = 1.5171573, so the point is -1.3439008.
	//
	// Lerping the two already-divided centroids would give -1.3796531 instead. The second
	// assertion is what makes this pair able to go red: they are 3.6 cm apart, so a build
	// that took the cheap route passes the first check on a loose epsilon and fails this one.
	{
		const float s   = 300.0f / sqrtf(2.0f);
		const vec2  p45 = aeroCentreOfPressure(&cs, v2(s, s));
		CHECK_NEAR_F("at 45 degrees it is the true blended centroid", p45.y,
		             -1.3439008f, 1e-4f);
		CHECK_TRUE("...and NOT the midpoint of the two centroids",
		           fabsf(p45.y - (-1.3796531f)) > 0.01f);
	}

	// The shipping craft's centre of mass sits at 300 kg x -2.75 / 4300 kg = -0.1918605 m,
	// because the tank is 4000 kg wet and the engine 300. The centre of pressure is below
	// that at every attitude, which is the statement "this rocket is aerodynamically stable".
	{
		const vec2 com = craftCentreOfMass(&s_ship);
		CHECK_NEAR_F("the pad craft's centre of mass", com.y, -0.1918605f, 1e-4f);
		CHECK_TRUE("its centre of pressure is behind its centre of mass nose-on",
		           aeroCentreOfPressure(&cs, v2(0.0f, 300.0f)).y < com.y);
		CHECK_TRUE("...and broadside as well",
		           aeroCentreOfPressure(&cs, v2(300.0f, 0.0f)).y < com.y);

		// Straight up the axis on a symmetric craft there is no torque at all — the arm and
		// the force are the same line. A phantom torque here would spin a rocket that was
		// flying perfectly, which is the failure mode a centre of pressure most easily
		// introduces.
		const vec2 f = aeroDrag(&cs, v2(0.0f, 300.0f), 1.225f);
		const vec2 r = v2Sub(aeroCentreOfPressure(&cs, v2(0.0f, 300.0f)), com);
		CHECK_NEAR_F("a symmetric craft flying dead ahead feels no aero torque",
		             v2Cross(r, f), 0.0f, 1e-2f);
	}

	// ---- the behaviour the whole phase exists for --------------------------------------
	// Two crafts from the same two parts. tank_small is 4000 kg wet, 2.0 x 4.0, cd 0.30;
	// nose_cone is 100 kg, 2.0 x 2.0, cd 0.30 — light, and all area.
	//
	//   STABLE:   cone on the tank's BOTTOM, centred at y = -3.
	//             com = 100 x -3 / 4100          = -0.0731707
	//             cop_axial   = (0.6x0 + 0.6x-3) / 1.2 = -1.5
	//             cop_lateral = (1.2x0 + 0.6x-3) / 1.8 = -1.0
	//   UNSTABLE: the same craft built the other way up — cone on the TOP, y = +3, and every
	//             one of those three numbers mirrored.
	//
	// Flown nose-first at 300 m/s with a 30 m/s crosswind, the drag force has a small -x
	// component. The torque is cross(cop - com, F) = -r.y * F.x, so an arm BELOW the centre
	// of mass turns the craft the way that closes the angle (negative, clockwise) and an arm
	// above it turns the craft the way that opens it. Sign, not magnitude: the magnitude is
	// whatever the two hulls happen to weigh, the sign is the physics.
	{
		craftInit(&s_stable, &s_table);
		CHECK_EQ_INT("stable craft: the tank is the root",
		             craftSetRoot(&s_stable, "tank_small"), 0);
		CHECK_TRUE("stable craft: the cone hangs off its bottom",
		           craftAttach(&s_stable, "nose_cone", 0, "bottom", "top") >= 0);

		craftInit(&s_unstable, &s_table);
		CHECK_EQ_INT("unstable craft: the same tank is the root",
		             craftSetRoot(&s_unstable, "tank_small"), 0);
		CHECK_TRUE("unstable craft: the same cone sits on its top",
		           craftAttach(&s_unstable, "nose_cone", 0, "top", "bottom") >= 0);

		CrossSection sc, uc;
		aeroCrossSection(&s_stable, &sc);
		aeroCrossSection(&s_unstable, &uc);

		CHECK_NEAR_F("stable craft: axial centre of pressure is 1.5 m aft",
		             sc.cop_axial.y, -1.5f, 1e-4f);
		CHECK_NEAR_F("stable craft: lateral centre of pressure is 1.0 m aft",
		             sc.cop_lateral.y, -1.0f, 1e-4f);
		CHECK_NEAR_F("unstable craft: it is 1.5 m FORWARD instead",
		             uc.cop_axial.y, 1.5f, 1e-4f);
		CHECK_NEAR_F("...and 1.0 m forward broadside", uc.cop_lateral.y, 1.0f, 1e-4f);

		const vec2 vel = v2(30.0f, 300.0f);

		const vec2 scom = craftCentreOfMass(&s_stable);
		CHECK_NEAR_F("stable craft: centre of mass", scom.y, -0.0731707f, 1e-5f);
		const vec2 sf = aeroDrag(&sc, vel, 1.225f);
		const vec2 sr = v2Sub(aeroCentreOfPressure(&sc, vel), scom);
		const float storque = v2Cross(sr, sf);
		CHECK_TRUE("area aft of mass gives a RESTORING torque", storque < 0.0f);
		CHECK_TRUE("...and it is a real torque, not a rounding error",
		           fabsf(storque) > 1000.0f);

		const vec2 ucom = craftCentreOfMass(&s_unstable);
		CHECK_NEAR_F("unstable craft: centre of mass", ucom.y, 0.0731707f, 1e-5f);
		const vec2 uf = aeroDrag(&uc, vel, 1.225f);
		const vec2 ur = v2Sub(aeroCentreOfPressure(&uc, vel), ucom);
		const float utorque = v2Cross(ur, uf);
		CHECK_TRUE("area forward of mass gives a DIVERGING torque", utorque > 0.0f);

		// The two crafts are exact mirrors, so the two torques must be too. This is the
		// check that catches a sign convention applied in one place and not the other.
		CHECK_NEAR_F("the mirrored craft feels the mirrored torque", utorque, -storque, 1.0f);
	}
}
