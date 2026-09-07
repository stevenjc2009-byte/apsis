// APSIS host tests — the camera (Phase 3.6).
//
// PLAN.md gives 3.6 no `*Verify:*` line, so the criteria are set here, as they were for
// 3.5. What "camera + L/R zoom" has to be true for:
//
//   1. SCREEN-UP IS RADIAL UP, EVERYWHERE. atmosphere.h depends on it by name: the
//      band is a screen-aligned quad and a rolled camera would need its clipping redone
//      in a rotated frame. Checked at 16 angles around the planet, not just at theta=0
//      where every sign error looks correct.
//   2. THE TWO PROJECTIONS ARE DIFFERENT, ON PURPOSE. terrain_view.c emits planet-frame
//      offsets and atmosphere.c emits screen-aligned ones. One rotates, one must not.
//   3. PANNING SIDEWAYS DOES NOT CLIMB. The polar pan is not a stylistic choice — a
//      straight-line pan gains real altitude, and there is a number for it below.
//   4. BOTH CONTROLS ARE SCALE-FREE across a 240,000x zoom range: constant pixels per
//      second of pan, constant ratio per second of zoom.
//   5. SURFACE TO ORBIT ACTUALLY WORKS, driving the real terrain and atmosphere. This
//      is the Phase 3 outcome and it is the last section: fly the whole zoom range and
//      assert the planet is on screen at every step of it.

#include <math.h>
#include <stdlib.h>

#include "test.h"

#include "sim/atmosphere.h"
#include "sim/camera.h"
#include "sim/terrain.h"
#include "sim/terrain_chunk.h"
#include "sim/terrain_view.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define TWO_PI 6.28318530717958647693

// The same planet as tests/test_terrain_view.c and tests/test_atmosphere.c — Earth at
// the 1:20 system scale, with the atmosphere those tests already characterise. Using a
// different planet here would make a failure in the last section ambiguous between the
// camera and the terrain.
#define PLANET_R    318550.0
#define SEED        0x5f3759dfU
#define BASE_CHUNKS 16384
#define ATMO_H       50000.0
#define SCALE_H      10000.0

#define SCREEN_W 400
#define SCREEN_H 240

#define MPP_NEAR    0.05
#define MPP_FAR 12000.0

#define MAX_RUNGS 1024

#define DT (1.0 / 60.0)

// The camera's terrain-following floor, as sim/camera.h's CameraFloorFn. Same one-liner
// scene/world.c installs — it is here rather than shared because the point of section 9
// is to test the CAMERA against the real terrain, not to test world.c's wiring.
static double testGroundRadius(const void *ctx, double angle)
{
	return terrainRadiusAt((const Terrain *)ctx, angle);
}

static Camera makeCamera(double altitude, double angle, double mpp)
{
	Camera c;
	const double r = PLANET_R + altitude;
	cameraInit(&c, wv(r * cos(angle), r * sin(angle)), mpp, SCREEN_W, SCREEN_H);
	cameraSetZoomRange(&c, MPP_NEAR, MPP_FAR);
	cameraSetRadiusRange(&c, PLANET_R - 10000.0, PLANET_R + 40000000.0);
	return c;
}

