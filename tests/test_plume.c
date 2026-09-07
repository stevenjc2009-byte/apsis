// APSIS — Phase 4.6. The exhaust plume's sizing law and its two culls (C12).
//
// Every expected number is hand-computed from sim/plume.h's constants, not recomputed
// from the code. The engine under test is the one the game flies: engine_small, 2.0 m
// wide (data/parts.txt).
//
// Why this is worth testing at all when the output is decoration: a plume is the only
// thing on the screen that reports the throttle and the altitude at a glance, and one
// that is wrong is worse than one that is absent — a flame that keeps its sea-level size
// at 80 km silently teaches the player that the atmosphere is not there.

#include <math.h>
#include <stdio.h>

#include "sim/plume.h"
#include "test.h"

#define NOZZLE 2.0f   // engine_small's width, metres

void test_plume(void);

void test_plume(void)
{
	printf("\n-- engine plumes (4.6) --\n");

	// ---- the throttle cull -------------------------------------------------------------
	CHECK_TRUE("a shut-down engine has no plume", !plumeShape(NOZZLE, 0.0f, 1.0f).visible);
	CHECK_TRUE("1% throttle is still under the threshold",
	           !plumeShape(NOZZLE, 0.01f, 1.0f).visible);
	CHECK_TRUE("the threshold itself is visible",
	           plumeShape(NOZZLE, PLUME_MIN_THROTTLE, 1.0f).visible);
	CHECK_TRUE("full throttle is visible", plumeShape(NOZZLE, 1.0f, 1.0f).visible);
	CHECK_TRUE("a part with no nozzle has no plume",
	           !plumeShape(0.0f, 1.0f, 1.0f).visible);

	// A culled shape must be ZEROED, not merely flagged — the draw path skips it, but the
	// overdraw accounting in world.c reads width and length off the same struct.
	{
		const PlumeShape s = plumeShape(NOZZLE, 0.0f, 1.0f);
		CHECK_NEAR_F("a culled plume has no length", s.length, 0.0f, 0.0f);
		CHECK_NEAR_F("...and no width", s.width, 0.0f, 0.0f);
		CHECK_NEAR_F("...and no alpha", s.alpha, 0.0f, 0.0f);
	}

	// ---- length at sea level ------------------------------------------------------------
	// Full throttle, density_norm = 1 (sea level): vac = 0, reach = PLUME_LEN_SL = 2.0,
	// so length = 2.0 m * 2.0 * 1.0 = 4.0 m. Longer than the 1.5 m engine, shorter than
	// the 5.5 m rocket — which is the band the number was chosen to land in.
	{
		const PlumeShape s = plumeShape(NOZZLE, 1.0f, 1.0f);
		CHECK_NEAR_F("sea-level full-throttle length is 4 m", s.length, 4.0f, 1e-4f);
		// width = 2.0 * (1 + 0.8*0) * (0.6 + 0.4*1) = 2.0 m — exactly the nozzle.
		CHECK_NEAR_F("...and it is exactly nozzle-wide", s.width, 2.0f, 1e-4f);
		CHECK_NEAR_F("...at full brightness", s.alpha, 1.0f, 1e-4f);
	}

	// ---- length in vacuum ---------------------------------------------------------------
	// vac = 1, reach = PLUME_LEN_VAC = 4.0, so length = 2.0 * 4.0 = 8.0 m, and
	// width = 2.0 * PLUME_WIDE_VAC * 1.0 = 3.6 m. This pair IS the altitude signature.
	{
		const PlumeShape s = plumeShape(NOZZLE, 1.0f, 0.0f);
		CHECK_NEAR_F("a vacuum plume is twice as long", s.length, 8.0f, 1e-4f);
		CHECK_NEAR_F("...and 1.8x as wide", s.width, 3.6f, 1e-4f);
	}

	// Halfway up, density_norm = 0.5: reach = 2.0 + 2.0*0.5 = 3.0, length = 6.0 m.
	// The interpolation has to be on DENSITY, not on altitude — density falls
	// exponentially and a plume that grew linearly with height would be wrong everywhere
	// except the two endpoints these assertions pin.
	CHECK_NEAR_F("half density gives the halfway length",
	             plumeShape(NOZZLE, 1.0f, 0.5f).length, 6.0f, 1e-4f);

	// ---- throttle scaling -----------------------------------------------------------------
	// Length is LINEAR in throttle because mass flow is. Half throttle, sea level:
	// 2.0 * 2.0 * 0.5 = 2.0 m.
	{
		const PlumeShape h = plumeShape(NOZZLE, 0.5f, 1.0f);
		CHECK_NEAR_F("half throttle is half the flame", h.length, 2.0f, 1e-4f);

		// Width does NOT halve — the engine still fills its own nozzle.
		// 2.0 * 1.0 * (0.6 + 0.4*0.5) = 1.6 m.
		CHECK_NEAR_F("...but the width barely narrows", h.width, 1.6f, 1e-4f);
		CHECK_TRUE("...which is the point: it is not a scaled copy",
		           h.width > 0.5f * plumeShape(NOZZLE, 1.0f, 1.0f).width);

		// alpha = 0.35 + 0.65*0.5 = 0.675
		CHECK_NEAR_F("half throttle is dimmer but not dim", h.alpha, 0.675f, 1e-4f);
	}

	// Monotonic in throttle at fixed density, and in altitude at fixed throttle. A law
	// that is right at three sample points and non-monotonic between them looks like a
	// flickering engine and would pass every assertion above.
	{
		float prev = -1.0f;
		for (int i = 2; i <= 100; i++) {
			const float len = plumeShape(NOZZLE, (float)i / 100.0f, 1.0f).length;
			if (len <= prev) {
				CHECK_TRUE("length rises with throttle everywhere", false);
				break;
			}
			prev = len;
		}
		if (prev > 0.0f)
			CHECK_TRUE("length rises with throttle everywhere", true);
	}
	{
		float prev = 1e9f;
		for (int i = 0; i <= 100; i++) {
			const float len = plumeShape(NOZZLE, 1.0f, (float)i / 100.0f).length;
			if (len >= prev) {
				CHECK_TRUE("length falls as the air thickens", false);
				break;
			}
			prev = len;
		}
		if (prev < 1e9f)
			CHECK_TRUE("length falls as the air thickens", true);
	}

	// ---- clamping ------------------------------------------------------------------------
	// Out-of-range inputs are clamped, not rejected: this runs in a draw path where an
	// error has nowhere to go, and a NaN here would poison six vertices of the shared
	// buffer and take the whole batched draw with it.
	CHECK_NEAR_F("throttle above 1 clamps to the full-throttle length",
	             plumeShape(NOZZLE, 4.0f, 1.0f).length, 4.0f, 1e-4f);
	CHECK_TRUE("a negative throttle is culled, not negative",
	           !plumeShape(NOZZLE, -1.0f, 1.0f).visible);
	CHECK_NEAR_F("density above 1 clamps to the sea-level length",
	             plumeShape(NOZZLE, 1.0f, 9.0f).length, 4.0f, 1e-4f);
	CHECK_NEAR_F("a negative density clamps to the vacuum length",
	             plumeShape(NOZZLE, 1.0f, -1.0f).length, 8.0f, 1e-4f);

	// A bigger engine gets a proportionally bigger flame with no second constant. This is
	// the assertion that says the law is in nozzle widths rather than in metres.
	CHECK_NEAR_F("a 6 m nozzle gets a 12 m sea-level flame",
	             plumeShape(6.0f, 1.0f, 1.0f).length, 12.0f, 1e-4f);

	// ---- the mount overlap ------------------------------------------------------------------
	// Not a free parameter: at 0 the quad's fade-in is on the nozzle and the flame draws
	// detached from the engine (which is what the first device run showed); at 0.5 or more
	// the quad's centre is at or above the nozzle and the bright core is hidden inside the
	// bell. Anything outside that band is a bug, and this is where it gets caught.
	CHECK_TRUE("the mount overlap actually overlaps", PLUME_MOUNT_OVERLAP > 0.0f);
	CHECK_TRUE("...and does not swallow the flame's core", PLUME_MOUNT_OVERLAP < 0.5f);
	// The overlap is hidden by the engine only if it is shorter than the engine. A
	// sea-level flame is 4 m, so the overlap is 1.0 m against a 1.5 m tall engine_small.
	CHECK_NEAR_F("the hidden length fits inside engine_small",
	             plumeShape(NOZZLE, 1.0f, 1.0f).length * PLUME_MOUNT_OVERLAP, 1.0f, 1e-4f);
	CHECK_TRUE("...with room to spare",
	           plumeShape(NOZZLE, 1.0f, 1.0f).length * PLUME_MOUNT_OVERLAP < 1.5f);

	// The off-screen cull's assertions are NOT here any more. 4.7 moved the predicate out
	// of sim/plume.h into sim/viewport.h so parts could share it, and the tests went with
	// it to tests/test_viewport.c. A test left behind testing a wrapper is a test that
	// stops noticing when the thing it wrapped changes.

	// ---- P20: the flame, not just the flare -------------------------------------------
	// steve, 2026-08-24: *"a proper redo of flame for the engine"*. plumeShape is still the
	// law; plumeFlameShape is three copies of it — the flare, a white-hot core inside it, and
	// shock diamonds that only exist in air. The assertions below are about the RELATIONSHIPS
	// between those three, because that is what a picture can be wrong about: a core that
	// outgrew its flare, a diamond that popped into existence at a threshold, a flicker that
	// grew without bound. None of those is visible in a single screenshot.

	printf("\n-- engine flames (P20) --\n");

	// The two culls still fire, and they fire FIRST — nothing downstream of an invisible
	// flare may be visible either, or a shut-down engine draws a white core in mid-air.
	{
		const PlumeFlame f = plumeFlameShape(NOZZLE, 0.0f, 1.0f, 0.0f, 0.0f);
		CHECK_TRUE("a shut-down engine has no flare", !f.outer.visible);
		CHECK_TRUE("...and no core", !f.core.visible);
		CHECK_TRUE("...and no shock diamonds", f.disk_count == 0);
	}
	CHECK_TRUE("a part with no nozzle has no flame",
	           !plumeFlameShape(0.0f, 1.0f, 1.0f, 0.0f, 0.0f).outer.visible);

	// The core is a scaled copy and can never escape its own flare. Walked across the whole
	// throttle x density square rather than sampled: the failure this guards against is
	// exactly the one that only appears at a corner of that square.
	{
		bool ok = true;
		for (int ti = 1; ti <= 20 && ok; ti++) {
			for (int di = 0; di <= 20 && ok; di++) {
				const PlumeFlame f = plumeFlameShape(NOZZLE, (float)ti / 20.0f,
				                                     (float)di / 20.0f, 0.13f * (float)ti, 0.0f);
				if (!f.outer.visible)
					continue;
				if (!(f.core.visible && f.core.length < f.outer.length
				                     && f.core.width  < f.outer.width
				                     && f.core.alpha  <= f.outer.alpha))
					ok = false;
			}
		}
		CHECK_TRUE("the core is always inside its own flare", ok);
	}

	// Shock diamonds need BOTH air and mass flow, and each gate has to fade rather than
	// switch — a diamond that appeared at full alpha the instant the density crossed 0.30
	// would pop, and popping is the thing a threshold always does if nobody checks.
	CHECK_TRUE("no shock diamonds in vacuum",
	           plumeFlameShape(NOZZLE, 1.0f, 0.0f, 0.0f, 0.0f).disk_count == 0);
	CHECK_TRUE("none at the density threshold itself",
	           plumeFlameShape(NOZZLE, 1.0f, PLUME_DISK_DENSITY, 0.0f, 0.0f).disk_count == 0);
	CHECK_TRUE("none at a throttle below the flow threshold",
	           plumeFlameShape(NOZZLE, PLUME_DISK_THROTTLE, 1.0f, 0.0f, 0.0f).disk_count == 0);
	CHECK_TRUE("but there are some at sea level at full throttle",
	           plumeFlameShape(NOZZLE, 1.0f, 1.0f, 0.0f, 0.0f).disk_count == PLUME_DISK_COUNT);
	{
		// Just past the density gate the alpha must be near zero, and at sea level it must be
		// a real brightness. That pair is what "fades in" means as a number.
		const PlumeFlame lo = plumeFlameShape(NOZZLE, 1.0f, PLUME_DISK_DENSITY + 0.01f,
		                                      0.0f, 0.0f);
		const PlumeFlame hi = plumeFlameShape(NOZZLE, 1.0f, 1.0f, 0.0f, 0.0f);
		CHECK_TRUE("a diamond fades in from nothing", lo.disk.alpha < 0.05f);
		CHECK_TRUE("...and reaches full brightness in thick air", hi.disk.alpha > 0.5f);
		CHECK_TRUE("...and is never brighter than the flare it sits in",
		           hi.disk.alpha <= hi.outer.alpha);
	}

	// The diamonds are stamped at fractions of the FLARE's length, so they must all land
	// inside it — a node past the tip is a bright blob floating below the rocket.
	{
		const PlumeFlame f = plumeFlameShape(NOZZLE, 1.0f, 1.0f, 0.0f, 0.0f);
		const float last = f.disk_at + f.disk_step * (float)(f.disk_count - 1);
		CHECK_TRUE("the first shock diamond is below the nozzle", f.disk_at > 0.0f);
		CHECK_TRUE("...and the last is still inside the flame", last < 1.0f);
	}

	// The flicker. Bounded, non-constant, and AREA-preserving to within a few percent — the
	// last one is what makes it read as combustion rather than as the throttle moving, and it
	// is the property a careless `length *= k` with no matching width term would break.
	{
		float lo = 1e9f, hi = -1e9f, area_lo = 1e9f, area_hi = -1e9f;
		for (int i = 0; i < 400; i++) {
			const PlumeFlame f = plumeFlameShape(NOZZLE, 1.0f, 1.0f, (float)i * 0.011f, 0.0f);
			const float len  = f.outer.length;
			const float area = f.outer.length * f.outer.width;
			if (len < lo) lo = len;
			if (len > hi) hi = len;
			if (area < area_lo) area_lo = area;
			if (area > area_hi) area_hi = area;
		}
		// The nominal sea-level full-throttle length is 4.0 m; the flicker is +-9% at worst.
		CHECK_TRUE("the flame actually breathes", hi - lo > 0.1f);
		CHECK_TRUE("...but never doubles", hi < 4.0f * 1.15f);
		CHECK_TRUE("...and never collapses", lo > 4.0f * 0.85f);
		CHECK_TRUE("...and the lit area barely moves", (area_hi - area_lo) / area_hi < 0.02f);
	}

	// Two engines on the same craft must not breathe in lockstep — that is the whole reason
	// plumeDrawBuild passes an index-derived phase. Same time, different phase, different size.
	{
		const PlumeFlame a = plumeFlameShape(NOZZLE, 1.0f, 1.0f, 3.0f, 0.0f);
		const PlumeFlame b = plumeFlameShape(NOZZLE, 1.0f, 1.0f, 3.0f, 0.37f);
		CHECK_TRUE("engines flicker out of step with each other",
		           fabsf(a.outer.length - b.outer.length) > 1e-3f);
	}

	// A constant clock gives a steady flame. This is the property that lets a screenshot
	// comparison in tools/ mean anything at all, and it is free to assert.
	CHECK_NEAR_F("a frozen clock gives a frozen flame",
	             plumeFlameShape(NOZZLE, 1.0f, 1.0f, 7.0f, 0.0f).outer.length,
	             plumeFlameShape(NOZZLE, 1.0f, 1.0f, 7.0f, 0.0f).outer.length, 0.0f);
}
