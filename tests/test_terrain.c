// APSIS host tests — radial heightmap (Phase 3.1).
//
// What is actually worth asserting about a noise function is not "does it produce the
// numbers I expected" — it produces whatever the hash produces, and pinning those down
// tests nothing. What matters is the set of properties the rest of the game is going to
// depend on:
//
//   - It is DETERMINISTIC, or the 3DS and the host disagree about where the ground is.
//   - It is PERIODIC over 2*PI, or there is a permanent cliff at one longitude.
//   - It is CONTINUOUS, or the terrain strip has holes in it.
//   - It stays inside a stated ENVELOPE, or the horizon cull in 3.3 clips the ground.
//   - The three terms actually DO something — each is switched off in turn and the
//     surface has to change measurably. Without those controls this file would pass
//     just as happily against a generator that returns 0.0.

#include <stdio.h>
#include <time.h>

#include "test.h"

#include "sim/terrain.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define TWO_PI 6.28318530717958647693

// Earth at the 1:20 system scale APSIS uses: 6371 km / 20.
#define PLANET_R 318550.0
#define SEED     0x5f3759dfU

void test_terrain(void);

// Peak-to-peak height over a full revolution, used as "how much terrain is there".
static float sweepRange(const Terrain *t, int samples, float *out_min, float *out_max)
{
	float lo = 1e30f, hi = -1e30f;
	for (int i = 0; i < samples; i++) {
		const float h = terrainHeight(t, TWO_PI * (double)i / (double)samples);
		if (h < lo) lo = h;
		if (h > hi) hi = h;
	}
	if (out_min) *out_min = lo;
	if (out_max) *out_max = hi;
	return hi - lo;
}