void test_camera(void)
{
	printf("\n-- camera (3.6) --\n");

	// ---------------------------------------------------------------------------
	// 1. The basis, and the upright contract
	// ---------------------------------------------------------------------------

	{
		int up_ok = 1, right_ok = 1, orth_ok = 1;
		double worst_up = 0.0;

		for (int i = 0; i < 16; i++) {
			const double th = TWO_PI * (double)i / 16.0;
			const Camera c = makeCamera(1000.0, th, 10.0);

			const wvec2 u = cameraUp(&c);
			const wvec2 r = cameraRight(&c);

			// Up is the outward radial. Anything else and the atmosphere band is
			// clipped along the wrong axis.
			if (fabs(u.x - cos(th)) > 1e-12 || fabs(u.y - sin(th)) > 1e-12)
				up_ok = 0;
			if (fabs(r.x - sin(th)) > 1e-12 || fabs(r.y + cos(th)) > 1e-12)
				right_ok = 0;
			if (fabs(wvDot(u, r)) > 1e-12)
				orth_ok = 0;

			// The real statement of the contract: a point straight up from the camera
			// in the PLANET frame lands straight up on the SCREEN, at x = 0.
			const vec2 straight_up = v2((float)(u.x * 500.0), (float)(u.y * 500.0));
			const vec2 s = cameraProject(&c, straight_up);
			if (fabs((double)s.x) > worst_up)
				worst_up = fabs((double)s.x);
			if (s.y <= 0.0f)
				up_ok = 0;
		}

		CHECK_TRUE("screen-up is the outward radial at every angle round the planet", up_ok);
		CHECK_TRUE("screen-right is up rotated -90 degrees", right_ok);
		CHECK_TRUE("the basis is orthogonal", orth_ok);
		CHECK_TRUE("a point radially above the camera projects to screen x = 0",
		           worst_up < 1e-4);
		TEST_LOG("      (16 angles: worst horizontal error on a 50 m radial offset is %.2e px)\n",
		         worst_up);
	}

	// ---------------------------------------------------------------------------
	// 2. Scale and the round trip
	// ---------------------------------------------------------------------------

	{
		const Camera c = makeCamera(1000.0, 0.9, 7.5);

		// One pixel of zoom is one pixel on screen, whichever direction it points.
		const wvec2 u = cameraUp(&c);
		const wvec2 r = cameraRight(&c);
		const double d = 120.0 * c.mpp;   // 120 px worth of metres

		const vec2 su = cameraProject(&c, v2((float)(u.x * d), (float)(u.y * d)));
		const vec2 sr = cameraProject(&c, v2((float)(r.x * d), (float)(r.y * d)));

		CHECK_NEAR_F("120 px of radial offset projects to 120 px up", su.y, 120.0f, 0.01f);
		CHECK_NEAR_F("...and to 0 px sideways", su.x, 0.0f, 0.01f);
		CHECK_NEAR_F("120 px of tangential offset projects to 120 px right", sr.x, 120.0f, 0.01f);
		CHECK_NEAR_F("...and to 0 px up", sr.y, 0.0f, 0.01f);

		// Round trip through the double path, at both ends of the zoom range. This is
		// what picking will use in Phase 5, so it has to hold at 12 km per pixel too.
		double worst = 0.0;
		const double zooms[] = { MPP_NEAR, 1.0, 100.0, MPP_FAR };
		for (int z = 0; z < 4; z++) {
			Camera k = makeCamera(200000.0, 2.1, zooms[z]);
			for (int i = -2; i <= 2; i++)
				for (int j = -2; j <= 2; j++) {
					const double px = (double)i * 97.0;
					const double py = (double)j * 61.0;
					const wvec2 w = cameraUnproject(&k, px, py);
					const wvec2 rel = wvSub(w, k.pos);
					const vec2 back = cameraProject(&k, v2((float)rel.x, (float)rel.y));
					const double ex = fabs((double)back.x - px);
					const double ey = fabs((double)back.y - py);
					if (ex > worst) worst = ex;
					if (ey > worst) worst = ey;
				}
		}
		CHECK_TRUE("project(unproject(p)) == p at every zoom", worst < 1e-3);
		TEST_LOG("      (100 points x 4 zooms, worst round-trip error %.2e px)\n", worst);
	}

	// ---------------------------------------------------------------------------
	// 3. The aligned projection must NOT rotate
	// ---------------------------------------------------------------------------

	{
		const vec2 band_corner = v2((float)(-0.5 * SCREEN_W * 12.0), 8000.0f);
		vec2 first = v2(0.0f, 0.0f);
		int same = 1;

		for (int i = 0; i < 16; i++) {
			const Camera c = makeCamera(20000.0, TWO_PI * (double)i / 16.0, 12.0);
			const vec2 s = cameraProjectAligned(&c, band_corner);
			if (i == 0)
				first = s;
			else if (fabs((double)(s.x - first.x)) > 1e-6 ||
			         fabs((double)(s.y - first.y)) > 1e-6)
				same = 0;
		}

		CHECK_TRUE("the atmosphere band's projection is unaffected by camera angle", same);
		CHECK_NEAR_F("the band's left edge lands on the screen's left edge",
		             first.x, (float)(-0.5 * SCREEN_W), 0.01f);

		// And the rotating projection genuinely does rotate — otherwise the test above
		// is passing because both functions are the same function.
		const Camera a = makeCamera(20000.0, 0.0,  12.0);
		const Camera b = makeCamera(20000.0, 1.35, 12.0);
		const vec2 pa = cameraProject(&a, band_corner);
		const vec2 pb = cameraProject(&b, band_corner);
		CHECK_TRUE("...while the planet-frame projection does rotate with it",
		           fabs((double)(pa.x - pb.x)) > 1.0 || fabs((double)(pa.y - pb.y)) > 1.0);
	}

	// ---------------------------------------------------------------------------
	// 4. Pan
	// ---------------------------------------------------------------------------

	{
		// Sideways at constant altitude. The failure this guards against is the
		// straight-line pan: adding right * distance to the world position instead of
		// walking the arc.
		Camera c = makeCamera(100000.0, 0.4, 1500.0);
		const double r0 = cameraRadius(&c);

		for (int i = 0; i < 600; i++)      // 10 s of full stick
			cameraPan(&c, 1.0, 0.0, DT);

		const double r1 = cameraRadius(&c);
		const double moved = fabs(cameraAngle(&c) - 0.4) * r0;

		CHECK_NEAR_D("panning sideways holds the altitude exactly", r1, r0, 1e-6);
		CHECK_TRUE("...and actually moves along the ground", moved > 1000.0);

		// What the straight-line version would have done from the same start.
		const double flat = sqrt(r0 * r0 + moved * moved) - r0;
		TEST_LOG("      (10 s pan = %.1f km along the arc, altitude change %.2e m;"
		         " a straight-line pan would have climbed %.1f km)\n",
		         moved / 1000.0, fabs(r1 - r0), flat / 1000.0);
		CHECK_TRUE("...and the straight-line version really would have climbed",
		           flat > 1000.0);
	}

	{
		// The pan law: a fixed number of PIXELS per second at every zoom.
		//
		// ⚠ MEASURED AS ARC LENGTH AT THE CAMERA'S RADIUS, NOT AS THE ON-SCREEN
		// DISPLACEMENT OF A PINNED WORLD POINT. The first version of this test did the
		// latter and failed at 12,000 m/px by 245 px out of 240 — correctly. At that
		// zoom one second of full stick is 2.88e6 m of arc at a radius of 468 km, which
		// is 6.1 RADIANS: the camera goes most of the way round the planet in a second,
		// and a "pinned point" comes out the far side. Nothing was wrong with the pan;
		// the test's model of it was flat.
		//
		// What the law actually says on a curved world is that the camera travels 240
		// px of arc per second AT ITS OWN RADIUS. Ground below it moves slower in
		// proportion to r_ground / r_camera — at the far zoom above, 163 px/s.
		int scale_free = 1;
		double worst = 0.0;
		const double zooms[] = { MPP_NEAR, 0.25, 20.0, 1500.0, MPP_FAR };

		for (int z = 0; z < 5; z++) {
			Camera c = makeCamera(150000.0, 0.0, zooms[z]);
			const double r = cameraRadius(&c);

			// Accumulated frame by frame and UNWRAPPED. Comparing start and end angles
			// directly was the second thing this test got wrong: at 12,000 m/px the
			// second's pan is 6.147 rad, atan2 hands that back wrapped to 0.136, and
			// the check read 5.3 px where 240 was due. The camera was right both times.
			double swept_total = 0.0;
			for (int i = 0; i < 60; i++) {
				const double a0 = cameraAngle(&c);
				cameraPan(&c, 1.0, 0.0, DT);
				double d = cameraAngle(&c) - a0;
				while (d >  M_PI) d -= TWO_PI;
				while (d < -M_PI) d += TWO_PI;
				swept_total += fabs(d);
			}

			const double arc_px = swept_total * r / c.mpp;
			const double err = fabs(arc_px - CAM_PAN_PX_PER_S);
			if (err > worst) worst = err;
			if (err > 0.5)
				scale_free = 0;
		}

		CHECK_TRUE("one second of full stick travels 240 px of arc at EVERY zoom",
		           scale_free);
		TEST_LOG("      (5 zooms spanning %.0fx: worst deviation %.3f px of %.0f)\n",
		         MPP_FAR / MPP_NEAR, worst, CAM_PAN_PX_PER_S);

		// And in the regime where the arc IS effectively straight — anything close
		// enough that the sweep is under a hundredth of a radian — the on-screen
		// displacement of a pinned point has to agree with it, or the projection and
		// the pan disagree about what a pixel is.
		Camera c = makeCamera(150000.0, 0.0, 1.0);
		const wvec2 mark = c.pos;
		const double th0 = cameraAngle(&c);
		for (int i = 0; i < 60; i++)
			cameraPan(&c, 1.0, 0.0, DT);
		const double swept = fabs(th0 - cameraAngle(&c));
		const wvec2 rel = wvSub(mark, c.pos);
		const vec2 s = cameraProject(&c, v2((float)rel.x, (float)rel.y));

		CHECK_TRUE("the small-angle case really is small", swept < 0.01);
		CHECK_NEAR_F("...and there the world slides exactly 240 px in one second",
		             s.x, (float)(-CAM_PAN_PX_PER_S), 0.5f);
	}

	{
		// The radius clamps. Without the lower one the camera walks to the planet
		// centre, terrainBuildStrip returns 0 for rc <= 0, and the screen goes black
		// with nothing to say why.
		Camera c = makeCamera(1000.0, 0.0, 100.0);
		cameraSetRadiusRange(&c, PLANET_R, PLANET_R + 1000000.0);

		for (int i = 0; i < 6000; i++)
			cameraPan(&c, 0.0, -1.0, DT);
		CHECK_NEAR_D("panning down stops at the inner radius limit",
		             cameraRadius(&c), PLANET_R, 1e-6);

		for (int i = 0; i < 60000; i++)
			cameraPan(&c, 0.0, 1.0, DT);
		CHECK_NEAR_D("panning up stops at the outer radius limit",
		             cameraRadius(&c), PLANET_R + 1000000.0, 1e-6);

		CHECK_TRUE("the camera never reaches the planet centre", cameraRadius(&c) > 0.0);
	}

	// ---------------------------------------------------------------------------
	// 5. Zoom
	// ---------------------------------------------------------------------------

	{
		Camera c = makeCamera(1000.0, 0.0, 1.0);
		cameraSetZoomRange(&c, 1e-6, 1e9);   // out of the way, so the law is what is measured

		const double before = c.mpp;
		for (int i = 0; i < 60; i++)
			cameraZoom(&c, +1, DT);
		const double after_1s = c.mpp;

		for (int i = 0; i < 60; i++)
			cameraZoom(&c, +1, DT);
		const double after_2s = c.mpp;

		const double ratio1 = after_1s / before;
		const double ratio2 = after_2s / after_1s;

		CHECK_NEAR_D("one second of zoom is a fixed ratio", ratio1, exp(CAM_ZOOM_RATE), 1e-9);
		CHECK_NEAR_D("the second second is the SAME ratio, not the same step",
		             ratio2, ratio1, 1e-9);
		TEST_LOG("      (1 s of R multiplies m/px by %.4f, wherever you start)\n", ratio1);

		// In and out are exact inverses, so a player who zooms out and back lands on
		// the number they started from rather than drifting a little each time.
		for (int i = 0; i < 120; i++)
			cameraZoom(&c, -1, DT);
		CHECK_NEAR_D("zooming out then in returns to the starting zoom", c.mpp, before,
		             before * 1e-12);
	}

	{
		// How long the whole range takes, and that it is actually reachable.
		Camera c = makeCamera(1000.0, 0.0, MPP_NEAR);
		int frames = 0;
		while (c.mpp < MPP_FAR * 0.999999 && frames < 60 * 30) {
			cameraZoom(&c, +1, DT);
			frames++;
		}
		const double secs = (double)frames * DT;

		CHECK_TRUE("held R crosses the entire zoom range", c.mpp >= MPP_FAR * 0.999999);
		CHECK_TRUE("...and takes between 3 and 8 seconds", secs > 3.0 && secs < 8.0);
		CHECK_NEAR_D("zooming out clamps exactly at the far limit", c.mpp, MPP_FAR, 1e-9);
		TEST_LOG("      (%.0f m/px to %.0f m/px, a factor of %.0f, in %.2f s)\n",
		         MPP_NEAR, MPP_FAR, MPP_FAR / MPP_NEAR, secs);

		for (int i = 0; i < 60 * 30; i++)
			cameraZoom(&c, -1, DT);
		CHECK_NEAR_D("zooming in clamps exactly at the near limit", c.mpp, MPP_NEAR, 1e-12);
	}

	// ---------------------------------------------------------------------------
	// 6. The dead zone
	// ---------------------------------------------------------------------------

	{
		CHECK_NEAR_D("a centred stick reads zero", cameraDeadzone(0.0), 0.0, 1e-15);
		CHECK_NEAR_D("drift inside the dead zone reads zero",
		             cameraDeadzone(CAM_DEADZONE * 0.99), 0.0, 1e-15);
		CHECK_NEAR_D("full deflection reads full", cameraDeadzone(1.0), 1.0, 1e-12);
		CHECK_NEAR_D("and full the other way", cameraDeadzone(-1.0), -1.0, 1e-12);

		// Continuity at the edge: the response must LEAVE zero smoothly, not step to
		// 0.15 of full speed the moment the stick crosses the boundary.
		const double just_out = cameraDeadzone(CAM_DEADZONE + 1e-6);
		CHECK_TRUE("the response is continuous at the edge of the dead zone",
		           just_out > 0.0 && just_out < 1e-4);

		// Monotonic, so there is no dead patch or reversal anywhere in the travel.
		int mono = 1;
		double prev = -2.0;
		for (int i = 0; i <= 200; i++) {
			const double a = -1.0 + 2.0 * (double)i / 200.0;
			const double d = cameraDeadzone(a);
			if (d < prev - 1e-15) mono = 0;
			prev = d;
		}
		CHECK_TRUE("the response is monotonic across the whole stick travel", mono);

		// Out-of-range input is clamped rather than amplified — the pad can read
		// slightly past full deflection at the corners of its travel.
		CHECK_NEAR_D("an over-range reading clamps to full", cameraDeadzone(1.7), 1.0, 1e-12);
	}

	// ---------------------------------------------------------------------------
	// 7. Surface to orbit, driving the real terrain and atmosphere
	//
	// This is the Phase 3 outcome, not a unit test: fly the whole zoom range and check
	// that a planet is on the screen at every frame of it.
	// ---------------------------------------------------------------------------

	{
		Terrain t;
		terrainInit(&t, PLANET_R, SEED);

		TerrainCache *cache = malloc(sizeof(TerrainCache));
		TerrainStripPoint *strip = malloc(sizeof(TerrainStripPoint) * MAX_RUNGS);
		CHECK_TRUE("the sweep's terrain cache and strip buffer allocate",
		           cache != NULL && strip != NULL);
		if (!cache || !strip) {
			free(cache);
			free(strip);
			return;
		}
		terrainCacheInit(cache, &t, BASE_CHUNKS);

		Atmosphere atmo;
		atmosphereInit(&atmo, PLANET_R, ATMO_H, SCALE_H, 90, 140, 210);

		Camera cam = makeCamera(5.0, 0.77, MPP_NEAR);
		cameraSetRadiusRange(&cam, PLANET_R - 1000.0, PLANET_R + 40000000.0);

		int  frames = 0;
		int  invisible = 0, truncated = 0, nonfinite = 0;
		int  min_v = 1 << 30, max_v = 0;
		int  min_v33 = 1 << 30, max_v33 = 0;   // only the zooms 3.3 measured, mpp >= 0.25
		int  atmo_over_1 = 0, atmo_drawn_outside = 0, atmo_frames = 0;
		int  skirt_outside = 0, skirt_above_near = 0, near_rungs = 0, far_rungs = 0;
		double worst_overdraw = 0.0;
		unsigned worst_gen = 0;

		// Hold R from the surface to the far limit, keeping the camera at an altitude
		// that matches the zoom the way a player flying out would. 0.7 of the screen's
		// half-diagonal keeps the ground on screen the whole way — the same reasoning
		// as the viewpoint table in tests/test_terrain_view.c, which had to be rebuilt
		// once because a row put the planet genuinely off screen.
		while (cam.mpp < MPP_FAR * 0.999999 && frames < 60 * 30) {
			cameraZoom(&cam, +1, DT);

			const double want_alt = 5.0 + 0.7 * cameraScreenRadius(&cam);
			const double th = cameraAngle(&cam);
			cam.pos = wv((PLANET_R + want_alt) * cos(th), (PLANET_R + want_alt) * sin(th));

			// A little pan every frame, so the sweep is never sitting on one arc.
			cameraPan(&cam, 0.35, 0.0, DT);

			terrainCacheBeginFrame(cache);

			TerrainView view;
			terrainViewInit(&view, cam.pos, cam.mpp, SCREEN_W, SCREEN_H);
			TerrainStripInfo info;
			terrainBuildStrip(cache, &view, strip, MAX_RUNGS, &info);

			if (!info.visible) invisible++;
			if (info.truncated) truncated++;
			if (info.vertices < min_v) min_v = info.vertices;
			if (info.vertices > max_v) max_v = info.vertices;
			if (cam.mpp >= 0.25) {
				if (info.vertices < min_v33) min_v33 = info.vertices;
				if (info.vertices > max_v33) max_v33 = info.vertices;
			}
			if (cache->gen_frame > worst_gen) worst_gen = cache->gen_frame;

			// Project every rung. The camera is what turns the strip into pixels, so
			// this is the first time that path has ever run.
			const wvec2 up_now = cameraUp(&cam);
			for (int i = 0; i < info.points; i++) {
				const vec2 s = cameraProject(&cam, strip[i].surface);
				const vec2 in = cameraProject(&cam, strip[i].inner);
				if (!isfinite((double)s.x) || !isfinite((double)s.y) ||
				    !isfinite((double)in.x) || !isfinite((double)in.y))
					nonfinite++;

				// The skirt has to be radially INSIDE the surface it hangs from. That
				// holds everywhere, including on the far limb of a full disc.
				const wvec2 pw = wv(cam.pos.x + (double)strip[i].surface.x,
				                    cam.pos.y + (double)strip[i].surface.y);
				const wvec2 iw = wv(cam.pos.x + (double)strip[i].inner.x,
				                    cam.pos.y + (double)strip[i].inner.y);
				if (wvLen(iw) > wvLen(pw) + 1e-6)
					skirt_outside++;

				// ⚠ "the skirt is BELOW the surface ON SCREEN" is only true on the NEAR
				// side. The first version of this test asserted it at every rung and
				// failed 446 times, correctly: on the far limb of a full disc the
				// surface is further from the eye than the planet's centre is, so its
				// screen y is below the centre the skirt has collapsed to. The strip
				// still fills — it becomes a fan from the centre — which is exactly
				// what the skirt rule in terrain_view.h was written to do. Split the
				// check at the terminator of visibility rather than weakening it.
				if (wvDot(pw, up_now) > 0.0) {
					near_rungs++;
					if (in.y > s.y)
						skirt_above_near++;
				} else {
					far_rungs++;
				}
			}

			// Atmosphere, fed the same camera and the ground radius from the strip
			// just built — the per-frame value atmosphere.h asks for.
			const double rc = cameraRadius(&cam);
			double ground_r = PLANET_R;
			for (int i = 0; i < info.points; i++) {
				const double gr = wvLen(wv(cam.pos.x + (double)strip[i].surface.x,
				                           cam.pos.y + (double)strip[i].surface.y));
				if (i == 0 || gr < ground_r) ground_r = gr;
			}

			AtmoVertex band[4];
			AtmoBandInfo binfo;
			const int nb = atmosphereBuildBand(&atmo, rc, ground_r, cam.mpp,
			                                   SCREEN_W, SCREEN_H, band, &binfo);
			if (nb) {
				atmo_frames++;
				if (binfo.overdraw > worst_overdraw) worst_overdraw = binfo.overdraw;
				if (binfo.overdraw > 1.0 + 1e-9) atmo_over_1++;
				if (rc - PLANET_R > ATMO_H) atmo_drawn_outside++;
			}

			frames++;
		}

		CHECK_TRUE("the planet is visible on every frame from the surface to the far limit",
		           invisible == 0);
		CHECK_EQ_INT("no frame truncates the terrain strip", truncated, 0);
		CHECK_EQ_INT("every projected vertex is finite", nonfinite, 0);
		CHECK_EQ_INT("the skirt is radially inside its surface at every rung",
		             skirt_outside, 0);
		CHECK_EQ_INT("the skirt is below its surface on screen on the near side",
		             skirt_above_near, 0);
		CHECK_TRUE("both sides of the planet are exercised by the sweep",
		           near_rungs > 0 && far_rungs > 0);
		// ⚠ A CONTINUOUS SWEEP FINDS A WIDER SPREAD THAN 3.3's SEVEN VIEWPOINTS DID.
		// NEITHER NUMBER IS WRONG — they are a sparse sample and a dense one of the same
		// sawtooth, and the two bounds are set from what each can actually see.
		// tests/test_terrain_view.c measures 118..308 vertices, a 2.61x spread, and
		// asserts 3x. Sweeping every frame of the zoom range instead of sampling seven
		// points measures 92..434 — because the LOD level is a ROUNDED log2, so between
		// two level switches the vertex spacing swings a full factor of 2 by
		// construction (sqrt(2) either side of the 3 px target). A seven-point table
		// cannot see that sawtooth; it lands where it lands. The bound here is 5x for
		// that reason and not because 4x failed.
		//
		// The claim that actually protects the frame is the absolute one below: 3.3's
		// own 600-vertex budget, which the continuous sweep still respects.
		CHECK_TRUE("the vertex count stays in a narrow band over the zooms 3.3 measured",
		           max_v33 <= 5 * min_v33);
		CHECK_TRUE("no frame in the whole sweep exceeds 3.3's 600-vertex budget",
		           max_v <= 600);
		CHECK_TRUE("and the planet never thins to nothing", min_v >= 8);
		CHECK_TRUE("the atmosphere never adds more than 1.0 to the overdraw factor",
		           atmo_over_1 == 0);
		CHECK_EQ_INT("the atmosphere is never drawn from outside it", atmo_drawn_outside, 0);
		CHECK_TRUE("the atmosphere IS drawn on the way up", atmo_frames > 0);

		TEST_LOG("      (%d frames surface -> %.0f m/px: vertices %d..%d over the whole"
		         " range, %d..%d over the zooms 3.3 measured)\n",
		         frames, MPP_FAR, min_v, max_v, min_v33, max_v33);
		TEST_LOG("      (%d near-side rungs, %d far-side; worst chunk generations in one"
		         " frame %u)\n", near_rungs, far_rungs, worst_gen);
		TEST_LOG("      (atmosphere drawn on %d of them, worst overdraw %.4f)\n",
		         atmo_frames, worst_overdraw);

		// ---------------------------------------------------------------------
		// 8. Panning fast along the surface — the Phase 3 gate's "no stutter"
		// ---------------------------------------------------------------------
		const double pan_zooms[] = { 0.25, 20.0, 400.0 };
		unsigned worst_pan_gen = 0;
		int pan_invisible = 0;

		for (int z = 0; z < 3; z++) {
			Camera p = makeCamera(0.7 * (double)SCREEN_H * pan_zooms[z], 0.0, pan_zooms[z]);

			for (int i = 0; i < 300; i++) {   // 5 s of full stick
				cameraPan(&p, 1.0, 0.0, DT);
				terrainCacheBeginFrame(cache);

				TerrainView view;
				terrainViewInit(&view, p.pos, p.mpp, SCREEN_W, SCREEN_H);
				TerrainStripInfo info;
				terrainBuildStrip(cache, &view, strip, MAX_RUNGS, &info);

				if (!info.visible) pan_invisible++;
				if (cache->gen_frame > worst_pan_gen) worst_pan_gen = cache->gen_frame;
			}
		}

		CHECK_EQ_INT("the ground stays visible through 15 s of full-speed panning",
		             pan_invisible, 0);
		CHECK_TRUE("panning never regenerates more than a handful of chunks in one frame",
		           worst_pan_gen <= 4);
		TEST_LOG("      (3 zooms x 5 s at full stick: worst %u chunks generated in one frame)\n",
		         worst_pan_gen);

		// ---------------------------------------------------------------------
		// 9. The terrain-following floor
		//
		// Before this existed the inner limit was a flat PLANET_R + 5 m, and the
		// terrain stands kilometres above the reference radius — so holding the
		// stick down, or simply panning sideways into rising ground, put the eye
		// inside a mountain. The floor is read at the angle the camera ARRIVES at,
		// which is what makes the sideways case work; the control below is the same
		// run with no floor, and it must go through the ground.
		// ---------------------------------------------------------------------
		{
			const double CLEAR = 5.0;
			const double R_LO  = PLANET_R + (double)terrainMinHeight(&t);

			// One longitude proves nothing here: the terrain is above datum in some
			// places and below it in others, so a single test angle can pass with no
			// floor at all. 64 of them, all the way round.
			// --- A. hold the stick straight down from 200 m up ---
			int    below = 0, resting = 0;
			double worst_penetration = 0.0;
			double lowest_clearance  = HUGE_VAL;

			for (int k = 0; k < 64; k++) {
				const double th0 = TWO_PI * (double)k / 64.0;
				Camera f = makeCamera(200.0, th0, 0.25);
				cameraSetRadiusRange(&f, R_LO, PLANET_R + 40000000.0);
				cameraSetFloor(&f, testGroundRadius, &t, CLEAR);

				for (int i = 0; i < 300; i++) {   // 5 s, and the descent takes 3.3 s
					cameraPan(&f, 0.0, -1.0, DT);
					const double gap =
						cameraRadius(&f) - terrainRadiusAt(&t, cameraAngle(&f));

					if (gap < CLEAR - 1e-6) {
						below++;
						if (CLEAR - gap > worst_penetration)
							worst_penetration = CLEAR - gap;
					}
					if (gap < lowest_clearance) lowest_clearance = gap;
					if (fabs(gap - CLEAR) < 1e-9) resting++;
				}
			}

			CHECK_EQ_INT("the eye never goes below the ground while panning down", below, 0);
			CHECK_TRUE("and it really did come to rest ON the floor, so the check ran",
			           resting > 0);
			CHECK_TRUE("the clearance it settles at is the one asked for",
			           lowest_clearance >= CLEAR - 1e-9 &&
			           lowest_clearance <= CLEAR + 1e-9);

			// --- B. pure sideways, starting exactly on the floor ---
			// This is the case a clamp evaluated at the OLD angle gets wrong: the
			// radius never changes, so nothing looks out of range until the ground
			// has already risen past the eye. With pad_y = 0 the radius can only ever
			// move UP, and only the floor can move it — so `lifts` counts hills the
			// camera was carried over, and nothing else.
			// 20 m/px is used so 10 s of stick covers 48 km of ground rather than
			// 600 m; the terrain's features are kilometres wide.
			int side_below = 0, side_lifts = 0;
			double worst_side_pen = 0.0, tallest_climb = 0.0;

			for (int k = 0; k < 64; k++) {
				const double th0 = TWO_PI * (double)k / 64.0;
				Camera s = makeCamera(terrainRadiusAt(&t, th0) + CLEAR - PLANET_R,
				                      th0, 20.0);
				cameraSetRadiusRange(&s, R_LO, PLANET_R + 40000000.0);
				cameraSetFloor(&s, testGroundRadius, &t, CLEAR);

				const double r_start = cameraRadius(&s);
				for (int i = 0; i < 600; i++) {
					const double before = cameraRadius(&s);
					cameraPan(&s, 1.0, 0.0, DT);

					const double gap =
						cameraRadius(&s) - terrainRadiusAt(&t, cameraAngle(&s));
					if (gap < CLEAR - 1e-6) {
						side_below++;
						if (CLEAR - gap > worst_side_pen) worst_side_pen = CLEAR - gap;
					}
					if (cameraRadius(&s) > before + 1e-9) side_lifts++;
				}
				if (cameraRadius(&s) - r_start > tallest_climb)
					tallest_climb = cameraRadius(&s) - r_start;
			}

			CHECK_EQ_INT("panning sideways into rising ground lifts the eye over it",
			             side_below, 0);
			CHECK_TRUE("...and rising ground really did push it up during those runs",
			           side_lifts > 0);

			// CONTROL. The old flat limit, on the same descent. If this does not go
			// through the ground then none of the checks above could have failed
			// either, and the whole section would be decoration.
			int ctrl_below = 0, ctrl_angles = 0;
			double ctrl_worst = 0.0;

			for (int k = 0; k < 64; k++) {
				const double th0 = TWO_PI * (double)k / 64.0;
				Camera c0 = makeCamera(200.0, th0, 0.25);
				cameraSetRadiusRange(&c0, PLANET_R + 5.0, PLANET_R + 40000000.0);

				int hit = 0;
				for (int i = 0; i < 300; i++) {
					cameraPan(&c0, 0.0, -1.0, DT);
					const double gap =
						cameraRadius(&c0) - terrainRadiusAt(&t, cameraAngle(&c0));
					if (gap < 0.0) {
						ctrl_below++;
						hit = 1;
						if (-gap > ctrl_worst) ctrl_worst = -gap;
					}
				}
				ctrl_angles += hit;
			}

			CHECK_TRUE("the flat PLANET_R + 5 limit really does bury the camera",
			           ctrl_below > 0);

			TEST_LOG("      (64 longitudes x 5 s of full down-stick: %d frames resting "
			         "on the floor, closest approach %.6f m, worst penetration %.3g m)\n",
			         resting, lowest_clearance, worst_penetration);
			TEST_LOG("      (64 longitudes x 10 s of pure sideways at 20 m/px: floor "
			         "lifted the eye on %d frames, tallest single climb %.0f m, "
			         "penetration %.3g m)\n", side_lifts, tallest_climb, worst_side_pen);
			TEST_LOG("      (control, flat PLANET_R + 5 m: underground on %d frames at "
			         "%d of 64 longitudes, worst %.0f m below the surface)\n",
			         ctrl_below, ctrl_angles, ctrl_worst);
		}

		free(strip);
		free(cache);
	}

	// -------------------------------------------------------------------------
	// 10. Following the craft — Phase 12.1
	//
	// Until now nothing in the shipping build ever moved the camera by itself:
	// the 8.4 reentry probe had to pin it to the craft to photograph the glow,
	// and said so in its own comment. `cameraFollow` is that pin, made a real
	// control law.
	//
	// What it has to be true for:
	//   A. It rides the craft's motion exactly, so a craft doing 7 km/s stays
	//      framed at 0.25 m/px.
	//   B. It does NOT eat the pan. A player who panned 40 px off centre is
	//      still 40 px off centre a second later, because looking around while
	//      flying is the whole reason pan exists in flight.
	//   C. It reels the craft back in when the offset would take it off screen —
	//      a hard burn away from the camera, or a player who panned into empty
	//      sky, both end with the rocket visible again.
	//   D. It respects the terrain floor. The ride is a straight translation and
	//      a straight translation near the ground goes through hills.
	//
	// The CONTROL for A and C is the same run with no follow at all: that is
	// the behaviour being replaced, and it must lose the craft off the screen.
	// -------------------------------------------------------------------------
	{
		const double MPP   = 0.25;              // the 8.4 probe's zoom
		const double SLACK_PX = CAM_FOLLOW_SLACK * (double)SCREEN_H;

		// --- A. it rides the motion, and the control loses the craft ---
		{
			Camera f = makeCamera(45000.0, 0.0, MPP);
			Camera c = makeCamera(45000.0, 0.0, MPP);   // control: never followed

			// A craft climbing at 200 m/s and accelerating downrange, 5 s of it.
			wvec2 prev = f.pos;
			double worst_follow_px = 0.0, worst_ctrl_px = 0.0;

			for (int i = 0; i < 300; i++) {
				const double t  = (double)(i + 1) * DT;
				const double up = 200.0 * t + 0.5 * 20.0 * t * t;   // 20 m/s^2
				const wvec2  now = wv((PLANET_R + 45000.0 + up) * cos(0.0),
				                      (PLANET_R + 45000.0 + up) * sin(0.0));

				cameraFollow(&f, prev, now);
				prev = now;

				const double fdx = (f.pos.x - now.x) / f.mpp;
				const double fdy = (f.pos.y - now.y) / f.mpp;
				const double fpx = sqrt(fdx * fdx + fdy * fdy);
				if (fpx > worst_follow_px) worst_follow_px = fpx;

				const double cdx = (c.pos.x - now.x) / c.mpp;
				const double cdy = (c.pos.y - now.y) / c.mpp;
				const double cpx = sqrt(cdx * cdx + cdy * cdy);
				if (cpx > worst_ctrl_px) worst_ctrl_px = cpx;
			}

			CHECK_TRUE("the followed camera keeps the craft inside the slack circle",
			           worst_follow_px <= SLACK_PX + 1e-6);
			CHECK_TRUE("CONTROL: the un-followed camera loses it off the screen",
			           worst_ctrl_px > 0.5 * (double)SCREEN_H);

			TEST_LOG("      (5 s of a 20 m/s^2 climb at %.2f m/px: followed worst "
			         "%.1f px off centre, un-followed %.0f px)\n",
			         MPP, worst_follow_px, worst_ctrl_px);
		}

		// --- B. the player's pan survives the follow ---
		{
			Camera f = makeCamera(45000.0, 0.0, MPP);

			// Pan 40 px up, then follow a craft that is moving. The offset the pan
			// created must still be there afterwards: a follow that assigned the
			// craft's position would have wiped it on the first frame.
			const wvec2 craft0 = f.pos;
			f.pos = wv(f.pos.x + 40.0 * MPP * cos(0.0),
			           f.pos.y + 40.0 * MPP * sin(0.0));
			const double off0 = wvLen(wvSub(f.pos, craft0));

			wvec2 prev = craft0;
			for (int i = 0; i < 60; i++) {
				const double up  = 100.0 * (double)(i + 1) * DT;
				const wvec2  now = wv((PLANET_R + 45000.0 + up), 0.0);
				cameraFollow(&f, prev, now);
				prev = now;
			}

			const double off1 = wvLen(wvSub(f.pos, prev));
			CHECK_NEAR_D("a 40 px pan is still exactly 40 px after a second of follow",
			             off1, off0, 1e-6);
			TEST_LOG("      (pan offset %.3f m before, %.3f m after 60 followed frames)\n",
			         off0, off1);
		}

		// --- C. the slack circle actually clamps ---
		{
			Camera f = makeCamera(45000.0, 0.0, MPP);
			const wvec2 craft = f.pos;

			// Pan a long way out — ten times the slack — and follow a stationary
			// craft. One call must bring it back to exactly the slack radius, not
			// merely closer.
			f.pos = wv(f.pos.x + 10.0 * SLACK_PX * MPP, f.pos.y);
			cameraFollow(&f, craft, craft);

			const double off_px = wvLen(wvSub(f.pos, craft)) / f.mpp;
			CHECK_NEAR_D("a camera panned into empty sky is reeled back to the slack radius",
			             off_px, SLACK_PX, 1e-6);
			TEST_LOG("      (%.0f px of pan clamped back to %.1f px, the slack circle)\n",
			         10.0 * SLACK_PX, off_px);
		}

		// --- D. the terrain floor still holds ---
		{
			Terrain ft;
			terrainInit(&ft, PLANET_R, SEED);

			int    through = 0, ctrl_through = 0;
			double worst = 0.0, ctrl_worst = 0.0;

			for (int k = 0; k < 64; k++) {
				const double th = TWO_PI * (double)k / 64.0;

				Camera f = makeCamera(2000.0, th, 4.0);
				cameraSetFloor(&f, testGroundRadius, &ft, 5.0);

				// A craft descending through the surface — an impact, or a probe
				// injecting a state below ground. The camera must stop at the floor.
				wvec2 prev = f.pos;
				for (int i = 0; i < 200; i++) {
					const double r   = PLANET_R + 2000.0 - 40.0 * (double)i;
					const wvec2  now = wv(r * cos(th), r * sin(th));

					cameraFollow(&f, prev, now);
					prev = now;

					const double gap = cameraRadius(&f) - terrainRadiusAt(&ft, cameraAngle(&f));
					if (gap < 0.0) {
						through++;
						if (-gap > worst) worst = -gap;
					}

					// CONTROL: where the craft itself is. The camera is being asked to
					// go somewhere underground — if it never is, the floor above was
					// never tested and the whole case is decoration.
					const double cgap = r - terrainRadiusAt(&ft, th);
					if (cgap < 0.0) {
						ctrl_through++;
						if (-cgap > ctrl_worst) ctrl_worst = -cgap;
					}
				}
			}

			CHECK_EQ_INT("following a craft into the ground never puts the eye underground",
			             through, 0);
			CHECK_TRUE("CONTROL: with no floor the same descent does go underground",
			           ctrl_through > 0);
			TEST_LOG("      (64 longitudes x 200 frames of descent: %d underground with the "
			         "floor (worst %.3g m), %d without it (worst %.0f m))\n",
			         through, worst, ctrl_through, ctrl_worst);
		}
	}

	// ---------------------------------------------------------------------------
	// 11. cameraFitRadius — the widest zoom that still fits a planet on screen.
	//
	// P24, wave 7. Nothing above ever called it: every makeCamera() in this file sets
	// mpp_max by hand, the way the shipping camera used to be configured before this
	// function existed to derive it FROM a planet instead. The formula (camera.c:220)
	// is 2 * r * (1 + margin), the inflated on-screen diameter at 1 m/px, divided by
	// whichever screen axis is SHORTER — fitting the longer one would clip the planet
	// top and bottom, which is exactly what the header warns about.
	// ---------------------------------------------------------------------------
	{
		// A camera with the shipping screen, so the hand-derived numbers below can be
		// checked against a familiar shorter axis: 240 px (SCREEN_H < SCREEN_W).
		Camera c = makeCamera(1000.0, 0.0, 1.0);

		const double want0 = 2.0 * PLANET_R / (double)SCREEN_H;
		CHECK_NEAR_D("zero margin is exactly the diameter over the shorter axis",
		             cameraFitRadius(&c, PLANET_R, 0.0), want0, want0 * 1e-9);

		// A margin of 1.0 (100% extra room) must exactly DOUBLE the answer — the
		// trickiest claim here, because a margin bug that used (1 + margin) as a
		// divisor rather than a multiplier would still return a plausible-looking
		// smaller number instead of the doubled one. Proven able to fail below.
		const double want1 = 2.0 * PLANET_R * 2.0 / (double)SCREEN_H;
		CHECK_NEAR_D("a margin of 1.0 exactly doubles the near-zero-margin result",
		             cameraFitRadius(&c, PLANET_R, 1.0), want1, want1 * 1e-9);
		CHECK_NEAR_D("...and it is exactly twice the margin-0 answer",
		             cameraFitRadius(&c, PLANET_R, 1.0), 2.0 * want0, want0 * 1e-9);

		// The SHORTER axis governs, whichever one it is: a portrait screen (240 wide,
		// 400 tall) has the same 240 px shorter side as the landscape one above and
		// must give the IDENTICAL answer.
		Camera portrait;
		cameraInit(&portrait, wv(PLANET_R + 1000.0, 0.0), 1.0, 240, 400);
		CHECK_NEAR_D("a portrait screen with the same shorter axis gives the same answer",
		             cameraFitRadius(&portrait, PLANET_R, 0.0), want0, want0 * 1e-9);

		// A bigger planet needs a larger far-zoom limit — a strict ordering rather than
		// a second hand-derived number, so this does not just repeat the arithmetic
		// above under a different name.
		CHECK_TRUE("a bigger planet needs a larger far-zoom limit",
		           cameraFitRadius(&c, PLANET_R * 2.0, 0.0) >
		           cameraFitRadius(&c, PLANET_R, 0.0));

		// Degenerate screen: cameraFitRadius falls back to the camera's OWN mpp rather
		// than dividing by a shorter axis of zero. Exercised on both axes, because
		// `shorter` picks whichever is smaller and either one being zero must trip it.
		Camera zero_w, zero_h, zero_both;
		cameraInit(&zero_w,    wv(PLANET_R, 0.0), 77.0, 0,   240);
		cameraInit(&zero_h,    wv(PLANET_R, 0.0), 77.0, 400, 0);
		cameraInit(&zero_both, wv(PLANET_R, 0.0), 77.0, 0,   0);
		CHECK_NEAR_D("a zero screen WIDTH falls back to the camera's own mpp",
		             cameraFitRadius(&zero_w, PLANET_R, 0.0), 77.0, 1e-9);
		CHECK_NEAR_D("a zero screen HEIGHT falls back to the camera's own mpp",
		             cameraFitRadius(&zero_h, PLANET_R, 0.0), 77.0, 1e-9);
		CHECK_NEAR_D("a zero-by-zero screen also falls back rather than dividing by zero",
		             cameraFitRadius(&zero_both, PLANET_R, 0.0), 77.0, 1e-9);

		// P24, wave 7 — A NaN POSITION, WHICH IS THE CASE THE THREE DEGENERATE-CENTRE
		// GUARDS WERE WRITTEN FOR AND THE ONE THEY LET THROUGH.
		//
		// camera.h states the contract in its own words: a camera with no defined "up"
		// falls back to +y "rather than returning NaN". All three guards spelled that as
		// `r <= 0.0`, and `NaN <= 0.0` is FALSE — so a NaN position was the single input
		// the fallback existed for and the single input that skipped it. Zero was handled;
		// NaN walked past and came out the other side.
		//
		// Why it matters more here than in most places: the camera multiplies EVERY vertex
		// the frame draws. camera.c's own comment two lines above cameraUp says it — a
		// screen full of NaN draws nothing at all and looks identical to a dead renderer,
		// so the player sees a black screen with no error and nothing to report. And
		// cameraFollow's clamp is worse than transient: with r NaN both `r < lo` and
		// `r > r_max` are false, so the clamp declines to clamp and writes the NaN
		// straight back into c->pos. Once in, it never leaves.
		//
		// All three are exercised, not just the one with the documented contract, because
		// they are three separate copies of the same misspelling and a fix applied to one
		// proves nothing about the other two. Proven able to fail: against the `<= 0.0`
		// spelling all three of these reported NaN.
		{
			Camera nan_cam;
			cameraInit(&nan_cam, wv((double)NAN, (double)NAN), 10.0, 400, 240);

			const wvec2 up = cameraUp(&nan_cam);
			CHECK_TRUE("a NaN camera position still has a finite up vector",
			           isfinite(up.x) && isfinite(up.y));
			CHECK_NEAR_D("...and it is the documented +y fallback (x)", up.x, 0.0, 1e-12);
			CHECK_NEAR_D("...and it is the documented +y fallback (y)", up.y, 1.0, 1e-12);

			// Panning from a NaN position must RECOVER to somewhere real, the same way
			// panning from dead centre lifts to the inner limit, rather than carrying the
			// NaN forward into the new position.
			Camera nan_pan;
			cameraInit(&nan_pan, wv((double)NAN, (double)NAN), 10.0, 400, 240);
			cameraSetRadiusRange(&nan_pan, PLANET_R, PLANET_R * 100.0);
			cameraPan(&nan_pan, 1.0, 0.0, 1.0 / 60.0);
			CHECK_TRUE("panning from a NaN position recovers to a finite one",
			           isfinite(nan_pan.pos.x) && isfinite(nan_pan.pos.y));

			// cameraFollow ends in a clamp that reads r and decides whether to correct it.
			// A NaN r fails both comparisons, so the clamp silently agrees the position is
			// fine and stores it — the failure mode where a guard runs, finds nothing to
			// object to, and is wrong.
			Camera nan_follow;
			cameraInit(&nan_follow, wv((double)NAN, (double)NAN), 10.0, 400, 240);
			cameraSetRadiusRange(&nan_follow, PLANET_R, PLANET_R * 100.0);
			cameraFollow(&nan_follow, wv(PLANET_R, 0.0), wv(PLANET_R, 100.0));
			CHECK_TRUE("following from a NaN position does not store a NaN back",
			           isfinite(nan_follow.pos.x) && isfinite(nan_follow.pos.y));
		}

		TEST_LOG("      (Earth, margin 0: %.1f m/px; margin 1.0: %.1f m/px; portrait "
		         "agrees: %.1f m/px)\n",
		         cameraFitRadius(&c, PLANET_R, 0.0), cameraFitRadius(&c, PLANET_R, 1.0),
		         cameraFitRadius(&portrait, PLANET_R, 0.0));
	}
}
