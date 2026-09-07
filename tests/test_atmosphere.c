// APSIS host tests — atmosphere band and C11 clipping (Phase 3.4).
//
// PLAN.md 3.4's verification is: *"overdraw meter — atmosphere adds at most 1.0 to the
// overdraw factor."* The overdraw METER is a hardware reading and is H-listed, but the
// thing it would be measuring is geometry — the fraction of the screen the band covers —
// and that is arithmetic which is identical on any machine. So the criterion is checked
// here, across the whole zoom and altitude range, and the hardware pass confirms the
// meter agrees.

#include <stdio.h>
#include <math.h>

#include "test.h"

#include "sim/atmosphere.h"

#define PLANET_R   318550.0
#define ATMO_H      50000.0    // top of atmosphere
#define SCALE_H     10000.0    // 5 scale heights to the top
// The ground under the camera. Real terrain, so the bottom clip is a real clip;
// see the note in atmosphere.h about why the height envelope's minimum is not it.
#define GROUND_R   (PLANET_R + 40.0)

#define SCREEN_W 400
#define SCREEN_H 240

void test_atmosphere(void);

void test_atmosphere(void)
{
	printf("\n-- 3.4 atmosphere: pre-baked gradient, C11 band clipping --\n");

	Atmosphere a;
	atmosphereInit(&a, PLANET_R, ATMO_H, SCALE_H, 90, 140, 210);

	// ---------------------------------------------------------------------------
	// 1. The density curve.
	// ---------------------------------------------------------------------------
	{
		CHECK_NEAR_D("density is 1.0 at the ground",
		             atmosphereDensity(&a, 0.0), 1.0, 1e-12);
		CHECK_NEAR_D("density is EXACTLY 0.0 at the top of atmosphere",
		             atmosphereDensity(&a, ATMO_H), 0.0, 1e-12);
		CHECK_NEAR_D("and stays 0 above it",
		             atmosphereDensity(&a, ATMO_H * 2.0), 0.0, 1e-12);
		CHECK_NEAR_D("below the ground it clamps rather than exploding",
		             atmosphereDensity(&a, -1000.0), 1.0, 1e-12);

		// P24, wave 7: a NaN altitude is not "at or below the ground". `altitude <= 0.0` and
		// `altitude >= a->height` are both false for NaN, so the old code fell through to the
		// exp() curve and returned NaN — which atmosphereBakeGradient then turns into an
		// undefined-behaviour `(unsigned char)` cast, and atmosphereBuildBand's caller (this
		// file's section 5) blends straight into a vertex colour.
		CHECK_TRUE("a NaN altitude returns a finite density, not a NaN",
		           isfinite(atmosphereDensity(&a, (double)NAN)));

		// Monotonic, and actually curved — a linear ramp would pass a monotonicity test
		// just as well, so the midpoint is checked against the straight line.
		int decreasing = 1;
		double prev = 2.0;
		for (int i = 0; i <= 200; i++) {
			const double d = atmosphereDensity(&a, ATMO_H * (double)i / 200.0);
			if (d > prev) decreasing = 0;
			prev = d;
		}
		CHECK_TRUE("density falls monotonically from ground to top", decreasing);

		const double mid = atmosphereDensity(&a, ATMO_H * 0.5);
		CHECK_TRUE("the falloff is exponential, not linear", mid < 0.35);
		TEST_LOG("      (density at half the atmosphere height: %.4f, "
		         "against 0.5 for a linear ramp)\n", mid);
	}

	// ---------------------------------------------------------------------------
	// 2. The baked gradient.
	// ---------------------------------------------------------------------------
	{
		unsigned char rgba[ATMO_GRADIENT_ROWS * 4];
		atmosphereBakeGradient(&a, rgba, ATMO_GRADIENT_ROWS);

		// Exactly 255, not "nearly". The first version sampled texel CENTRES across the
		// full range, which put row 0 at 781 m of altitude and capped the densest sky the
		// game can show at 236/255. Caught here: `got 0, want 1` on `rgba[3] > 240`.
		CHECK_EQ_INT("the ground end of the gradient is FULLY opaque", rgba[3], 255);
		CHECK_EQ_INT("the top end is FULLY transparent",
		             rgba[(ATMO_GRADIENT_ROWS - 1) * 4 + 3], 0);

		int mono = 1, colour_constant = 1;
		for (int i = 1; i < ATMO_GRADIENT_ROWS; i++) {
			if (rgba[i * 4 + 3] > rgba[(i - 1) * 4 + 3])
				mono = 0;
			if (rgba[i * 4 + 0] != 90 || rgba[i * 4 + 1] != 140 || rgba[i * 4 + 2] != 210)
				colour_constant = 0;
		}
		CHECK_TRUE("alpha falls monotonically up the column", mono);
		CHECK_TRUE("the colour is constant — only alpha carries the gradient",
		           colour_constant);

		// The step between the last two texels is what a hard edge would look like.
		const int step = (int)rgba[(ATMO_GRADIENT_ROWS - 2) * 4 + 3] -
		                 (int)rgba[(ATMO_GRADIENT_ROWS - 1) * 4 + 3];
		CHECK_TRUE("there is no visible step at the top of the gradient", step <= 4);
		TEST_LOG("      (gradient alpha: %d at the ground, %d, %d at the top; "
		         "top step %d/255)\n",
		         rgba[3], rgba[(ATMO_GRADIENT_ROWS - 2) * 4 + 3],
		         rgba[(ATMO_GRADIENT_ROWS - 1) * 4 + 3], step);

		// The control: without the shift-and-renormalise in atmosphereDensity, the top
		// texel would carry exp(-H/hs) of alpha. Confirm that residue is real and big
		// enough to matter, so the test above could genuinely fail.
		const double raw_top = exp(-ATMO_H / SCALE_H) * 255.0;
		CHECK_TRUE("the un-shifted curve WOULD have left a visible edge", raw_top >= 1.0);
		TEST_LOG("      (a bare exp() would leave %.2f/255 of alpha at the top edge)\n",
		         raw_top);
	}

	// ---------------------------------------------------------------------------
	// 3. THE PLAN'S TEST — overdraw never exceeds 1.0, anywhere.
	// ---------------------------------------------------------------------------
	{
		static const double ALTS[] = {
			0.0, 5.0, 100.0, 1000.0, 5000.0, 12000.0, 25000.0, 40000.0,
			49000.0, 49999.0, 50000.0, 60000.0, 150000.0, 2000000.0
		};
		static const double MPPS[] = {
			0.25, 1.0, 5.0, 20.0, 60.0, 200.0, 400.0, 1200.0, 4000.0, 12000.0, 40000.0
		};
		const int NA = (int)(sizeof(ALTS) / sizeof(ALTS[0]));
		const int NM = (int)(sizeof(MPPS) / sizeof(MPPS[0]));

		double worst = 0.0, sum = 0.0;
		double worst_alt = 0.0, worst_mpp = 0.0;
		int    drawn = 0, skipped_outside = 0, skipped_offscreen = 0;
		int    over_one = 0, bad_vertex_count = 0;

		AtmoVertex quad[4];
		for (int i = 0; i < NA; i++) {
			for (int j = 0; j < NM; j++) {
				AtmoBandInfo info;
				const int n = atmosphereBuildBand(&a, GROUND_R + ALTS[i], GROUND_R,
				                                  MPPS[j], SCREEN_W, SCREEN_H, quad, &info);

				if (n != 0 && n != 4) bad_vertex_count++;
				if (info.visible) {
					drawn++;
					sum += info.overdraw;
					if (info.overdraw > worst) {
						worst = info.overdraw;
						worst_alt = ALTS[i];
						worst_mpp = MPPS[j];
					}
					if (info.overdraw > 1.0 + 1e-12) over_one++;
				} else if (info.camera_outside) {
					skipped_outside++;
				} else {
					skipped_offscreen++;
				}
			}
		}

		CHECK_EQ_INT("atmosphere adds at most 1.0 to the overdraw factor", over_one, 0);
		CHECK_EQ_INT("a band is either 4 vertices or none", bad_vertex_count, 0);
		TEST_LOG("      (%d altitude x zoom combinations: %d drawn, %d skipped as "
		         "outside, %d clipped away)\n",
		         NA * NM, drawn, skipped_outside, skipped_offscreen);
		TEST_LOG("      (worst overdraw %.4f, at %.0f m altitude and %.2f m/px)\n",
		         worst, worst_alt, worst_mpp);

		// THE CONTROL. "At most 1.0" is a claim a plain full-screen quad also satisfies:
		// blend the whole screen whenever the camera is inside the atmosphere and the
		// overdraw is 1.0 every time, passing the plan's criterion while doing nothing.
		// So the clipping has to be shown to actually clip, and the honest measure is the
		// MEAN over the sweep against the 1.0 that the unclipped version would cost.
		const double mean = sum / (double)drawn;
		CHECK_TRUE("the clipping removes a real fraction of the fill", mean < 0.8);
		TEST_LOG("      (mean overdraw %.4f against 1.0000 for an unclipped "
		         "full-screen quad — C11 removes %.0f%% of the blended pixels)\n",
		         mean, 100.0 * (1.0 - mean));

		// The worst case IS exactly 1.0, and that is correct rather than a failure — it
		// was asserted as `worst < 1.0` first and went red. Deep inside the atmosphere at
		// close zoom, BOTH boundaries are off screen: at 100 m altitude and 0.25 m/px the
		// screen is 60 m tall, the ground is just below it and the top of atmosphere is
		// 50 km above it. Every pixel genuinely is sky. There is nothing to clip, and no
		// implementation of C11 can do better than a full screen there.
		CHECK_TRUE("the worst case reaches exactly one full screen and no more",
		           worst <= 1.0 + 1e-12 && worst > 0.999);

		// And the case C11 exists for: the whole atmosphere in frame, so the band is a
		// slab with space above it. An unclipped quad blends the screen to draw this.
		AtmoBandInfo wide_out;
		atmosphereBuildBand(&a, GROUND_R + 200.0, GROUND_R, 1200.0,
		                    SCREEN_W, SCREEN_H, NULL, &wide_out);
		CHECK_TRUE("with the whole atmosphere in frame the band is well under a screen",
		           wide_out.visible && wide_out.overdraw < 0.7);
		TEST_LOG("      (200 m up at 1200 m/px, whole atmosphere in frame: band %.1f px "
		         "of %d, overdraw %.4f)\n",
		         wide_out.band_px, SCREEN_H, wide_out.overdraw);
	}

	// ---------------------------------------------------------------------------
	// 4. C11's skip: above the atmosphere, nothing is emitted at all.
	// ---------------------------------------------------------------------------
	{
		AtmoVertex quad[4];
		AtmoBandInfo info;

		const int n_out = atmosphereBuildBand(&a, PLANET_R + ATMO_H + 1.0, GROUND_R,
		                                      100.0, SCREEN_W, SCREEN_H, quad, &info);
		CHECK_EQ_INT("one metre above the top of atmosphere emits zero vertices",
		             n_out, 0);
		CHECK_TRUE("and reports WHY it was skipped", info.camera_outside);
		CHECK_NEAR_D("with zero overdraw", info.overdraw, 0.0, 1e-15);

		const int n_in = atmosphereBuildBand(&a, PLANET_R + ATMO_H - 1.0, GROUND_R,
		                                     100.0, SCREEN_W, SCREEN_H, quad, &info);
		CHECK_EQ_INT("one metre BELOW it still draws", n_in, 4);
		CHECK_TRUE("and is not reported as outside", !info.camera_outside);

		// The boundary itself belongs to the skip, so there is no altitude at which a
		// zero-height band gets emitted.
		const int n_edge = atmosphereBuildBand(&a, PLANET_R + ATMO_H, GROUND_R,
		                                       100.0, SCREEN_W, SCREEN_H, quad, &info);
		CHECK_EQ_INT("exactly at the top of atmosphere is skipped, not degenerate",
		             n_edge, 0);
	}

	// ---------------------------------------------------------------------------
	// 5. The quad itself.
	// ---------------------------------------------------------------------------
	{
		AtmoVertex q[4];
		AtmoBandInfo info;
		const double mpp = 20.0;
		const int n = atmosphereBuildBand(&a, GROUND_R + 2000.0, GROUND_R,
		                                  mpp, SCREEN_W, SCREEN_H, q, &info);
		CHECK_EQ_INT("a mid-atmosphere view builds the quad", n, 4);

		CHECK_TRUE("the quad spans the full screen width",
		           fabs((double)q[1].pos.x - (double)q[0].pos.x)
		               >= (double)SCREEN_W * mpp - 1e-6);
		CHECK_TRUE("its top edge is above its bottom edge",
		           (double)q[2].pos.y > (double)q[0].pos.y);
		CHECK_TRUE("the bottom edge samples denser gradient than the top",
		           q[0].v < q[2].v);

		int finite = 1, uv_in_range = 1;
		for (int i = 0; i < 4; i++) {
			if (!isfinite(q[i].pos.x) || !isfinite(q[i].pos.y) ||
			    !isfinite(q[i].u) || !isfinite(q[i].v))
				finite = 0;
			if (q[i].u < 0.0f || q[i].u > 1.0f || q[i].v < 0.0f || q[i].v > 1.0f)
				uv_in_range = 0;
		}
		CHECK_TRUE("no vertex is NaN or infinite", finite);
		CHECK_TRUE("every UV is inside the cell", uv_in_range);

		// Clipping must MOVE the gradient window, not stretch it. Two views at the same
		// altitude and different zooms see different amounts of band; the gradient
		// coordinate at the SAME world altitude has to match.
		AtmoBandInfo wide;
		atmosphereBuildBand(&a, GROUND_R + 2000.0, GROUND_R,
		                    mpp * 4.0, SCREEN_W, SCREEN_H, NULL, &wide);
		const double alt_at_v_hi_narrow = info.v_hi * ATMO_H;
		const double alt_at_v_hi_wide   = wide.v_hi * ATMO_H;
		CHECK_TRUE("zooming out reveals more of the gradient, it does not stretch it",
		           alt_at_v_hi_wide > alt_at_v_hi_narrow);
		TEST_LOG("      (at 2 km altitude: %.0f m/px shows up to %.0f m, "
		         "%.0f m/px shows up to %.0f m)\n",
		         mpp, alt_at_v_hi_narrow, mpp * 4.0, alt_at_v_hi_wide);
	}

	// ---------------------------------------------------------------------------
	// 6. The curved bottom edge.
	// ---------------------------------------------------------------------------
	{
		// Zoomed out enough that the ground's curvature across the screen is real, the
		// bottom clip must sit BELOW the ground directly under the camera — otherwise
		// the bottom corners of the screen show a wedge of unpainted sky.
		const double mpp = 2000.0;
		const double alt = 10000.0;
		AtmoBandInfo info;
		atmosphereBuildBand(&a, GROUND_R + alt, GROUND_R, mpp, SCREEN_W, SCREEN_H,
		                    NULL, &info);

		const double ground_below_camera = -alt;   // relative to the camera, +up
		CHECK_TRUE("the bottom clip follows the ground's curve, not the point below the "
		           "camera", info.band_lo < ground_below_camera);
		TEST_LOG("      (at %.0f m/px the ground is %.0f m below the camera at screen "
		         "centre and %.0f m at the edge — a %.1f px difference)\n",
		         mpp, -ground_below_camera, -info.band_lo,
		         (ground_below_camera - info.band_lo) / mpp);

		// And when the screen is wider than the planet, the ground leaves the sides
		// entirely and the clip falls back to the screen edge rather than a NaN sqrt.
		AtmoBandInfo huge;
		atmosphereBuildBand(&a, GROUND_R + 100.0, GROUND_R, 40000.0,
		                    SCREEN_W, SCREEN_H, NULL, &huge);
		CHECK_TRUE("a screen wider than the planet does not produce a NaN band",
		           isfinite(huge.band_lo) && isfinite(huge.band_hi));
	}

	// ---------------------------------------------------------------------------
	// 7. P24, wave 7: a NaN camera or ground radius is not "outside the atmosphere".
	// ---------------------------------------------------------------------------
	//
	// world.c:6600 reads camera_radius off cameraRadius(&s_cam) with no finiteness guard of
	// its own before handing it to atmosphereBuildBand, mirroring trajSegmentVisible's fix in
	// trajectory.c: one upfront isfinite check on every caller-supplied radius, rather than
	// patching the `alt_cam >= a->height` and `hi <= lo` comparisons individually and hoping
	// every path through them stays covered. A NaN camera_radius makes `alt_cam` NaN, which
	// fails the `>= a->height` outside-check, then fails the `hi <= lo` clip-away check too —
	// so info->visible ended up true with NaN vertices reaching the renderer.
	{
		AtmoVertex q[4];
		AtmoBandInfo info;

		const int n_cam = atmosphereBuildBand(&a, (double)NAN, GROUND_R, 20.0,
		                                      SCREEN_W, SCREEN_H, q, &info);
		CHECK_EQ_INT("a NaN camera radius emits no vertices", n_cam, 0);
		CHECK_TRUE("...and is not reported visible", !info.visible);

		const int n_gnd = atmosphereBuildBand(&a, GROUND_R + 2000.0, (double)NAN, 20.0,
		                                      SCREEN_W, SCREEN_H, q, &info);
		CHECK_EQ_INT("a NaN ground radius emits no vertices", n_gnd, 0);
		CHECK_TRUE("...and is not reported visible", !info.visible);
	}
}
