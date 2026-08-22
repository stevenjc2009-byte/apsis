// APSIS host tests — the P9 effects maths: the plasma shock stack and the near
// starfield layer.
//
// Both features are DRAWN on the device — gfx/heatdraw.c builds the stack's quads,
// scene/world.c pushes the near sprites — but every NUMBER they draw with lives in
// sim/heating.{c,h} and sim/starfield.{c,h}, which is what makes them testable here at
// all: gfx/ is device-only, so the contract the pixels consume is pinned here as
// arithmetic a reader can check by hand, the same way tests/test_celestial.c pins the
// P8 marker geometry.
//
// Four properties matter more than the rest:
//
//   1. THE STACK IS THE HEAT MODEL'S, NOT A SECOND EFFECT. The quads ignite exactly
//      where 8.4's glow does (glow > 0 — there is no second threshold), quad 0 shares
//      the glow's anchor exactly (zero offset), and alpha is heatingGlow's ramp scaled
//      down toward HEAT_PLASMA_TAIL across the stack. Two numbers claiming to describe
//      one flow field is how a fireball ends up detached from its own shock.
//
//   2. THE STACK GEOMETRY IS EXACT ARITHMETIC. Offsets are -(k * STEP * radius) along
//      the unit travel direction: constant spacing, antiparallel to velocity, zero
//      lateral drift, and out-of-range k clamps to an end instead of reading whatever
//      follows the array.
//
//   3. THE NEAR LAYER IS FASTER THAN THE FAR LAYER BY EXACTLY THE FACTOR. The design
//      names STAR_NEAR_PARALLAX = 0.85 "relative to camera pan"; because the factor
//      multiplies metres-per-pixel, that means the near layer sweeps 1/0.85 px for
//      every pixel of far drift, and in the SAME direction. Measured below against
//      starfieldBuild's own unwrapped scroll so the two layers cannot silently diverge.
//
//   4. THE NEAR LAYOUT IS TOROIDAL AND DETERMINISTIC. Every star lands inside the
//      screen rectangle on EVERY frame (nothing to cull — which is exactly why its
//      vertex cost had to be a #define), the same inputs bake the same sky forever,
//      and travelling exactly one tile-width of near drift maps the layer onto itself.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "test.h"

#include "sim/heating.h"
#include "sim/starfield.h"

void test_pfx(void);

// Shortest signed distance from p0 to p1 modulo `span` — how far a wrapped feature
// actually moved when it may have crossed either edge of the screen on the way.
static float wrappedDelta(float p0, float p1, float span)
{
	float d = p1 - p0;
	d -= span * roundf(d / span);
	return d;
}

// The top screen, whose dimensions the worst-case budgets in sim/starfield.h and
// scene/world.c are derived against.
#define TW 400
#define TH 240

// The camera feeds both builders metres: world.c passes (arc travelled, radius), so the
// tests do too — x moves the sky sideways, y (the radius) drifts it vertically.
#define CAM_R 318550.0

// The near layer's metres per pixel: the far constant scaled by the parallax factor.
// Written out rather than re-derived so the expected displacements below read as the
// numbers they are checked against.
#define NEAR_MPP (8000.0 * 0.85)

