// APSIS host tests — terrain LOD, horizon cull and backface reject (Phase 3.3).
//
// PLAN.md 3.3's verification is one sentence: *"terrain vertex count stays within a
// narrow band from orbit to landed."* That is a whole-zoom-range property, so the test
// is a sweep through seven real viewpoints — standing on the ground, hovering, climbing,
// in the upper atmosphere, in low orbit, in high orbit, and far enough out that the
// planet is a disc — and an assertion on the spread of the counts.
//
// The control that makes it mean anything is the same sweep with the LOD switched off.
// Without it, "the vertex count is roughly constant" is a claim about nothing: a
// generator that emitted 60 vertices whatever you asked it would also pass.

#include <stdio.h>

#include "test.h"

#include "sim/terrain_view.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define TWO_PI 6.28318530717958647693

#define PLANET_R    318550.0
#define SEED        0x5f3759dfU

// 16384 level-0 chunks: 2*PI*R/(16384*64) = 1.9088 m between samples at the finest level.
// The chunk COUNT is an index space, not storage: the cache still holds 32 chunks
// whatever this is, so the finer grid costs nothing but a larger maximum level.
//
// ⚠ CORRECTED 2026-08-18. This comment used to justify the number by VERTEX PITCH IN
// PIXELS — "4096 gives 7.6 m, which at 0.25 m/px is 30 px per segment, a visibly faceted
// horizon". That reasoning is wrong and section 8 below is the measurement that killed
// it. Pitch is not faceting. What makes a silhouette look polygonal is the SAGITTA: how
// far the emitted chord departs from the true curve, perpendicular to it. terrain.h says
// the height function is band-limited to "a few kilometres" on this planet, so a chord
// tens of pixels long still tracks the curve to a fraction of a pixel. Measured, the
// worst sagitta anywhere in the zoom range is 0.26 px — a chord 39 px long at the closest
// zoom deviates by 0.03 px. Raising BASE_CHUNKS to 262144 was tried and is strictly
// worse: at 0.05 m/px it emits 195 rungs instead of 13, fifteen times the vertices, to
// move the sagitta from 0.005 px to 0.008 px. 16384 stays because it is measured good
// enough, not because 4096 was measured bad.
#define BASE_CHUNKS 16384

#define SCREEN_W 400
#define SCREEN_H 240

#define MAX_RUNGS 1024

typedef struct {
	const char *name;
	double      altitude;   // metres above the reference radius
	double      mpp;
} Viewpoint;

// The zoom at each altitude is NOT arbitrary. The first version of this table paired
// 600 km up with 2500 m/px, which puts the screen's half-diagonal at 583 km while the
// ground is 600 km away — the planet is genuinely off screen, and the strip correctly
// returned nothing. A viewpoint that cannot see the planet tests nothing about LOD, so
// each row here is chosen so the half-diagonal (233 * mpp metres) comfortably exceeds
// the altitude. The last row goes further still: 2799 km of half-diagonal against a
// camera 2000 km up on a 318 km planet puts the WHOLE disc on screen, which is the case
// the horizon cull gets wrong (see the warning in terrain_view.h).
static const Viewpoint VIEWS[] = {
	{ "landed",        5.0,      0.25 },
	{ "hover",       200.0,      1.0  },
	{ "launch",     5000.0,     60.0  },
	{ "upper atmo", 50000.0,    400.0  },
	{ "low orbit", 150000.0,   1200.0  },
	{ "high orbit",600000.0,   4000.0  },
	{ "far",      2000000.0,  12000.0  },
};
#define NVIEWS ((int)(sizeof(VIEWS) / sizeof(VIEWS[0])))

void test_terrain_view(void);

static TerrainView viewAt(const Viewpoint *vp, double theta)
{
	TerrainView v;
	const double r = PLANET_R + vp->altitude;
	// Through the real initialiser, so the sweep runs on exactly the settings the
	// renderer uses. Section 4 flips cull_horizon by hand where C5 is under test.
	terrainViewInit(&v, wv(r * cos(theta), r * sin(theta)), vp->mpp, SCREEN_W, SCREEN_H);
	return v;
}