void test_terrain(void)
{
	printf("\n-- 3.1 radial heightmap --\n");

	Terrain t;
	terrainInit(&t, PLANET_R, SEED);

	// ---------------------------------------------------------------------------
	// 1. Determinism — the same angle twice, and a rebuilt planet.
	// ---------------------------------------------------------------------------
	{
		const double a = 1.234567;
		const float  h1 = terrainHeight(&t, a);
		const float  h2 = terrainHeight(&t, a);
		CHECK_TRUE("the same angle gives bit-identical height twice", h1 == h2);

		Terrain rebuilt;
		terrainInit(&rebuilt, PLANET_R, SEED);
		CHECK_TRUE("the same seed rebuilds a bit-identical planet",
		           terrainHeight(&rebuilt, a) == h1);

		// The control. Without this, a generator that ignored its seed entirely would
		// sail through both assertions above.
		Terrain other;
		terrainInit(&other, PLANET_R, SEED + 1u);
		CHECK_TRUE("a different seed gives a different planet",
		           terrainHeight(&other, a) != h1);
	}

	// ---------------------------------------------------------------------------
	// 2. Periodicity — the seam at 0 / 2*PI.
	// ---------------------------------------------------------------------------
	{
		float worst = 0.0f;
		for (int i = 0; i < 64; i++) {
			const double a = TWO_PI * (double)i / 64.0;
			const float  h0 = terrainHeight(&t, a);
			const float  h1 = terrainHeight(&t, a + TWO_PI);
			const float  h2 = terrainHeight(&t, a - TWO_PI * 3.0);
			float d = fabsf(h1 - h0);
			if (fabsf(h2 - h0) > d) d = fabsf(h2 - h0);
			if (d > worst) worst = d;
		}
		// Not exactly zero: adding 2*PI to a double angle and taking the fractional
		// part back out loses a few ULPs of the argument, and the noise amplifies that
		// by its own slope. A millimetre on a 318 km planet is rounding, not a seam.
		CHECK_TRUE("height is periodic in 2*PI, including negative winds",
		           worst < 1e-3f);
		TEST_LOG("      (worst wrap difference: %.3e m)\n", (double)worst);

		// And the seam itself, approached from both sides.
		const float below = terrainHeight(&t, TWO_PI - 1e-7);
		const float above = terrainHeight(&t, 1e-7);
		CHECK_NEAR_F("no cliff at the 0 / 2*PI seam", below, above, 0.05f);
	}

	// ---------------------------------------------------------------------------
	// 3. Continuity — no cliffs anywhere.
	// ---------------------------------------------------------------------------
	{
		// 200,000 samples is about one every 10 m of ground on this planet, which is
		// finer than the terrain strip will ever be tessellated, so any step this
		// misses cannot appear on screen either.
		const int N = 200000;
		const double step = TWO_PI / (double)N;

		float worst_step = 0.0f;
		double worst_at = 0.0;
		float prev = terrainHeight(&t, 0.0);

		for (int i = 1; i <= N; i++) {
			const double a = step * (double)i;
			const float  h = terrainHeight(&t, a);
			const float  d = fabsf(h - prev);
			if (d > worst_step) { worst_step = d; worst_at = a; }
			prev = h;
		}

		// The steepest legitimate feature is a crater wall. The narrowest crater is
		// 0.004 rad wide on a 318 km planet — 1.3 km of ground — and about 200 m deep,
		// so the true worst slope is around 0.3 m per 10 m step. 5 m of step allows an
		// order of magnitude of headroom and would still catch any real discontinuity,
		// which would be hundreds of metres.
		CHECK_TRUE("no discontinuity anywhere on the surface", worst_step < 5.0f);
		TEST_LOG("      (worst step over %d samples: %.4f m at %.4f rad)\n",
		         N, (double)worst_step, worst_at);
	}

	// ---------------------------------------------------------------------------
	// 4. The envelope the horizon cull will trust.
	// ---------------------------------------------------------------------------
	{
		float lo, hi;
		const float range = sweepRange(&t, 200000, &lo, &hi);

		CHECK_TRUE("every sample sits below terrainMaxHeight", hi <= terrainMaxHeight(&t));
		CHECK_TRUE("every sample sits above terrainMinHeight", lo >= terrainMinHeight(&t));

		// A conservative bound is only useful if it is not absurd — a bound 100x the
		// real terrain would make the horizon cull draw the whole planet.
		CHECK_TRUE("the envelope is conservative but not useless",
		           (terrainMaxHeight(&t) - terrainMinHeight(&t)) < range * 8.0f);

		TEST_LOG("      (terrain %.1f m .. %.1f m; envelope %.1f m .. %.1f m)\n",
		         (double)lo, (double)hi,
		         (double)terrainMinHeight(&t), (double)terrainMaxHeight(&t));
		TEST_LOG("      (peak-to-peak %.1f m on a %.0f km radius = %.2f%%)\n",
		         (double)range, PLANET_R / 1000.0,
		         (double)range * 100.0 / PLANET_R);
	}

	// ---------------------------------------------------------------------------
	// 5. Each of the three terms does something. These are the controls.
	// ---------------------------------------------------------------------------
	{
		float lo, hi;
		const float full = sweepRange(&t, 20000, &lo, &hi);

		// Craters off.
		Terrain no_craters = t;
		no_craters.crater_count = 0;
		float clo, chi;
		const float noise_only = sweepRange(&no_craters, 20000, &clo, &chi);
		CHECK_TRUE("craters are what make the deepest point deep", lo < clo - 100.0f);
		TEST_LOG("      (deepest with craters %.1f m, without %.1f m)\n",
		         (double)lo, (double)clo);

		// fBm off — measured with the craters ALREADY off. Measuring it against the
		// full surface does not work and is the first thing this test got wrong: the
		// deepest crater is 2228 m and the whole fBm is 636 m, so peak-to-peak barely
		// moves when the noise goes away and the assertion fails on a working
		// generator. Isolate the term instead of hoping it dominates.
		Terrain flat = no_craters;
		flat.noise_amp = 0.0f;
		const float nothing = sweepRange(&flat, 20000, NULL, NULL);

		CHECK_TRUE("with fBm and craters both off the surface is exactly flat",
		           nothing == 0.0f);
		CHECK_TRUE("the fBm is what supplies the surface's general shape",
		           noise_only > 100.0f);
		TEST_LOG("      (fBm alone spans %.1f m; with it off, %.1f m)\n",
		         (double)noise_only, (double)nothing);

		// Plains mask off — pin the roughness at 1 everywhere and the surface must get
		// rougher, because the mask can only ever reduce it.
		Terrain no_mask = t;
		no_mask.plains_floor = 1.0f;
		const float without_mask = sweepRange(&no_mask, 20000, NULL, NULL);
		CHECK_TRUE("the plains mask is holding roughness down somewhere",
		           without_mask > full);
		TEST_LOG("      (range with mask %.1f m, mask disabled %.1f m)\n",
		         (double)full, (double)without_mask);
	}

	// ---------------------------------------------------------------------------
	// 6. The plains mask makes flat REGIONS, not just flat points.
	// ---------------------------------------------------------------------------
	{
		// Slide a window a tenth of a revolution wide around the planet and record the
		// roughest and smoothest window. If the mask worked, those differ by a lot; if
		// the mask were a no-op the surface would be statistically uniform and they
		// would be close.
		const int W = 512;
		const int windows = 64;
		float roughest = 0.0f, smoothest = 1e30f;

		for (int w = 0; w < windows; w++) {
			const double base = TWO_PI * (double)w / (double)windows;
			float lo = 1e30f, hi = -1e30f;
			for (int i = 0; i < W; i++) {
				const double a = base + (TWO_PI / 10.0) * (double)i / (double)W;
				const float  h = terrainHeight(&t, a);
				if (h < lo) lo = h;
				if (h > hi) hi = h;
			}
			const float r = hi - lo;
			if (r > roughest)  roughest  = r;
			if (r < smoothest) smoothest = r;
		}

		CHECK_TRUE("there are genuinely flat regions and genuinely rough ones",
		           roughest > smoothest * 3.0f);
		TEST_LOG("      (roughest window %.1f m, smoothest %.1f m, ratio %.1fx)\n",
		         (double)roughest, (double)smoothest,
		         (double)(roughest / smoothest));
	}

	// ---------------------------------------------------------------------------
	// 7. Cost. A HOST number — see HARDWARE-TESTS.md.
	// ---------------------------------------------------------------------------
	{
		const int N = 100000;
		volatile float sink = 0.0f;

		const clock_t c0 = clock();
		for (int i = 0; i < N; i++)
			sink += terrainHeight(&t, TWO_PI * (double)i / (double)N);
		const clock_t c1 = clock();

		const double ms_each = 1000.0 * (double)(c1 - c0) / (double)CLOCKS_PER_SEC
		                     / (double)N;

		// P24, wave 7 — THE TAUTOLOGY. `sink != 0.0f || sink == 0.0f` is true for every
		// float sink can hold, including NaN, so it could never go red and proved nothing
		// about the loop it sat under.
		//
		// The honest replacement leans on section 4's own envelope: every terrainHeight
		// sample this file has ever taken is checked there to sit inside
		// [terrainMinHeight, terrainMaxHeight], so a sum of N such samples is bounded
		// elementwise inside [N * min, N * max] — a real mathematical fact about this
		// accumulator's inputs, not a re-implementation of terrainHeight. `slack` is not
		// a fudge for the assertion to pass; it is the float32 accumulator's own rounding
		// budget — up to N additions of a term as large as the envelope, each carrying
		// FLT_EPSILON of relative error.
		//
		// This is weaker than "prove the loop was not optimised away" — a compiler that
		// discarded the loop entirely and left sink at 0.0f would still pass, since 0
		// sits inside an envelope that straddles the datum. It is not weaker than the
		// line it replaces, which could not fail for ANY value at all. An absent check
		// would be more honest than one that cannot fail; this one can, and the proof is
		// below.
		CHECK_TRUE("the sink is finite, so the accumulator itself did not overflow or NaN",
		           isfinite(sink));
		{
			const float lo_bound = (float)N * terrainMinHeight(&t);
			const float hi_bound = (float)N * terrainMaxHeight(&t);
			const float slack = (float)N * 1e-6f *
			    (fabsf(terrainMinHeight(&t)) + fabsf(terrainMaxHeight(&t)));
			CHECK_TRUE("the sink falls inside the envelope its own N samples must sum within",
			           sink >= lo_bound - slack && sink <= hi_bound + slack);
			TEST_LOG("      (sink %.1f, envelope [%.1f, %.1f] over %d samples)\n",
			         (double)sink, (double)lo_bound, (double)hi_bound, N);
		}
		TEST_LOG("      (%.5f ms per sample on host; a 512-vertex chunk = %.4f ms)\n",
		         ms_each, ms_each * 512.0);
	}
}
