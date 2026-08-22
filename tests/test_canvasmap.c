// Canvas coordinate mapping — the build editor's touch->craft and craft->screen pair.
//
// The test that matters here is the ROUND TRIP: canvasTouchToCraft and
// canvasCraftToScreen are exact inverses across the TWO PIXEL FRAMES — touch px are
// top-left origin (+y down), GPU px bottom-left origin (+y up) — so a touch at
// (tx, ty) reappears from craft space at (tx, h - ty): same physical pixel, opposite
// datum.  The suite asserts that on a grid of sample points across both the 400-wide
// (old) and 320-wide (current) layouts.  The camera position helper is pinned to the
// value editorInit feeds s_cam for the 320-wide layout.

#include "../source/sim/canvasmap.h"
#include "test.h"

void test_canvasmap(void);

void test_canvasmap(void)
{
	printf("\n-- canvasmap --\n");

	// ---- craft (0,0) maps to (w/2, origin_y) for both layouts --------------------
	{
		// Craft (0,0) is NOT touch (0,0): touch (0,0) -> canvas (0, h) ->
		// craft ((0 - w/2)/ppm, (h - origin_y)/ppm).  Craft (0,0) is reached from
		// touch (w/2, h - origin_y).  So the datum pin goes through the inverse:
		// craft (0,0) -> screen must land on (w/2, origin_y).
		float sx, sy;
		canvasCraftToScreen(400.0f, 12.0f, 48.0f, 0.0f, 0.0f, &sx, &sy);
		CHECK_NEAR_F("canvasmap 400w: craft(0,0) -> screen_x", sx, 200.0f, 1e-4f);
		CHECK_NEAR_F("canvasmap 400w: craft(0,0) -> screen_y", sy, 48.0f, 1e-4f);
	}
	{
		float sx, sy;
		canvasCraftToScreen(320.0f, 12.0f, 48.0f, 0.0f, 0.0f, &sx, &sy);
		CHECK_NEAR_F("canvasmap 320w: craft(0,0) -> screen_x", sx, 160.0f, 1e-4f);
		CHECK_NEAR_F("canvasmap 320w: craft(0,0) -> screen_y", sy, 48.0f, 1e-4f);
	}

	// ---- touchToCraft and craftToScreen are exact inverses ------------------------
	// Grid of sample points: several x values and several y values, for both layouts.
	// The pair inverts ACROSS FRAMES: touch px count +y down from the top-left,
	// canvasCraftToScreen's output counts +y up from the bottom-left (that is the
	// frame the draw pass consumes — see the header).  One physical pixel is
	// therefore expected to come back at y' = h - y, not y' = y; pinning that flip
	// here guards its direction exactly as much as the round trip itself.
	{
		static const float ww[2] = { 400.0f, 320.0f };
		static const float hh = 240.0f;
		static const float pp = 12.0f;
		static const float oy = 48.0f;
		int mismatches = 0;
		int probed     = 0;

		for (int lw = 0; lw < 2; lw++) {
			const float sw = ww[lw];
			// Sample touch-space points: edges, centre, a few off-centre.
			const float txs[6] = { 0.0f, sw * 0.25f, sw * 0.5f,
			                       sw * 0.75f, sw - 1.0f, sw * 0.33f };
			const float tys[6] = { 0.0f, 30.0f, hh * 0.5f,
			                       hh - 48.0f, hh - 1.0f, 77.0f };

			for (int ix = 0; ix < 6; ix++) {
				for (int iy = 0; iy < 6; iy++) {
					const float tx = txs[ix];
					const float ty = tys[iy];
					float mx, my;
					canvasTouchToCraft(sw, hh, pp, oy, tx, ty, &mx, &my);
					float sx, sy;
					canvasCraftToScreen(sw, pp, oy, mx, my, &sx, &sy);

					// touch (tx, ty) -> craft -> GPU should land back on the same
					// pixel, expressed in the GPU frame: (tx, hh - ty).
					const float dx = sx - tx;
					const float dy = sy - (hh - ty);
					if (fabsf(dx) > 1e-4f || fabsf(dy) > 1e-4f)
						mismatches++;
					probed++;
				}
			}
		}
		CHECK_TRUE("canvasmap: round-trip probed a meaningful number of points", probed > 60);
		CHECK_EQ_INT("canvasmap: touch->craft->GPU round-trip is exact across frames",
		             mismatches, 0);
	}

	// ---- y-flip direction: touch (0,0) is top-left of screen ----------------------
	// In craft space, top-left means +x is RIGHT and +y is UP from the centre.
	// touch (0,0) -> canvas (0, h) -> craft: x = (0 - w/2)/ppm < 0, y = (h - oy)/ppm > 0
	// touch (0,h) -> canvas (0, 0) -> craft: x = (0 - w/2)/ppm < 0, y = (0 - oy)/pm < 0
	{
		float tlx, tly, blx, bly, trx, try_;
		canvasTouchToCraft(320.0f, 240.0f, 12.0f, 48.0f, 0.0f, 0.0f,   &tlx, &tly);
		canvasTouchToCraft(320.0f, 240.0f, 12.0f, 48.0f, 0.0f, 240.0f, &blx, &bly);
		CHECK_TRUE("canvasmap: touch top-left has positive craft y", tly > 0.0f);
		CHECK_TRUE("canvasmap: touch bottom-left has negative craft y", bly < 0.0f);
		// Both are at the left edge, so both have negative craft x.
		CHECK_TRUE("canvasmap: touch left edge has negative craft x", tlx < 0.0f);
		canvasTouchToCraft(320.0f, 240.0f, 12.0f, 48.0f, 320.0f, 0.0f, &trx, &try_);
		CHECK_TRUE("canvasmap: touch right edge has positive craft x", trx > 0.0f);
	}

	// ---- camPosY reproduces the value editorInit feeds s_cam ----------------------
	// For the 320-wide layout: h=240, ppm=12, origin_y=48 -> (120 - 48)/12 = 6.0 m.
	{
		const float cam_y = canvasCamPosY(240.0f, 12.0f, 48.0f);
		CHECK_NEAR_F("canvasmap: camPosY for 320w layout", cam_y, 6.0f, 1e-4f);
	}

	// ---------------------------------------------------------------------------
	// GESTURES (P4) — the live-view forms.
	//
	// The editor now zooms (6..24 px/m) and pans, so every mapping question gets asked
	// through canvasTouchToCraftAt / canvasCraftToScreenAt with a live datum pixel.
	// Three properties are pinned here, in the order they can break:
	//
	//   1. DATUM PINS PER SCALE — craft (0,0) lands on (w/2, origin_y) through the
	//      ORIGINAL pair at each of ppm 6 / 12 / 24, because the home view must stay
	//      correct no matter what the clamp range became.
	//   2. EXACT REDUCTION — the _At pair fed the DEFAULT view reproduces the original
	//      pair bit-for-bit (==, not epsilon). This is the byte-compatibility promise:
	//      until the player actually pans or zooms, placement arithmetic is unchanged.
	//   3. ROUND TRIP THROUGH PANNED VIEWS — touch -> craft -> GPU returns to the same
	//      physical pixel across frames, at every scale, with the datum parked well
	//      away from home.
	// ---------------------------------------------------------------------------

	{
		static const float ppms[3] = { 6.0f, 12.0f, 24.0f };
		const float sw = 320.0f;
		const float oy = 48.0f;

		// 1. Datum pin per scale, through the originals.
		for (int k = 0; k < 3; k++) {
			char msg[80];
			float sx, sy;
			canvasCraftToScreen(sw, ppms[k], oy, 0.0f, 0.0f, &sx, &sy);
			snprintf(msg, sizeof msg,
			         "canvasmap: craft(0,0) pinned at ppm %.0f", (double)ppms[k]);
			CHECK_NEAR_F(msg, sx, sw * 0.5f, 1e-4f);
			CHECK_NEAR_F(msg, sy, oy, 1e-4f);
		}

		// 2. Exact reduction: default view => _At pair IS the original pair.
		int reduce_mismatch = 0;
		for (int k = 0; k < 3; k++) {
			const float ppm = ppms[k];
			float ax, ay, bx, by;
			canvasTouchToCraft(sw, 240.0f, ppm, oy, 123.0f, 77.0f, &ax, &ay);
			canvasTouchToCraftAt(240.0f, ppm, sw * 0.5f, oy, 123.0f, 77.0f, &bx, &by);
			if (ax != bx || ay != by)
				reduce_mismatch++;
			canvasCraftToScreen(sw, ppm, oy, -3.25f, 9.5f, &ax, &ay);
			canvasCraftToScreenAt(ppm, sw * 0.5f, oy, -3.25f, 9.5f, &bx, &by);
			if (ax != bx || ay != by)
				reduce_mismatch++;
		}
		CHECK_EQ_INT("canvasmap: _At pair reduces exactly to originals at default view",
		             reduce_mismatch, 0);

		// 3. Round trip through a PANNED view at every scale. Datum parked at
		// (40, 200): bottom-left-ish, so both axes carry a real offset.
		int pan_mismatches = 0;
		int pan_probed     = 0;
		for (int k = 0; k < 3; k++) {
			const float ppm = ppms[k];
			const float ox = 40.0f;
			const float vx = 200.0f;
			const float txs[5] = { 1.0f, 80.0f, 160.0f, 240.0f, 318.0f };
			const float tys[5] = { 1.0f, 60.0f, 120.0f, 180.0f, 238.0f };
			for (int ix = 0; ix < 5; ix++) {
				for (int iy = 0; iy < 5; iy++) {
					float mx, my, sx, sy;
					canvasTouchToCraftAt(240.0f, ppm, ox, vx, txs[ix], tys[iy],
					                     &mx, &my);
					canvasCraftToScreenAt(ppm, ox, vx, mx, my, &sx, &sy);
					if (fabsf(sx - txs[ix]) > 1e-4f ||
					    fabsf(sy - (240.0f - tys[iy])) > 1e-4f)
						pan_mismatches++;
					pan_probed++;
				}
			}
		}
		CHECK_TRUE("canvasmap: panned round-trip probed all three scales",
		           pan_probed == 75);
		CHECK_EQ_INT("canvasmap: panned view round-trip is exact at ppm 6/12/24",
		             pan_mismatches, 0);

		// The DRAG LAW the editor applies — ox' = ox + dx, oy' = oy - dy, the y delta
		// sign-flipped because touch grows DOWN while GPU grows UP — pinned through
		// the public helpers by content-follows-finger: the world point grabbed at
		// press time is still under the pen after the drag, expressed purely as a
		// view change. Drag right 30 px and up 10 px from a grab at (100, 100).
		float gx, gy, hx, hy;
		canvasTouchToCraftAt(240.0f, 12.0f, 160.0f, 48.0f,
		                     100.0f, 100.0f, &gx, &gy);
		canvasTouchToCraftAt(240.0f, 12.0f, 160.0f + 30.0f, 48.0f - (-10.0f),
		                     130.0f, 90.0f, &hx, &hy);
		CHECK_NEAR_F("canvasmap: pan drag keeps the grabbed point under the pen",
		             hx, gx, 1e-5f);
		CHECK_NEAR_F("canvasmap: pan drag keeps the grabbed point under the pen (y)",
		             hy, gy, 1e-5f);

		// ...and the same drag really moved the world with the finger: craft (0,0)
		// lands 30 px right and 10 px higher on screen afterwards.
		float sx0, sy0, sx1, sy1;
		canvasCraftToScreenAt(12.0f, 160.0f, 48.0f, 0.0f, 0.0f, &sx0, &sy0);
		canvasCraftToScreenAt(12.0f, 190.0f, 58.0f, 0.0f, 0.0f, &sx1, &sy1);
		CHECK_NEAR_F("canvasmap: datum follows an upward drag upward", sx1 - sx0, 30.0f, 1e-5f);
		CHECK_NEAR_F("canvasmap: datum follows an upward drag upward (GPU y)", sy1 - sy0, 10.0f, 1e-5f);

		// Zoom direction: one metre occupies MORE pixels as ppm rises. Guards against
		// an mpp/ppm inversion ever creeping into the helpers' callers.
		float sx6a, sy6a, sx24a, sy24a, sx6b, sy6b, sx24b, sy24b;
		canvasCraftToScreenAt(6.0f,  160.0f, 48.0f, 0.0f, 0.0f, &sx6a,  &sy6a);
		canvasCraftToScreenAt(6.0f,  160.0f, 48.0f, 1.0f, 0.0f, &sx6b,  &sy6b);
		canvasCraftToScreenAt(24.0f, 160.0f, 48.0f, 0.0f, 0.0f, &sx24a, &sy24a);
		canvasCraftToScreenAt(24.0f, 160.0f, 48.0f, 1.0f, 0.0f, &sx24b, &sy24b);
		CHECK_NEAR_F("canvasmap: 1 m spans 6 px at ppm 6",   sx6b - sx6a, 6.0f, 1e-4f);
		CHECK_NEAR_F("canvasmap: 1 m spans 24 px at ppm 24", sx24b - sx24a, 24.0f, 1e-4f);
		CHECK_NEAR_F("canvasmap: datum unmoved by scaling about it", sy24b - sy24a, 0.0f, 1e-6f);
	}
}