// Worst perpendicular deviation, in PIXELS, between the emitted polyline and the true
// terrainRadiusAt curve — the number that actually decides whether the horizon reads as
// curved or as a row of flats. `stride` skips vertices: 1 measures the strip as drawn,
// and anything larger deliberately coarsens it, which is how section 8's control proves
// this probe can go red at all.
//
// Each chord is sampled at 32 interior points; the distance is the standard
// |cross(P - A, B - A)| / |B - A|, divided by mpp to land in pixels.
static double worstSagittaPx(const Terrain *t, const TerrainView *v,
                             const TerrainStripPoint *p, int n, int stride,
                             double *worst_pitch_px)
{
	double worst = 0.0;

	for (int i = 0; i + stride < n; i += stride) {
		const double ax = (double)p[i].surface.x + v->camera.x;
		const double ay = (double)p[i].surface.y + v->camera.y;
		const double bx = (double)p[i + stride].surface.x + v->camera.x;
		const double by = (double)p[i + stride].surface.y + v->camera.y;

		const double ex = bx - ax, ey = by - ay;
		const double len = sqrt(ex * ex + ey * ey);
		if (len <= 0.0)
			continue;

		if (worst_pitch_px && len / v->mpp > *worst_pitch_px)
			*worst_pitch_px = len / v->mpp;

		// Walk the TRUE curve between the two endpoints' angles, not between the
		// endpoints themselves — the curve is a function of angle, so that is the
		// thing the chord is standing in for.
		const double a0 = atan2(ay, ax);
		double da = atan2(by, bx) - a0;
		while (da >  M_PI) da -= TWO_PI;
		while (da < -M_PI) da += TWO_PI;

		for (int s = 1; s < 32; s++) {
			const double th = a0 + da * ((double)s / 32.0);
			const double r  = terrainRadiusAt(t, th);
			const double d  = fabs((r * cos(th) - ax) * ey - (r * sin(th) - ay) * ex)
			                  / len / v->mpp;
			if (d > worst)
				worst = d;
		}
	}

	return worst;
}

