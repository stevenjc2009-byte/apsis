// APSIS — behavioural verification of sim/aero.c against first-principles physics.
//
// tests/test_aero.c already pins the exact numbers the game's data produces (parts.txt,
// a real craft, a real planet). This file asks a different question: not "does aero.c do
// what aero.c does", but "is the PHYSICS right" — drag opposes velocity at every angle,
// scales as v^2 and as rho, a wider craft eats more air, zero speed is zero force (not a
// divide-by-zero), reentry heating is really drag*speed, and nothing here can be made to
// emit a NaN or an unbounded value by garbage input. Every behaviour below was proved to
// be able to go RED before it was left GREEN — see the session report for the verbatim
// failing output each deliberate break produced.

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sim/aero.h"
#include "sim/atmosphere.h"
#include "sim/craft.h"
#include "sim/heating.h"
#include "sim/part.h"
#include "sim/vec2.h"
#include "test.h"

void test_aero_behaviour(void);

// A hand-built cross-section, bypassing Craft/PartTable entirely: the seven behaviours
// this file checks are properties of aeroDrag/aeroDensity/aeroCentreOfPressure's own
// arithmetic, not of how a craft's geometry gets projected into one (test_aero.c already
// covers that projection in detail). Isotropic (axial == lateral, cd_axial == cd_lateral)
// unless a test specifically wants the attitude blend.
static CrossSection makeCS(float axial, float cd_axial, float lateral, float cd_lateral)
{
	CrossSection cs;
	cs.axial       = axial;
	cs.cd_axial    = cd_axial;
	cs.lateral     = lateral;
	cs.cd_lateral  = cd_lateral;
	cs.cop_axial   = v2(0.0f, 0.0f);
	cs.cop_lateral = v2(0.0f, 0.0f);
	cs.wsum_axial  = axial * cd_axial;
	cs.wsum_lateral = lateral * cd_lateral;
	return cs;
}

static bool finite2(vec2 v) { return isfinite(v.x) && isfinite(v.y); }

// Local pi, rather than M_PI: this file builds with -std=c11, and M_PI is a POSIX
// extension some libc's hide behind feature-test macros under strict C11.
#define TEST_PI 3.14159265358979323846f

