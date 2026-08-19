// APSIS host tests — sim/heating (Phase 8.4): reentry heat balance.
//
// The two things worth testing hardest are the ones a reader cannot check by eye. The first
// is that the equilibrium the header claims — T_eq = into_craft * P / (mass * skin_c * cool)
// — is really the equilibrium the code reaches, because that expression is the whole
// justification for using a linear cooling term instead of Stefan-Boltzmann. The second is
// the event ordering, because a burn-up and an ignition can land on the SAME frame and the
// caller does very different things with them.
//
// The tuning is pinned too. A reentry that is meant to glow and survive, and one that is
// meant to destroy the craft, are both written down as worked numbers here, so a later
// change to any of the five constants shows up as a failing test naming the case it broke
// rather than as a rocket that quietly stops burning up.

#include <math.h>

#include "test.h"

#include "sim/heating.h"

void test_heating(void);

#define DT (1.0f / 60.0f)

// A reentry the game is meant to survive: the default craft's mass, and a drag force and
// speed in the band 4.5 actually produces on a steep entry.
#define REENTRY_MASS  8500.0f
#define REENTRY_DRAG  85000.0f
#define REENTRY_SPEED 2000.0f

// The closed form from heating.h, written out independently of heating.c so the test is
// checking the code against the DOCUMENTED model rather than against itself.
static float equilibrium(const HeatPolicy *p, float drag, float speed, float mass)
{
	return p->into_craft * (drag * speed) / (mass * p->skin_c * p->cool);
}

// Run `n` frames of heating and return the last event seen.
static HeatEvent run(const HeatPolicy *p, HeatState *hs, int n,
                     float drag, float speed, float mass)
{
	HeatEvent last = HEAT_NONE;
	for (int i = 0; i < n; i++)
		last = heatingUpdate(p, hs, drag, speed, mass, DT);
	return last;
}