void test_terrain_view(void)
{
	printf("\n-- 3.3 terrain LOD / horizon cull / backface reject --\n");

	Terrain t;
	terrainInit(&t, PLANET_R, SEED);

	TerrainCache cache;
	terrainCacheInit(&cache, &t, BASE_CHUNKS);

	static TerrainStripPoint rungs[MAX_RUNGS];

	// ---------------------------------------------------------------------------
	// 1. THE PLAN'S TEST — the vertex count across the whole zoom range.
	// ---------------------------------------------------------------------------
	int lo_v = 1 << 30, hi_v = 0;
	int total_truncated = 0;
	int all_visible = 1;

	{
		TEST_LOG("      %-11s %6s %5s %7s %7s %6s %6s %6s\n",
		         "view", "m/px", "lod", "arc rad", "chunks", "verts", "bface", "degen");

		for (int i = 0; i < NVIEWS; i++) {
			terrainCacheBeginFrame(&cache);

			const TerrainView v = viewAt(&VIEWS[i], 1.0);
			TerrainStripInfo info;
			terrainBuildStrip(&cache, &v, rungs, MAX_RUNGS, &info);

			if (info.vertices < lo_v) lo_v = info.vertices;
			if (info.vertices > hi_v) hi_v = info.vertices;
			total_truncated += info.truncated;
			if (!info.visible) all_visible = 0;

			TEST_LOG("      %-11s %6.0f %5d %7.4f %7d %6d %6d %6d\n",
			         VIEWS[i].name, VIEWS[i].mpp, info.level,
			         info.arc1 - info.arc0, info.chunks_used, info.vertices,
			         info.rejected_backface, info.rejected_degenerate);
		}

		CHECK_TRUE("the planet is visible from every viewpoint", all_visible);
		CHECK_EQ_INT("no viewpoint overflowed the vertex buffer", total_truncated, 0);
		// ⚠ THIS IS A SEVEN-POINT SAMPLE OF A SAWTOOTH, NOT THE FULL SPREAD. The LOD
		// level is a ROUNDED log2, so between two level switches the vertex spacing
		// swings a full factor of two by construction (sqrt(2) either side of the 3 px
		// target). Seven viewpoints land where they land: they measure 118..308, a
		// 2.61x spread. tests/test_camera.c sweeps every frame of the whole zoom range
		// and measures 92..434, and asserts 5x for exactly that reason. Both numbers
		// are right; 3x here is the bound this table can hold, not the bound the
		// renderer respects. The absolute 600-vertex budget below is the real claim.
		CHECK_TRUE("vertex count stays within a narrow band from orbit to landed",
		           hi_v <= lo_v * 3);
		CHECK_TRUE("the worst viewpoint still fits a sane budget", hi_v <= 600);

		TEST_LOG("      (vertices %d .. %d across the whole zoom range, spread %.2fx)\n",
		         lo_v, hi_v, (double)hi_v / (double)lo_v);
	}

	// ---------------------------------------------------------------------------
	// 2. The control — the same sweep with the LOD unable to leave level 0.
	// ---------------------------------------------------------------------------
	{
		// A copy of the cache with its level ceiling pinned at 0. Copying rather than
		// mutating the real one keeps the sweep above reproducible.
		static TerrainCache pinned;
		pinned = cache;
		pinned.max_level = 0;

		int worst = 0;
		for (int i = 0; i < NVIEWS; i++) {
			terrainCacheBeginFrame(&pinned);
			const TerrainView v = viewAt(&VIEWS[i], 1.0);
			TerrainStripInfo info;
			terrainBuildStrip(&pinned, &v, rungs, MAX_RUNGS, &info);
			if (info.considered > worst)
				worst = info.considered;
		}

		// `considered` rather than `vertices`, because the buffer cap would hide the
		// real explosion behind a truncation count.
		CHECK_TRUE("without LOD the count explodes at wide zoom", worst > 20000);
		TEST_LOG("      (level 0 forced: worst viewpoint considers %d samples, "
		         "against %d vertices with LOD)\n", worst, hi_v);
	}

	// ---------------------------------------------------------------------------
	// 3. The LOD level itself — one step per doubling of the zoom.
	// ---------------------------------------------------------------------------
	{
		TerrainView a = viewAt(&VIEWS[4], 1.0);
		TerrainView b = a;
		b.mpp = a.mpp * 2.0;
		TerrainView d = a;
		d.mpp = a.mpp * 0.5;

		const int la = terrainViewLevel(&cache, &a);
		const int lb = terrainViewLevel(&cache, &b);
		const int ld = terrainViewLevel(&cache, &d);

		CHECK_EQ_INT("doubling the zoom-out raises the LOD level by exactly one",
		             lb, la + 1);
		CHECK_EQ_INT("halving it lowers the level by exactly one", ld, la - 1);

		// The level is clamped, not allowed to run off either end.
		TerrainView tiny = a;
		tiny.mpp = 1e-6;
		CHECK_EQ_INT("absurdly close zoom clamps at the finest level",
		             terrainViewLevel(&cache, &tiny), 0);
		TerrainView huge = a;
		huge.mpp = 1e9;
		CHECK_EQ_INT("absurdly far zoom clamps at the coarsest level",
		             terrainViewLevel(&cache, &huge), cache.max_level);
	}

	// ---------------------------------------------------------------------------
	// 4. C5 — the horizon cull, and the reason it is off by default.
	// ---------------------------------------------------------------------------
	{
		terrainCacheBeginFrame(&cache);
		TerrainView v = viewAt(&VIEWS[5], 1.0);   // high orbit
		v.cull_horizon = true;
		TerrainStripInfo info;
		terrainBuildStrip(&cache, &v, rungs, MAX_RUNGS, &info);

		const double rc = PLANET_R + VIEWS[5].altitude;
		const double r_min = PLANET_R + (double)terrainMinHeight(&t);
		const double expect = acos(r_min / rc);

		CHECK_NEAR_D("the horizon half-angle matches acos(r_min / rc)",
		             info.horizon_half_angle, expect, 1e-12);
		CHECK_TRUE("with C5 on, less than half the planet is walked at all",
		           (info.arc1 - info.arc0) < M_PI);

		// The cull has to be conservative in the safe direction: using the MINIMUM
		// possible radius must give a WIDER horizon than using the true radius, so it
		// can only ever keep hidden ground, never hide visible ground.
		CHECK_TRUE("the horizon bound errs towards keeping ground, not hiding it",
		           expect > acos(PLANET_R / rc));
		TEST_LOG("      (high orbit: horizon %.4f rad, conservative by %.4f rad "
		         "= %.0f km of ground)\n",
		         expect, expect - acos(PLANET_R / rc),
		         (expect - acos(PLANET_R / rc)) * PLANET_R / 1000.0);

		// --- and now the case that says C5 must not be on ---
		// From far enough out the whole planet is inside the screen, so a correct 2D
		// orthographic render shows a complete disc. The strip fills from the surface
		// down to the planet centre, so the arc it walks IS the fraction of the disc
		// that gets filled. If C5 caps that arc, the rest of the disc is simply not
		// drawn — a wedge missing out of the planet, which no amount of LOD fixes.
		// The decision is that the renderer leaves C5 off, so the initialiser has to say
		// so. Without this, someone flipping the default gets a broken planet and a
		// green suite, because every other test sets the flag explicitly.
		TerrainView fresh;
		terrainViewInit(&fresh, wv(PLANET_R + 1000.0, 0.0), 10.0, SCREEN_W, SCREEN_H);
		CHECK_TRUE("terrainViewInit leaves the horizon cull off", !fresh.cull_horizon);

		terrainCacheBeginFrame(&cache);
		TerrainView off = viewAt(&VIEWS[6], 1.0);       // far — whole planet on screen
		TerrainStripInfo i_off;
		terrainBuildStrip(&cache, &off, rungs, MAX_RUNGS, &i_off);

		terrainCacheBeginFrame(&cache);
		TerrainView on = off;
		on.cull_horizon = true;
		TerrainStripInfo i_on;
		terrainBuildStrip(&cache, &on, rungs, MAX_RUNGS, &i_on);

		const double arc_off = i_off.arc1 - i_off.arc0;
		const double arc_on  = i_on.arc1  - i_on.arc0;

		CHECK_NEAR_D("with C5 off, a fully on-screen planet walks the complete circle",
		             arc_off, TWO_PI, 1e-9);
		CHECK_TRUE("with C5 on, the same view walks well under the complete circle",
		           arc_on < TWO_PI * 0.75);
		TEST_LOG("      (far view, whole planet on screen: C5 off walks %.4f rad "
		         "for %d vertices; C5 on walks %.4f rad for %d — %.0f%% of the disc "
		         "missing, saving %d vertices)\n",
		         arc_off, i_off.vertices, arc_on, i_on.vertices,
		         100.0 * (1.0 - arc_on / arc_off),
		         i_off.vertices - i_on.vertices);
	}

	// ---------------------------------------------------------------------------
	// 5. C8 — the rejects earn their place, WHEN the horizon assumption is taken.
	// ---------------------------------------------------------------------------
	//
	// The backface reject is the exact per-vertex form of C5, so it only does anything
	// when C5 is enabled — the sweep is run with the flag on for that reason. Its value
	// is largest exactly where C5's conservatism is worst: low down, zoomed out, where
	// the envelope's 8 km of slack spans many samples.
	{
		int rejected_anywhere = 0;
		int considered_total = 0, emitted_total = 0;

		for (int i = 0; i < NVIEWS; i++) {
			terrainCacheBeginFrame(&cache);
			TerrainView v = viewAt(&VIEWS[i], 1.0);
			v.cull_horizon = true;
			TerrainStripInfo info;
			terrainBuildStrip(&cache, &v, rungs, MAX_RUNGS, &info);
			rejected_anywhere += info.rejected_backface + info.rejected_degenerate;
			considered_total  += info.considered;
			emitted_total     += info.points;
		}

		CHECK_EQ_INT("every considered sample is either emitted or rejected",
		             considered_total,
		             emitted_total + rejected_anywhere);

		// MEASURED, and initially asserted the other way round: across all seven sweep
		// viewpoints the rejects remove NOTHING. That is not a broken test and not dead
		// code — it is what the arithmetic says. C5's conservatism is the 8.2 km the
		// height envelope reaches below datum, which at high orbit is 0.0095 rad of
		// arc, while the LOD step at that zoom is 0.049 rad. The slack is a fifth of one
		// sample, so usually no sample lands in it. Everywhere closer in, the screen
		// bound is tighter than the horizon and there is nothing past it to reject.
		CHECK_EQ_INT("across the sweep the rejects find nothing left to remove",
		             rejected_anywhere, 0);
		TEST_LOG("      (%d samples considered across all views, %d emitted, "
		         "%d rejected = %.1f%%)\n",
		         considered_total, emitted_total, rejected_anywhere,
		         100.0 * (double)rejected_anywhere / (double)considered_total);

		// The worst case for C5's conservatism: 100 m up, zoomed right out. The
		// envelope horizon allows a huge arc; the true horizon at that altitude is
		// sqrt(2*R*h) = 8 km of ground either way. Almost everything C5 lets through
		// is genuinely over the horizon, and C8 is what removes it.
		terrainCacheBeginFrame(&cache);
		TerrainView low;
		terrainViewInit(&low, wv(PLANET_R + 100.0, 0.0), 500.0, SCREEN_W, SCREEN_H);
		low.cull_horizon = true;
		TerrainStripInfo li;
		terrainBuildStrip(&cache, &low, rungs, MAX_RUNGS, &li);

		CHECK_TRUE("low and zoomed out, the backface reject removes most of the arc",
		           li.rejected_backface > li.points);
		TEST_LOG("      (100 m up at 500 m/px: %d samples considered, %d rejected as "
		         "backfacing, %d kept)\n",
		         li.considered, li.rejected_backface, li.points);
	}

	// ---------------------------------------------------------------------------
	// 6. The strip itself is well formed.
	// ---------------------------------------------------------------------------
	{
		terrainCacheBeginFrame(&cache);
		const TerrainView v = viewAt(&VIEWS[2], 1.0);   // launch
		TerrainStripInfo info;
		const int n = terrainBuildStrip(&cache, &v, rungs, MAX_RUNGS, &info);

		CHECK_TRUE("the strip has enough rungs to make triangles", n >= 2);

		int inner_outside = 0, duplicate = 0, non_finite = 0;
		for (int i = 0; i < n; i++) {
			// The skirt vertex must sit strictly closer to the planet centre than its
			// surface vertex, or the triangle it makes is inverted.
			const wvec2 s = wv((double)rungs[i].surface.x + v.camera.x,
			                   (double)rungs[i].surface.y + v.camera.y);
			const wvec2 q = wv((double)rungs[i].inner.x + v.camera.x,
			                   (double)rungs[i].inner.y + v.camera.y);
			if (wvLen(q) >= wvLen(s))
				inner_outside++;

			if (!isfinite(rungs[i].surface.x) || !isfinite(rungs[i].surface.y) ||
			    !isfinite(rungs[i].inner.x)   || !isfinite(rungs[i].inner.y))
				non_finite++;

			if (i > 0 &&
			    rungs[i].surface.x == rungs[i - 1].surface.x &&
			    rungs[i].surface.y == rungs[i - 1].surface.y)
				duplicate++;
		}

		CHECK_EQ_INT("every skirt vertex is inside its surface vertex", inner_outside, 0);
		CHECK_EQ_INT("no vertex is NaN or infinite", non_finite, 0);
		CHECK_EQ_INT("no two consecutive surface vertices coincide", duplicate, 0);

		// The skirt has to clear the bottom of the screen or the fill shows a gap.
		const double half_diag =
			0.5 * sqrt((double)(SCREEN_W * SCREEN_W + SCREEN_H * SCREEN_H)) * v.mpp;
		int too_shallow = 0;
		for (int i = 0; i < n; i++) {
			const double d = sqrt((double)rungs[i].inner.x * (double)rungs[i].inner.x +
			                      (double)rungs[i].inner.y * (double)rungs[i].inner.y);
			if (d < half_diag)
				too_shallow++;
		}
		CHECK_EQ_INT("the skirt reaches past the screen edge everywhere", too_shallow, 0);
	}

	// ---------------------------------------------------------------------------
	// 7. It behaves the same everywhere on the planet, including across the seam.
	// ---------------------------------------------------------------------------
	{
		int lo = 1 << 30, hi = 0;
		for (int i = 0; i < 720; i++) {
			terrainCacheBeginFrame(&cache);
			const double theta = TWO_PI * (double)i / 720.0 - M_PI;   // spans the seam
			const TerrainView v = viewAt(&VIEWS[3], theta);
			TerrainStripInfo info;
			terrainBuildStrip(&cache, &v, rungs, MAX_RUNGS, &info);
			if (info.vertices < lo) lo = info.vertices;
			if (info.vertices > hi) hi = info.vertices;
		}
		CHECK_TRUE("vertex count is stable all the way round the planet",
		           hi <= lo + 8);
		TEST_LOG("      (720 camera angles including the seam: %d .. %d vertices)\n",
		         lo, hi);
	}

	// ---------------------------------------------------------------------------
	// 8. HOW CURVED DOES THE HORIZON ACTUALLY LOOK — the sagitta sweep.
	//
	// This exists because the BASE_CHUNKS comment at the top of this file was wrong
	// for two days, and wrong in a way that reads as obviously right: it judged the
	// terrain's smoothness by the vertex PITCH in pixels. Pitch is not what the eye
	// sees. A 40 px chord across a curve that only bends by a hundredth of a pixel
	// over that span is invisible; a 3 px chord across a sharp corner is not.
	//
	// The measurement is here, permanently, so the claim can never again be
	// re-derived from pitch. If someone changes BASE_CHUNKS, TERRAIN_TARGET_PX, the
	// noise octaves or the LOD rounding, this is the check that notices.
	// ---------------------------------------------------------------------------
	{
		static const double MPPS[] = { 0.05, 0.25, 1.3, 20.0, 200.0, 600.0,
		                               2000.0, 12000.0 };
		static const double ALTS[] = { 2.0, 500.0, 20000.0, 200000.0 };
		#define NMPPS ((int)(sizeof(MPPS) / sizeof(MPPS[0])))
		#define NALTS ((int)(sizeof(ALTS) / sizeof(ALTS[0])))

		double worst_sag = 0.0, worst_pitch = 0.0, worst_sag_mpp = 0.0;

		for (int m = 0; m < NMPPS; m++) {
			double sag_here = 0.0, pitch_here = 0.0;

			for (int a = 0; a < NALTS; a++) {
				for (int k = 0; k < 16; k++) {
					const double th = TWO_PI * (double)k / 16.0;
					const double r  = terrainRadiusAt(&t, th) + ALTS[a];

					terrainCacheBeginFrame(&cache);
					TerrainView v;
					terrainViewInit(&v, wv(r * cos(th), r * sin(th)), MPPS[m],
					                SCREEN_W, SCREEN_H);
					TerrainStripInfo info;
					const int n = terrainBuildStrip(&cache, &v, rungs, MAX_RUNGS,
					                                &info);

					const double s = worstSagittaPx(&t, &v, rungs, n, 1,
					                                &pitch_here);
					if (s > sag_here) sag_here = s;
				}
			}

			TEST_LOG("      mpp %9.2f   worst pitch %7.2f px   worst sagitta %7.4f px\n",
			         MPPS[m], pitch_here, sag_here);

			if (sag_here > worst_sag) { worst_sag = sag_here; worst_sag_mpp = MPPS[m]; }
			if (pitch_here > worst_pitch) worst_pitch = pitch_here;
		}

		// 1.0 px, against a measured 0.26. The bound is a whole pixel rather than
		// something snug because the sagitta is a sawtooth in zoom — the LOD level is
		// a ROUNDED log2, so between two level switches the chord length swings a
		// full factor of two by construction, and the sagitta with it. A tight bound
		// would fail on a zoom this table happens not to sample.
		CHECK_TRUE("the emitted ground never departs from the true curve by a pixel",
		           worst_sag < 1.0);

		// And the counterpart the old comment got backwards: long chords are FINE.
		// If this ever stops being true the pitch argument would deserve revisiting.
		CHECK_TRUE("...even though the chords themselves get long at the closest zoom",
		           worst_pitch > 20.0);

		TEST_LOG("      (worst over %d zooms x %d altitudes x 16 longitudes: "
		         "sagitta %.4f px at %.2f m/px, pitch %.2f px)\n",
		         NMPPS, NALTS, worst_sag, worst_sag_mpp, worst_pitch);

		// --- CONTROL. A check that cannot go red proves nothing. ---
		// The same probe on a deliberately decimated polyline: keep every 8th vertex
		// and throw the rest away. That is exactly the artefact the bound above is
		// meant to catch, and it has to blow straight through it. 600 m/px is used
		// because that is where the real sweep measured its worst, so the control is
		// the honest worst case made eight times coarser rather than a fresh one.
		double ctrl = 0.0, ctrl_pitch = 0.0;
		for (int k = 0; k < 16; k++) {
			const double th = TWO_PI * (double)k / 16.0;
			const double r  = terrainRadiusAt(&t, th) + 500.0;

			terrainCacheBeginFrame(&cache);
			TerrainView v;
			terrainViewInit(&v, wv(r * cos(th), r * sin(th)), 600.0,
			                SCREEN_W, SCREEN_H);
			TerrainStripInfo info;
			const int n = terrainBuildStrip(&cache, &v, rungs, MAX_RUNGS, &info);

			const double s = worstSagittaPx(&t, &v, rungs, n, 8, &ctrl_pitch);
			if (s > ctrl) ctrl = s;
		}

		CHECK_TRUE("decimating the strip 8:1 does break the sagitta bound",
		           ctrl > 1.0);
		TEST_LOG("      (control, every 8th vertex at 600 m/px: sagitta %.4f px "
		         "from %.2f px chords — %.0fx the real strip's worst)\n",
		         ctrl, ctrl_pitch, ctrl / worst_sag);

		#undef NMPPS
		#undef NALTS
	}
}