void test_aero_behaviour(void)
{
	printf("\n-- aero behavioural verification (drag, density, reentry heating) --\n");

	// ======================================================================================
	// 1. DRAG OPPOSES VELOCITY, AT EVERY ANGLE.
	//
	// The classic sign error is invisible on a straight-up ascent (angle 90) because a
	// flipped sign there just looks like "less thrust". It shows up the moment the craft is
	// not flying dead along one axis. Anisotropic cross-section (axial != lateral) so the
	// AREA is genuinely a function of angle too, not just direction.
	// ======================================================================================
	{
		const CrossSection cs  = makeCS(2.0f, 0.30f, 6.0f, 0.50f);
		const float        rho = 1.225f;
		const float        spd = 250.0f;

		// Degrees, deliberately including 0, 90, 180, 270 (on-axis), 45/135/225/315
		// (diagonal, where axial and lateral blend equally), and three off-round angles
		// so the check is not quietly tuned to "nice" numbers.
		const float degs[] = { 0.0f, 17.0f, 45.0f, 90.0f, 135.0f, 163.0f, 180.0f,
		                       225.0f, 270.0f, 315.0f, 333.0f, 359.0f };
		int all_opposed = 1;
		float worst_dot = -1.0f;
		for (size_t i = 0; i < sizeof(degs) / sizeof(degs[0]); i++) {
			const float rad = degs[i] * TEST_PI / 180.0f;
			const vec2  vel = v2(spd * cosf(rad), spd * sinf(rad));
			const vec2  f   = aeroDrag(&cs, vel, rho);

			CHECK_TRUE("drag force is finite", finite2(f));

			const vec2 fdir = v2Norm(f);
			const vec2 vdir = v2Norm(vel);
			const float dot = v2Dot(fdir, vdir);
			if (dot > worst_dot)
				worst_dot = dot;
			if (dot > -0.9999f)
				all_opposed = 0;
		}
		CHECK_TRUE("drag points exactly opposite velocity at every angle tested "
		           "(worst-case dot(normalised F, normalised V) reported below)",
		           all_opposed);
		printf("      measured: worst dot(F_hat, V_hat) across %zu angles = %.6f "
		       "(perfect opposition is -1.0)\n",
		       sizeof(degs) / sizeof(degs[0]), (double)worst_dot);
	}

	// ======================================================================================
	// 2. DRAG SCALES WITH v^2 — measured by fitting the exponent across four speeds, not
	// by reading the 0.5*rho*v^2 term off the page.
	// ======================================================================================
	{
		const CrossSection cs  = makeCS(2.0f, 0.30f, 2.0f, 0.30f); // isotropic: angle is
		                                                            // not the thing under
		                                                            // test here
		const float rho = 1.225f;

		const float speeds[] = { 50.0f, 100.0f, 200.0f, 400.0f };
		float mags[4];
		for (int i = 0; i < 4; i++) {
			const vec2 f = aeroDrag(&cs, v2(0.0f, speeds[i]), rho);
			mags[i] = v2Len(f);
		}

		printf("      measured drag magnitude: v=50 -> %.4f N, v=100 -> %.4f N, "
		       "v=200 -> %.4f N, v=400 -> %.4f N\n",
		       (double)mags[0], (double)mags[1], (double)mags[2], (double)mags[3]);

		const float ratio_100_50  = mags[1] / mags[0];
		const float ratio_200_100 = mags[2] / mags[1];
		const float ratio_400_200 = mags[3] / mags[2];
		printf("      measured ratios (each a speed-doubling): %.4fx, %.4fx, %.4fx "
		       "(quadratic predicts 4.0x every time)\n",
		       (double)ratio_100_50, (double)ratio_200_100, (double)ratio_400_200);

		CHECK_NEAR_F("doubling 50->100 quadruples drag", ratio_100_50, 4.0f, 0.01f);
		CHECK_NEAR_F("doubling 100->200 quadruples drag", ratio_200_100, 4.0f, 0.01f);
		CHECK_NEAR_F("doubling 200->400 quadruples drag", ratio_400_200, 4.0f, 0.01f);

		// The exponent itself, fit from the widest pair (50 and 400, an 8x speed span)
		// rather than any single doubling — this is the number that actually answers
		// "is it v^2", independent of which two samples happen to be picked.
		const float exponent = logf(mags[3] / mags[0]) / logf(speeds[3] / speeds[0]);
		printf("      measured exponent (fit across v=50..400, an 8x span) = %.6f "
		       "(want 2.0)\n", (double)exponent);
		CHECK_NEAR_F("fitted exponent is 2.0 (quadratic), not 1.0 (linear) or something else",
		             exponent, 2.0f, 0.001f);
	}

	// ======================================================================================
	// 3. DRAG SCALES WITH DENSITY, AND DENSITY FALLS WITH ALTITUDE TOWARD ZERO — NOT A FLOOR.
	// ======================================================================================
	{
		// The real planet constants from scene/world.c / tests/test_aero.c, so "sea
		// level" and "high altitude" mean something a player would recognise.
		const double PLANET_R = 318550.0;
		const double ATMO_H   = 50000.0;
		const double SCALE_H  = 10000.0;

		Atmosphere atmo;
		atmosphereInit(&atmo, PLANET_R, ATMO_H, SCALE_H, 0, 0, 0);

		const float alts[] = { 0.0f, 10000.0f, 20000.0f, 30000.0f, 40000.0f, 49999.0f };
		float rhos[6];
		for (int i = 0; i < 6; i++)
			rhos[i] = aeroDensity(&atmo, alts[i]);

		printf("      measured density by altitude: 0m=%.6f 10km=%.6f 20km=%.6f "
		       "30km=%.6f 40km=%.6f 49999m=%.6f kg/m^3\n",
		       (double)rhos[0], (double)rhos[1], (double)rhos[2],
		       (double)rhos[3], (double)rhos[4], (double)rhos[5]);

		int strictly_falling = 1;
		for (int i = 1; i < 6; i++)
			if (!(rhos[i] < rhos[i - 1]))
				strictly_falling = 0;
		CHECK_TRUE("density falls monotonically with altitude across the whole band",
		           strictly_falling);

		CHECK_NEAR_F("density at the surface is AERO_RHO0", rhos[0], 1.225f, 1e-4f);
		CHECK_TRUE("density just under the top of atmosphere is a small fraction of "
		           "sea level, not a floor", rhos[5] < 0.01f * rhos[0]);
		CHECK_NEAR_F("density AT the top of atmosphere is exactly zero, not asymptotic",
		             aeroDensity(&atmo, (float)ATMO_H), 0.0f, 0.0f);
		CHECK_NEAR_F("density stays exactly zero above the top of atmosphere (vacuum)",
		             aeroDensity(&atmo, (float)ATMO_H + 50000.0f), 0.0f, 0.0f);

		// Drag itself, sea level vs high altitude, same craft and same speed.
		const CrossSection cs = makeCS(2.0f, 0.30f, 2.0f, 0.30f);
		const float sea_drag  = v2Len(aeroDrag(&cs, v2(0.0f, 300.0f), rhos[0]));
		const float high_drag = v2Len(aeroDrag(&cs, v2(0.0f, 300.0f), rhos[4])); // 40 km
		printf("      measured drag at identical speed: sea level = %.2f N, "
		       "40 km = %.2f N (ratio %.1fx)\n",
		       (double)sea_drag, (double)high_drag,
		       (double)(sea_drag / (high_drag > 0.0f ? high_drag : 1.0f)));
		CHECK_TRUE("sea-level drag is far greater than high-altitude drag at the same speed",
		           sea_drag > 50.0f * high_drag);

		// Density scaling is exactly linear: doubling rho must exactly double the force,
		// independent of the atmosphere model above.
		const float f1 = v2Len(aeroDrag(&cs, v2(0.0f, 300.0f), 0.6125f));
		const float f2 = v2Len(aeroDrag(&cs, v2(0.0f, 300.0f), 1.2250f));
		printf("      measured drag at rho=0.6125 -> %.4f N, at rho=1.2250 -> %.4f N "
		       "(ratio %.4fx, want 2.0x)\n",
		       (double)f1, (double)f2, (double)(f2 / f1));
		CHECK_NEAR_F("doubling density exactly doubles drag", f2 / f1, 2.0f, 0.001f);
	}

	// ======================================================================================
	// 4. ZERO VELOCITY GIVES ZERO DRAG — NOT NaN, NOT A DIVIDE-BY-ZERO.
	// ======================================================================================
	{
		const CrossSection cs = makeCS(2.0f, 0.30f, 5.5f, 0.33f);
		const vec2 f = aeroDrag(&cs, v2(0.0f, 0.0f), 1.225f);
		printf("      measured drag at v=(0,0): (%.6f, %.6f)\n", (double)f.x, (double)f.y);
		CHECK_TRUE("zero velocity gives a finite force", finite2(f));
		CHECK_NEAR_F("...and it is exactly zero, not a near-zero garbage value",
		             v2Len(f), 0.0f, 0.0f);

		// The normalise inside aeroDrag is `vel_local * (1/speed)`. If the zero-speed
		// guard were ever weakened to admit exactly zero, this is the line that would
		// produce 0 * (1/0) = 0 * inf = NaN.
		const vec2 fz = aeroDrag(&cs, v2(0.0f, -0.0f), 1.225f);
		CHECK_TRUE("negative-zero velocity is still finite and zero",
		           finite2(fz) && v2Len(fz) == 0.0f);
	}

	// ======================================================================================
	// 5. CROSS-SECTION MATTERS — a wider craft eats more air at identical speed/altitude.
	// ======================================================================================
	{
		const CrossSection narrow = makeCS(2.0f, 0.30f, 2.0f, 0.30f);
		const CrossSection wide   = makeCS(6.0f, 0.30f, 6.0f, 0.30f); // 3x the width, same Cd
		const vec2 vel = v2(0.0f, 220.0f);
		const float rho = 1.225f;

		const float fn = v2Len(aeroDrag(&narrow, vel, rho));
		const float fw = v2Len(aeroDrag(&wide, vel, rho));
		printf("      measured drag: 2m-wide craft = %.2f N, 6m-wide craft = %.2f N "
		       "(ratio %.4fx, want 3.0x)\n",
		       (double)fn, (double)fw, (double)(fw / fn));

		CHECK_TRUE("the wider craft feels strictly more drag", fw > fn);
		CHECK_NEAR_F("...and the increase is exactly proportional to the area (3x width = 3x drag)",
		             fw / fn, 3.0f, 0.001f);
	}

	// ======================================================================================
	// 6. REENTRY HEATING IS drag * speed — verified against heating.h's public API (the
	// only door into that model; heating.c itself is outside this file's ownership so it
	// cannot be broken-and-restored here the way aero.c's own functions are below). The
	// discriminating power is proved analytically instead: a plausible wrong formula
	// (drag + speed, rather than drag * speed) is computed alongside the real one and
	// shown to disagree with what heating.c actually produces, and the multiplicative
	// signature is confirmed by doubling each term independently.
	// ======================================================================================
	{
		const HeatPolicy p = heatingDefaultPolicy();
		const float drag  = 38587.5f;   // the 4.5 nose-first reference figure (test_aero.c)
		const float speed = 300.0f;
		const float mass  = 4300.0f;    // the same craft's wet mass
		const float dt    = 0.1f;

		// From heating.c's own `settle()`: starting at temp = 0, `temp -= cool*temp*dt`
		// is a no-op (temp is 0), so after one step temp == gain exactly. That is what
		// makes a single-step measurement an exact probe of the gain formula rather
		// than something already blurred by cooling.
		HeatState hs = { 0 };
		HeatEvent ev = heatingUpdate(&p, &hs, drag, speed, mass, dt);
		(void)ev;

		const float expect_product = p.into_craft * (drag * speed) / (mass * p.skin_c) * dt;
		const float expect_sum     = p.into_craft * (drag + speed) / (mass * p.skin_c) * dt;

		printf("      measured heat gain after one step: %.6f K "
		       "(drag*speed formula predicts %.6f K, a drag+speed formula would predict %.6f K)\n",
		       (double)hs.temp, (double)expect_product, (double)expect_sum);

		CHECK_NEAR_F("one-step temperature gain matches P = drag * speed exactly",
		             hs.temp, expect_product, 0.0005f);
		CHECK_TRUE("...and is NOT what a drag + speed formula would have produced "
		           "(proves this check can tell the two apart)",
		           fabsf(hs.temp - expect_sum) > 0.01f);

		// Multiplicative signature: doubling EITHER term alone must double the gain,
		// and doubling BOTH must quadruple it. A sum-based or single-term formula would
		// fail at least one of these three.
		HeatState hs_drag2 = { 0 };
		heatingUpdate(&p, &hs_drag2, drag * 2.0f, speed, mass, dt);
		HeatState hs_speed2 = { 0 };
		heatingUpdate(&p, &hs_speed2, drag, speed * 2.0f, mass, dt);
		HeatState hs_both2 = { 0 };
		heatingUpdate(&p, &hs_both2, drag * 2.0f, speed * 2.0f, mass, dt);

		printf("      measured: gain(drag) = %.6f K, gain(2x drag) = %.6f K "
		       "(ratio %.4fx), gain(2x speed) = %.6f K (ratio %.4fx), "
		       "gain(2x both) = %.6f K (ratio %.4fx)\n",
		       (double)hs.temp, (double)hs_drag2.temp, (double)(hs_drag2.temp / hs.temp),
		       (double)hs_speed2.temp, (double)(hs_speed2.temp / hs.temp),
		       (double)hs_both2.temp, (double)(hs_both2.temp / hs.temp));

		CHECK_NEAR_F("doubling drag alone doubles the heat gain",
		             hs_drag2.temp / hs.temp, 2.0f, 0.001f);
		CHECK_NEAR_F("doubling speed alone doubles the heat gain",
		             hs_speed2.temp / hs.temp, 2.0f, 0.001f);
		CHECK_NEAR_F("doubling both quadruples the heat gain (confirms the product, not a sum)",
		             hs_both2.temp / hs.temp, 4.0f, 0.002f);

		// Cannot go negative or non-finite: NaN/Inf drag must contribute no heat (not a
		// NaN temperature that then poisons every future frame — heating.c's own defence,
		// exercised here through the public API).
		HeatState hs_nan = { 0 };
		heatingUpdate(&p, &hs_nan, NAN, speed, mass, dt);
		CHECK_TRUE("NaN drag leaves the temperature finite and non-negative",
		           isfinite(hs_nan.temp) && hs_nan.temp >= 0.0f);

		HeatState hs_inf = { 0 };
		heatingUpdate(&p, &hs_inf, INFINITY, speed, mass, dt);
		printf("      measured temp after an infinite-drag step: %.6f (must be finite)\n",
		       (double)hs_inf.temp);
		CHECK_TRUE("infinite drag leaves the temperature finite (heating.c's own isfinite(gain) guard)",
		           isfinite(hs_inf.temp));

		HeatState hs_neg = { 0 };
		heatingUpdate(&p, &hs_neg, -drag, speed, mass, dt);
		CHECK_NEAR_F("a negative drag magnitude (nonsensical, but must not go through as "
		             "negative heat) produces the SAME gain as positive, via fabsf",
		             hs_neg.temp, hs.temp, 0.0005f);
		CHECK_TRUE("...and it is never negative", hs_neg.temp >= 0.0f);
	}

	// ======================================================================================
	// 7. FINITENESS UNDER ABUSE — every public entry point in aero.h, fed NaN and infinity.
	//
	// This project's own house rule (P24 wave 7, documented in aero.c next to aeroDrag):
	// `x <= 0.0f` is FALSE for a NaN x, so a guard spelled that way passes exactly the
	// value it exists to catch. The correct spelling is `!(x > 0.0f)`. Every check below
	// specifically targets NaN, which must never reach an output; a genuine INFINITY is
	// a documented, deliberate exception in aeroDrag's rho/velocity guard (ordering
	// comparisons against infinity are well-defined in IEEE-754) and is tested separately
	// below to confirm it is still the ONE place infinity is allowed through.
	// ======================================================================================
	{
		const CrossSection cs = makeCS(2.0f, 0.30f, 5.5f, 0.33f);

		// -- aeroDrag: every combination of a NaN component --------------------------------
		CHECK_TRUE("aeroDrag: NaN rho -> finite (zero) force",
		           finite2(aeroDrag(&cs, v2(0.0f, 300.0f), NAN)));
		CHECK_TRUE("aeroDrag: NaN vel.x -> finite (zero) force",
		           finite2(aeroDrag(&cs, v2(NAN, 300.0f), 1.225f)));
		CHECK_TRUE("aeroDrag: NaN vel.y -> finite (zero) force",
		           finite2(aeroDrag(&cs, v2(0.0f, NAN), 1.225f)));
		CHECK_TRUE("aeroDrag: NaN vel.x AND vel.y -> finite (zero) force",
		           finite2(aeroDrag(&cs, v2(NAN, NAN), 1.225f)));
		CHECK_TRUE("aeroDrag: NaN rho AND NaN velocity -> finite (zero) force",
		           finite2(aeroDrag(&cs, v2(NAN, NAN), NAN)));

		// Documented exception: infinite RHO is not caught by the NaN guard and is
		// allowed to produce an unbounded (but not NaN) force — see aero.c's comment on
		// aeroDrag. This is the one place this file expects non-finite output, and it is
		// asserted explicitly so a future change that also swallows infinity (quietly
		// changing the contract) would show up as a failure here, not as a silent gap.
		{
			const vec2 f = aeroDrag(&cs, v2(300.0f, 300.0f), INFINITY);
			CHECK_TRUE("aeroDrag: infinite rho is NOT swallowed by the NaN guard "
			           "(deliberate, documented exception) — produces a non-finite force",
			           !finite2(f) && v2Len(f) > 0.0f);
		}
		// Infinite VELOCITY, by contrast, is not part of that documented exception and
		// must not be allowed to poison the DIRECTION the force is applied in: dir is
		// vel * (1/speed), and speed = sqrt(inf^2 + inf^2) = inf, so dir = inf/inf = NaN
		// component-wise UNLESS both components are handled consistently.
		{
			const vec2 f = aeroDrag(&cs, v2(INFINITY, INFINITY), 1.225f);
			printf("      measured aeroDrag at v=(inf,inf), rho=1.225: (%g, %g)\n",
			       (double)f.x, (double)f.y);
			CHECK_TRUE("aeroDrag: infinite velocity -> finite (zero) force "
			           "(the isinf(vsq) guard this session added)",
			           finite2(f));
		}

		// -- aeroDensity ---------------------------------------------------------------------
		Atmosphere atmo;
		atmosphereInit(&atmo, 318550.0, 50000.0, 10000.0, 0, 0, 0);
		CHECK_TRUE("aeroDensity: NaN altitude -> finite density",
		           isfinite(aeroDensity(&atmo, NAN)));
		CHECK_TRUE("aeroDensity: +infinity altitude -> finite density",
		           isfinite(aeroDensity(&atmo, INFINITY)));
		CHECK_TRUE("aeroDensity: -infinity altitude -> finite density",
		           isfinite(aeroDensity(&atmo, -INFINITY)));
		CHECK_TRUE("aeroDensity: NULL atmosphere -> finite (zero) density",
		           isfinite(aeroDensity(NULL, 0.0f)));

		// -- aeroCentreOfPressure --------------------------------------------------------------
		CHECK_TRUE("aeroCentreOfPressure: NaN vel.x -> finite point",
		           finite2(aeroCentreOfPressure(&cs, v2(NAN, 300.0f))));
		CHECK_TRUE("aeroCentreOfPressure: NaN vel.y -> finite point",
		           finite2(aeroCentreOfPressure(&cs, v2(0.0f, NAN))));
		CHECK_TRUE("aeroCentreOfPressure: infinite velocity -> finite point",
		           finite2(aeroCentreOfPressure(&cs, v2(INFINITY, INFINITY))));
		CHECK_TRUE("aeroCentreOfPressure: zero velocity -> finite (broadside) point",
		           finite2(aeroCentreOfPressure(&cs, v2(0.0f, 0.0f))));

		// -- aeroCrossSection / aeroGroupCrossSection, fed a NaN part placement -------------
		// Built by hand rather than through craftAttach: a NaN offset or rotation is not
		// something the editor can ever produce (nodes always coincide at real
		// coordinates), but the cache-building loop is a public entry point that a
		// corrupted save (P24's whole reason for existing) could still hand a bad float
		// to, so it is tested here anyway.
		{
			static PartTable table;
			memset(&table, 0, sizeof(table));
			table.count = 1;
			// A normal, finite part — width/height/cd all sane. The ONLY non-finite
			// input in this test is the part's PLACEMENT (offset/rot on the craft
			// slot below), which isolates the abuse to exactly the thing being tested:
			// the projection loop in aeroGroupCrossSection, not the part table.
			table.part[0].width  = 2.0f;
			table.part[0].height = 4.0f;
			table.part[0].cd     = 0.30f;
			table.part[0].engine_node = -1;

			Craft c;
			memset(&c, 0, sizeof(c));
			c.table = &table;
			c.count = 1;
			c.part[0].part   = 0;
			c.part[0].offset = v2(NAN, NAN);
			c.part[0].rot    = NAN;
			c.part[0].parent = -1;
			c.part[0].group  = CRAFT_GROUP_ROOT;
			c.part[0].stage_link = 0;
			c.part[0].flip   = 0;

			CrossSection ncs;
			aeroCrossSection(&c, &ncs);
			printf("      measured cross-section from a NaN-placed part: axial=%g "
			       "lateral=%g cd_axial=%g cd_lateral=%g cop_axial=(%g,%g) "
			       "cop_lateral=(%g,%g)\n",
			       (double)ncs.axial, (double)ncs.lateral,
			       (double)ncs.cd_axial, (double)ncs.cd_lateral,
			       (double)ncs.cop_axial.x, (double)ncs.cop_axial.y,
			       (double)ncs.cop_lateral.x, (double)ncs.cop_lateral.y);

			CHECK_TRUE("aeroCrossSection: a NaN part offset/rotation does not leak NaN "
			           "into axial/lateral widths",
			           isfinite(ncs.axial) && isfinite(ncs.lateral));
			CHECK_TRUE("...or into the drag coefficients",
			           isfinite(ncs.cd_axial) && isfinite(ncs.cd_lateral));
			CHECK_TRUE("...or into the centre-of-pressure points",
			           finite2(ncs.cop_axial) && finite2(ncs.cop_lateral));

			CrossSection gcs;
			aeroGroupCrossSection(&c, CRAFT_GROUP_ROOT, &gcs);
			CHECK_TRUE("aeroGroupCrossSection: the same NaN-placed part, filtered by "
			           "group, does not leak NaN either",
			           isfinite(gcs.axial) && isfinite(gcs.lateral) &&
			           finite2(gcs.cop_axial) && finite2(gcs.cop_lateral));
		}
	}
}