void test_pfx(void)
{
	TEST_LOG("plasma shock stack (sim/heating.c)\n");

	{
		const vec2 fwd  = v2(1.0f, 0.0f);
		const float rad = 4.0f;

		// Quad 0 sits ON the glow anchor. If it did not, the arc and the fireball would
		// be two decals that happen to touch, and would separate the first time either
		// constant moved.
		const vec2 o0 = heatingPlasmaOffset(fwd, rad, 0);
		CHECK_NEAR_F("stack: quad 0 offset x is zero", o0.x, 0.0f, 1e-6f);
		CHECK_NEAR_F("stack: quad 0 offset y is zero", o0.y, 0.0f, 1e-6f);

		// Each later quad steps back along NEGATIVE velocity by exactly k*STEP*radius.
		for (int k = 1; k < HEAT_PLASMA_QUADS; k++) {
			const vec2 o    = heatingPlasmaOffset(fwd, rad, k);
			const float exp = -(float)k * HEAT_PLASMA_STEP * rad;

			char name[80];
			snprintf(name, sizeof(name), "stack: quad %d offset is -velocity * k*step*r", k);
			CHECK_NEAR_F(name, o.x, exp, 1e-5f);
			snprintf(name, sizeof(name), "stack: quad %d has no lateral drift", k);
			CHECK_NEAR_F(name, o.y, 0.0f, 1e-5f);
		}

		// Constant spacing between neighbours — a stack that bunches or stretches reads
		// as flicker, not as plasma.
		const vec2 o1 = heatingPlasmaOffset(fwd, rad, 1);
		const vec2 o2 = heatingPlasmaOffset(fwd, rad, HEAT_PLASMA_QUADS - 1);
		CHECK_NEAR_F("stack: spacing between quads is STEP*radius",
		             o2.x - o1.x, -(float)(HEAT_PLASMA_QUADS - 2) * HEAT_PLASMA_STEP * rad,
		             1e-5f);

		// Antiparallel holds for any direction, not just axis-aligned ones.
		const vec2 diag = v2Scale(v2(0.70710678f, -0.70710678f),
		                          -HEAT_PLASMA_STEP * rad);
		const vec2 od   = heatingPlasmaOffset(v2(0.70710678f, -0.70710678f), rad, 1);
		CHECK_NEAR_F("stack: diagonal flow offsets along -flow (x)", od.x, diag.x, 1e-5f);
		CHECK_NEAR_F("stack: diagonal flow offsets along -flow (y)", od.y, diag.y, 1e-5f);

		// Out-of-range k clamps to the nearest end rather than reading out of bounds —
		// the caller loops 0..QUADS-1 today, but the contract should not depend on that.
		const vec2 oneg = heatingPlasmaOffset(fwd, rad, -5);
		const vec2 obig = heatingPlasmaOffset(fwd, rad, HEAT_PLASMA_QUADS + 9);
		CHECK_TRUE("stack: negative k clamps to quad 0",
		           oneg.x == 0.0f && oneg.y == 0.0f);
		CHECK_NEAR_F("stack: oversized k clamps to last quad", obig.x,
		             -(float)(HEAT_PLASMA_QUADS - 1) * HEAT_PLASMA_STEP * rad, 1e-6f);
	}

	{
		const float g = 0.75f;

		// Zero flux emits nothing: the stack fades in with the glow rather than popping
		// on at some separate threshold.
		int all_zero = 1;
		for (int k = 0; k < HEAT_PLASMA_QUADS; k++)
			if (heatingPlasmaAlpha(0.0f, k) != 0.0f)
				all_zero = 0;
		CHECK_TRUE("stack: alpha is zero at glow 0 for every quad", all_zero);

		// Leading quad carries the peak, scaled only by flux.
		CHECK_NEAR_F("stack: leading quad alpha is ALPHA * glow",
		             heatingPlasmaAlpha(g, 0), HEAT_PLASMA_ALPHA * g, 1e-6f);

		// Monotonically cooler back over the vehicle...
		float prev = heatingPlasmaAlpha(g, 0);
		int monotone = 1;
		for (int k = 1; k < HEAT_PLASMA_QUADS; k++) {
			const float a = heatingPlasmaAlpha(g, k);
			if (!(a < prev))
				monotone = 0;
			prev = a;
		}
		CHECK_TRUE("stack: alpha decreases strictly across the stack", monotone);

		// ...down to exactly the documented tail ratio, not merely below it.
		CHECK_NEAR_F("stack: tail quad ratio equals HEAT_PLASMA_TAIL",
		             heatingPlasmaAlpha(g, HEAT_PLASMA_QUADS - 1)
		                 / heatingPlasmaAlpha(g, 0),
		             HEAT_PLASMA_TAIL, 1e-6f);

		// Brighter entry, brighter stack, in lockstep.
		CHECK_NEAR_F("stack: alpha rises linearly with glow",
		             heatingPlasmaAlpha(0.25f, 0) * 3.0f,
		             heatingPlasmaAlpha(0.75f, 0), 1e-5f);

		// The ramp clamps above 1 the same way heatingGlow does.
		CHECK_NEAR_F("stack: glow above 1 clamps",
		             heatingPlasmaAlpha(5.0f, 0), heatingPlasmaAlpha(1.0f, 0), 0.0f);

		// k clamps mirror the offset's.
		CHECK_NEAR_F("stack: alpha oversized k clamps to tail",
		             heatingPlasmaAlpha(g, 99),
		             heatingPlasmaAlpha(g, HEAT_PLASMA_QUADS - 1), 0.0f);
	}

	TEST_LOG("near starfield layer (sim/starfield.c)\n");

	{
		NearStar ns[STAR_NEAR_COUNT];

		const int n = starfieldNearBuild(wv(0.0, CAM_R), TW, TH, ns, STAR_NEAR_COUNT);
		CHECK_EQ_INT("stars: build writes every sprite", n, STAR_NEAR_COUNT);

		// A short buffer is honoured on a whole sprite — the layer never asks for more
		// room than the caller granted, mirroring the quad builders' whole-quad rule.
		NearStar few[4];
		CHECK_EQ_INT("stars: build respects a smaller max",
		             starfieldNearBuild(wv(0.0, CAM_R), TW, TH, few, 4), 4);
		CHECK_EQ_INT("stars: degenerate max returns nothing",
		             starfieldNearBuild(wv(0.0, CAM_R), TW, TH, few, 0), 0);

		CHECK_EQ_INT("stars: degenerate width returns nothing",
		             starfieldNearBuild(wv(0.0, CAM_R), 0, TH, ns, STAR_NEAR_COUNT), 0);
		CHECK_EQ_INT("stars: degenerate height returns nothing",
		             starfieldNearBuild(wv(0.0, CAM_R), TW, 0, ns, STAR_NEAR_COUNT), 0);
		CHECK_EQ_INT("stars: null output returns nothing",
		             starfieldNearBuild(wv(0.0, CAM_R), TW, TH, NULL, STAR_NEAR_COUNT), 0);

		// Toroidal wrap: every star is inside the rectangle on every frame — there is
		// no cull behind which this layer could hide cost, by construction.
		int inside = 1;
		for (int i = 0; i < n && inside; i++) {
			if (!(ns[i].x >= 0.0f && ns[i].x < (float)TW)) inside = 0;
			if (!(ns[i].y >= 0.0f && ns[i].y < (float)TH)) inside = 0;
			if (!(ns[i].radius > 0.0f))                    inside = 0;
			if (!(ns[i].brightness > 0.0f && ns[i].brightness <= 1.0f)) inside = 0;
		}
		CHECK_TRUE("stars: all sprites lie inside the screen rectangle", inside);

		// Deterministic layout: same camera, same sky. The far tile earns this with a
		// fixed seed; a drifting near layer would shimmer against it.
		NearStar again[STAR_NEAR_COUNT];
		starfieldNearBuild(wv(0.0, CAM_R), TW, TH, again, STAR_NEAR_COUNT);
		int same = 1;
		for (int i = 0; i < n && same; i++)
			if (ns[i].x != again[i].x || ns[i].y != again[i].y ||
			    ns[i].radius != again[i].radius ||
			    ns[i].brightness != again[i].brightness)
				same = 0;
		CHECK_TRUE("stars: identical inputs bake an identical sky", same);

		// -- PARALLAX AGAINST THE FAR LAYER --------------------------------------
		//
		// Move the camera 500 m along the ground. The far layer's scroll advances
		// 500 / 8000 px; each near sprite must move 500 / 6800 px in the SAME direction
		// (leftward, matching the tiled field's UV walk). Measuring per star through
		// wrappedDelta keeps any sprite that crossed a screen edge honest.
		const double step_m    = 500.0;
		const double near_exp  = -step_m / NEAR_MPP;

		StarVertex sv[STAR_MAX_VERTS];
		StarViewInfo info0, info1;
		starfieldBuild(wv(1000.0, CAM_R), TW, TH, sv, STAR_MAX_VERTS, &info0);
		starfieldBuild(wv(1000.0 + step_m, CAM_R), TW, TH, sv, STAR_MAX_VERTS, &info1);

		NearStar m0[STAR_NEAR_COUNT], m1[STAR_NEAR_COUNT];
		starfieldNearBuild(wv(1000.0, CAM_R), TW, TH, m0, STAR_NEAR_COUNT);
		starfieldNearBuild(wv(1000.0 + step_m, CAM_R), TW, TH, m1, STAR_NEAR_COUNT);

		int near_ok = 1;
		double worst = 0.0;
		for (int i = 0; i < STAR_NEAR_COUNT; i++) {
			// Signed displacement, unwrapped. NEGATIVE means leftward — the same
			// direction the tiled field slides as its scroll grows.
			const double moved = (double)wrappedDelta(m0[i].x, m1[i].x, (float)TW);
			if (moved > 0.0)           // moved right instead of left
				near_ok = 0;
			else if (fabs(moved - near_exp) > worst)
				worst = fabs(moved - near_exp);
		}
		CHECK_TRUE("stars: near layer drifts the same direction as the tiled one",
		           near_ok);
		CHECK_NEAR_D("stars: near sprites advance by dmetres/(mpp*factor)",
		             worst, 0.0, 1e-3);

		// The RATIO is the actual claim: 1/0.85 times the far scroll's advance, taken
		// from the first sprite's unwrapped step.
		const double far_moved = info1.scroll_x - info0.scroll_x;
		const double near_mean = (double)wrappedDelta(m0[0].x, m1[0].x, (float)TW);
		CHECK_NEAR_D("stars: near/far drift ratio equals 1/STAR_NEAR_PARALLAX",
		             near_mean / far_moved, -1.0 / 0.85, 1e-3);

		// The vertical feed is the radius, and it parallaxes too: climbing 300 m drifts
		// every sprite DOWN by the same factor-scaled amount.
		NearStar v0[STAR_NEAR_COUNT], v1[STAR_NEAR_COUNT];
		starfieldNearBuild(wv(1000.0, CAM_R), TW, TH, v0, STAR_NEAR_COUNT);
		starfieldNearBuild(wv(1000.0, CAM_R + 300.0), TW, TH, v1, STAR_NEAR_COUNT);
		const double vexp = -300.0 / NEAR_MPP;
		int v_ok = 1;
		for (int i = 0; i < STAR_NEAR_COUNT; i++) {
			const double moved = (double)wrappedDelta(v0[i].y, v1[i].y, (float)TH);
			if (fabs(moved - vexp) > 1e-3)
				v_ok = 0;
		}
		CHECK_TRUE("stars: radius feed drifts the layer vertically by the factor", v_ok);

		// One full tile of near travel maps the layer onto ITSELF — the torus closing.
		// This pins the factor end to end: any change to STAR_NEAR_PARALLAX changes how
		// many metres a full lap costs, and this assertion notices.
		NearStar lap0[STAR_NEAR_COUNT], lap1[STAR_NEAR_COUNT];
		const double lap_m = (double)TW * NEAR_MPP;
		starfieldNearBuild(wv(5000.0, CAM_R), TW, TH, lap0, STAR_NEAR_COUNT);
		starfieldNearBuild(wv(5000.0 + lap_m, CAM_R), TW, TH, lap1, STAR_NEAR_COUNT);
		int closed = 1;
		for (int i = 0; i < STAR_NEAR_COUNT; i++) {
			if (wrappedDelta(lap0[i].x, lap1[i].x, (float)TW) > 0.01f ||
			    wrappedDelta(lap0[i].y, lap1[i].y, (float)TH) > 0.01f)
				closed = 0;
		}
		CHECK_TRUE("stars: one near tile-width of travel closes the torus", closed);
	}
}
