// APSIS host tests — atmosphere NaN-input audit follow-up (P24, wave 7, finishing this file).
//
// tests/test_atmosphere.c already covers a NaN `altitude` argument and a NaN
// camera_radius/ground_radius argument. It does not cover the case this file adds: the
// Atmosphere struct's own fields (`radius`, `height`, `scale_height`) going non-finite.
// Those are set once by atmosphereInit and every real call site in this tree passes a
// compile-time literal, so none of this is reachable through today's data — but
// atmosphereDensity and atmosphereBuildBand cannot know that, and the guards added in this
// wave exist specifically so a corrupt body definition fails closed instead of writing NaN
// vertices into the render list.

#include <math.h>
#include <stdio.h>

#include "test.h"

#include "sim/aero.h"
#include "sim/atmosphere.h"

#define PLANET_R 318550.0
#define ATMO_H    50000.0
#define SCALE_H   10000.0
#define GROUND_R (PLANET_R + 40.0)

#define SCREEN_W 400
#define SCREEN_H 240

void test_atmo_nan(void);

void test_atmo_nan(void)
{
	printf("\n-- atmosphere NaN-field audit follow-up --\n");

	// ---- atmosphereDensity: a NaN a->height must not reach the exp() curve -------------
	{
		Atmosphere a;
		atmosphereInit(&a, PLANET_R, (double)NAN, SCALE_H, 90, 140, 210);
		CHECK_TRUE("a NaN a->height returns a finite density, not a NaN",
		           isfinite(atmosphereDensity(&a, 100.0)));
	}

	// ---- aeroDensity: a NaN a->rho0 -----------------------------------------------------
	//
	// The sibling case the wave-7 pass missed. rho0 is the only Atmosphere field that is
	// consumed OUTSIDE atmosphere.c — aeroDensity (sim/aero.c) multiplies it in — so none
	// of the guards this file already covers can see it. Before the fix, atmosphereInit
	// accepted the NaN, atmosphereDensity returned a perfectly finite curve value, and the
	// multiply at the end of aeroDensity turned it back into NaN.
	{
		Atmosphere a;
		atmosphereInit(&a, PLANET_R, ATMO_H, SCALE_H, 90, 140, 210);
		a.rho0 = (double)NAN;
		CHECK_TRUE("a NaN a->rho0 returns a finite density, not a NaN",
		           isfinite(aeroDensity(&a, 100.0f)));
		CHECK_NEAR_F("...and specifically zero, the file's no-atmosphere answer",
		             aeroDensity(&a, 100.0f), 0.0f, 0.0f);
	}

	// A positive control for the pair above: with rho0 left as atmosphereInit set it, the
	// same call must still return a REAL density well above zero. Without this, deleting
	// the body of aeroDensity and returning 0.0f unconditionally would pass both checks.
	{
		Atmosphere a;
		atmosphereInit(&a, PLANET_R, ATMO_H, SCALE_H, 90, 140, 210);
		const float rho = aeroDensity(&a, 100.0f);
		CHECK_TRUE("control: an untouched atmosphere still has real density near the ground",
		           isfinite(rho) && rho > 0.5f);
	}

	// ---- atmosphereDensity: a NaN a->scale_height must not reach the exp() curve -------
	{
		Atmosphere a;
		atmosphereInit(&a, PLANET_R, ATMO_H, (double)NAN, 90, 140, 210);
		CHECK_TRUE("a NaN a->scale_height returns a finite density, not a NaN",
		           isfinite(atmosphereDensity(&a, 100.0)));
	}

	// ---- atmosphereBuildBand: a NaN mpp must not reach the band math -------------------
	{
		Atmosphere a;
		atmosphereInit(&a, PLANET_R, ATMO_H, SCALE_H, 90, 140, 210);

		AtmoVertex q[4];
		AtmoBandInfo info;
		const int n = atmosphereBuildBand(&a, GROUND_R + 2000.0, GROUND_R, (double)NAN,
		                                  SCREEN_W, SCREEN_H, q, &info);
		CHECK_EQ_INT("a NaN mpp emits no vertices", n, 0);
		CHECK_TRUE("...and is not reported visible", !info.visible);
	}

	// ---- atmosphereBuildBand: a NaN a->height must not reach the band math -------------
	{
		Atmosphere a;
		atmosphereInit(&a, PLANET_R, (double)NAN, SCALE_H, 90, 140, 210);

		AtmoVertex q[4];
		AtmoBandInfo info;
		const int n = atmosphereBuildBand(&a, GROUND_R + 2000.0, GROUND_R, 20.0,
		                                  SCREEN_W, SCREEN_H, q, &info);
		CHECK_EQ_INT("a NaN a->height emits no vertices", n, 0);
		CHECK_TRUE("...and is not reported visible", !info.visible);
	}

	// ---- atmosphereBuildBand: THE REPORTED FAIL-OPEN, via a NaN a->radius -------------
	//
	// camera_radius and ground_radius are both finite here — the isfinite checks earlier
	// in atmosphereBuildBand do not apply. The NaN enters through `a->radius`, which
	// nothing upstream of the `hi <= lo` / `!(hi > lo)` check guards, and which corrupts
	// `hi = (a->radius + a->height) - camera_radius` into NaN. Before this wave,
	// `hi <= lo` was false for a NaN hi, so this fell through with info->visible left true
	// and NaN vertices written into `q`.
	{
		Atmosphere a;
		atmosphereInit(&a, (double)NAN, ATMO_H, SCALE_H, 90, 140, 210);

		AtmoVertex q[4];
		AtmoBandInfo info;
		const int n = atmosphereBuildBand(&a, GROUND_R + 2000.0, GROUND_R, 20.0,
		                                  SCREEN_W, SCREEN_H, q, &info);
		CHECK_EQ_INT("a NaN a->radius emits no vertices", n, 0);
		CHECK_TRUE("...and is not reported visible", !info.visible);
	}
}