void test_heating(void)
{
	const HeatPolicy POL = heatingDefaultPolicy();

	printf("\n-- heating: the policy is the constants --\n");

	CHECK_NEAR_F("into_craft is 2%", POL.into_craft, 0.02f, 0.0f);
	CHECK_NEAR_F("skin_c is the folded 9 J/(kg K), not aluminium's 900", POL.skin_c, 9.0f, 0.0f);
	CHECK_NEAR_F("cool is a 20 s time constant", POL.cool, 0.05f, 0.0f);
	CHECK_NEAR_F("glow starts at 300 K above ambient", POL.glow_t, 300.0f, 0.0f);
	CHECK_NEAR_F("failure at 1800 K above ambient", POL.fail_t, 1800.0f, 0.0f);
	CHECK_TRUE("the glow threshold is below the failure threshold", POL.glow_t < POL.fail_t);

	printf("\n-- heating: nothing happens to a craft that is not flying --\n");

	{
		HeatState hs = { 0 };
		const HeatEvent ev = run(&POL, &hs, 600, 0.0f, 0.0f, REENTRY_MASS);
		CHECK_EQ_INT("ten seconds of zero drag raises no event", (int)ev, (int)HEAT_NONE);
		CHECK_NEAR_F("and leaves the craft at exactly ambient", hs.temp, 0.0f, 0.0f);
		CHECK_TRUE("and not glowing", !hs.glowing);
		CHECK_TRUE("and not failed", !hs.failed);
	}
	{
		// On the pad: real mass, real air, but standing still. `speed` is the factor that
		// must zero the product, and this is the case that catches a model built on rho
		// alone rather than on the drag work.
		HeatState hs = { 0 };
		run(&POL, &hs, 600, 0.0f, 0.0f, REENTRY_MASS);
		CHECK_NEAR_F("a craft sitting on the pad reads exactly 0 K above ambient",
		             hs.temp, 0.0f, 0.0f);
	}

	printf("\n-- heating: one frame, worked by hand --\n");

	{
		// P = 85,000 N * 2,000 m/s = 1.70e8 W.
		// gain = 0.02 * 1.70e8 / (8,500 * 9) / 60 = 44.4444... / 60 = 0.7407407 K.
		// The craft starts at ambient, so the cooling term — which heating.c applies BEFORE
		// the gain — takes 0 to 0 and the frame's whole answer is the gain.
		HeatState hs = { 0 };
		const HeatEvent ev = heatingUpdate(&POL, &hs, REENTRY_DRAG, REENTRY_SPEED,
		                                   REENTRY_MASS, DT);
		TEST_LOG("heating: one 1/60 s frame of a 1.70e8 W entry = %.7f K", (double)hs.temp);
		CHECK_NEAR_F("one frame of a 1.70e8 W entry raises 0.7407407 K",
		             hs.temp, 0.7407407f, 1e-5f);
		CHECK_EQ_INT("and 0.74 K is nowhere near the glow threshold, so no event",
		             (int)ev, (int)HEAT_NONE);
	}

	printf("\n-- heating: the equilibrium the header claims is the one it reaches --\n");

	{
		// Five minutes at a fixed entry condition. The cooling time constant is 20 s, so
		// 300 s is fifteen of them and the approach is complete to well under a kelvin.
		HeatState hs = { 0 };
		run(&POL, &hs, 60 * 300, REENTRY_DRAG, REENTRY_SPEED, REENTRY_MASS);

		const float want = equilibrium(&POL, REENTRY_DRAG, REENTRY_SPEED, REENTRY_MASS);
		TEST_LOG("heating: equilibrium reached %.3f K, closed form %.3f K",
		         (double)hs.temp, (double)want);
		CHECK_NEAR_F("a sustained entry settles on the closed-form equilibrium",
		             hs.temp, want, 0.5f);
		CHECK_NEAR_F("which for the reference entry is 888.9 K above ambient",
		             want, 888.888f, 0.01f);
	}

	printf("\n-- heating: the tuning, pinned as worked cases --\n");

	{
		// THE CASE THE GAME IS BUILT AROUND: a steep entry glows brightly and the craft
		// lives. If a later change to the constants breaks this, the rocket stops burning
		// up on reentry and nothing else says so.
		HeatState hs = { 0 };
		run(&POL, &hs, 60 * 300, REENTRY_DRAG, REENTRY_SPEED, REENTRY_MASS);
		CHECK_TRUE("the reference reentry glows", hs.glowing);
		CHECK_TRUE("and does not destroy the craft", !hs.failed);
		CHECK_TRUE("with real headroom, not by a hair", hs.temp < POL.fail_t * 0.75f);
	}
	{
		// Four times the drag — a much steeper entry on the same craft. T_eq scales
		// linearly with the power, so 888.9 * 4 = 3555.6 K, twice the failure threshold.
		HeatState hs = { 0 };
		const float want = equilibrium(&POL, REENTRY_DRAG * 4.0f, REENTRY_SPEED, REENTRY_MASS);
		CHECK_NEAR_F("four times the drag predicts 3555.6 K", want, 3555.55f, 0.05f);

		int frames = 0;
		while (!hs.failed && frames < 60 * 300) {
			heatingUpdate(&POL, &hs, REENTRY_DRAG * 4.0f, REENTRY_SPEED, REENTRY_MASS, DT);
			frames++;
		}
		TEST_LOG("heating: a 4x-drag entry destroyed the craft after %d frames (%.2f s)",
		         frames, (double)frames * (double)DT);
		CHECK_TRUE("a four-times-steeper entry destroys the craft", hs.failed);
		CHECK_TRUE("and takes long enough to be seen coming, not instantly",
		           (float)frames * DT > 1.0f);
	}

	printf("\n-- heating: the events fire once each, in the right order --\n");

	{
		HeatState hs = { 0 };
		int ignites = 0, burnups = 0, cooleds = 0;
		for (int i = 0; i < 60 * 300; i++) {
			const HeatEvent ev = heatingUpdate(&POL, &hs, REENTRY_DRAG, REENTRY_SPEED,
			                                   REENTRY_MASS, DT);
			if (ev == HEAT_IGNITE) ignites++;
			if (ev == HEAT_BURNUP) burnups++;
			if (ev == HEAT_COOLED) cooleds++;
		}
		CHECK_EQ_INT("a five-minute entry ignites exactly once", ignites, 1);
		CHECK_EQ_INT("and never cools while it is still entering", cooleds, 0);
		CHECK_EQ_INT("and never burns up below the failure threshold", burnups, 0);
	}
	{
		// Heat it past the glow threshold, then take the air away.
		HeatState hs = { 0 };
		run(&POL, &hs, 60 * 60, REENTRY_DRAG, REENTRY_SPEED, REENTRY_MASS);
		CHECK_TRUE("glowing after a minute of entry", hs.glowing);

		int cooleds = 0, frames = 0;
		while (hs.glowing && frames < 60 * 600) {
			if (heatingUpdate(&POL, &hs, 0.0f, 0.0f, REENTRY_MASS, DT) == HEAT_COOLED)
				cooleds++;
			frames++;
		}
		TEST_LOG("heating: stopped glowing %.1f s after the air went away",
		         (double)frames * (double)DT);
		CHECK_EQ_INT("dropping back below the glow threshold reports COOLED exactly once",
		             cooleds, 1);
		CHECK_TRUE("and it takes tens of seconds, not one frame",
		           (float)frames * DT > 5.0f);
	}
	{
		// Ten thousand frames of an entry violent enough to cross BOTH thresholds inside a
		// single frame. The burn-up is the answer that matters, so it must be the one
		// returned, and it must be returned once.
		HeatState hs = { 0 };
		int ignites = 0, burnups = 0;
		for (int i = 0; i < 10000; i++) {
			const HeatEvent ev = heatingUpdate(&POL, &hs, REENTRY_DRAG * 10000.0f,
			                                   REENTRY_SPEED, REENTRY_MASS, DT);
			if (ev == HEAT_IGNITE) ignites++;
			if (ev == HEAT_BURNUP) burnups++;
		}
		CHECK_EQ_INT("crossing both thresholds in one frame reports BURNUP", burnups, 1);
		CHECK_EQ_INT("and does NOT also report an ignition", ignites, 0);
		CHECK_TRUE("and the craft stays failed for the rest of the run", hs.failed);
	}

	printf("\n-- heating: the peak never decays --\n");

	{
		HeatState hs = { 0 };
		run(&POL, &hs, 60 * 120, REENTRY_DRAG, REENTRY_SPEED, REENTRY_MASS);
		const float hot = hs.peak;
		CHECK_TRUE("the peak tracked the temperature up", hot > POL.glow_t);

		run(&POL, &hs, 60 * 600, 0.0f, 0.0f, REENTRY_MASS);
		CHECK_TRUE("ten minutes of cooling really cooled it", hs.temp < 1.0f);
		CHECK_NEAR_F("but the peak is unchanged", hs.peak, hot, 0.0f);
	}

	printf("\n-- heating: garbage in does not produce a NaN craft --\n");

	{
		// A craft mid-rebuild can briefly report a nonsense mass. The heat must be skipped
		// and the COOLING must still run, because a temperature that stops decaying is a
		// glow that never goes out.
		HeatState hs = { 0 };
		run(&POL, &hs, 60 * 120, REENTRY_DRAG, REENTRY_SPEED, REENTRY_MASS);
		const float before = hs.temp;

		for (int i = 0; i < 60; i++)
			heatingUpdate(&POL, &hs, REENTRY_DRAG, REENTRY_SPEED, 0.0f, DT);
		CHECK_TRUE("a zero mass adds no heat", hs.temp <= before);
		CHECK_TRUE("but still cools", hs.temp < before);
		CHECK_TRUE("and leaves a finite temperature", isfinite(hs.temp));
	}
	{
		HeatState hs = { 0 };
		run(&POL, &hs, 60, REENTRY_DRAG, REENTRY_SPEED, REENTRY_MASS);
		const float before = hs.temp;
		heatingUpdate(&POL, &hs, NAN, REENTRY_SPEED, REENTRY_MASS, DT);
		heatingUpdate(&POL, &hs, REENTRY_DRAG, NAN, REENTRY_MASS, DT);
		heatingUpdate(&POL, &hs, REENTRY_DRAG, REENTRY_SPEED, NAN, DT);
		heatingUpdate(&POL, &hs, INFINITY, INFINITY, REENTRY_MASS, DT);
		CHECK_TRUE("NaN and infinite inputs leave a finite temperature", isfinite(hs.temp));
		CHECK_TRUE("and cannot make the craft hotter", hs.temp < before);
	}
	{
		HeatState hs = { 0 };
		run(&POL, &hs, 60, REENTRY_DRAG, REENTRY_SPEED, REENTRY_MASS);
		const float before = hs.temp;
		CHECK_EQ_INT("a NaN dt raises no event",
		             (int)heatingUpdate(&POL, &hs, REENTRY_DRAG, REENTRY_SPEED,
		                                REENTRY_MASS, NAN), (int)HEAT_NONE);
		CHECK_EQ_INT("a zero dt raises no event",
		             (int)heatingUpdate(&POL, &hs, REENTRY_DRAG, REENTRY_SPEED,
		                                REENTRY_MASS, 0.0f), (int)HEAT_NONE);
		CHECK_EQ_INT("a negative dt raises no event",
		             (int)heatingUpdate(&POL, &hs, REENTRY_DRAG, REENTRY_SPEED,
		                                REENTRY_MASS, -1.0f), (int)HEAT_NONE);
		CHECK_NEAR_F("and none of the three changed the temperature", hs.temp, before, 0.0f);
	}
	{
		// A frame LONGER than the 20 s cooling time constant. Explicit cooling would take
		// the temperature negative here, which would read as a craft colder than the air.
		HeatState hs = { 0 };
		run(&POL, &hs, 60 * 120, REENTRY_DRAG, REENTRY_SPEED, REENTRY_MASS);
		heatingCool(&POL, &hs, 1000.0f);
		CHECK_TRUE("a frame far longer than the cooling constant cannot go below ambient",
		           hs.temp >= 0.0f);
		CHECK_TRUE("and lands exactly at ambient", hs.temp == 0.0f);
	}

	printf("\n-- heating: cooling can only ever cool --\n");

	{
		HeatState hs = { 0 };
		run(&POL, &hs, 60 * 120, REENTRY_DRAG, REENTRY_SPEED, REENTRY_MASS);

		int ignites = 0, burnups = 0, cooleds = 0;
		float prev = hs.temp;
		bool monotone = true;
		for (int i = 0; i < 60 * 600; i++) {
			const HeatEvent ev = heatingCool(&POL, &hs, DT);
			if (ev == HEAT_IGNITE) ignites++;
			if (ev == HEAT_BURNUP) burnups++;
			if (ev == HEAT_COOLED) cooleds++;
			if (hs.temp > prev) monotone = false;
			prev = hs.temp;
		}
		CHECK_TRUE("heatingCool never raises the temperature on any frame", monotone);
		CHECK_EQ_INT("heatingCool can never ignite", ignites, 0);
		CHECK_EQ_INT("heatingCool can never burn up", burnups, 0);
		CHECK_EQ_INT("but it does report the one frame the glow goes out", cooleds, 1);
		CHECK_TRUE("and it never leaves the craft failed", !hs.failed);
	}

	printf("\n-- heating: the glow ramp the drawing layer reads --\n");

	{
		HeatState hs = { 0 };

		hs.temp = 0.0f;
		CHECK_NEAR_F("ambient is glow 0", heatingGlow(&POL, &hs), 0.0f, 0.0f);

		hs.temp = POL.glow_t;
		CHECK_NEAR_F("exactly at the glow threshold is glow 0",
		             heatingGlow(&POL, &hs), 0.0f, 0.0f);

		hs.temp = POL.fail_t;
		CHECK_NEAR_F("exactly at the failure threshold is glow 1",
		             heatingGlow(&POL, &hs), 1.0f, 0.0f);

		hs.temp = 0.5f * (POL.glow_t + POL.fail_t);
		CHECK_NEAR_F("halfway between them is glow 0.5",
		             heatingGlow(&POL, &hs), 0.5f, 1e-6f);

		hs.temp = POL.fail_t * 100.0f;
		CHECK_NEAR_F("far past failure is clamped to 1", heatingGlow(&POL, &hs), 1.0f, 0.0f);

		hs.temp = -100.0f;
		CHECK_NEAR_F("below ambient is clamped to 0", heatingGlow(&POL, &hs), 0.0f, 0.0f);

		// The ramp must be monotone across the whole band, or the glow would brighten and
		// dim again on a steady entry.
		bool monotone = true;
		float prev = -1.0f;
		for (int i = 0; i <= 200; i++) {
			hs.temp = (float)i * 20.0f;
			const float g = heatingGlow(&POL, &hs);
			if (g < prev) monotone = false;
			prev = g;
		}
		CHECK_TRUE("the ramp is monotone from ambient to well past failure", monotone);
	}
	{
		// A degenerate policy: the two thresholds equal. It must not divide by zero, and
		// the answer must still be a usable 0-or-1.
		HeatPolicy deg = POL;
		deg.fail_t = deg.glow_t;

		HeatState hs = { 0 };
		hs.temp = deg.glow_t - 1.0f;
		CHECK_NEAR_F("a zero-width glow band below the threshold is 0",
		             heatingGlow(&deg, &hs), 0.0f, 0.0f);
		hs.temp = deg.glow_t;
		CHECK_NEAR_F("a zero-width glow band at the threshold is 1",
		             heatingGlow(&deg, &hs), 1.0f, 0.0f);
	}
}
